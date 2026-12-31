package dev.miltkozi.madodra

import android.graphics.Bitmap
import android.graphics.Canvas
import android.graphics.Color
import android.graphics.ColorMatrixColorFilter
import android.graphics.Paint
import android.graphics.Rect
import androidx.core.graphics.createBitmap
import com.google.android.gms.tasks.Task
import com.google.android.gms.tasks.Tasks
import java.util.concurrent.CancellationException
import java.util.concurrent.Executor
import java.util.concurrent.TimeUnit
import java.util.concurrent.TimeoutException
import java.util.Locale
import com.google.mlkit.vision.common.InputImage
import com.google.mlkit.vision.text.TextRecognition
import com.google.mlkit.vision.text.japanese.JapaneseTextRecognizerOptions
import java.io.Closeable

interface OcrEngine : Closeable {
    /** If a timed wait ends early, keep the input bitmap alive until recognition completes. */
    fun whenIdle(action: () -> Unit) = action()
    fun recognize(bitmap: Bitmap): List<Line>
    fun recognize(bitmap: Bitmap, valid: () -> Boolean): List<Line> =
        if (valid()) recognize(bitmap) else emptyList()
}

// Trim empty columns only on a black gutter. Feeding a 15:1 strip to a
// detector that resizes the long edge can undo an otherwise useful upscale.
internal class SubtitleCrop(val source: Box, val dark: Boolean) {
    val width = source.w * 2
    val height = maxOf(256, source.h * 2 + 64, (width + 4) / 5)
    val top = (height - source.h * 2) / 2

    fun restore(line: Line): Line? {
        val l = line.x.coerceIn(0, width) / 2
        val r = ((line.x + line.width).coerceIn(0, width) + 1) / 2
        val t = (line.y - top).coerceIn(0, source.h * 2) / 2
        val b = ((line.y + line.height - top).coerceIn(0, source.h * 2) + 1) / 2
        if (r <= l || b <= t) return null
        return line.copy(x = source.x + l, y = source.y + t, width = r - l, height = b - t)
    }

    companion object {
        fun measure(strip: Box, pixels: IntArray, pill: Boolean = false): SubtitleCrop {
            // The native pill crop already excludes the moving flanks. Dense
            // white text can cover well over 10% of this much smaller bitmap.
            if (pill) return SubtitleCrop(strip, true)
            var left = strip.w
            var right = -1
            var dark = 0
            val count = strip.w * strip.h
            for (i in 0 until count) {
                val c = pixels[i]
                val light = (2 * (c ushr 16 and 255) + (c ushr 8 and 255) + (c and 255)) / 4
                if (light < 40) dark++
                if (light > 80) {
                    left = minOf(left, i % strip.w)
                    right = maxOf(right, i % strip.w)
                }
            }
            if (dark < count * .9 || right < left) return SubtitleCrop(strip, false)
            val margin = maxOf(24, strip.h / 2)
            left = maxOf(0, left - margin)
            right = minOf(strip.w, right + 1 + margin)
            return SubtitleCrop(Box(strip.x + left, strip.y, right - left, strip.h), true)
        }
    }
}

// Match the core's japanese() check when ranking passes. The native core
// still decides which lines can actually be submitted for translation.
private fun japanese(text: String): Boolean {
    var jp = 0
    var latin = 0
    for (c in text.codePoints().toArray()) when (c) {
        in 0x3041..0x3096, in 0x30a1..0x30fa, in 0x3400..0x9fff, in 0xff66..0xff9d,
        in 0x1b000..0x1b16f, in 0x20000..0x2a6df, in 0x2a700..0x2ee5f,
        in 0x2f800..0x2fa1f, in 0x30000..0x3347f -> jp++
        in 65..90, in 97..122 -> latin++
    }
    return jp > 1 || jp == 1 && latin < 4
}

