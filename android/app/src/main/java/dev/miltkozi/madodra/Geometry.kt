package dev.miltkozi.madodra

import kotlin.math.roundToInt

data class SafeArea(val left: Int = 0, val top: Int = 0, val right: Int = 0, val bottom: Int = 0) {
    fun scale(sw: Int, sh: Int, w: Int, h: Int): SafeArea {
        require(sw > 0 && sh > 0 && w > 0 && h > 0)
        fun x(i: Int) = (i.toDouble() * w / sw).roundToInt()
        fun y(i: Int) = (i.toDouble() * h / sh).roundToInt()
        return SafeArea(x(left), y(top), x(right), y(bottom))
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
