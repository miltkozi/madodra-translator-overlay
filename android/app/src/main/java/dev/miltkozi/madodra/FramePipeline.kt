package dev.miltkozi.madodra

import android.content.Context
import android.graphics.Bitmap
import android.os.Build
import android.os.PowerManager
import android.os.SystemClock
import android.widget.Toast
import java.util.concurrent.ExecutorService
import java.util.concurrent.Executors
import java.util.concurrent.Semaphore
import java.util.zip.CRC32

internal fun Plane.maskHybrid(subtitle: Box, pill: Box?, sw: Int, sh: Int) {
    if (subtitle != excluded) mask(subtitle)
    pill?.let { mask(it.fitMask(sw, sh, w, h)) }
}

internal class FramePipeline(
    private val context: Context,
    private val session: ProjectionSession,
    private val state: CaptureState,
    private val verifier: ExclusionVerifier,
    windows: () -> OverlayController?,
    private val diagnostic: Boolean,
    private val restart: () -> Unit,
    private val finishWith: (String) -> Unit
) {
    private val overlay by lazy(windows)
    private val main = session.main
    private val frames = session.frames
    private val refreshReader = { session.skipFrame(recapture = true) }
    private val wm get() = session.wm
    private val power by lazy { context.getSystemService(PowerManager::class.java) }
    private val jobs = Executors.newSingleThreadExecutor()
    private val bitmapSlot = Semaphore(1)
    private val captures = bitmapPool()
    private val scaled = bitmapPool()
    private val stripPixels = PixelScratch()
    private val patchPixels = PixelScratch()
    private val core = MobileCore()
    private var ocr: OcrEngine? = null
    // Worker-only guard for frames queued before main processes the terminal failure.
    private var ocrStartupFailed = false
    private var translator: Translator? = null
    private var retryAfter = 0L
    private val trace = CaptureTrace { android.util.Log.d("MadodraCapture", it) }
    private var scanOnScreen = false

    fun initialize(settings: Settings) {
        core.load(settings.glossary())
        translator = settings.backend(core)
        ocr = when (settings.ocrEngine) {
            OcrChoice.MLKIT -> MlKitJapaneseOcrEngine()
            OcrChoice.ONNX_V6_SMALL -> FallbackOcrEngine(
                primary = { OnnxMobileOcrEngine(context) },
                fallback = ::MlKitJapaneseOcrEngine
            ) {
                main.post {
                    Toast.makeText(context, "파인튜닝 OCR 초기화 실패 · ML Kit OCR로 전환됨", Toast.LENGTH_LONG).show()
                }
            }
        }
    }

    fun probeCleared() { scanOnScreen = false }

    fun start(id: CaptureGeneration, w: Int, h: Int) {
        val active = state.active
        val scan = active == Mode.SCAN_PENDING
        val live = state.live && (active == Mode.AUTO || active == Mode.STORY)
        val proofEpoch = state.proofEpoch
        val exclusion = state.captureBarrier(scanOnScreen)
        val metrics = wm.currentWindowMetrics
        val sw = metrics.bounds.width()
        val sh = metrics.bounds.height()
        val safe = metrics.safe().scale(sw, sh, w, h)
        val hybrid = active == Mode.STORY && !live && !diagnostic
        // Stable system bar reservations keep the controls reachable. The game itself
        // uses the immersive display, so hidden bars must not shift dialogue detection.
        val shown = metrics.windowInsets.getInsets(android.view.WindowInsets.Type.systemBars() or
            android.view.WindowInsets.Type.displayCutout())
        val story = SafeArea(shown.left, shown.top, shown.right, shown.bottom)
            .scale(sw, sh, w, h).storyInsets(w, h)
        frames.post {
            if (!id.active) return@post
            try {
                session.resetReader()
                captures.discard()
                jobs.execute {
                    scaled.discard()
                    stripPixels.clear()
                    patchPixels.clear()
                }
                retryAfter = 0
            } catch (_: Exception) { session.failCapture(id) }
        }

        fun attach(hybridMask: Box?) {
            frames.postDelayed({
                if (!id.active) return@postDelayed
                try {
                    when {
                        scan -> core.configure(CoreMode.UI, safe)
                        active == Mode.AUTO -> core.configure(CoreMode.AUTO, story, aspect = 16.0 / 9.0)
                        else -> core.configure(CoreMode.STORY, story, aspect = 16.0 / 9.0, hybridMask = hybridMask)
                    }
                    session.attach(w, h)
                    poll(id, active, hybridMask, sw, sh, live || exclusion.inPlace, LiveCadence(active), proofEpoch)
                } catch (_: Exception) { session.failCapture(id) }
            }, if (diagnostic && Build.VERSION.SDK_INT < 34) 5000L else 0L)
        }
        fun connect() {
            if (!id.active || (!scan && active != Mode.STORY && !(live && active == Mode.AUTO))) return
            if (live) verifier.awaitGrip(id, requireNotNull(overlay), proofEpoch) { attach(null) }
            else if (hybrid) {
                // Initial attachment and rotations can precede the caption layer's layout.
                val windows = requireNotNull(overlay)
                val deadline = SystemClock.uptimeMillis() + 1500
                fun awaitLayout() {
                    if (!id.active) return
                    val bar = if (windows.pillBounds == null) null else windows.watchSubtitle(sw, sh) {
                        // A new generation configures the core and reader with
                        // the same mask after the new layer geometry is drawn.
                        main.post { if (id.active) restart() }
                    }
                    if (bar != null) attach(bar.fitMask(sw, sh, w, h))
                    else if (SystemClock.uptimeMillis() < deadline) main.postDelayed(::awaitLayout, 32)
                    else session.failCapture(id)
                }
                awaitLayout()
            } else attach(null)
        }
        if (exclusion.needsBlank) {
            val windows = requireNotNull(overlay)
            var confirmed = false
            windows.clearBeforeCapture(exclusion) {
                if (!id.active) return@clearBeforeCapture
                confirmed = true
                state.blankCommitted()
                scanOnScreen = false
                if (!scan) windows.show(emptyList(), sw, sh)
                connect()
            }
            // Both a frozen scan and revoked live captions can extend beyond
            // the hybrid mask. Do not attach its reader until both clears commit.
            if (!scan) main.postDelayed({
                if (id.active && !confirmed) finishWith("오버레이 지우기 시간 초과 · 공유 중지됨")
            }, 3000)
        } else connect()
    }

    private fun poll(id: CaptureGeneration, active: Mode, hybridMask: Box?, sw: Int, sh: Int, inPlace: Boolean,
                     cadence: LiveCadence, proofEpoch: Long) {
        if (!id.active) return
        val scan = active == Mode.SCAN_PENDING
        fun schedule(normal: Long) {
            if (!id.active) return
            val delay = if (inPlace && !scan) requireNotNull(overlay).nextLivePoll(normal, refreshReader) else normal
            frames.postDelayed({ poll(id, active, hybridMask, sw, sh, inPlace, cadence, proofEpoch) }, delay)
        }
        try {
            val wait = retryAfter - SystemClock.elapsedRealtime()
            if (wait > 0) {
                schedule(wait)
                return
            }
            var fresh = false
            if (!scan || session.plane == null) {
                session.copyLatest(hybridMask, compareRgb = cadence.ui)?.let { p ->
                    fresh = true
                    if (inPlace && !scan) {
                        val controls = overlay?.controlsForFrame(session.frameTimestampNs, live = true)
                        if (!verifier.verify(id, proofEpoch, p, controls, sw, sh)) return
                        // Intermediate positions in a drag cannot be checked with
                        // just two grips. Never retain this frame for debounce.
                        if (controls?.multipleMoves == true) session.skipFrame(controls.recapture)
                    } else if (hybridMask != null) {
                        val controls = overlay?.controlsForFrame(session.frameTimestampNs)
                        if (controls == null) session.skipFrame()
                        else p.maskHybrid(hybridMask, controls.mask, sw, sh)
                    }
                }
                if (scan && session.plane != null) {
                    // Only the clean copy reaches the core. Frozen comparisons use a separate reader.
                    session.detach()
                    main.post { if (id.active) overlay?.show(emptyList(), sw, sh) }
                }
            }
            val frame = session.plane
            if (frame != null && diagnostic) {
                val summary = frame.stats()
                main.post { if (id.active) finishWith(summary) }
                return
            }
            if (frame != null && cadence.shouldIngest(fresh, id.current, retryAfter != 0L, frame,
                    SystemClock.elapsedRealtime())) {
                retryAfter = 0
                // Only this frame queue acquires the slot. The worker can only
                // release it, so a free slot stays free through handoff.
                val decision = core.ingest(frame.bytes, frame.w, frame.h, frame.row, frame.pixel,
                    ocrAvailable = bitmapSlot.availablePermits() > 0)
                val now = SystemClock.elapsedRealtime()
                cadence.observe(decision, now, decision.ticket == 0L && decision.crop == null && frame.isDark())
                trace.observe(decision, now)
                if (decision.clear) {
                    id.select(0)
                    if (!scan) main.post {
                        if (id.active) overlay?.show(emptyList(), frame.w, frame.h)
                    }
                }
                if (decision.ticket != 0L) {
                    val submitted = bitmapSlot.handoffTicket(id, decision.ticket, {
                        cadence.started(decision, frame, now)
                        frame.bitmap(decision.crop, captures)
                    }, captures::release) { bitmap ->
                        jobs.execute { process(id, decision, scan, inPlace, bitmap, frame.w, frame.h, cadence) }
                    }
                    if (submitted && scan) return
                }
            }
            schedule(cadence.delay(power.currentThermalStatus, SystemClock.elapsedRealtime()))
        } catch (_: Exception) { session.failCapture(id) }
    }

    private fun process(id: CaptureGeneration, decision: Decision, scan: Boolean, inPlace: Boolean,
                        bitmap: Bitmap, w: Int, h: Int, cadence: LiveCadence) {
        val ticket = decision.ticket
        try {
            if (ocrStartupFailed || !id.valid(ticket)) return
            val crop = decision.crop
            val engine = requireNotNull(ocr)
            val subtitle = crop?.let {
                val (x, y, width, height) = decision.viewport
                engine.recognizeSubtitle(bitmap, it, Box(x, y, width, height), decision.subtitlePill,
                    stripPixels, scaled) { id.valid(ticket) }
            }
            val lines = subtitle?.lines ?: recoverSecondLine(engine.recognize(bitmap) { id.valid(ticket) }, decision) { ink ->
                if (id.valid(ticket)) engine.readStoryLine(bitmap, ink, scaled) else emptyList()
            }
            if (!id.valid(ticket)) {
                trace.result(ticket, lines.size, null, SystemClock.elapsedRealtime(), subtitle)
                return
            }
            var batch = core.submit(ticket, lines)
            val requests = batch.getJSONArray("requests")
            trace.result(ticket, lines.size, requests.length(), SystemClock.elapsedRealtime(),
                subtitle, batch.getBoolean("replace"), batch.getJSONArray("captions").length())
            if (requests.length() > 0) {
                requireNotNull(translator).translateBatch(requests, id, ticket) { answers ->
                    batch = core.complete(ticket, answers)
                }
            }
            if (batch.getBoolean("replace") || scan) {
                val captions = readCaptions(batch.getJSONArray("captions"), bitmap, inPlace, !decision.ui,
                    crop, w, h, decision.subtitlePill, patchPixels)
                if (decision.ui && !scan) frames.post {
                    if (id.valid(ticket)) {
                        cadence.result(ticket, captions.size)
                        cadence.published()
                    }
                }
                main.post {
                    if (id.valid(ticket)) {
                        if (scan) {
                            state.published()
                            scanOnScreen = captions.isNotEmpty()
                        }
                        overlay?.show(captions, w, h, scan, inPlace)
                        if (scan && captions.isNotEmpty()) {
                            val screen = wm.currentWindowMetrics.bounds
                            val masks = captions.flatMap { c -> listOf(c.placement) + c.extensions.map { it.placement } }
                            frames.post { watchFrozen(id, ticket, masks, screen.width(), screen.height()) }
                        }
                        if (scan && captions.isEmpty())
                            Toast.makeText(context, "인식된 UI 글자가 없습니다", Toast.LENGTH_SHORT).show()
                    }
                }
            }
        } catch (_: OcrInitException) {
            ocrStartupFailed = true
            main.post { finishWith("문자 인식 초기화 실패 · 앱을 다시 설치하거나 재시작하세요") }
        } catch (e: Exception) {
            if (e is java.util.concurrent.TimeoutException) {
                main.post { finishWith("문자 인식 시간 초과 · 공유를 다시 시작하세요") }
                return
            }
            if (!id.valid(ticket)) return
            runCatching { core.reset(ticket) }
            val error = e as? TranslationError
            // Limit local OCR rechecks. FailureGate independently controls network eligibility.
            frames.post { if (id.active) retryAfter = SystemClock.elapsedRealtime() + 1000 }
            main.post {
                if (!id.active) return@post
                if (error != null && error.kind.suspends) {
                    finishWith(error.kind.description + " · 설정 확인 후 공유를 다시 시작하세요")
                } else {
                    if (scan) { state.choose(Mode.UI_IDLE); restart() }
                    if (scan || error?.suppressedRequest != true)
                        Toast.makeText(context, error?.kind?.description ?: "인식 실패 · 다시 시도합니다", Toast.LENGTH_SHORT).show()
                }
            }
        } finally {
            val slot = bitmapSlot
            captures.releaseWhenIdle(bitmap, ocr, slot::release)
        }
    }

    /** This reader can only dismiss the current result. Its pixels never enter MobileCore or OCR. */
    private fun watchFrozen(id: CaptureGeneration, ticket: Long, masks: List<Box>, sw: Int, sh: Int) {
        if (!id.valid(ticket)) return
        val source = session.plane ?: return
        fun dismiss() {
            main.post {
                if (id.valid(ticket) && state.clearFrozen()) restart()
            }
        }
        try {
            val watch = FrozenWatch(source.w, source.h, masks)
            val reference = source.luma()
            session.attach(source.w, source.h)
            var lastPill: Box? = null
            fun checkFrame() {
                if (!id.valid(ticket)) return
                try {
                    val changed = session.compareLatest { current ->
                        val pill = overlay?.controlsForFrame()?.mask?.fitMask(sw, sh, source.w, source.h)
                        val excluded = if (pill == null) lastPill else lastPill?.union(pill) ?: pill
                        lastPill = pill
                        watch.changed(excluded, reference, current)
                    }
                    if (changed) {
                        dismiss()
                        return
                    }
                    frames.postDelayed(::checkFrame, maxOf(450L, pollingMs(power.currentThermalStatus)))
                } catch (_: Exception) { dismiss() }
            }
            frames.postDelayed(::checkFrame, 450L)
        } catch (_: Exception) { dismiss() }
    }

    // Called from the tail of the projection queue after its last producer.
    fun drain(afterClose: () -> Unit) = jobs.drainWorker(afterClose) {
        releaseAll(captures::discard, scaled::discard, stripPixels::clear, patchPixels::clear,
            { closeDrainedWorker(core, ocr) })
    }
}