internal class SubtitlePass(val inverted: Boolean, val lines: List<Line>, view: Box) {
    private class Candidate(val line: Line, view: Box) {
        val jp = japanese(line.text)
        val chars = line.text.codePointCount(0, line.text.length)
        val offset = kotlin.math.abs(2 * (line.x - view.x) + line.width - view.w)
        val quality = when {
            !jp -> 0
            line.width < 2 || line.height < view.h / 90 || offset > view.w * 2 / 5 -> 1
            line.height !in view.h / 60..view.h / 12 -> 2
            offset > view.w / 5 || line.confidence < (if (chars <= 3) .78f else .52f) -> 3
            else -> 4
        }
    }
    private val best = lines.map { Candidate(it, view) }
        .maxWithOrNull(compareBy<Candidate> { it.quality }.thenBy { it.line.confidence }.thenBy { it.chars })
    val quality = best?.quality ?: -1
    val confidence = best?.line?.confidence ?: 0f

    fun summary(): String {
        val info = best?.let {
            val l = it.line
            val score = String.format(Locale.ROOT, "%.2f", l.confidence)
            "(${l.x},${l.y},${l.width},${l.height} conf=$score jp=${it.jp} chars=${it.chars})"
        } ?: "none"
        return "pass=${if (inverted) "inverted" else "normal"} lines=${lines.size} best=$info"
    }
}

// A retry can refine a valid primary read. Cancellation and terminal
// session failures still belong to the worker that owns the capture.
internal inline fun <T> optionalOcr(read: () -> T): T? = try {
    read()
} catch (failure: Exception) {
    when (failure) {
        // A timed-out ML Kit task can still own both bitmaps and the only capture permit.
        is TimeoutException, is CancellationException, is InterruptedException, is OcrInitException -> throw failure
        else -> null
    }
}

internal fun chooseSubtitle(dark: Boolean, view: Box, valid: () -> Boolean,
                            recognize: (Boolean) -> List<Line>): SubtitlePass {
    // On black gutters start with dark strokes on white. One opposite
    // polarity retry is enough, and neither pass consumes the native ticket.
    val first = SubtitlePass(dark, recognize(dark), view)
    if (!dark || first.quality == 4 || !valid()) return first
    val other = if (first.lines.isEmpty()) SubtitlePass(false, recognize(false), view)
        else optionalOcr { SubtitlePass(false, recognize(false), view) } ?: return first
    return if (other.quality > first.quality ||
        other.quality == first.quality && other.confidence > first.confidence) other else first
}

internal fun OcrEngine.recognizeSubtitle(bitmap: Bitmap, strip: Box, view: Box, pill: Boolean = false,
                                         scratch: PixelScratch = PixelScratch(), scaled: ImagePool<Bitmap>? = null,
                                         valid: () -> Boolean): SubtitlePass {
    val crop = if (pill) SubtitleCrop(strip, true) else {
        val pixels = scratch.get(strip.w * strip.h)
        bitmap.getPixels(pixels, 0, strip.w, 0, 0, strip.w, strip.h)
        SubtitleCrop.measure(strip, pixels)
    }
    return withScaledCrop(bitmap, strip, crop, pill, scaled, valid) { pass ->
        chooseSubtitle(crop.dark, view, valid, pass)
    }
}

private val floorText = Regex("第?[0-9０-９]+階層")

