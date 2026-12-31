package dev.miltkozi.madodra

import kotlin.math.abs
import kotlin.math.ceil
import kotlin.math.roundToInt

internal fun detectorSize(w: Int, h: Int): Pair<Int, Int> {
    require(w > 0 && h > 0)
    val scale = minOf(1.0, 960.0 / maxOf(w, h))
    fun edge(n: Int) = maxOf(1, (n * scale / 32).roundToInt()) * 32
    return edge(w) to edge(h)
}

// Windows uses a slightly narrower glyph pitch for game fonts, then pads the
// right edge with normalized zeros. The model's time dimension is pitch / 8.
internal fun recognitionSize(box: Box, height: Int): Pair<Int, Int> {
    val lower = box.y > height * .65f && box.y < height * .90f && box.w in (10 * box.h + 1) until 14 * box.h
    val width = ceil(38f * box.w / box.h).toInt().coerceIn(8, if (lower) 320 else 512)
    val pitch = when {
        width <= 128 * 1.14f -> 128
        width <= 256 * 1.14f -> 256
        else -> 512
    }
    return minOf(width, pitch) to pitch
}

private fun String.chapterText() = trim().trimEnd('>', '＞', ' ', '　').map {
    if (it in '０'..'９') '0' + (it - '０') else it
}.joinToString("")

private val chapterDigits = Regex("[0-9]{1,2}")
private val completeChapter = Regex("[0-9]{1,2}章スタート")
private val chapterFragment = Regex("([0-9]{0,2})章ス(?:タ(?:ー(?:ト)?)?)?")

private fun Line.precedesChapter(fragment: Line): Boolean {
    if (confidence < .80f || x >= fragment.x || !chapterDigits.matches(text.chapterText())) return false
    val gap = fragment.x - (x + width)
    val overlap = minOf(y + height, fragment.y + fragment.height) - maxOf(y, fragment.y)
    return gap in -(width / 2)..fragment.height && overlap * 2 >= maxOf(height, fragment.height)
}

// Keep the accelerator's fixed detector shape. When independent Home links
// establish the row, recognize just the missing slots from the original pixels.
// A slot is a search area, never a source of text without recognizer evidence.
internal data class HomeProbe(val box: Box, val label: String?) {
    fun accept(line: Line): Line? {
        if (line.confidence !in .80f..1f) return null
        val text = line.text.trim()
        if (label != null) {
            val playerVariant = label == "プレイヤーマッチ" && line.confidence >= .90f &&
                (text == "プレイヤーマッ" || text == "プレイヤーマッテ")
            if (text != label && !playerVariant && !(label == "ユニオン" && text == "ュニオン")) return null
            return line.copy(text = label)
        }
        val chapter = text.chapterText()
        if (!Regex("[0-9]{1,2}章スター(?:ト)?").matches(chapter)) return null
        return line.copy(text = chapter.removeSuffix("ト") + "ト")
    }

    fun merge(lines: MutableList<Line>, candidate: Line) {
        val accepted = accept(candidate) ?: return
        val overlapping = lines.filter {
            val dx = minOf(accepted.x + accepted.width, it.x + it.width) - maxOf(accepted.x, it.x)
            val dy = minOf(accepted.y + accepted.height, it.y + it.height) - maxOf(accepted.y, it.y)
            dx * 2 >= it.width && dy * 2 >= it.height
        }
        if (label == null) {
            val number = accepted.text.substringBefore('章')
            val originals = overlapping.filter { it.text.contains("章ス") }
            if (originals.isEmpty()) return
            val replaced = originals.toMutableSet()
            for (line in originals) {
                val text = line.text.chapterText()
                val digits = chapterFragment.matchEntire(text)?.groupValues?.get(1) ?: return
                if (completeChapter.matches(text) || accepted.confidence < line.confidence) return
                // The fragment may already contain the units digit, e.g. "１" + "2章スタ".
                val prefixes = lines.filter { it.precedesChapter(line) }
                if (prefixes.size > 1) return
                val prefix = prefixes.singleOrNull()
                if (prefix != null) {
                    if (prefix !in overlapping || accepted.confidence < prefix.confidence) return
                    replaced.add(prefix)
                }
                val originalNumber = prefix?.text?.chapterText().orEmpty() + digits
                if (originalNumber.isNotEmpty() && originalNumber != number) return
            }
            lines.removeAll(replaced)
        } else {
            if (overlapping.any { it.confidence > accepted.confidence }) return
            lines.removeAll(overlapping.toSet())
        }
        lines.add(accepted)
    }
}

