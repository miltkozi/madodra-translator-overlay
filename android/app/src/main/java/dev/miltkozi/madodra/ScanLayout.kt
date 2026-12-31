package dev.miltkozi.madodra

import java.nio.ByteBuffer
import kotlin.math.abs
import kotlin.math.roundToInt

private const val OPACITY = 79
internal const val OVERLAY_ALPHA = OPACITY / 100f
internal const val TICKER_COLOR = 0xe8101220.toInt()
internal fun Box.tickerRadius() = minOf(w, h) * .45f
internal fun Box.tickerText(): Box {
    val dx = minOf(w / 6, h / 3)
    val dy = h / 10
    return Box(x + dx, y + dy, w - 2 * dx, h - 2 * dy)
}
private const val SOURCE = 100 - OPACITY
private const val MIN_CHANNEL = (SOURCE * 255 + 99) / 100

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

internal data class ScanLabel(val text: String, val placement: Box, val erase: Box, val lines: List<Box>,
                              val battleHud: Boolean = false, val ruby: List<Box> = emptyList(),
                              val inkHeight: Int = 0, val leading: Boolean = false,
                              val singleLine: Boolean = false, val eraseBottom: Int = 0) {
    val glyphHeight = if (inkHeight > 0) inkHeight else {
        val heights = lines.map { it.h }.sorted()
        if (heights.isEmpty()) placement.h
        else (heights[heights.size / 2] + heights[(heights.size - 1) / 2]) / 2
    }
    // An empty native erase rectangle explicitly protects a label.
    val source = if (erase.w > 0 && erase.h > 0) ruby.fold(lines.fold(erase, Box::union), Box::union) else null
    // Effect tags have their own placement and no source ink. Protected UI
    // labels and dialogue also omit erase, but are never HUD snapshots.
    val ticker = battleHud && source == null && lines.isEmpty()
    // Native erase padding can overlap adjacent glyphs. Only unpadded
    // lines own space between labels. Protected labels reserve their placement.
    val glyphs = if (source == null) listOf(placement) else lines.ifEmpty { listOf(erase) }
    val ink = glyphs.reduce(Box::union)
}

internal data class ScanBounds(val text: Box, val plate: Box?, val extensions: List<Box> = emptyList())

// A short heading and a wider title share a left edge, sometimes with
// a one-icon indent. Keep the ink height independent of erase padding.
internal fun ScanLabel.leftColumn(all: List<ScanLabel>, plate: Box): Box? {
    if (glyphs.size != 1 || ink.x !in plate.x until plate.right) return null
    val paired = all.any { other ->
        if (this === other || other.glyphs.size != 1) return@any false
        val header = if (ink.y < other.ink.y) ink else other.ink
        val title = if (ink.y < other.ink.y) other.ink else ink
        header.w * 2 <= title.w && header.h <= title.h && title.y - header.bottom in 0..title.h * 2 &&
            abs(title.x - header.x) <= title.h
    }
    if (!paired || ink.y < plate.y || ink.bottom > plate.bottom) return null
    return Box(ink.x, ink.y, plate.right - ink.x, ink.h)
}

private fun Box.overlaps(r: Box) = x < r.right && right > r.x && y < r.bottom && bottom > r.y

// Preserve the full text width when adjacent OCR baselines barely overlap.
// Every piece is disjoint, so no pixel gets compensated twice.
private fun Box.without(r: Box): List<Box> {
    if (!overlaps(r)) return listOf(this)
    val l = maxOf(x, r.x)
    val end = minOf(right, r.right)
    val t = maxOf(y, r.y)
    val b = minOf(bottom, r.bottom)
    if ((b - t) * 4 <= h && (end - l) * 4 >= w) return buildList {
        if (y < t) add(Box(x, y, w, t - y))
        if (bottom > b) add(Box(x, b, w, bottom - b))
        if (x < l) add(Box(x, t, l - x, b - t))
        if (end < right) add(Box(end, t, right - end, b - t))
    }
    return buildList {
        if (x < l) add(Box(x, y, l - x, h))
        if (end < right) add(Box(end, y, right - end, h))
        if (y < r.y) add(Box(l, y, end - l, r.y - y))
        if (bottom > r.bottom) add(Box(l, r.bottom, end - l, bottom - r.bottom))
    }
}

