package dev.miltkozi.madodra

import ai.onnxruntime.OnnxTensor
import ai.onnxruntime.OrtEnvironment
import ai.onnxruntime.OrtException
import ai.onnxruntime.OrtProvider
import ai.onnxruntime.OrtSession
import android.content.Context
import android.graphics.Bitmap
import android.util.Log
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
    override fun recognize(bitmap: Bitmap, valid: () -> Boolean) = engine().recognize(bitmap, valid)

    // A timed-out ML Kit task can still own the captured or scaled bitmap.
    override fun whenIdle(action: () -> Unit) = active?.whenIdle(action) ?: action()

    override fun close() {
        closed = true
        val previous = active
        active = null
        previous?.close()
    }
}

internal class OnnxMobileOcrEngine(
    context: Context, choice: OcrChoice = OcrChoice.ONNX_V6_SMALL,
    accelerator: OcrAccelerator = OcrAccelerator.CPU, stats: OcrStats = OcrStats(),
    notifyFallback: () -> Unit = {}
) : OcrEngine {
    private val assets = context.applicationContext.assets
    private val pixels = PixelScratch()
    private val model = run {
        val labels = assets.open(choice.asset("dict.txt")).bufferedReader().use { it.readLines() }
        MobilePaddleOcr(labels, accelerator, stats, notifyFallback, context.applicationContext) { file ->
            assets.openFd(choice.asset(file)).use { fd ->
                fd.createInputStream().use { stream ->
                    stream.channel.map(FileChannel.MapMode.READ_ONLY, fd.startOffset, fd.length)
                }
            }
        }
    }

    override fun recognize(bitmap: Bitmap) = recognize(bitmap) { true }

    override fun recognize(bitmap: Bitmap, valid: () -> Boolean): List<Line> {
        if (!valid()) return emptyList()
        val w = bitmap.width
        val h = bitmap.height
        val argb = pixels.get(w * h)
        bitmap.getPixels(argb, 0, w, 0, 0, w, h)
        return model.recognize(argb, w, h, valid = valid)
    }

    override fun close() {
        pixels.clear()
        model.close()
    }
}

// Every session borrows its own options. The same stack unwinds a partial
// construction, a failed warmup and normal shutdown in reverse order.
internal class OcrSessions<O : AutoCloseable, S : AutoCloseable>(
    private val options: () -> O,
    private val configure: (O, Boolean) -> Unit,
    private val open: (String, O) -> S
) : Closeable {
    private val owned = ArrayDeque<AutoCloseable>()
    val detector: S
    val recognizer: S
    // Portrait and cropped reads use their original aspect and resolution.
    val dynamicDetector by lazy(LazyThreadSafetyMode.NONE) { create("det.onnx", false) }

    init {
        try {
            detector = create("det.onnx", true)
            recognizer = create("rec.onnx", false)
        } catch (failure: Throwable) {
            close()
            throw failure
        }
    }

    private fun create(file: String, primaryDetector: Boolean): S {
        val owner = options()
        try {
            configure(owner, primaryDetector)
            val session = open(file, owner)
            owned.addLast(owner)
            owned.addLast(session)
            return session
        } catch (failure: Throwable) {
            owner.closeNative()
            throw failure
        }
    }

    private fun AutoCloseable.closeNative() {
        try { close() } catch (_: LinkageError) {
            // A missing JNI symbol must not prevent releasing the other handles.
        } catch (_: Exception) { /* continue unwinding */ }
    }

    override fun close() {
        while (owned.isNotEmpty()) owned.removeLast().closeNative()
    }
}

// Vendor messages can include installation paths and arbitrary input. Keep only
// diagnostic tokens from the first line, never a raw message or stack trace.
internal fun acceleratorFallbackLog(requested: OcrAccelerator, stage: String, failure: Throwable): String {
    val line = failure.message.orEmpty().lineSequence().first().take(1024)
    val tokens = Regex(
        """\b(?:unsupported_soc|provider_unavailable|backend_missing|nonfinite_output|no_qnn_nodes|""" +
            """(?:QNN|ORT)_[A-Z0-9_]+|(?i:fastrpc|cdsp|htp|opencl|dlopen|lib(?:Qnn\w+|cdsprpc|OpenCL)\.so|""" +
            """(?:error|code|status)[ :=]+(?:0x[a-f0-9]+|\d+)))\b"""
    )
    val detail = tokens.findAll(line).map { it.value }.distinct().joinToString(" ").take(120)
    return "ocr accel fallback requested=${requested.key} stage=$stage error=${failure.javaClass.simpleName}" +
        if (detail.isEmpty()) "" else ": $detail"
}