internal fun ExecutorService.drainWorker(afterClose: () -> Unit = {}, close: () -> Unit) {
    try {
        execute { try { close() } finally { afterClose() } }
    } finally {
        shutdown()
    }
}

// Selecting a ticket cancels the previous worker's calls. Only the owner of
// the bitmap slot may do that. Explicit clears are processed before dispatch.
internal fun <T : Any> Semaphore.handoffTicket(
    id: CaptureGeneration, ticket: Long,
    create: () -> T, dispose: (T) -> Unit, submit: (T) -> Unit
): Boolean = handoff({ if (id.select(ticket)) create() else null }, dispose, submit)

internal fun <T : Any> Semaphore.handoff(
    create: () -> T?, dispose: (T) -> Unit, submit: (T) -> Unit
): Boolean {
    if (!tryAcquire()) return false
    var resource: T? = null
    var submitted = false
    try {
        resource = create() ?: return false
        submit(resource)
        submitted = true
        return true
    } finally {
        if (!submitted) try { resource?.let(dispose) } finally { release() }
    }
}

// The core owns motion classification and the 400 ms full UI OCR gate.
// Check a moving scene twice per settle interval, then slow down on stable UI.
internal class LiveCadence(private val mode: Mode) {
    var ui = mode == Mode.AUTO
        private set
    private var settleUntil = 0L
    private var quietSince = -1L
    private var dark = false

