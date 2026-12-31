package dev.miltkozi.madodra

import android.graphics.Bitmap
import android.graphics.Color
import androidx.core.graphics.get
import org.json.JSONArray
import org.json.JSONObject

internal data class ErasePatch(val placement: Box, val bitmap: Bitmap?)
internal data class Caption(val text: String, val placement: Box, val background: Int, val patch: Bitmap?,
                            val extensions: List<ErasePatch> = emptyList(), val leftColumn: Box? = null,
                            val ticker: Boolean = false, val textBox: Box = placement,
                            val glyphHeight: Int = textBox.h, val singleLine: Boolean = false,
                            val leading: Boolean = false)

private fun JSONArray.box(w: Int, h: Int, empty: Boolean = false): Box {
    require(length() == 4)
    fun coordinate(i: Int) = get(i) as? Int ?: throw IllegalArgumentException("Invalid caption coordinate")
    val r = Box(coordinate(0), coordinate(1), coordinate(2), coordinate(3))
    if (empty && r == Box(0, 0, 0, 0)) return r
    require(r.w in 1..w && r.h in 1..h && r.x in 0..w - r.w && r.y in 0..h - r.h)
    return r
}

private fun JSONObject.flag(key: String) = if (!has(key)) false else
    get(key) as? Boolean ?: throw IllegalArgumentException("Invalid caption flag")

private fun JSONObject.height(key: String, max: Int): Int {
    if (!has(key)) return 0
    val n = get(key) as? Int ?: throw IllegalArgumentException("Invalid caption height")
    require(n in 0..max)
    return n
}

internal fun readCaptions(data: JSONArray, bitmap: Bitmap, inPlace: Boolean, story: Boolean = false,
                          crop: Box? = null, width: Int = bitmap.width, height: Int = bitmap.height,
                          subtitlePill: Boolean = false, scratch: PixelScratch = PixelScratch()): List<Caption> {
    val dx = crop?.x ?: 0
    val dy = crop?.y ?: 0
    return readCaptions(data, width, height, inPlace, story, crop, { x, y ->
        bitmap[(x - dx).coerceIn(0, bitmap.width - 1), (y - dy).coerceIn(0, bitmap.height - 1)]
    }, subtitlePill, scratch) { r, background ->
        val count = r.w * r.h
        val colors = scratch.get(count)
        bitmap.getPixels(colors, 0, r.w, r.x - dx, r.y - dy, r.w, r.h)
        for (i in 0 until count) colors[i] = compensatedColor(background, colors[i])
        // The main thread owns each immutable patch after this copy.
        Bitmap.createBitmap(colors, r.w, r.h, Bitmap.Config.ARGB_8888)
    }
}

internal fun readCaptions(data: JSONArray, width: Int, height: Int, inPlace: Boolean, story: Boolean,
                          crop: Box?, pixel: (Int, Int) -> Int, subtitlePill: Boolean = false,
                          scratch: PixelScratch = PixelScratch(), battleHud: Boolean = false,
                          patchFor: (Box, Int) -> Bitmap?): List<Caption> {
    val labels = data.mapObjects { item ->
        fun boxes(field: String): List<Box> {
            val rows = item.getJSONArray(field)
            return List(rows.length()) { rows.getJSONArray(it).box(width, height) }
        }
        val lines = boxes("lines")
        val ruby = boxes("ruby")
        val placement = item.getJSONArray("placement").box(width, height)
        val erase = item.getJSONArray("erase").box(width, height, empty = true)
        val original = if (story && inPlace) lines.reduceOrNull(Box::union) else null
        if (story && inPlace && original == null) return@mapObjects null
        val limit = item.height("eraseBottom", height)
        require(limit == 0 || limit > placement.y)
        ScanLabel(item.getJSONObject("text").getString("target"), original ?: placement,
            original ?: erase, lines, battleHud && !story, ruby, item.height("inkHeight", height),
            item.flag("leading"), item.flag("singleLine"), limit)
    }.filterNotNull()
    var budget = width * height
    // A partial UI batch keeps untranslated rows in labels for scanBounds.
    return labels.filter { it.text.isNotEmpty() }.map { label ->
        if (label.ticker) return@map Caption(label.text, label.placement, TICKER_COLOR, null, ticker = true,
            glyphHeight = label.glyphHeight, singleLine = true)
        if (subtitlePill && inPlace && story && crop != null) {
            // Cover even punctuation missed by OCR. At 79% window alpha
            // the minimum reproducible gray over a white stroke is 54.
            return@map Caption(label.text, crop, moviePlate, patchFor(crop, moviePlate),
                glyphHeight = label.glyphHeight, singleLine = label.singleLine)
        }
        val bounds = scanBounds(label, labels, width, height, scratch, pixel)
        val plate = bounds.plate
        if (plate == null || !inPlace) return@map Caption(label.text, bounds.text, Color.BLACK, null,
            glyphHeight = label.glyphHeight, singleLine = label.singleLine, leading = label.leading)
        fun clipped(area: Box): Box {
            if (crop == null) return area
            // Native boxes are full-frame. Clip only the erase padding at strip edges.
            val left = maxOf(area.x, crop.x)
            val top = maxOf(area.y, crop.y)
            return Box(left, top, minOf(area.right, crop.right) - left, minOf(area.bottom, crop.bottom) - top)
        }
        val r = clipped(plate)
        require(r.w > 0 && r.h > 0) { "Caption outside crop" }
        val background = if (story && crop != null) moviePlate else {
            val sampled = perimeterColor(r, width, height, scratch, pixel)
            // At 79% opacity, 201 is the brightest channel reproducible
            // over black ink. Use the same attainable target across the plate.
            eraseTarget(sampled)
        }
        fun patch(area: Box): Bitmap? {
            val pixels = area.w * area.h
            require(pixels <= budget) { "Caption patch budget exceeded" }
            budget -= pixels
            return patchFor(area, background)
        }
        return@map Caption(label.text, r, background, patch(r), bounds.extensions.mapNotNull {
            val area = clipped(it)
            if (area.w > 0 && area.h > 0) ErasePatch(area, patch(area)) else null
        }, if (story) null else label.leftColumn(labels, r)?.intersect(bounds.text),
            textBox = clipped(bounds.text), glyphHeight = label.glyphHeight,
            singleLine = label.singleLine, leading = label.leading)
    }
}
