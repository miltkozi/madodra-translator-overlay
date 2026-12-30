package dev.miltkozi.madodra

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
    fun scaled(sw: Int, sh: Int, w: Int, h: Int): Box {
        fun sx(n: Int) = (n.toDouble() * w / sw).roundToInt()
        fun sy(n: Int) = (n.toDouble() * h / sh).roundToInt()
        return Box(sx(x), sy(y), sx(right) - sx(x), sy(bottom) - sy(y))
    }
}

fun pollingMs(thermal: Int) = when {
    thermal >= 3 -> 1000L
    thermal >= 2 -> 400L
    thermal == 1 -> 250L
    else -> 160L
}