    private var remaining = 0
    private var reading = 0L
    private var startedAt = 0L
    private var lastFingerprint = -1L
    private var emptyCount = 0
    private var nextRead = 0L
    private var sameEmpty: Boolean? = null

    // After one empty verification the core waits for a clear. A transient
    // animation can clear the snapshot and settle back on the same empty
    // screen. Keep a short-lived fingerprint, never a copy of its pixels.
    private fun fingerprint(frame: Plane) = CRC32().apply { update(frame.bytes.duplicate()) }.value

    private fun resetEmpty() {
        reading = 0
        emptyCount = 0
        nextRead = 0
        sameEmpty = null
    }

    fun started(decision: Decision, frame: Plane, now: Long) {
        if (!ui || !decision.ui || decision.crop != null) return
        val key = fingerprint(frame)
        if (key != lastFingerprint || now - startedAt > 3000) resetEmpty()
        lastFingerprint = key
        reading = decision.ticket
        startedAt = now
    }

    fun result(ticket: Long, captions: Int) {
        if (ticket == 0L || ticket != reading) return
        reading = 0
        if (captions != 0) {
            resetEmpty()
            return
        }
        emptyCount = minOf(4, emptyCount + 1)
        nextRead = startedAt + 900L + (emptyCount - 1) * 300L
        // Motion may have arrived while the worker was recognizing this frame.
        sameEmpty = null
    }