// A clipped final kana can extend beyond the normal pad. Follow adjacent ink for
// at most one glyph, stopping at a gap, a solid divider or the next label.
private fun trailingInk(box: Box, direction: Int, width: Int, color: Int,
                        pixel: (Int, Int) -> Int): Int {
    fun light(c: Int) = ((c ushr 16 and 255) + 2 * (c ushr 8 and 255) + (c and 255)) / 4
    val background = light(color)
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
    val limit = if (label.eraseBottom > 0) minOf(height, label.eraseBottom) else height
    val base = source.expand(0, 0, width, limit)
    if (base.w == 0 || base.h == 0) return ScanBounds(label.placement, null)
    val padded = base.expand(pad, maxOf(1, pad / 2), width, limit)
    // A fitted roster baseline already starts at the first source glyph.
    var left = if (label.leading && label.singleLine && label.inkHeight > 0) base.x else padded.x
    var right = padded.right
    if (pixel != null && !(label.singleLine && label.inkHeight > 0)) {
        // A two-line union is taller than trailingInk's single-glyph limit.
        // Follow each exposed edge at its own baseline before clipping to neighbors.
        val bg = perimeterColor(base, width, height, scratch, pixel)
        fun follow(row: Box) {
            if (row.w <= 0 || row.h !in 10..(height / 12)) return
            if (!label.leading && row.x - row.h < base.x) left = minOf(left, row.x - pad - trailingInk(row, -1, width, bg, pixel))
            if (row.right + row.h > base.right) right = maxOf(right, row.right + pad + trailingInk(row, 1, width, bg, pixel))
        }
        if (base.h > height / 12) label.lines.forEach { follow(it.expand(0, 0, width, height)) }
        else follow(base)
        left = left.coerceAtLeast(0)
        right = right.coerceAtMost(width)
    }
    var top = padded.y
    var bottom = padded.bottom
    val ink = label.ink
    for (other in all) {
        if (label === other) continue
        val r = other.ink
        if (r.y < bottom && r.bottom > top) {
            if (r.right <= ink.x) left = maxOf(left, (ink.x + r.right + 1) / 2)
            if (r.x >= ink.right) right = minOf(right, (ink.right + r.x) / 2)
        }
        if (r.x < right && r.right > left) {
            if (r.bottom <= ink.y) top = maxOf(top, (ink.y + r.bottom + 1) / 2)
            if (r.y >= ink.bottom) bottom = minOf(bottom, (ink.bottom + r.y) / 2)
        }
    }
    if (bottom <= top || right <= left) return ScanBounds(Box(0, 0, 0, 0), null)
    val plate = Box(left, top, right - left, bottom - top)
    // Midpoint clipping handles separate labels. A shorter second line can
    // leave a neighbor inside the union itself, including its new padding.
    var pieces: List<Box>? = null
    for (other in all) {
        if (label === other) continue
        if (!plate.overlaps(other.ink) && other.ruby.isEmpty()) continue
        for (r in if (other.ruby.isEmpty()) other.glyphs else other.glyphs + other.ruby) {
            if (r.w <= 0 || r.h <= 0 || !plate.overlaps(r)) continue
            pieces = pieces?.flatMap { it.without(r) } ?: plate.without(r)
        }
    }
    // A detached piece of padding can be much larger than the surviving
    // text. Pick the fragment with the most usable original baseline.
    val main = if (pieces == null) plate else pieces.maxByOrNull {
        val overlap = label.placement.intersect(it)
        overlap.w * minOf(overlap.h, label.glyphHeight)
    }
        ?: return ScanBounds(Box(0, 0, 0, 0), null)
    val text = label.placement.intersect(main)
    return ScanBounds(text, main, pieces?.minus(main).orEmpty())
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

// Choose one attainable target for the entire plate. Clamping only the
// inverse paint leaves white strokes brighter than the adjacent background.
internal fun eraseTarget(color: Int): Int {
    fun channel(shift: Int) = (color ushr shift and 255).coerceIn(MIN_CHANNEL, 255 - MIN_CHANNEL) shl shift
    return (255 shl 24) or channel(16) or channel(8) or channel(0)
}

internal val moviePlate = eraseTarget(0)

// WindowManager blends the entire layer, even opaque paint. Cancel the original ink's
// contribution where the required channel value lies within the display gamut.
internal fun compensatedColor(background: Int, original: Int): Int {
    fun component(shift: Int): Int {
        val target = background ushr shift and 255
        val source = original ushr shift and 255
        return ((100 * target - SOURCE * source + OPACITY / 2) / OPACITY).coerceIn(0, 255)
    }
    return (255 shl 24) or (component(16) shl 16) or (component(8) shl 8) or component(0)
}

internal fun interface Luma {
    fun at(x: Int, y: Int): Int
    fun pixel(x: Int, y: Int): Int = at(x, y)
}

// A single image can have padded rows and gaps between pixels. Compare all
// four bytes for OCR, including changes that would round to the same luma.
internal class ScanPixels(buffer: ByteBuffer, private val row: Int, private val stride: Int) : Luma {
    private val bytes = buffer.slice()
    override fun pixel(x: Int, y: Int) = bytes.getInt(y * row + x * stride)
    override fun at(x: Int, y: Int): Int {
        val rgba = pixel(x, y)
        return ((rgba ushr 24) * 77 + (rgba ushr 16 and 255) * 150 + (rgba ushr 8 and 255) * 29) shr 8
    }
}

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

    // Before publication there are no painted captions to mask. A replacement
    // confined to one OCR line can be too small to trip the multi-tile watcher.
    fun changedBeforeCommit(lines: List<Line>, pill: Box?, before: Luma, after: Luma): Boolean {
        if (changed(pill, before, after)) return true
        // Even a control covering an OCR box makes its contents unverifiable.
        for (line in lines) {
            val r = Box(line.x, line.y, line.width, line.height).expand(0, 0, width, height)
            for (y in r.y until r.bottom) for (x in r.x until r.right)
                if (before.pixel(x, y) != after.pixel(x, y)) return true
        }
        return false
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
