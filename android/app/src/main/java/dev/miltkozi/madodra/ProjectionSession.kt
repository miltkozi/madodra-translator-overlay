package dev.miltkozi.madodra

import android.app.Activity
import android.content.Context
import android.content.Intent
import android.graphics.Bitmap
import android.graphics.PixelFormat
import android.hardware.display.DisplayManager
import android.hardware.display.VirtualDisplay
import android.media.Image
import android.media.ImageReader
import android.media.projection.MediaProjection
import android.media.projection.MediaProjectionManager
import android.os.*
import android.view.Surface
import android.view.WindowManager
import java.nio.ByteBuffer
import java.nio.ByteOrder

/** A failed creation consumes consent too. Never retry the same projection. */
internal class DisplayCreation {
    private var attempted = false
    fun <T : Any> create(factory: () -> T?): T {
        check(!attempted)
        attempted = true
        return requireNotNull(factory())
    }
}

// A callback already queued when a parked reader is replaced may find it closed.
internal inline fun drainParkedFrame(acquire: () -> AutoCloseable?) {
    runCatching { acquire()?.close() }
}

// Projection thread only. A null surface turns the display off on One UI,
// preventing the visibility callback that would otherwise resume capture.
internal class ProjectionOutputs<R : AutoCloseable>(
    private val createParked: (Int, Int) -> R,
    private val bind: (R?) -> Unit,
    private val releaseDisplay: () -> Unit
) {
    private var parkedReader: R? = null
    private var parkedWidth = 0
    private var parkedHeight = 0
    var reader: R? = null
        private set

    // ContentRecorder can keep the initial surface transform across non-null
    // swaps. Bind the target-sized sink before issuing a display resize.
    fun ensureParked(w: Int, h: Int, createDisplay: (R) -> Unit) {
        check(reader == null)
        val previous = parkedReader
        if (previous != null && parkedWidth == w && parkedHeight == h) return
        val next = createParked(w, h)
        try {
            if (previous == null) createDisplay(next) else bind(next)
        } catch (failure: Throwable) {
            releaseAll(next::close)
            throw failure
        }
        parkedReader = next
        parkedWidth = w
        parkedHeight = h
        previous?.close()
    }

    fun attach(output: R) {
        try {
            check(reader == null)
            bind(output)
            reader = output
        } finally {
            if (reader !== output) output.close()
        }
    }

    fun detach() {
        val current = reader ?: return
        bind(checkNotNull(parkedReader))
        reader = null
        current.close()
    }

    fun closeDisplay() {
        releaseAll({ bind(null) }, releaseDisplay, { reader?.close() }, { parkedReader?.close() })
        reader = null
        parkedReader = null
    }
}

/** Retain an owned plane for debounce on static screens, never an ImageReader image. */
internal class Plane(val w: Int, val h: Int, val row: Int, val pixel: Int, val excluded: Box? = null) {
    val bytes: ByteBuffer
    private val data: ByteBuffer
    private val full = Box(0, 0, w, h)
    private var tight: ByteBuffer? = null
    private var packedRegion: Box? = null
    private var zeros = ByteArray(0)
    private var dark: Boolean? = null
    private var hasCopy = false
    var rgbChanged = true
        private set
    init {
        require(w > 0 && h > 0 && pixel >= 4 && row >= (w - 1L) * pixel + 4)
        if (excluded != null) require(contains(excluded))
        bytes = ByteBuffer.allocateDirect(Math.multiplyExact(h, row))
        data = bytes.duplicate()
    }

    private fun contains(r: Box) = r.w > 0 && r.h > 0 && r.x in 0..w - r.w && r.y in 0..h - r.h

    // Compare two RGBA pixels per load on the common path. The first RGB
    // difference ends the scan and the remainder is copied in bulk. Preserve
    // alpha-only updates in the matching prefix without counting them as motion.
    private fun firstRgbChange(source: ByteBuffer, start: Int, packed: Boolean): Int {
        for (y in 0 until h) {
            var i = y * row
            val last = i + (w - 1) * pixel
            if (pixel == 4) {
                while (i < last) {
                    val next = source.getLong(start + i)
                    val delta = next xor bytes.getLong(i)
                    if (delta and 0xffffff00ffffff00UL.toLong() != 0L) return i
                    if (packed && delta != 0L) bytes.putLong(i, next)
                    i += 8
                }
            }
            while (i <= last) {
                val next = source.getInt(start + i)
                val delta = next xor bytes.getInt(i)
                if (delta and -256 != 0) return i
                if (packed && delta != 0) bytes.putInt(i, next)
                i += pixel
            }
        }
        return -1
    }