    // Popup tiles need two displayed observations. A final producer update
    // may arrive during OCR, before the new snapshot can watch those tiles.
    fun published() {
        if (ui) {
            // Cover the 900 ms native verification gate even if the producer
            // stops and the first retained poll runs immediately.
            remaining = if (emptyCount == 1) 4 else 2
            quietSince = -1L
        }
    }

    fun shouldIngest(fresh: Boolean, current: Long, retry: Boolean, frame: Plane? = null,
                     now: Long = 0L): Boolean {
        if (retry) {
            quietSince = -1L
            resetEmpty()
        }
        if (fresh && ui) {
            // An animated producer can submit the exact same menu repeatedly.
            // Changed frames always reach the native popup detector and arm
            // both retained checks, including during an empty-screen delay.
            remaining = maxOf(remaining, 2)
            if (frame?.rgbChanged != false) {
                quietSince = -1L
                sameEmpty = null
                return true
            }
        }
        // Never slow capture, verification, a changed frame or a published
        // popup watch. Only defer a settled, unoccupied re-trigger. At expiry
        // current == 0 guarantees another poll even if the producer stopped.
        if (ui && current == 0L && emptyCount >= 2 && now >= settleUntil && now < nextRead && frame != null) {
            if (sameEmpty == null) sameEmpty = fingerprint(frame) == lastFingerprint
            if (sameEmpty == true) return false
            resetEmpty()
        }
        if (fresh || current == 0L || !ui || retry) return true
        if (remaining == 0) return false
        remaining--
        return true
    }

