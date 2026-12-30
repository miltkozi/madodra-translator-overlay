package dev.miltkozi.madodra

import kotlin.math.abs
import kotlin.math.roundToInt

internal const val OVERLAY_ALPHA = 0.79f

internal fun Box.union(other: Box): Box {
    if (w <= 0 || h <= 0) return other
    if (other.w <= 0 || other.h <= 0) return this
    val l = minOf(x, other.x)
    val t = minOf(y, other.y)
    return Box(l, t, maxOf(right, other.right) - l, maxOf(bottom, other.bottom) - t)
}

internal fun Box.expand(dx: Int, dy: Int, width: Int, height: Int): Box {
    val l = (x - dx).coerceIn(0, width)
    val t = (y - dy).coerceIn(0, height)
    return Box(l, t, (right + dx).coerceIn(l, width) - l, (bottom + dy).coerceIn(t, height) - t)
}

internal data class ScanLabel(val text: String, val placement: Box, val erase: Box, val lines: List<Box>) {
    // An empty native erase rectangle explicitly protects a label.
    val source = if (erase.w > 0 && erase.h > 0) lines.fold(erase, Box::union) else null
}

internal data class ScanBounds(val text: Box, val plate: Box?)

// A clipped final kana can extend beyond the normal pad. Follow adjacent ink for
// at most one glyph, stopping at a gap, a solid divider or the next label.
internal fun trailingInk(box: Box, direction: Int, width: Int, height: Int, scratch: PixelScratch,
                         pixel: (Int, Int) -> Int): Int {
    if (box.h !in 10..(height / 12)) return 0
    fun light(c: Int) = ((c ushr 16 and 255) + 2 * (c ushr 8 and 255) + (c and 255)) / 4
    val background = light(perimeterColor(box, width, height, scratch, pixel))
    var extent = 0
    val gap = (box.h / 7).coerceIn(2, 6)
    for (distance in 1..box.h) {
        val x = if (direction > 0) box.right - 1 + distance else box.x - distance
        if (x !in 0 until width || distance - extent > gap) break
        var ink = 0
        for (y in box.y until box.bottom) if (abs(light(pixel(x, y)) - background) > 55) ink++
        if (ink * 10 >= box.h * 9) break
        if (ink >= 2) extent = distance
    }
    return extent
}

internal fun scanBounds(
    label: ScanLabel, all: List<ScanLabel>, width: Int, height: Int,
    scratch: PixelScratch = PixelScratch(),
    pixel: ((Int, Int) -> Int)? = null
): ScanBounds {
    val source = label.source ?: return ScanBounds(label.placement, null)
    val pad = (height / 216f).roundToInt().coerceIn(2, 12)
    val base = source.expand(0, 0, width, height)
    if (base.w == 0 || base.h == 0) return ScanBounds(label.placement, null)
    val padded = base.expand(pad, maxOf(1, pad / 2), width, height)
    var left = padded.x
    var right = padded.right
    if (pixel != null) {
        left = (left - trailingInk(base, -1, width, height, scratch, pixel)).coerceAtLeast(0)
        right = (right + trailingInk(base, 1, width, height, scratch, pixel)).coerceAtMost(width)
    }
    var top = padded.y
    var bottom = padded.bottom
    for (other in all) {
        if (label === other) continue
        val r = other.source ?: other.placement
        if (r.y < bottom && r.bottom > top) {
            if (r.right <= base.x) left = maxOf(left, (base.x + r.right + 1) / 2)
            if (r.x >= base.right) right = minOf(right, (base.right + r.x) / 2)
        }
        if (r.x < right && r.right > left) {
            if (r.bottom <= base.y) top = maxOf(top, (base.y + r.bottom + 1) / 2)
            if (r.y >= base.bottom) bottom = minOf(bottom, (base.bottom + r.y) / 2)
        }
    }
    val plate = Box(left, top, right - left, bottom - top)
    return ScanBounds(plate, plate)
}

// Equal weight for all four sides. Sample the middle third, avoiding corner ornaments.
internal fun perimeterColor(r: Box, width: Int, height: Int, scratch: PixelScratch = PixelScratch(),
                            pixel: (Int, Int) -> Int): Int {
    // Keep samples and one sortable channel side by side in the patch scratch.
    val channel = 4 * 3 * 9
    val samples = scratch.get(2 * channel)
    var n = 0
    fun sample(x: Int, y: Int) {
        if (x in 0 until width && y in 0 until height) samples[n++] = pixel(x, y)
    }
    for (d in 2..4) for (i in 0..8) {
        val x = r.x + (r.w - 1) * (8 + i) / 24
        val y = r.y + (r.h - 1) * (8 + i) / 24
        sample(x, r.y - d)
        sample(x, r.bottom + d - 1)
        sample(r.x - d, y)
        sample(r.right + d - 1, y)
    }
    if (n == 0) return pixel(r.x, r.y)
    fun median(shift: Int): Int {
        for (i in 0 until n) samples[channel + i] = samples[i] ushr shift and 255
        samples.sort(channel, channel + n)
        return (samples[channel + (n - 1) / 2] + samples[channel + n / 2]) / 2
    }
    return (255 shl 24) or (median(16) shl 16) or (median(8) shl 8) or median(0)
}

// At 79% window opacity, 54 is the darkest uniform gray achievable over white.
internal val moviePlate = 0xff363636.toInt()

// WindowManager blends the entire layer, even opaque paint. Cancel the original ink's
// contribution where the required channel value lies within the display gamut.
internal fun compensatedColor(background: Int, original: Int): Int {
    fun component(shift: Int): Int {
        val target = background ushr shift and 255
        val source = original ushr shift and 255
        return ((100 * target - 21 * source + 39) / 79).coerceIn(0, 255)
    }
    return (255 shl 24) or (component(16) shl 16) or (component(8) shl 8) or component(0)
}

internal fun interface Luma { fun at(x: Int, y: Int): Int }

/** A sparse comparison against the clean scan. No OCR tickets, images or text leave this path. */
internal class FrozenWatch(private val width: Int, private val height: Int, masks: List<Box>) {
    private val step = (height / 240).coerceAtLeast(2)
    private val cols = (width + step - 1) / step
    private val rows = (height + step - 1) / step
    private val excluded = BooleanArray(cols * rows)
    private val cell = maxOf(4, 64 / step)
    private val across = (cols + cell - 1) / cell
    private val counts = IntArray(across * ((rows + cell - 1) / cell))

    init {
        for (mask in masks) {
            val r = mask.expand(3, 3, width, height)
            for (j in r.y / step until (r.bottom + step - 1) / step)
                excluded.fill(true, j * cols + r.x / step, j * cols + (r.right + step - 1) / step)
        }
    }

    // Tile counts catch a narrow moving scrollbar as well as broad panel transitions.
    fun changed(pill: Box?, before: Luma, after: Luma): Boolean {
        counts.fill(0)
        val ignore = pill?.expand(5, 5, width, height)
        var changed = 0
        var tiles = 0
        for (j in 0 until rows) {
            val y = j * step
            for (i in 0 until cols) {
                val x = i * step
                if (excluded[j * cols + i] || (ignore != null && y in ignore.y until ignore.bottom &&
                        x in ignore.x until ignore.right)) continue
                if (abs(before.at(x, y) - after.at(x, y)) < 32) continue
                val index = (j / cell) * across + i / cell
                if (++counts[index] == maxOf(3, cell / 2)) tiles++
                changed++
                if (tiles >= 3 && changed >= maxOf(12, cell * 2)) return true
            }
        }
        return false
    }
}
