package dev.miltkozi.madodra

import android.content.Context
import android.graphics.Bitmap
import android.widget.Toast
import org.json.JSONArray

/** Publishes only current tickets on main. A frozen scan gets a dismissal-only reader. */
internal class FramePublisher(
    private val context: Context,
    private val session: ProjectionSession,
    private val state: CaptureState,
    layers: Lazy<OverlayController?>,
    private val thermalStatus: () -> Int,
    private val restart: () -> Unit,
    private val finishWith: (String) -> Unit
) {
    companion object {
        fun present(id: CaptureGeneration, ticket: Long, state: CaptureState, scan: Boolean,
                    captions: List<Caption>, show: () -> Unit, restart: () -> Unit, revision: Long = 0L) {
            if (!id.valid(ticket) || (revision != 0L && !id.currentLayer(revision))) return
            if (scan) {
                state.published(captions.isNotEmpty())
                if (captions.isEmpty()) {
                    restart()
                    return
                }
            }
            show()
        }
    }

    private val overlay by layers
    private val main = session.main
    private val frames = session.frames
    var scanOnScreen = false
        private set

    fun cleared() { scanOnScreen = false }

    fun clear(id: CaptureGeneration, w: Int, h: Int, revision: Long = 0) {
        if (!id.selectHud(revision, false)) return
        main.post { if (id.currentHud(revision, false)) overlay?.show(emptyList(), w, h) }
    }

    private val hudPixels = PixelScratch()

    // Read only the dirty rectangles while the projection queue owns this plane.
    // Never retain capture bytes or bind HUD lifetime to the current OCR ticket.
    fun publishSnapshot(id: CaptureGeneration, revision: Long, snapshot: JSONArray, frame: Plane, battle: Boolean) {
        if (!id.active) return
        val w = frame.w
        val h = frame.h
        val pixels = ScanPixels(frame.bytes, frame.row, frame.pixel)
        fun argb(x: Int, y: Int) = (pixels.pixel(x, y) ushr 8) or 0xff000000.toInt()
        val captions = readCaptions(snapshot, w, h, true, false, null, ::argb,
            scratch = hudPixels, battleHud = battle) { r, background ->
            val colors = hudPixels.get(r.w * r.h)
            var index = 0
            for (y in r.y until r.bottom) for (x in r.x until r.right)
                colors[index++] = compensatedColor(background, argb(x, y))
            Bitmap.createBitmap(colors, r.w, r.h, Bitmap.Config.ARGB_8888)
        }
        if (!id.selectHud(revision, true)) return
        main.post {
            if (id.currentHud(revision, true)) overlay?.show(captions, w, h, inPlace = true)
        }
    }

    fun diagnostic(id: CaptureGeneration, summary: String) {
        main.post { if (id.active) finishWith(summary) }
    }

    fun finish(message: String) {
        main.post { finishWith(message) }
    }

    fun notifyFallback(message: String) {
        main.post { Toast.makeText(context, message, Toast.LENGTH_LONG).show() }
    }

    fun publish(id: CaptureGeneration, ticket: Long, revision: Long, captions: List<Caption>, w: Int, h: Int,
                scan: Boolean, inPlace: Boolean, partial: TranslationError?) {
        main.post {
            if (!id.valid(ticket) || (revision != 0L && !id.currentLayer(revision))) return@post
            if (partial?.kind?.suspends == true) {
                finishWith(partial.kind.description + " · 설정 확인 후 공유를 다시 시작하세요")
                return@post
            }
            if (partial != null && (scan || !partial.suppressedRequest))
                Toast.makeText(context, partial.kind.description, Toast.LENGTH_SHORT).show()
            if (scan && captions.isEmpty() && partial == null)
                Toast.makeText(context, "인식된 UI 글자가 없습니다", Toast.LENGTH_SHORT).show()
            if (scan) scanOnScreen = captions.isNotEmpty()
            present(id, ticket, state, scan, captions, {
                overlay?.show(captions, w, h, scan, inPlace)
            }, restart, revision)
            if (scan && captions.isNotEmpty()) {
                val screen = session.wm.currentWindowMetrics.bounds
                val masks = captions.flatMap { c -> listOf(c.placement) + c.extensions.map { it.placement } }
                val area = CaptureArea(screen.width(), screen.height(), state.width, state.height)
                frames.post { watchFrozen(id, ticket, masks, area) }
            }
        }
    }

    fun failed(id: CaptureGeneration, ticket: Long, scan: Boolean, error: TranslationError?) {
        main.post {
            if (!id.valid(ticket)) return@post
            if (error != null && error.kind.suspends) {
                finishWith(error.kind.description + " · 설정 확인 후 공유를 다시 시작하세요")
            } else {
                if (scan) { state.choose(Mode.UI_IDLE); restart() }
                if (scan || error?.suppressedRequest != true)
                    Toast.makeText(context, error?.kind?.description ?: "인식 실패 · 다시 시도합니다", Toast.LENGTH_SHORT).show()
            }
        }
    }

    /** This reader can only dismiss the current result. Its pixels never enter MobileCore or OCR. */
    private fun watchFrozen(id: CaptureGeneration, ticket: Long, masks: List<Box>, area: CaptureArea) {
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
                        val pill = overlay?.controlsForFrame()?.mask?.let { area.mask(it, source.w, source.h) }
                        val excluded = if (pill == null) lastPill else lastPill?.union(pill) ?: pill
                        lastPill = pill
                        watch.changed(excluded, reference, current)
                    }
                    if (changed) {
                        dismiss()
                        return
                    }
                    frames.postDelayed(::checkFrame, maxOf(450L, pollingMs(thermalStatus())))
                } catch (_: Exception) { dismiss() }
            }
            frames.postDelayed(::checkFrame, 450L)
        } catch (_: Exception) { dismiss() }
    }
}
