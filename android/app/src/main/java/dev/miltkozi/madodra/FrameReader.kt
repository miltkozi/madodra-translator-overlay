package dev.miltkozi.madodra

import android.os.Build
import android.os.SystemClock

internal fun Plane.maskHybrid(subtitle: Box, pill: Box?, sw: Int, sh: Int) {
    if (subtitle != excluded) mask(subtitle)
    pill?.let { mask(it.fitMask(sw, sh, w, h)) }
}

internal fun Mode.releaseIfParked(reset: () -> Unit) {
    if (this == Mode.HIDDEN || this == Mode.UI_IDLE) reset()
}

// Retire inference before cadence, diagnostics or layer work on the projection queue.
internal fun CaptureGeneration.retireFor(decision: Decision) {
    if (decision.clear) select(0)
    else if (decision.cancelledTicket != 0L) retire(decision.cancelledTicket)
}

internal enum class FrameRead {
    NO_IMAGE, FRESH, REJECTED;

    fun verifyLatest(hasPlane: Boolean, validate: () -> Boolean) = hasPlane && when (this) {
        NO_IMAGE -> true // The retained plane was already observed by poll.
        REJECTED -> false
        FRESH -> validate()
    }
}

internal data class FrameGeometry(
    val w: Int, val h: Int, val sw: Int, val sh: Int, val safe: SafeArea, val visible: SafeArea,
    val area: CaptureArea = CaptureArea(sw, sh, sw, sh)
)

// One stream per attachment. Worker feedback always targets its original
// generation, even when an ML Kit completion arrives after a restart.
internal interface FrameStream {
    val id: CaptureGeneration
    val scan: Boolean
    val inPlace: Boolean
    fun started(decision: Decision, frame: Plane, now: Long)
    fun verify(lines: List<Line>): Boolean
    fun watchScan(ticket: Long, lines: List<Line>)
    fun refreshBattle()
    fun published(ticket: Long, count: Int, dueAt: Long)
    fun failed(ticket: Long)
    fun slotReleased()
}

