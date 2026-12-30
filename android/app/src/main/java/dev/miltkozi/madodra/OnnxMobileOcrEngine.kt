package dev.miltkozi.madodra

import ai.onnxruntime.OnnxTensor
import ai.onnxruntime.OrtEnvironment
import ai.onnxruntime.OrtSession
import android.content.Context
import android.graphics.Bitmap
import java.io.Closeable
import java.nio.ByteBuffer
import java.nio.ByteOrder
import java.nio.channels.FileChannel

internal class OcrInitException(cause: Throwable) : Exception(cause)

// Selection runs once on the serial OCR worker, never on the service thread.
// Limit fallback to construction: a bad frame must not switch engines.
internal class FallbackOcrEngine(
    private val primary: () -> OcrEngine,
    private val fallback: () -> OcrEngine,
    private val notifyFallback: () -> Unit
) : OcrEngine {
    private var active: OcrEngine? = null
    private var startupFailure: OcrInitException? = null
    private var closed = false

    private fun failStartup(cause: Throwable): Nothing {
        throw OcrInitException(cause).also { startupFailure = it }
    }

    internal fun engine(): OcrEngine {
        check(!closed)
        startupFailure?.let { throw it }
        active?.let { return it }
        val preferred = try {
            primary()
        } catch (_: LinkageError) {
            null // Missing JNI library or failed native class initialization.
        } catch (_: Exception) {
            null // Invalid dictionary, asset or ORT session.
        }
        val selected = preferred ?: try {
            fallback()
        } catch (failure: LinkageError) {
            failStartup(failure)
        } catch (failure: Exception) {
            failStartup(failure)
        }
        active = selected
        if (preferred == null) notifyFallback()
        return selected
    }

    override fun recognize(bitmap: Bitmap) = engine().recognize(bitmap)

    // A timed-out ML Kit task can still own the captured or scaled bitmap.
    override fun whenIdle(action: () -> Unit) = active?.whenIdle(action) ?: action()

    override fun close() {
        closed = true
        val previous = active
        active = null
        previous?.close()
    }
}

internal class OnnxMobileOcrEngine(context: Context) : OcrEngine {
    private val assets = context.applicationContext.assets
    private val pixels = PixelScratch()
    private val model = run {
        val labels = assets.open("ocr_v6_small/dict.txt").bufferedReader().use { it.readLines() }
        MobilePaddleOcr(labels) { file ->
            assets.openFd("ocr_v6_small/$file").use { fd ->
                fd.createInputStream().use { stream ->
                    stream.channel.map(FileChannel.MapMode.READ_ONLY, fd.startOffset, fd.length)
                }
            }
        }
    }

    override fun recognize(bitmap: Bitmap): List<Line> {
        val w = bitmap.width
        val h = bitmap.height
        val argb = pixels.get(w * h)
        bitmap.getPixels(argb, 0, w, 0, 0, w, h)
        return model.recognize(argb, w, h)
    }

    override fun close() {
        pixels.clear()
        model.close()
    }
}

// ORT borrows the options for the lifetime of both sessions. Roll back in
// reverse construction order even when loading the second model fails.
internal class OcrSessions<O : AutoCloseable, S : AutoCloseable>(
    private val options: O, configure: (O) -> Unit, open: (String, O) -> S
) : Closeable {
    val detector: S
    val recognizer: S

    init {
        var first: S? = null
        try {
            configure(options)
            detector = open("det.onnx", options)
            first = detector
            recognizer = open("rec.onnx", options)
        } catch (failure: Throwable) {
            releaseAll({ first?.closeNative() }, { options.closeNative() })
            throw failure
        }
    }

    private fun AutoCloseable.closeNative() {
        try { close() } catch (_: LinkageError) {
            // A missing JNI symbol must not prevent releasing the other handles.
        }
    }

    override fun close() = releaseAll(
        { recognizer.closeNative() }, { detector.closeNative() }, { options.closeNative() })
}

// All mutable buffers are local to the serial worker. Both networks share
// the same direct input and pinned output; ORT never retains a frame.
internal class MobilePaddleOcr(labels: List<String>, map: (String) -> ByteBuffer) : Closeable {
    private val env = OrtEnvironment.getEnvironment()
    private val input = OcrInput()
    private val db = DbNet()
    private val ctc = CtcDecoder(labels)
    private var source = direct(0)
    private var target = direct(0)
    private var scores = FloatArray(0)

    private val sessions = run {
        require(ctc.classes == 12939) { "v6_small dictionary mismatch" }
        OcrSessions(OrtSession.SessionOptions(), configure = { options ->
            options.setIntraOpNumThreads(4)
            options.setInterOpNumThreads(1)
            options.setDeterministicCompute(true)
            options.addConfigEntry("session.intra_op.allow_spinning", "0")
            // As on desktop CPU, avoid extended layer-norm fusion after FP16 cast insertion.
            options.setOptimizationLevel(OrtSession.SessionOptions.OptLevel.BASIC_OPT)
            options.setMemoryPatternOptimization(false)
        }) { file, options -> env.createSession(map(file), options) }
    }

    private fun direct(size: Int) =
        ByteBuffer.allocateDirect(size * Float.SIZE_BYTES).order(ByteOrder.nativeOrder()).asFloatBuffer()

    private fun infer(session: OrtSession, data: FloatArray, width: Int, height: Int,
                      outputShape: LongArray): FloatArray {
        val n = 3 * width * height
        val count = outputShape.fold(1L, Long::times).toInt()
        if (source.capacity() < n) source = direct(n)
        if (target.capacity() < count) {
            target = direct(count)
            scores = FloatArray(count)
        }
        source.clear().limit(n)
        source.put(data, 0, n).flip()
        target.clear().limit(count)
        val shape = longArrayOf(1, 3, height.toLong(), width.toLong())
        OnnxTensor.createTensor(env, source, shape).use { x ->
            OnnxTensor.createTensor(env, target, outputShape).use { y ->
                session.run(mapOf("x" to x), mapOf("fetch_name_0" to y)).close()
            }
        }
        target.rewind()
        target.get(scores, 0, count)
        return scores
    }

    fun recognize(argb: IntArray, w: Int, h: Int): List<Line> {
        val (dw, dh) = detectorSize(w, h)
        val frame = input.resize(argb, w, Box(0, 0, w, h), dw, dh)
        val map = infer(sessions.detector, frame, dw, dh, longArrayOf(1, 1, dh.toLong(), dw.toLong()))
        return db.boxes(map, dw, dh, w, h).mapNotNull { box ->
            val (width, pitch) = recognitionSize(box, h)
            val crop = input.resize(argb, w, box, width, 48, pitch, detect = false)
            val steps = pitch / 8
            val result = infer(sessions.recognizer, crop, pitch, 48, longArrayOf(1, steps.toLong(), ctc.classes.toLong()))
            ctc.decode(result, steps, box)
        }
    }

    override fun close() = sessions.close()
}