internal fun homeProbes(lines: List<Line>, w: Int, h: Int): List<HomeProbe> {
    if (w * 9 + 8 < h * 16 || h < 360) return emptyList()
    val links = listOf("光の間", "プレイヤーマッチ", "ユニオン", "ショップ", "ガチャ", "パーティ", "クエスト")
    fun x(i: Int) = (w / 2.0 + (i - 3) * .246 * h).roundToInt()
    fun scale(n: Int) = (n * h / 720.0).roundToInt()
    val found = links.indices.filter { i ->
        lines.any { line ->
            line.text == links[i] && line.confidence >= .75f &&
                abs(line.x + line.width / 2 - x(i)) < scale(40) &&
                abs(line.y + line.height / 2 - scale(675)) < scale(16)
        }
    }
    val navigation = found.size >= 2 && (0 in found || found.size >= 3)
    val chapter = lines.any {
        val text = it.text.chapterText()
        chapterFragment.matches(text) && !completeChapter.matches(text) &&
            abs(it.y + it.height / 2 - scale(253)) < scale(28) &&
            abs(it.x + it.width / 2 - (w / 2 + scale(492))) < scale(70)
    }
    // The stamina bar fades in before the navigation. Only probe the
    // chapter button on this evidence, never the still invisible links.
    if (!navigation) {
        if (!chapter) return emptyList()
        fun near(line: Line, dx: Int, y: Int, tolerance: Int) = line.confidence >= .80f &&
            abs(line.x + line.width / 2 - (w / 2 + scale(dx))) < scale(tolerance) &&
            abs(line.y + line.height / 2 - scale(y)) < scale(20)
        val stamina = lines.any { near(it, -6, 34, 50) && it.text.matches(Regex("[0-9]{1,4}/[0-9]{1,4}")) }
        val detail = lines.any {
            near(it, 81, 34, 35) && it.text == "Max" ||
                near(it, -450, 300, 130) && it.text.matches(Regex("あと[0-9]{1,3}(日|時間)"))
        }
        if (!stamina || !detail) return emptyList()
    }
    return buildList {
        if (navigation) for (i in links.indices) if (i !in found) {
            val width = scale(if (i == 1) 156 else 98)
            add(HomeProbe(Box(x(i) - width / 2, scale(661), width, scale(29)), links[i]))
        }
        if (chapter) {
            add(HomeProbe(Box(w / 2 + scale(426), scale(238), scale(132), scale(31)), null))
        }
    }
}

internal class OcrInput {
    private val left = IntArray(960)
    private val right = IntArray(960)
    private val mix = FloatArray(960)
    private val mean = floatArrayOf(.485f, .456f, .406f)
    private val std = floatArrayOf(.229f, .224f, .225f)
    private var data = FloatArray(0)

    // Half-pixel bilinear sampling from Android ARGB to planar BGR, including
    // for the detector (the Windows reference applies ImageNet values in BGR).
    fun resize(argb: IntArray, stride: Int, box: Box, width: Int, height: Int,
               pitch: Int = width, detect: Boolean = true): FloatArray {
        val plane = height * pitch
        if (data.size < 3 * plane) data = FloatArray(3 * plane)
        if (width < pitch) data.fill(0f, 0, 3 * plane)
        for (x in 0 until width) {
            val f = ((x + .5f) * box.w / width - .5f).coerceIn(0f, box.w - 1f)
            left[x] = box.x + f.toInt()
            right[x] = minOf(left[x] + 1, box.right - 1)
            mix[x] = f - f.toInt()
        }
        for (y in 0 until height) {
            val f = ((y + .5f) * box.h / height - .5f).coerceIn(0f, box.h - 1f)
            val a = (box.y + f.toInt()) * stride
            val b = minOf(a + stride, (box.bottom - 1) * stride)
            val t = f - f.toInt()
            for (x in 0 until width) {
                val ul = argb[a + left[x]]
                val ur = argb[a + right[x]]
                val dl = argb[b + left[x]]
                val dr = argb[b + right[x]]
                val k = mix[x]
                for (c in 0..2) {
                    val shift = c * 8
                    val u = ul ushr shift and 255
                    val d = dl ushr shift and 255
                    val top = u + k * ((ur ushr shift and 255) - u)
                    val bottom = d + k * ((dr ushr shift and 255) - d)
                    val v = top + t * (bottom - top)
                    data[c * plane + y * pitch + x] =
                        if (detect) (v / 255f - mean[c]) / std[c] else v / 127.5f - 1f
                }
            }
        }
        if (!detect) {
            // Contrast adjustment for translucent strokes uses the green plane.
            var avg = 0f
            for (y in height until height * 2) for (x in 0 until width) avg += data[y * pitch + x]
            avg /= width * height
            for (y in 0 until 3 * height) for (x in 0 until width) {
                val i = y * pitch + x
                data[i] = ((data[i] - avg) * 1.55f + avg * .65f).coerceIn(-1f, 1f)
            }
        }
        return data
    }
}