    fun copy(source: ByteBuffer, compareRgb: Boolean = true) {
        require(source.remaining() >= (h - 1L) * row + (w - 1L) * pixel + 4)
        val start = source.position()
        val limit = source.limit()
        val order = source.order()
        val length = minOf(source.remaining(), bytes.capacity())
        // Native classification and retained debounce need every unmasked pixel,
        // even outside the previous cinema crop. The fixed hybrid subtitle area
        // stays zero from allocation. Copy contiguous spans around it.
        fun span(from: Int, to: Int) {
            if (from >= to) return
            source.limit(start + to).position(start + from)
            bytes.position(from)
            bytes.put(source)
        }
        packedRegion = null
        dark = null
        bytes.clear()
        try {
            var from = 0
            rgbChanged = true
            if (compareRgb && hasCopy && excluded == null) {
                val packed = pixel == 4 && row == w * 4
                val first = firstRgbChange(source.order(ByteOrder.BIG_ENDIAN), start, packed)
                rgbChanged = first >= 0
                // Strided buffers still need their padding and gaps copied.
                if (packed) from = if (rgbChanged) first else length
            }
            if (excluded != null) {
                for (y in excluded.y until excluded.bottom) {
                    span(from, y * row + excluded.x * pixel)
                    from = y * row + (excluded.right - 1) * pixel + 4
                }
            }
            span(from, length)
            hasCopy = true
        } finally {
            source.order(order)
            source.limit(limit).position(start)
            bytes.clear()
        }
    }

    fun mask(r: Box) {
        val left = r.x.coerceIn(0, w)
        val end = r.right.coerceIn(left, w)
        if (end == left || r.h <= 0) return
        packedRegion = null
        dark = null
        val length = (end - left - 1) * pixel + 4
        if (zeros.size < length) zeros = ByteArray(length)
        data.clear()
        for (y in r.y.coerceIn(0, h) until r.bottom.coerceIn(0, h)) {
            data.position(y * row + left * pixel)
            data.put(zeros, 0, length)
        }
    }

    // Projection-thread view, consumed synchronously by copyPixelsFromBuffer.
    fun packed(crop: Box?): ByteBuffer {
        data.clear()
        if (crop == null && pixel == 4 && row == w * 4) return data
        val region = crop ?: full
        require(contains(region))
        val length = region.w * region.h * 4
        if (pixel == 4 && (region.h == 1 || row == region.w * 4)) {
            val start = region.y * row + region.x * 4
            data.position(start).limit(start + length)
            return data
        }
        val output = tight?.takeIf { it.capacity() >= length }
            ?: ByteBuffer.allocateDirect(length).also { tight = it }
        if (packedRegion == region) {
            // A retry on the retained frame only has to rewind the last ROI.
            output.rewind()
            return output
        }
        packedRegion = null
        output.clear()
        for (y in region.y until region.bottom) {
            if (pixel == 4) {
                data.limit(y * row + region.right * 4).position(y * row + region.x * 4)
                output.put(data)
            } else for (x in region.x until region.right) output.putInt(data.getInt(y * row + x * pixel))
        }
        output.flip()
        packedRegion = region
        return output
    }

    fun bitmap(crop: Box? = null, pool: ImagePool<Bitmap>? = null): Bitmap {
        val source = packed(crop)
        val images = pool ?: bitmapPool()
        try {
            return images.acquire(crop?.w ?: w, crop?.h ?: h) { it.copyPixelsFromBuffer(source) }
        } catch (failure: Throwable) {
            if (pool == null) images.discard()
            throw failure
        }
    }

    fun luma() = rgbaLuma(bytes, row, pixel)

    // Same sparse central grid as the exclusion probe. Cache for retained polls.
    fun isDark(): Boolean {
        dark?.let { return it }
        var lit = 0
        for (y in 0 until 10) for (x in 0 until 16) {
            val i = (h * (7 + 4 * y) / 50) * row + (w * (5 + 2 * x) / 40) * pixel
            if (bytes.getInt(i) and 0xf8f8f800.toInt() != 0 && ++lit >= 3) {
                dark = false
                return false
            }
        }
        dark = true
        return true
    }

    fun stats(): String {
        var sum = 0L
        var live = 0L
        for (y in 0 until h) for (x in 0 until w) {
            val i = y * row + x * pixel
            val r = bytes[i].toInt() and 255
            val g = bytes[i + 1].toInt() and 255
            val b = bytes[i + 2].toInt() and 255
            sum += 299 * r + 587 * g + 114 * b
            if (r + g + b > 0) live++
        }
        val count = w.toDouble() * h
        val status = if (live == 0L) "검은 화면 · 보호 가능성" else "화면 신호 감지"
        return "$status · $w × $h\n평균 휘도 %.2f · 비흑색 %.2f%%".format(sum / count / 1000, live * 100 / count)
    }
}

