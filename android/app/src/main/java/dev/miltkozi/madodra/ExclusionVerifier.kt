package dev.miltkozi.madodra

import android.app.KeyguardManager
import android.content.Context
import android.os.PowerManager
import android.os.SystemClock
import android.widget.Toast
import java.nio.ByteBuffer

private fun ByteBuffer.rgb(offset: Int) =
    ((get(offset).toInt() and 255) shl 16) or ((get(offset + 1).toInt() and 255) shl 8) or
        (get(offset + 2).toInt() and 255)

// A later positive match of the pill's three colored dots revokes the sampled
// result before the frame enters the core. Absence alone never enables live mode.
internal fun gripCaptured(p: Plane, grip: Box?, sw: Int, sh: Int,
                          task: CaptureArea = CaptureArea(sw, sh, sw, sh)): Boolean? {
    val area = grip?.fit(sw, sh, p.w, p.h, task.taskW, task.taskH) ?: return null
    if (area.h < 12 || area.h / 6 >= area.w / 2 ||
        area.x < 0 || area.y < 0 || area.right > p.w || area.bottom > p.h) return null
    return matchesGrip(area) { x, y ->
        p.bytes.rgb(y * p.row + x * p.pixel)
    }
}

internal fun controlsCaptured(p: Plane, controls: PillFrame?, sw: Int, sh: Int,
                              task: CaptureArea = CaptureArea(sw, sh, sw, sh)): Boolean? {
    val current = gripCaptured(p, controls?.grip, sw, sh, task)
    if (current != false) return current
    val previous = controls?.previousGrip ?: return false
    return gripCaptured(p, previous, sw, sh, task)
}

// Commit signals submission only. Require two display callbacks and check
// ownership on both before observing the marker's actual visibility.
internal fun afterPresentation(active: () -> Boolean, next: (() -> Unit) -> Unit, ready: () -> Unit) {
    next { if (active()) next { if (active()) ready() } }
}

// Missing geometry is a veto, as is a positive match. Cancel worker access
// synchronously before posting revocation to the main thread.
internal fun acceptLiveFrame(id: CaptureGeneration, captured: Boolean?, revoke: () -> Unit): Boolean {
    if (captured == false) return true
    id.invalidate()
    revoke()
    return false
}