internal class DbNet {
    private var queue = IntArray(0)

    // Consume the probability map in place. The first pixel of each 8-connected
    // component is on its top row, so only the bottom edge needs updating.
    fun boxes(map: FloatArray, w: Int, h: Int, sourceW: Int, sourceH: Int): List<Box> {
        if (queue.size < w * h) queue = IntArray(w * h)
        val boxes = mutableListOf<Box>()
        val sx = sourceW.toFloat() / w
        val sy = sourceH.toFloat() / h
        for (i in 0 until w * h) {
            if (!(map[i] >= .20f)) continue
            var count = 1
            var head = 0
            var score = map[i]
            queue[0] = i
            map[i] = 0f
            var left = i % w
            var right = left
            val top = i / w
            var bottom = top
            while (head < count) {
                val q = queue[head++]
                val x = q % w
                val y = q / w
                left = minOf(left, x)
                right = maxOf(right, x)
                bottom = maxOf(bottom, y)
                for (row in maxOf(y - 1, 0)..minOf(y + 1, h - 1)) {
                    for (col in maxOf(x - 1, 0)..minOf(x + 1, w - 1)) {
                        val index = row * w + col
                        if (map[index] >= .20f) {
                            score += map[index]
                            map[index] = 0f
                            queue[count++] = index
                        }
                    }
                }
            }
            val bw = right - left + 1
            val bh = bottom - top + 1
            if (bw < 4 || bh < 3 || bw * 2 < bh || count < 12 || score < .62f * count) continue
            val pad = 1.6f * (bw * bh) / (2 * (bw + bh))
            val x = maxOf(0, ((left - pad) * sx).toInt())
            val y = maxOf(0, ((top - pad) * sy).toInt())
            val x1 = minOf(sourceW, ceil((right + 1 + pad) * sx).toInt())
            val y1 = minOf(sourceH, ceil((bottom + 1 + pad) * sy).toInt())
            val box = Box(x, y, x1 - x, y1 - y)
            if (boxes.none { overlaps(it, box) }) boxes.add(box)
            if (boxes.size == 512) break
        }
        boxes.sortBy { it.x }
        // A joined pair can make another fragment eligible on the next pass.
        repeat(2) {
            var i = 0
            while (i < boxes.size) {
                var a = boxes[i]
                var j = i + 1
                while (j < boxes.size) {
                    val b = boxes[j]
                    val height = maxOf(a.h, b.h)
                    val gap = maxOf(a.x, b.x) - minOf(a.right, b.right)
                    val limit = if (a.w > 2 * a.h && b.w > 2 * b.h && a.y < sourceH * .92f) .70f else -.05f
                    if (abs(a.y + a.bottom - b.y - b.bottom) < .52f * height &&
                        gap < limit * height && minOf(a.h, b.h) > .36f * height) {
                        a = a.union(boxes.removeAt(j))
                        boxes[i] = a
                        j = i + 1
                    } else j++
                }
                i++
            }
        }
        return boxes.filter { it.w * 10 >= it.h * 11 }.sortedWith(compareBy<Box> { it.y }.thenBy { it.x })
    }

    private fun overlaps(a: Box, b: Box): Boolean {
        val w = minOf(a.right, b.right) - maxOf(a.x, b.x)
        val h = minOf(a.bottom, b.bottom) - maxOf(a.y, b.y)
        return w > 0 && h > 0 && w * h > .78f * minOf(a.w * a.h, b.w * b.h)
    }
}

internal class CtcDecoder(labels: List<String>) {
    private val dictionary = listOf("") + labels + " "
    val classes get() = dictionary.size

    fun decode(scores: FloatArray, steps: Int, box: Box, stride: Int = classes, start: Int = 0): Line? {
        val text = StringBuilder()
        var previous = 0
        var count = 0
        var sum = 0f
        for (t in 0 until steps) {
            val offset = start + t * stride
            var best = 0
            var peak = scores[offset]
            // The model already emits softmax probabilities.
            if (!peak.isFinite()) return null
            for (i in 1 until stride) {
                if (!scores[offset + i].isFinite()) return null
                if (scores[offset + i] > peak) {
                    best = i
                    peak = scores[offset + i]
                }
            }
            if (best != previous && best in 1 until classes) {
                text.append(dictionary[best])
                sum += peak
                count++
            }
            previous = best
        }
        if (count == 0 || text.isBlank()) return null
        val confidence = sum / count
        if (!confidence.isFinite() || confidence < .50f) return null
        return Line(text.toString(), box.x, box.y, box.w, box.h, confidence.coerceAtMost(1f))
    }
}
