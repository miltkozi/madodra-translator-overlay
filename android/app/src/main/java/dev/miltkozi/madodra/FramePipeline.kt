package dev.miltkozi.madodra

import android.content.Context
import android.os.PowerManager
import android.os.SystemClock

/** Main-thread generation setup. The reader, worker and publisher outlive individual generations. */
internal class FramePipeline(
    context: Context,
    private val session: ProjectionSession,
    private val state: CaptureState,
    private val verifier: ExclusionVerifier,
    windows: () -> OverlayController?,
    private val diagnostic: Boolean,
    private val restart: () -> Unit,
    private val finishWith: (String) -> Unit,
    jobs: java.util.concurrent.ExecutorService
) {
    private val layers = lazy(windows)
    private val overlay by layers
    private val main = session.main
    private val power by lazy { context.getSystemService(PowerManager::class.java) }
    private val thermalStatus = { power.currentThermalStatus }
    private val core = MobileCore()
    private val trace = CaptureTrace { android.util.Log.d("MadodraCapture", it) }
    private val publisher = FramePublisher(context, session, state, layers, thermalStatus, restart, finishWith)
    private val runner = FrameJobRunner(context, session.frames, core, trace, publisher, jobs)
    private val reader = FrameReader(session, core, verifier, layers, thermalStatus, diagnostic, trace, runner, publisher)

    fun initialize(settings: Settings, generation: CaptureGeneration) = runner.initialize(settings, generation)
    fun probeCleared() = publisher.cleared()
    fun trim() = runner.trim()
    fun close() = runner.close()

    fun start(id: CaptureGeneration, w: Int, h: Int) {
        val active = state.active
        val scan = active == Mode.SCAN_PENDING
        val live = state.live && (active == Mode.AUTO || active == Mode.STORY)
        val proofEpoch = state.proofEpoch
        val exclusion = state.captureBarrier(publisher.scanOnScreen)
        val metrics = session.wm.currentWindowMetrics
        val sw = metrics.bounds.width()
        val sh = metrics.bounds.height()
        val area = CaptureArea(sw, sh, state.width, state.height)
        val safe = area.insets(metrics.safe(), w, h)
        val hybrid = active == Mode.STORY && !live && !diagnostic
        // Stable system bar reservations keep the controls reachable. The game itself
        // uses the immersive display, so hidden bars must not shift dialogue detection.
        val shown = metrics.windowInsets.getInsets(android.view.WindowInsets.Type.systemBars() or
            android.view.WindowInsets.Type.displayCutout())
        val visible = area.insets(SafeArea(shown.left, shown.top, shown.right, shown.bottom), w, h)
        val geometry = FrameGeometry(w, h, sw, sh, safe, visible, area)
        reader.reset(id, active)

        fun attach(hybridMask: Box?) {
            reader.attach(id, active, geometry, hybridMask, live || exclusion.inPlace, proofEpoch)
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
                    if (bar != null) attach(area.mask(bar, w, h).takeIf { it.w > 0 && it.h > 0 })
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
                publisher.cleared()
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
}

/** Only counts and geometry cross this boundary. Each channel has its own clock. */
internal class CaptureTrace(private val log: (String) -> Unit) {
    private var route = ""
    private var nextRoute = 0L
    private var nextTicket = 0L
    private var nextResult = 0L

    fun observe(d: Decision, now: Long) {
        val mode = when {
            d.scene == CoreScene.TRANSITION -> "pause"
            d.battle && d.ui -> "battle"
            d.ui -> "ui"
            d.cropKind == CropKind.SUBTITLE -> "cinema"
            d.scene == CoreScene.STORY && d.ticket == 0L && d.dialogue == null -> "hold"
            d.scene == CoreScene.STORY || d.ticket != 0L -> "story"
            else -> "idle"
        }
        val reason = when {
            !d.clear -> "none"
            d.clearReason != null -> d.clearReason
            d.scene == CoreScene.TRANSITION -> "transition"
            route.isEmpty() -> "initial"
            route != mode -> "route"
            else -> "content"
        }
        if (d.clear || d.cancelledTicket != 0L || route != mode && now >= nextRoute) {
            log("scene=${d.scene} route=$mode cropKind=${d.cropKind} clearReason=$reason " +
                "cancelled=${d.cancelledTicket} hudRevision=${d.hudRevision}")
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