private fun rgbaLuma(data: ByteBuffer, row: Int, pixel: Int) = Luma { x, y ->
    val i = y * row + x * pixel
    ((data[i].toInt() and 255) * 77 + (data[i + 1].toInt() and 255) * 150 +
        (data[i + 2].toInt() and 255) * 29) shr 8
}

/** Scratch is owned solely by the projection looper. A detach for frozen
 * comparisons preserves it, while a new generation always discards it. */
internal class RetainedPlane {
    private var scratch: Plane? = null
    private var usable = false
    val current get() = if (usable) scratch else null

    // A moving control can invalidate several frames in succession. Keep only
    // the storage for the next copy, never expose those pixels for rechecks.
    fun skip() { usable = false }
    fun discard() { skip(); scratch = null }

    fun copy(w: Int, h: Int, row: Int, pixel: Int, data: ByteBuffer, excluded: Box? = null,
             compareRgb: Boolean = true): Plane {
        val previous = scratch
        val target = if (previous != null && previous.w == w && previous.h == h &&
            previous.row == row && previous.pixel == pixel && previous.excluded == excluded) previous
            else Plane(w, h, row, pixel, excluded)
        val compare = usable && compareRgb
        usable = false
        target.copy(data, compare)
        scratch = target
        usable = true
        return target
    }
}

