package dev.miltkozi.madodra

import kotlin.math.ceil
import kotlin.math.floor
import kotlin.math.roundToInt

internal const val CAPTURE_HZ = 8f

// Keep MediaProjection callbacks in source coordinates. Quantize only at the
// output boundary so resize echoes never invalidate an active generation.
internal fun captureSize(width: Int, height: Int): Pair<Int, Int> {
    val short = minOf(width, height)
    require(short > 0)
    if (short <= 720) return width to height
    fun even(edge: Int) = (edge * 360.0 / short).roundToInt() * 2
    return even(width) to even(height)
}

data class SafeArea(val left: Int = 0, val top: Int = 0, val right: Int = 0, val bottom: Int = 0) {
    fun scale(sw: Int, sh: Int, w: Int, h: Int): SafeArea {
        require(sw > 0 && sh > 0 && w > 0 && h > 0)
        fun x(i: Int) = (i.toDouble() * w / sw).roundToInt()
        fun y(i: Int) = (i.toDouble() * h / sh).roundToInt()
        return SafeArea(x(left), y(top), x(right), y(bottom))
    }

    // The native viewport fits 16:9 into these insets. Keep the center of a
    // pillarboxed game fixed when the camera cutout is inside a side bar.
    fun storyInsets(w: Int, h: Int): SafeArea {
        val side = maxOf(left, right)
        return if ((w - 2 * side) * 9 >= (h - top - bottom) * 16)
            copy(left = side, right = side) else this
    }

    fun clamp(x: Int, y: Int, pw: Int, ph: Int, w: Int, h: Int) =
        x.coerceIn(left, maxOf(left, w - right - pw)) to y.coerceIn(top, maxOf(top, h - bottom - ph))

    fun subtitle(w: Int, h: Int): Box {
        val width = w - left - right
        val height = h - top - bottom
        return Box(left + width / 12, top + height / 10, width * 5 / 6, height * 14 / 100)
    }
}
data class Box(val x: Int, val y: Int, val w: Int, val h: Int) {
    val right get() = x + w
    val bottom get() = y + h
    fun intersect(other: Box): Box {
        val l = maxOf(x, other.x)
        val t = maxOf(y, other.y)
        return Box(l, t, (minOf(right, other.right) - l).coerceAtLeast(0),
            (minOf(bottom, other.bottom) - t).coerceAtLeast(0))
    }
    fun scaled(sw: Int, sh: Int, w: Int, h: Int): Box {
        fun sx(n: Int) = (n.toDouble() * w / sw).roundToInt()
        fun sy(n: Int) = (n.toDouble() * h / sh).roundToInt()
        return Box(sx(x), sy(y), sx(right) - sx(x), sy(bottom) - sy(y))
    }
}

// The layer draws in local pixels. Translate its actual bar to screen space
// before fitting the display into the (possibly letterboxed) capture.
internal fun Box.onScreen(layer: Box) = copy(x = x + layer.x, y = y + layer.y)

// Main-looper only. Each resize needs a new pre-draw at the display dimensions.
// A mask change invalidates both the retained plane and the native viewport.
internal class SubtitleLayout(private val sw: Int, private val sh: Int) {
    private var bar: Box? = null
    private var changed: (() -> Unit)? = null

    fun preDraw(layer: Box, localBar: Box): Boolean {
        val next = if (layer.w == sw && layer.h == sh) localBar.onScreen(layer) else null
        if (next == bar) return true
        bar = next
        val refresh = changed ?: return true
        changed = null
        refresh()
        return false // Defer drawing a relocated caption until the old capture stops.
    }

    fun watch(width: Int, height: Int, refresh: () -> Unit): Box? {
        if (width != sw || height != sh) return null
        return bar?.also { changed = refresh }
    }
}

// MediaProjection fits the display into the even-sized capture. The inverse
// must remove that exact padding before scaling back to display coordinates.
internal class CaptureTransform(sw: Int, sh: Int, w: Int, h: Int, taskW: Int = sw, taskH: Int = sh) {
    // MediaProjection reports task size but no window origin. A letterboxed
    // full-screen app is centered; only the task is fitted into the plane.
    val scale = minOf(w.toDouble() / taskW, h.toDouble() / taskH)
    val dx = (w - sw * scale) / 2
    val dy = (h - sh * scale) / 2
    fun displayX(x: Int) = ((x - dx) / scale).toFloat()
    fun displayY(y: Int) = ((y - dy) / scale).toFloat()
    fun displayBox(box: Box): Box {
        val l = displayX(box.x).roundToInt()
        val t = displayY(box.y).roundToInt()
        return Box(l, t, displayX(box.right).roundToInt() - l, displayY(box.bottom).roundToInt() - t)
    }
}

internal data class CaptureArea(val sw: Int, val sh: Int, val taskW: Int, val taskH: Int) {
    fun commonInsets(safe: SafeArea): SafeArea {
        val x = (sw - taskW + 1).coerceAtLeast(0) / 2
        val y = (sh - taskH + 1).coerceAtLeast(0) / 2
        return SafeArea(maxOf(safe.left, x), maxOf(safe.top, y), maxOf(safe.right, x), maxOf(safe.bottom, y))
    }
    fun transform(w: Int, h: Int) = CaptureTransform(sw, sh, w, h, taskW, taskH)
    fun insets(safe: SafeArea, w: Int, h: Int): SafeArea {
        val content = mask(Box(safe.left, safe.top, sw - safe.left - safe.right, sh - safe.top - safe.bottom), w, h)
        return SafeArea(content.x, content.y, w - content.right, h - content.bottom)
    }
    fun mask(r: Box, w: Int, h: Int) = r.fitMask(sw, sh, w, h, taskW, taskH)
}

internal fun Box.fitMask(sw: Int, sh: Int, w: Int, h: Int, taskW: Int = sw, taskH: Int = sh): Box {
    val transform = CaptureTransform(sw, sh, w, h, taskW, taskH)
    val scale = transform.scale
    val dx = transform.dx
    val dy = transform.dy
    val left = floor(dx + x * scale).toInt().coerceIn(0, w)
    val top = floor(dy + y * scale).toInt().coerceIn(0, h)
    val end = ceil(dx + right * scale).toInt().coerceIn(left, w)
    val bottomEdge = ceil(dy + bottom * scale).toInt().coerceIn(top, h)
    return Box(left, top, end - left, bottomEdge - top)
}

fun pollingMs(thermal: Int) = when {
    thermal >= 3 -> 1000L
    thermal >= 2 -> 400L
    thermal == 1 -> 250L
    else -> 160L
}