internal fun <T : Closeable> validatedSessions(
    accelerated: () -> T, warmup: (T) -> Unit, cpu: () -> T, notifyFallback: (Throwable) -> Unit
): T {
    val cause = try {
        val sessions = accelerated()
        try {
            warmup(sessions)
            return sessions
        } catch (failure: Throwable) {
            sessions.close()
            throw failure
        }
    } catch (failure: LinkageError) {
        failure
    } catch (failure: Exception) {
        failure
    }
    return cpu().also { notifyFallback(cause) }
}

// One serial owner for the warmed pair and its optional, lazily opened CPU
// detector. A failed accelerator pair is discarded even if CPU recovery fails.
internal class DetectorSessions<O : AutoCloseable, S : AutoCloseable>(
    private var pair: OcrSessions<O, S>, private var active: OcrAccelerator,
    private val cpu: () -> OcrSessions<O, S>, private val notifyFallback: () -> Unit
) : Closeable {
    private var terminal: OcrInitException? = null
    val recognizer get() = pair.recognizer
    val resolved get() = active

    private fun stop(cause: Throwable): Nothing {
        pair.close()
        throw OcrInitException(cause).also { terminal = it }
    }

    fun detect(width: Int, height: Int, run: (S, Int, Int) -> FloatArray): FloatArray {
        terminal?.let { throw it }
        val dynamic = active != OcrAccelerator.CPU && (width != QNN_WIDTH || height != QNN_HEIGHT)
        try {
            return run(if (dynamic) pair.dynamicDetector else pair.detector, width, height)
        } catch (failure: LinkageError) {
            if (active == OcrAccelerator.CPU) stop(failure)
        } catch (failure: Exception) {
            if (active == OcrAccelerator.CPU) throw failure
        }

        pair.close()
        active = OcrAccelerator.CPU
        try {
            pair = cpu()
        } catch (failure: LinkageError) {
            stop(failure)
        } catch (failure: Exception) {
            stop(failure)
        }
        notifyFallback()
        return try {
            run(pair.detector, width, height)
        } catch (failure: LinkageError) {
            stop(failure)
        } catch (failure: Exception) {
            stop(failure)
        }
    }

    override fun close() = pair.close()
}

internal fun configureCpuThreads(options: OrtSession.SessionOptions, xnnpack: Boolean): Int {
    val threads = minOf(4, Runtime.getRuntime().availableProcessors())
    options.setIntraOpNumThreads(threads)
    options.setInterOpNumThreads(1)
    // ORT fallback kernels still need the pool, but idle workers must yield to XNNPACK.
    if (xnnpack) options.addConfigEntry("session.intra_op.allow_spinning", "0")
    return threads
}

