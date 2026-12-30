package dev.miltkozi.madodra

import android.graphics.Bitmap
import android.graphics.Canvas
import android.graphics.Color
import android.graphics.ColorMatrixColorFilter
import android.graphics.Paint
import android.graphics.Rect
import com.google.android.gms.tasks.Task
import com.google.android.gms.tasks.Tasks
import java.util.concurrent.Executor
import java.util.concurrent.TimeUnit
import java.util.Locale
import com.google.mlkit.vision.common.InputImage
import com.google.mlkit.vision.text.TextRecognition
import com.google.mlkit.vision.text.japanese.JapaneseTextRecognizerOptions
import java.io.Closeable

interface OcrEngine : Closeable {
    /** If a timed wait ends early, keep the input bitmap alive until recognition completes. */
    fun whenIdle(action: () -> Unit) = action()
    fun recognize(bitmap: Bitmap): List<Line>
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

internal fun chooseSubtitle(dark: Boolean, view: Box, valid: () -> Boolean,
                            recognize: (Boolean) -> List<Line>): SubtitlePass {
    // On black gutters start with dark strokes on white. One opposite
    // polarity retry is enough, and neither pass consumes the native ticket.
    val first = SubtitlePass(dark, recognize(dark), view)
    if (!dark || first.quality == 4 || !valid()) return first
    val other = SubtitlePass(false, recognize(false), view)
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
    val x = crop.source.x - strip.x
    val src = Rect(x, 0, x + crop.source.w, strip.h)
    val dest = Rect(0, crop.top, crop.width, crop.top + strip.h * 2)
    val input = scaled?.acquire(crop.width, crop.height)
        ?: Bitmap.createBitmap(crop.width, crop.height, Bitmap.Config.ARGB_8888)
    fun pass(invert: Boolean): List<Line> {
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
        return recognize(input).mapNotNull(crop::restore)
    }
    try {
        return chooseSubtitle(crop.dark, view, valid, ::pass)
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

class MlKitJapaneseOcrEngine : OcrEngine {
    private val completion = OcrCompletion()
    override fun whenIdle(action: () -> Unit) = completion.whenIdle(action)
    private val client = TextRecognition.getClient(JapaneseTextRecognizerOptions.Builder().build())
    override fun recognize(bitmap: Bitmap): List<Line> {
        val result = completion.await(client.process(InputImage.fromBitmap(bitmap, 0)))
        return result.textBlocks.flatMap { block ->
            block.lines.mapNotNull { line ->
                val r = Rect(line.boundingBox ?: return@mapNotNull null)
                if (!r.intersect(0, 0, bitmap.width, bitmap.height) || line.text.isBlank()) return@mapNotNull null
                Line(line.text, r.left, r.top, r.width(), r.height(), line.confidence)
            }
        }
    }
    override fun close() = whenIdle { client.close() }
}