    fun observe(decision: Decision, now: Long, darkFrame: Boolean = false) {
        val wasUi = ui
        ui = mode == Mode.AUTO && decision.ui
        if (!ui || decision.crop != null) resetEmpty()
        else if (decision.clear) {
            reading = 0
            sameEmpty = null
        }
        val wasDark = dark
        dark = darkFrame && decision.crop == null && decision.ticket == 0L && mode != Mode.SCAN_PENDING
        // A sampled blackout only affects scheduling. Never skip verification,
        // native debounce, or a ticket on the strength of sampled pixels.
        if (decision.ticket != 0L || decision.crop != null || (!ui && !dark) || (decision.clear && !dark)) {
            quietSince = -1L
        } else if (quietSince < 0 || wasUi != ui || wasDark != dark) quietSince = now
        if (!ui) {
            settleUntil = 0L
            remaining = 0
        }
        else if (decision.clear) settleUntil = now + 400
    }

    fun delay(thermal: Int, now: Long): Long {
        val minimum = pollingMs(thermal)
        val steps = if (quietSince < 0) 0L else ((now - quietSince) / 1000L).coerceIn(0L, 2L)
        if (ui && now < settleUntil && !(dark && steps > 0)) return maxOf(minimum, 200L)
        val base = if (ui) maxOf(minimum, if (thermal == 1) 325L else 300L) else minimum
        return minOf(1000L, base + steps * if (ui) 50L else 40L)
    }
}

/** Only counts and geometry cross this boundary. Each channel has its own clock. */
internal class CaptureTrace(private val log: (String) -> Unit) {
    private var route = ""
    private var nextRoute = 0L
    private var nextTicket = 0L
    private var nextResult = 0L

    fun observe(d: Decision, now: Long) {
        val mode = when {
            d.ui -> "ui"
            d.crop != null -> "cinema"
            else -> "story"
        }
        if (route != mode && now >= nextRoute) {
            log("route=$mode clear=${d.clear}")
            route = mode
            nextRoute = now + 400
        }
        if (d.ticket != 0L && now >= nextTicket) {
            val size = d.crop?.let { "${it.w}x${it.h}" } ?: "full"
            log("ticket=${d.ticket} route=$mode crop=$size")
            nextTicket = now + 250
        }
    }

    fun result(ticket: Long, lines: Int, requests: Int?, now: Long, subtitle: SubtitlePass? = null,
               replace: Boolean = false, captions: Int = 0) {
        if (now < nextResult) return
        nextResult = now + 250
        val read = subtitle?.summary() ?: "lines=$lines"
        val batch = if (subtitle != null && requests != null) " replace=$replace captions=$captions" else ""
        log("ticket=$ticket $read requests=${requests ?: "stale"}$batch")
    }
}