// All mutable buffers are local to the serial worker. Both networks share
// the same direct input and pinned output; ORT never retains a frame.
internal class MobilePaddleOcr(
    labels: List<String>, requested: OcrAccelerator = OcrAccelerator.CPU,
    private val stats: OcrStats = OcrStats(), notifyFallback: () -> Unit = {},
    context: Context? = null, private val map: (String) -> ByteBuffer
) : Closeable {
    private val env = OrtEnvironment.getEnvironment()
    private val input = OcrInput()
    private val db = DbNet()
    private val ctc = CtcDecoder(labels)
    private var source = direct(0)
    private var target = direct(0)
    private var scores = FloatArray(0)
    private val sessions = run {
        require(ctc.classes == 12939) { "v6_small dictionary mismatch" }
        var active = requested
        val selected = if (requested == OcrAccelerator.CPU) cpuSessions()
        else {
            val qnn = QnnDetector(context, requested)
            qnn.use {
                var stage = "init"
                validatedSessions(
                    accelerated = { openSessions(configureDetector = qnn::configure) },
                    warmup = { pair ->
                        stage = "warmup"
                        val dummy = FloatArray(3 * QNN_WIDTH * QNN_HEIGHT)
                        val result = detect(pair.detector, QNN_WIDTH, QNN_HEIGHT, dummy)
                        check(result.all { it.isFinite() }) { "nonfinite_output" }
                        check(usedQnn(java.io.File(pair.detector.endProfiling()))) { "no_qnn_nodes" }
                    },
                    cpu = { active = OcrAccelerator.CPU; cpuSessions() },
                    notifyFallback = { cause ->
                        if (BuildConfig.DEBUG && context != null)
                            Log.d("MadodraCapture", acceleratorFallbackLog(requested, stage, cause))
                        notifyFallback()
                    }
                )
            }
        }
        stats.resolved = active
        DetectorSessions(selected, active, ::cpuSessions, notifyFallback)
    }

    private fun cpuSessions(): OcrSessions<OrtSession.SessionOptions, OrtSession> {
        return try {
            openSessions()
        } catch (_: OrtException) {
            openSessions(optimized = false)
        } catch (_: LinkageError) {
            openSessions(optimized = false)
        }
    }

    private fun openSessions(optimized: Boolean = true,
                             configureDetector: ((OrtSession.SessionOptions) -> Unit)? = null) =
        OcrSessions({ OrtSession.SessionOptions() }, configure = { options, detector ->
            val accelerated = detector && configureDetector != null
            val xnnpack = !accelerated && optimized && OrtProvider.XNNPACK in OrtEnvironment.getAvailableProviders()
            val threads = configureCpuThreads(options, xnnpack)
            options.setDeterministicCompute(true)
            if (optimized) {
                // FP16 cast insertion breaks this fusion in the bundled recognizer.
                options.addConfigEntry("optimization.disable_specified_optimizers", "SimplifiedLayerNormFusion")
                options.setOptimizationLevel(OrtSession.SessionOptions.OptLevel.ALL_OPT)
            } else options.setOptimizationLevel(OrtSession.SessionOptions.OptLevel.BASIC_OPT)
            if (detector && configureDetector != null) configureDetector(options)
            else if (xnnpack)
                options.addXnnpack(mapOf("intra_op_num_threads" to threads.toString()))
        }) { file, options -> env.createSession(map(file), options) }

    private fun detect(detector: OrtSession, w: Int, h: Int, frame: FloatArray) =
        infer(detector, w, h, longArrayOf(1, 1, h.toLong(), w.toLong())) { frame }

    private fun direct(size: Int) =
        ByteBuffer.allocateDirect(size * Float.SIZE_BYTES).order(ByteOrder.nativeOrder()).asFloatBuffer()

    private fun infer(session: OrtSession, width: Int, height: Int,
                      outputShape: LongArray, inputAt: (Int) -> FloatArray): FloatArray {
        val batch = outputShape[0].toInt()
        val n = 3 * width * height * batch
        val count = outputShape.fold(1L, Long::times).toInt()
        if (source.capacity() < n) source = direct(n)
        if (target.capacity() < count) {
            target = direct(count)
            scores = FloatArray(count)
        }
        source.clear().limit(n)
        repeat(batch) { source.put(inputAt(it), 0, n / batch) }
        source.flip()
        target.clear().limit(count)
        val shape = longArrayOf(batch.toLong(), 3, height.toLong(), width.toLong())
        OnnxTensor.createTensor(env, source, shape).use { x ->
            OnnxTensor.createTensor(env, target, outputShape).use { y ->
                session.run(mapOf("x" to x), mapOf("fetch_name_0" to y)).close()
            }
        }
        target.rewind()
        target.get(scores, 0, count)
        return scores
    }

    fun recognize(argb: IntArray, w: Int, h: Int, batchLimit: Int = 3,
                  valid: () -> Boolean = { true }): List<Line> {
        require(batchLimit in 1..3)
        if (!valid()) return emptyList()
        val (dw, dh) = detectorSize(w, h)
        val frame = input.resize(argb, w, Box(0, 0, w, h), dw, dh)
        val start = System.nanoTime()
        val map = sessions.detect(dw, dh) { detector, width, height ->
            detect(detector, width, height, frame)
        }
        stats.resolved = sessions.resolved
        stats.detection(if (dw == QNN_WIDTH && dh == QNN_HEIGHT) sessions.resolved else OcrAccelerator.CPU,
            System.nanoTime() - start)
        if (!valid()) return emptyList()
        val boxes = db.boxes(map, dw, dh, w, h)
        val sizes = boxes.map { recognitionSize(it, h) }
        val lines = mutableListOf<Line>()
        var i = 0
        while (i < boxes.size) {
            if (!valid()) return emptyList()
            val pitch = sizes[i].second
            // Preserve reading order and per-line normalization. Long lines
            // run alone to bound the size of the pinned output tensor.
            var batch = 1
            if (pitch <= 256) {
                while (batch < batchLimit && i + batch < boxes.size && sizes[i + batch].second == pitch) batch++
            }
            val steps = pitch / 8
            val shape = longArrayOf(batch.toLong(), steps.toLong(), ctc.classes.toLong())
            val recStart = System.nanoTime()
            val result = infer(sessions.recognizer, pitch, 48, shape) { slot ->
                input.resize(argb, w, boxes[i + slot], sizes[i + slot].first, 48, pitch, detect = false)
            }
            stats.recNs += System.nanoTime() - recStart
            repeat(batch) { slot ->
                ctc.decode(result, steps, boxes[i + slot], start = slot * steps * ctc.classes)?.let(lines::add)
            }
            i += batch
        }
        return if (valid()) lines else emptyList()
    }

    override fun close() = sessions.close()
}