// The story ticket owns the full bitmap. A missing baseline gets one
// inverted, enlarged read on that same capture before the ticket is consumed.
internal fun recoverSecondLine(lines: List<Line>, decision: Decision, retry: (Box) -> List<Line>): List<Line> {
    val first = decision.firstLine ?: return lines
    val ink = decision.secondLine ?: return lines
    val dialogue = decision.dialogue ?: return lines
    val viewHeight = decision.viewport[3]
    if (lines.size >= 4096) return lines
    fun width(line: Line, band: Box) = minOf(band.right, line.x + line.width) - maxOf(band.x, line.x)
    fun onRow(line: Line, band: Box): Boolean {
        val overlap = minOf(band.bottom, line.y + line.height) - maxOf(band.y, line.y)
        return overlap * 2 >= maxOf(band.h, line.height) && width(line, band) > 0
    }
    fun eligible(line: Line, band: Box): Boolean {
        // Match selectStory's center and bottom-edge filters in capture coordinates.
        if (line.height !in viewHeight / 60..viewHeight / 12 || !onRow(line, band) ||
            line.x + line.width / 2 !in dialogue.x until dialogue.right ||
            line.y + line.height / 2 !in dialogue.y until dialogue.bottom ||
            (line.y + line.height >= dialogue.bottom && line.height < viewHeight / 40)) return false
        val text = line.text.trim()
        return japanese(text) && text != "閉じる" && text != "次へ" && !floorText.matches(text)
    }
    fun covers(line: Line, band: Box) = width(line, band) * 2 >= maxOf(band.w, line.width)
    fun score(line: Line) = nativeConfidence(line.confidence)
    if (lines.none { eligible(it, first) && covers(it, first) && score(it) >= .52f }) return lines
    // Native joinStory accepts separate strong detections. Count their union
    // inside the ink, excluding gaps and duplicate detections.
    val originals = lines.filter { eligible(it, ink) }
    var end = ink.x
    var covered = 0
    for (line in originals.sortedBy { it.x }) {
        if (score(line) < .52f) continue
        val right = minOf(ink.right, line.x + line.width)
        covered += maxOf(0, right - maxOf(end, line.x))
        if (covered * 2 >= ink.w) return lines
        end = maxOf(end, right)
    }
    // Weak boxes must qualify individually for native ink corroboration.
    val originalWidth = originals.filter { covers(it, ink) }.maxOfOrNull { width(it, ink) } ?: 0
    // Only native code can verify stroke contrast. Keep an existing weak
    // candidate over another weak read that may fail that final check.
    val second = optionalOcr { retry(ink) } ?: return lines
    val recovered = second.filter {
        if (!eligible(it, ink) || !covers(it, ink)) return@filter false
        if (score(it) < .52f) return@filter originalWidth == 0 && covered == 0
        width(it, ink) * 4 >= originalWidth * 3
    }.maxWithOrNull(compareBy<Line> { score(it) }.thenBy { width(it, ink) }) ?: return lines
    return lines.filterNot { onRow(it, ink) } + recovered
}

internal fun OcrEngine.readStoryLine(bitmap: Bitmap, ink: Box, scaled: ImagePool<Bitmap>,
                                     valid: () -> Boolean = { true }): List<Line> {
    val full = Box(0, 0, bitmap.width, bitmap.height)
    val crop = SubtitleCrop(ink.expand(ink.h, ink.h / 2, full.w, full.h), true)
    return withScaledCrop(bitmap, full, crop, true, scaled, valid) { pass -> pass(true) }
}

private fun <T> OcrEngine.withScaledCrop(bitmap: Bitmap, bounds: Box, crop: SubtitleCrop, pill: Boolean,
                                         scaled: ImagePool<Bitmap>?, valid: () -> Boolean,
                                         read: ((Boolean) -> List<Line>) -> T): T {
    val x = crop.source.x - bounds.x
    val y = crop.source.y - bounds.y
    val src = Rect(x, y, x + crop.source.w, y + crop.source.h)
    val dest = Rect(0, crop.top, crop.width, crop.top + crop.source.h * 2)
    val input = scaled?.acquire(crop.width, crop.height)
        ?: createBitmap(crop.width, crop.height)
    fun pass(invert: Boolean): List<Line> {
        if (!valid()) return emptyList()
        input.eraseColor(if (invert) Color.WHITE else Color.BLACK)
        val paint = Paint(Paint.FILTER_BITMAP_FLAG)
        if (crop.dark) {
            val gain = if (invert) -2f else 1.5f
            val bias = if (pill) (if (invert) 335f else -60f) else (if (invert) 280f else -12f)
            val a = gain / 4
            // Pink antialiasing is strongest in red. Use the same weights
            // as the column trim so faint strokes survive both operations.
            paint.colorFilter = ColorMatrixColorFilter(floatArrayOf(
                2*a, a, a, 0f, bias, 2*a, a, a, 0f, bias, 2*a, a, a, 0f, bias, 0f, 0f, 0f, 1f, 0f))
        }
        Canvas(input).drawBitmap(bitmap, src, dest, paint)
        return recognize(input, valid).mapNotNull(crop::restore)
    }
    try {
        return read(::pass)
    } finally {
        // Tasks.await can time out while ML Kit still owns its input.
        if (scaled != null) scaled.releaseWhenIdle(input, this) else whenIdle { input.recycle() }
    }
}

