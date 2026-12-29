package dev.miltkozi.madodra

import android.graphics.Bitmap
import android.graphics.Rect
import com.google.android.gms.tasks.Task
import com.google.android.gms.tasks.Tasks
import java.util.concurrent.Executor
import java.util.concurrent.TimeUnit
import com.google.mlkit.vision.common.InputImage
import com.google.mlkit.vision.text.TextRecognition
import com.google.mlkit.vision.text.japanese.JapaneseTextRecognizerOptions
import java.io.Closeable

interface OcrEngine : Closeable {
    /** If a timed wait ends early, keep the input bitmap alive until recognition completes. */
    fun whenIdle(action: () -> Unit) = action()
    fun recognize(bitmap: Bitmap): List<Line>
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
                // Some bundled recognizers report zero when confidence is unavailable.
                Line(line.text, r.left, r.top, r.width(), r.height(), line.confidence.takeIf { it > 0f } ?: 1f)
            }
        }
    }
    override fun close() = whenIdle { client.close() }
}