internal class ExclusionVerifier(
    private val context: Context,
    private val session: ProjectionSession,
    private val state: CaptureState,
    private val owns: (CaptureGeneration) -> Boolean,
    private val restart: () -> Unit,
    private val finishWith: (String) -> Unit
) {
    private val main = session.main
    private val frames = session.frames
    private val wm get() = session.wm
    private val power by lazy { context.getSystemService(PowerManager::class.java) }
    private val keyguard by lazy { context.getSystemService(KeyguardManager::class.java) }
    private fun canObserveMarker() = probeEnvironmentReady(power.isInteractive, keyguard.isKeyguardLocked,
        android.provider.Settings.canDrawOverlays(context))

    fun awaitGrip(id: CaptureGeneration, windows: OverlayController, epoch: Long, connect: () -> Unit) {
        val deadline = SystemClock.uptimeMillis() + 1500
        fun checkPosition() {
            if (!id.active) return
            if (windows.gripOnScreen() != null) connect()
            else if (SystemClock.uptimeMillis() < deadline) main.postDelayed(::checkPosition, 32)
            else revokeLive(epoch)
        }
        checkPosition()
    }

    fun verify(id: CaptureGeneration, epoch: Long, frame: Plane, controls: PillFrame?, sw: Int, sh: Int, task: CaptureArea) =
        acceptLiveFrame(id, controlsCaptured(frame, controls, sw, sh, task)) {
            session.discard()
            main.post { revokeLive(epoch) }
        }

    private fun fallbackToast() {
        Toast.makeText(context,
            "오버레이 제외 검사 실패 · 안전 모드(자막 + 1탭 UI)로 전환됨",
            Toast.LENGTH_LONG).show()
    }

    private fun revokeLive(epoch: Long) {
        if (session.stopping() || !state.revoke(epoch)) return
        fallbackToast()
        restart()
    }

    fun startProbe(id: CaptureGeneration, windows: OverlayController, w: Int, h: Int,
                   probeDiagnostic: Boolean, completed: () -> Unit) {
        val settlement = state.beginProbe(SystemClock.uptimeMillis())
        val samples = settlement.samples
        // Every callback must still own this generation. No poll/ingest/translation is
        // scheduled until the marker has been removed and a new generation starts.
        fun finish(result: ProbeResult) {
            if (!id.active || !owns(id)) return
            id.invalidate()
            val screen = wm.currentWindowMetrics.bounds
            android.util.Log.i("MadodraProbe", result.summary(w, h, screen.width(), screen.height()))
            frames.post { releaseAll(session::detach) }
            if (probeDiagnostic) {
                windows.removeMarker {}
                finishWith(result.report())
                return
            }
            windows.removeMarker {
                if (!owns(id)) return@removeMarker
                state.finishProbe(result)
                if (!state.live) {
                    if (result.inconclusive) Toast.makeText(context, "제외 확인 불가 · 안전 모드로 전환됨", Toast.LENGTH_LONG).show()
                    else fallbackToast()
                }
                completed()
            }
            main.postDelayed({
                if (owns(id)) finishWith("검사 마커를 지우지 못해 화면 공유를 중지했습니다")
            }, 3000)
        }
        fun timeout() { samples.timeoutOutcome()?.let(::finish) }
        // Observe current bounds even while waiting for a draw or a stationary game's
        // first frame. The overlay context can rotate before the service callback.
        var drawing = false
        fun checkOrientation() {
            if (!id.active || !owns(id)) return
            val bounds = wm.currentWindowMetrics.bounds
            val sw = bounds.width()
            val sh = bounds.height()
            val step = settlement.sample(SystemClock.uptimeMillis(), sw, sh, w, h)
            if (step == ProbeStep.TIMEOUT) {
                timeout()
                return
            }
            if (state.configurationChanged(sw, sh, session.rotation)) {
                restart()
                return
            }
            if (!canObserveMarker()) {
                finish(ProbeResult(ProbeReason.MARKER_HIDDEN))
                return
            }
            main.postDelayed(::checkOrientation, PROBE_POLL_MS)
            if (step != ProbeStep.READY || drawing) return
            drawing = true
            windows.probeMarker(sw, sh, { id.active }) { marker ->
                if (marker == null || !canObserveMarker()) finish(ProbeResult(ProbeReason.MARKER_HIDDEN))
                else readProbe(id, w, h, marker.fit(sw, sh, w, h, state.width, state.height)) { result, received, stamp ->
                    val current = wm.currentWindowMetrics.bounds
                    if (SystemClock.uptimeMillis() >= settlement.deadline) {
                        timeout()
                    } else if (state.configurationChanged(current.width(), current.height(), session.rotation)) {
                        restart()
                    } else {
                        val reason = when {
                            current.width() != sw || current.height() != sh -> ProbeReason.SIZE
                            !canObserveMarker() ||
                                windows.visibleMarkerOnScreen(sw, sh) != marker -> ProbeReason.MARKER_HIDDEN
                            else -> result.reason
                        }
                        samples.accept(result.copy(reason = reason), received, stamp)?.let(::finish)
                    }
                }
            }
        }
        main.postAtTime(::timeout, settlement.deadline)
        frames.post {
            if (!id.active) return@post
            try {
                session.prepareProbe(w, h)
                main.post(::checkOrientation)
            } catch (_: Exception) {
                if (session.hasDisplay) main.post { finish(unknownProbe) }
            }
        }
    }

    // A fresh queue avoids retained images from an earlier capture. Each
    // observation still needs independent main-thread visibility checks.
    private fun readProbe(id: CaptureGeneration, w: Int, h: Int, box: Box,
                          observe: (ProbeResult, Long, Long) -> Unit) {
        frames.post {
            if (!id.active) return@post
            try {
                fun acquire() {
                    if (!id.active) return
                    var stamp = 0L
                    val result = try {
                        session.readLatest {
                            stamp = it.timestamp
                            val p = it.planes[0]
                            val data = p.buffer.slice()
                            if (it.width != w || it.height != h || p.pixelStride < 4) ProbeResult(ProbeReason.SIZE)
                            else inspectMarker(box, w, h) { x, y ->
                                data.rgb(y * p.rowStride + x * p.pixelStride)
                            }
                        } ?: return
                    } catch (_: Exception) { unknownProbe }
                    val received = SystemClock.uptimeMillis()
                    main.post { if (id.active) observe(result, received, stamp) }
                }
                // All acquisition runs on frames. Consume an already queued image
                // immediately, then listen until a usable frame or the shared deadline.
                session.attach(w, h, ::acquire)
                acquire()
            } catch (_: Exception) {
                main.post { if (id.active) observe(unknownProbe, SystemClock.uptimeMillis(), 0) }
            }
        }
    }
}