// Called at the tail of the serial worker. ML Kit never borrows the native core.
// Only the recognizer itself needs to defer its own close until its task finishes.
internal fun closeDrainedWorker(core: MobileCore, recognizer: OcrEngine?) =
    releaseAll({ core.close() }, { recognizer?.close() })

// Serial access from the OCR worker. Timing out does not cancel a Google Task.
internal class OcrCompletion(private val timeoutMs: Long = 8000) {
    private var pending: Task<*>? = null

    fun <T> await(task: Task<T>): T {
        pending = task
        return Tasks.await(task, timeoutMs, TimeUnit.MILLISECONDS)
    }

    fun whenIdle(action: () -> Unit) {
        val task = pending
        if (task == null || task.isComplete) action()
        else task.addOnCompleteListener(Executor { it.run() }) { action() }
    }
}

// ML Kit requires both dimensions >= 32, including after an ONNX fallback.
// Padding leaves stroke widths and the source pixel grid unchanged.
internal class MlKitInput(private val w: Int, private val h: Int) {
    val width = maxOf(32, w)
    val height = maxOf(32, h)
    val left = (width - w) / 2
    val top = (height - h) / 2

    fun restore(line: Line): Line? {
        val x = (line.x - left).coerceIn(0, w)
        val y = (line.y - top).coerceIn(0, h)
        val right = (line.x + line.width - left).coerceIn(0, w)
        val bottom = (line.y + line.height - top).coerceIn(0, h)
        if (right <= x || bottom <= y) return null
        return line.copy(x = x, y = y, width = right - x, height = bottom - y)
    }
}

class MlKitJapaneseOcrEngine : OcrEngine {
    internal var stats: OcrStats? = null
    private val completion = OcrCompletion()
    override fun whenIdle(action: () -> Unit) = completion.whenIdle(action)
    private val client = TextRecognition.getClient(JapaneseTextRecognizerOptions.Builder().build())
    override fun recognize(bitmap: Bitmap): List<Line> {
        val start = System.nanoTime()
        val size = MlKitInput(bitmap.width, bitmap.height)
        val input = if (size.width == bitmap.width && size.height == bitmap.height) bitmap
            else createBitmap(size.width, size.height)
        val result = try {
            if (input !== bitmap) {
                input.eraseColor(Color.BLACK)
                val dest = Rect(size.left, size.top, size.left + bitmap.width, size.top + bitmap.height)
                Canvas(input).drawBitmap(bitmap, null, dest, null)
            }
            completion.await(client.process(InputImage.fromBitmap(input, 0)))
        } finally {
            if (input !== bitmap) whenIdle { input.recycle() }
        }
        stats?.let { it.recNs += System.nanoTime() - start }
        return result.textBlocks.flatMap { block ->
            block.lines.mapNotNull { line ->
                val r = Rect(line.boundingBox ?: return@mapNotNull null)
                if (!r.intersect(0, 0, size.width, size.height) || line.text.isBlank()) return@mapNotNull null
                size.restore(Line(line.text, r.left, r.top, r.width(), r.height(), line.confidence))
            }
        }
    }
    override fun close() = whenIdle { client.close() }
}