internal class ProjectionSession(
    private val context: Context,
    val main: Handler,
    val frames: Handler,
    private val state: CaptureState,
    val stopping: () -> Boolean,
    private val restart: () -> Unit,
    private val stopCapture: () -> Unit,
    private val finishWith: (String) -> Unit
) {
    private val displays by lazy { context.getSystemService(DisplayManager::class.java) }
    private val physicalDisplay get() = displays.getDisplay(android.view.Display.DEFAULT_DISPLAY)
    private val displayListener = object : DisplayManager.DisplayListener {
        override fun onDisplayAdded(displayId: Int) = Unit
        override fun onDisplayRemoved(displayId: Int) = Unit
        override fun onDisplayChanged(displayId: Int) {
            if (displayId == android.view.Display.DEFAULT_DISPLAY) checkDisplay()
        }
    }
    val visualContext by lazy {
        context.createDisplayContext(physicalDisplay).createWindowContext(WindowManager.LayoutParams.TYPE_APPLICATION_OVERLAY, null)
    }
    val wm by lazy { visualContext.getSystemService(WindowManager::class.java) }
    val rotation get() = physicalDisplay.rotation
    private var projection: MediaProjection? = null
    val opened get() = projection != null
    private var displayWidth = 0
    private var displayHeight = 0
    private var displayDpi = 0
    // Only the projection thread owns the display, reader and scratch buffer.
    private var display: VirtualDisplay? = null
    private val displayCreation = DisplayCreation()
    private val outputs = ProjectionOutputs(
        ::parkingReader,
        { display?.surface = it?.surface },
        { display?.release() }
    )
    private val retained = RetainedPlane()
    val plane get() = retained.current
    var frameTimestampNs = 0L
        private set
    val hasDisplay get() = display != null

    private val callback = object : MediaProjection.Callback() {
        override fun onStop() { stopCapture() }
        override fun onCapturedContentResize(w: Int, h: Int) {
            if (Build.VERSION.SDK_INT >= 34 && !stopping() && state.resize(w, h)) restart()
        }
        override fun onCapturedContentVisibilityChanged(value: Boolean) {
            if (Build.VERSION.SDK_INT >= 34 && !stopping() && state.visibilityChanged(value)) restart()
        }
    }

    fun listen() = displays.registerDisplayListener(displayListener, main)

    fun open(token: Intent) {
        projection = requireNotNull(context.getSystemService(MediaProjectionManager::class.java)
            .getMediaProjection(Activity.RESULT_OK, token))
        projection?.registerCallback(callback, main)
    }

    fun begin(requested: Boolean) = sampleDisplay(requested)

    fun checkDisplay() {
        if (projection != null && !stopping()) sampleDisplay(null)
    }

    private fun sampleDisplay(start: Boolean?) {
        // Match the overlay metrics sampled by the probe, not the selected task's size.
        val metrics = if (Build.VERSION.SDK_INT >= 34) wm.currentWindowMetrics else wm.maximumWindowMetrics
        val bounds = metrics.bounds
        val shown = metrics.windowInsets.getInsets(android.view.WindowInsets.Type.systemBars() or
            android.view.WindowInsets.Type.displayCutout())
        val density = context.resources.displayMetrics.densityDpi
        val visible = SafeArea(shown.left, shown.top, shown.right, shown.bottom)
        if (start != null) state.beginSession(Build.VERSION.SDK_INT, start, bounds.width(), bounds.height(),
            rotation, density, metrics.safe(), visible)
        else if (state.configurationChanged(bounds.width(), bounds.height(), rotation, density, metrics.safe(), visible))
            restart()
    }

    fun failCapture(id: CaptureGeneration) = main.post {
        if (id.active) finishWith("캡처 실패 · 화면 크기와 공유 상태를 확인하세요")
    }

    private fun captureReader(w: Int, h: Int) =
        ImageReader.newInstance(w, h, PixelFormat.RGBA_8888, 2).apply {
            // SDK 35 MediaProjection only exposes the name/size/flags overload.
            // Surface votes cannot cap the producer. Poll latest at LiveCadence,
            // without a per-vsync listener outside the short exclusion probe.
            runCatching { surface.setFrameRate(CAPTURE_HZ, Surface.FRAME_RATE_COMPATIBILITY_DEFAULT) }
        }

    private fun parkingReader(w: Int, h: Int): ImageReader {
        val output = ImageReader.newInstance(w, h, PixelFormat.RGBA_8888, 2)
        try {
            output.setOnImageAvailableListener({ source ->
                drainParkedFrame { source.acquireLatestImage() }
            }, frames)
            return output
        } catch (failure: Throwable) {
            releaseAll(output::close)
            throw failure
        }
    }

    // MediaProjection tokens are single-use. Rotate/resize by replacing the surface,
    // never by asking the same projection for a second display.
    private fun ensureDisplay(w: Int, h: Int) {
        val dpi = context.resources.displayMetrics.densityDpi
        val current = display
        try {
            outputs.ensureParked(w, h) { parked ->
                display = displayCreation.create {
                    requireNotNull(projection).createVirtualDisplay("Madodra", w, h, dpi,
                        DisplayManager.VIRTUAL_DISPLAY_FLAG_AUTO_MIRROR, parked.surface, null, frames)
                }
            }
        } catch (failure: Exception) {
            // Consent belongs to the session, even if the generation changed.
            if (current == null) main.post { if (!stopping()) finishWith("화면 공유 생성 실패 · 공유를 다시 허용하세요") }
            throw failure
        }
        if (current != null && (displayWidth != w || displayHeight != h || displayDpi != dpi)) {
            current.resize(w, h, dpi)
        }
        displayWidth = w
        displayHeight = h
        displayDpi = dpi
    }

    // All methods below run on frames, except unregister on the main thread.
    fun detach() = outputs.detach()

    fun resetReader() {
        detach()
        retained.discard()
    }

    fun prepareProbe(w: Int, h: Int) {
        resetReader()
        ensureDisplay(w, h)
    }

    fun attach(w: Int, h: Int, available: (() -> Unit)? = null) {
        ensureDisplay(w, h)
        val output = captureReader(w, h)
        outputs.attach(output)
        if (available != null) output.setOnImageAvailableListener({ available() }, frames)
    }

    fun <T> readLatest(read: (Image) -> T): T? = outputs.reader?.acquireLatestImage()?.use(read)

    fun copyLatest(excluded: Box?, compareRgb: Boolean): Plane? = readLatest { image ->
        frameTimestampNs = image.timestamp
        val p = image.planes[0]
        val fixed = excluded?.takeIf {
            it.w > 0 && it.h > 0 && it.x in 0..image.width - it.w && it.y in 0..image.height - it.h
        }
        retained.copy(image.width, image.height, p.rowStride, p.pixelStride, p.buffer, fixed, compareRgb)
    }

    fun discard() = retained.discard()
    fun skipFrame(recapture: Boolean = false) {
        retained.skip()
        if (recapture) {
            // Rebind only the reader. The existing virtual display can produce
            // a clean snapshot even when the selected app has stopped drawing.
            detach()
            attach(displayWidth, displayHeight)
        }
    }

    fun compareLatest(changed: (Luma) -> Boolean) = readLatest { image ->
        val p = image.planes[0]
        changed(rgbaLuma(p.buffer.slice(), p.rowStride, p.pixelStride))
    } == true

    fun unregister(closeOverlay: () -> Unit) = releaseAll(
        { displays.unregisterDisplayListener(displayListener) }, closeOverlay,
        { projection?.unregisterCallback(callback) }
    )

    fun closeDisplay() = releaseAll(
        outputs::closeDisplay, { display = null }, retained::discard, { projection?.stop() }
    )
}