internal class FrameReader(
    private val session: ProjectionSession,
    private val core: MobileCore,
    private val verifier: ExclusionVerifier,
    layers: Lazy<OverlayController?>,
    private val thermalStatus: () -> Int,
    private val diagnostic: Boolean,
    private val trace: CaptureTrace,
    private val runner: FrameJobRunner,
    private val publisher: FramePublisher
) {
    companion object {
        fun read(core: MobileCore, frame: Plane, available: Boolean): Decision =
            core.ingest(frame.bytes, frame.w, frame.h, frame.row, frame.pixel, available)
    }

    private val overlay by layers
    private val frames = session.frames
    private val polls = PendingPoll({ task, delay -> frames.postDelayed(task, delay) }, frames::removeCallbacks)
    private val refreshReader = { session.skipFrame(recapture = true) }

    fun reset(id: CaptureGeneration, active: Mode) {
        frames.post {
            if (!id.active) return@post
            try {
                polls.cancel()
                active.releaseIfParked(core::resetCapture)
                session.resetReader()
                runner.resetBuffers()
            } catch (_: LinkageError) { session.failCapture(id) }
            catch (_: Exception) { session.failCapture(id) }
        }
    }

    fun attach(id: CaptureGeneration, active: Mode, geometry: FrameGeometry, hybridMask: Box?,
               inPlace: Boolean, proofEpoch: Long) {
        frames.postDelayed({
            if (!id.active) return@postDelayed
            try {
                val (w, h, sw, sh, safe, visible) = geometry
                when {
                    active == Mode.SCAN_PENDING -> core.configure(CoreMode.UI, safe)
                    // Native AUTO centers the story independently. Preserve both
                    // physical edges for UI and battle controls.
                    active == Mode.AUTO -> core.configure(CoreMode.AUTO, visible, aspect = 16.0 / 9.0)
                    else -> core.configure(CoreMode.STORY, visible.storyInsets(w, h),
                        aspect = 16.0 / 9.0, hybridMask = hybridMask)
                }
                session.attach(w, h)
                Stream(id, active, hybridMask, sw, sh, inPlace, proofEpoch, geometry.area).poll()
            } catch (_: LinkageError) { session.failCapture(id) }
            catch (_: Exception) { session.failCapture(id) }
        }, if (diagnostic && Build.VERSION.SDK_INT < 34) 5000L else 0L)
    }

    private inner class Stream(
        override val id: CaptureGeneration,
        active: Mode,
        private val hybridMask: Box?,
        private val sw: Int,
        private val sh: Int,
        override val inPlace: Boolean,
        private val proofEpoch: Long,
        private val area: CaptureArea
    ) : FrameStream {
        override val scan = active == Mode.SCAN_PENDING
        private val cadence = LiveCadence(active) { dueAt -> polls.advance(SystemClock.elapsedRealtime(), dueAt) }

        private fun schedule() {
            if (!id.active) return
            val normal = cadence.delay(thermalStatus(), SystemClock.elapsedRealtime())
            val delay = if (inPlace && !scan) requireNotNull(overlay).nextLivePoll(normal, refreshReader) else normal
            polls.schedule(SystemClock.elapsedRealtime(), delay, ::poll)
        }

        private fun readFrame(): FrameRead {
            session.copyLatest(hybridMask, compareRgb = cadence.ui)?.let { p ->
                if (inPlace && !scan) {
                    val controls = overlay?.controlsForFrame(session.frameTimestampNs, live = true)
                    if (!verifier.verify(id, proofEpoch, p, controls, sw, sh, area)) return FrameRead.REJECTED
                    // Intermediate positions in a drag cannot be checked with
                    // just two grips. Never retain this frame for debounce.
                    if (controls?.multipleMoves == true) session.skipFrame(controls.recapture)
                } else if (hybridMask != null) {
                    val controls = overlay?.controlsForFrame(session.frameTimestampNs)
                    if (controls == null) session.skipFrame()
                    else {
                        p.maskHybrid(hybridMask, null, sw, sh)
                        p.mask(area.mask(controls.mask, p.w, p.h))
                    }
                }
                return FrameRead.FRESH
            }
            return FrameRead.NO_IMAGE
        }

        fun poll() {
            if (!id.active) return
            try {
                val read = if (!scan || session.plane == null) readFrame() else FrameRead.NO_IMAGE
                if (!id.active || read == FrameRead.REJECTED) return
                val fresh = read == FrameRead.FRESH
                if (scan && fresh) {
                    // Later comparisons must never overwrite the clean OCR source.
                    publisher.clear(id, sw, sh)
                }
                val frame = session.plane
                if (frame != null && diagnostic) {
                    publisher.diagnostic(id, frame.stats())
                    return
                }
                val now = SystemClock.elapsedRealtime()
                if (frame != null && cadence.shouldIngest(fresh, id.current, cadence.retryDue(now), frame, now)) {
                    if (ingest(frame, now) && scan) return
                }
                schedule()
            } catch (_: LinkageError) { session.failCapture(id) }
            catch (_: Exception) { session.failCapture(id) }
        }

        private fun ingest(frame: Plane, sampledAt: Long): Boolean {
            // Only this frame queue acquires the slot. The worker can only
            // release it, so a free slot stays free through handoff.
            val decision = read(core, frame, runner.available && cadence.allowOcr(sampledAt, thermalStatus()))
            id.retireFor(decision)
            val now = SystemClock.elapsedRealtime()
            cadence.observe(decision, now, decision.ticket == 0L && decision.crop == null && frame.isDark())
            trace.observe(decision, now)
            updateLayer(decision, frame)
            // Snapshot rendering may have taken time since the native decision.
            return decision.ticket != 0L && runner.submit(this, decision, frame, SystemClock.elapsedRealtime())
        }

        private fun updateLayer(decision: Decision, frame: Plane) {
            if (decision.clear && !scan && !decision.hudChanged)
                publisher.clear(id, frame.w, frame.h, decision.hudRevision)
            if (decision.hudChanged && id.active) {
                val snapshot = core.readBattleSnapshot(decision.hudRevision)
                publisher.publishSnapshot(id, decision.hudRevision, snapshot, frame, decision.battle)
            }
        }

        // Both validation and post-commit observation can consume a HUD change.
        private fun observeOnly(frame: Plane): Decision {
            val check = read(core, frame, false)
            id.retireFor(check)
            val now = SystemClock.elapsedRealtime()
            cadence.observe(check, now)
            trace.observe(check, now)
            updateLayer(check, frame)
            return check
        }

        override fun refreshBattle() {
            if (id.active) session.plane?.let(::observeOnly)
        }

        override fun started(decision: Decision, frame: Plane, now: Long) = cadence.started(decision, frame, now)

        private var scanWatch: FrozenWatch? = null

        private fun scanChanged(lines: List<Line>): Boolean {
            val frame = session.plane ?: return true
            val watch = scanWatch ?: FrozenWatch(frame.w, frame.h, emptyList())
            return session.readLatest { image ->
                if (image.width != frame.w || image.height != frame.h) return@readLatest true
                val p = image.planes[0]
                val pill = overlay?.controlsForFrame()?.mask?.let { area.mask(it, frame.w, frame.h) }
                watch.changedBeforeCommit(lines, pill, ScanPixels(frame.bytes, frame.row, frame.pixel),
                    ScanPixels(p.buffer, p.rowStride, p.pixelStride))
            } == true
        }

        override fun watchScan(ticket: Long, lines: List<Line>) {
            frames.post {
                if (!id.valid(ticket)) return@post
                val frame = session.plane ?: return@post
                scanWatch = FrozenWatch(frame.w, frame.h, emptyList())
                fun checkFrame() {
                    if (scanWatch == null || !id.valid(ticket)) return
                    try {
                        if (scanChanged(lines)) {
                            scanWatch = null
                            id.retire(ticket)
                            session.detach()
                            publisher.scanChanged(id)
                        } else frames.postDelayed(::checkFrame, 150L)
                    } catch (_: Exception) { session.failCapture(id) }
                }
                checkFrame()
            }
        }

        // Called synchronously on the projection queue immediately before commit.
        override fun verify(lines: List<Line>): Boolean {
            if (scan) {
                val changed = scanChanged(lines)
                scanWatch = null
                session.detach()
                return !changed
            }
            val updated = readFrame()
            return updated.verifyLatest(session.plane != null) {
                !observeOnly(requireNotNull(session.plane)).clear
            }
        }

        override fun published(ticket: Long, count: Int, dueAt: Long) {
            frames.post {
                if (!id.valid(ticket)) return@post
                cadence.result(ticket, count, dueAt)
                // Native scheduling owns partial OCR retries. FailureGate
                // independently decides whether to issue HTTP requests.
                cadence.published()
            }
        }

        override fun failed(ticket: Long) {
            frames.post { if (id.valid(ticket)) cadence.deferOcr(SystemClock.elapsedRealtime()) }
        }

        override fun slotReleased() {
            if (scan) frames.post { scanWatch = null }
            else frames.post { if (id.active) cadence.slotReleased(thermalStatus()) }
        }
    }
}
