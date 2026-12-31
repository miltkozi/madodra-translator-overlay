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
import java.io.IOException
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
    cpuEngine: OcrChoice = choice,
    notifyFallback: () -> Unit = {}
) : OcrEngine {
    private val assets = context.applicationContext.assets
    private val pixels = PixelScratch()
    private val model = run {
        val labels = assets.open(choice.asset("dict.txt")).bufferedReader().use { it.readLines() }
        MobilePaddleOcr(labels, accelerator, stats, notifyFallback, context.applicationContext, choice, cpuEngine) { asset ->
            assets.openFd(asset).use { fd ->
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

internal enum class OcrTier(val optimized: Boolean, val xnnpack: Boolean = false, val qnn: Boolean = false) {
    QNN_ALL(true, qnn = true), QNN_BASIC(false, qnn = true),
    XNNPACK_ALL(true, xnnpack = true), XNNPACK_BASIC(false, xnnpack = true),
    CPU_ALL(true), CPU_BASIC(false);

    companion object {
        val accelerated = listOf(QNN_ALL, QNN_BASIC)
        fun cpu(xnnpack: Boolean) = if (xnnpack) listOf(XNNPACK_ALL, XNNPACK_BASIC, CPU_BASIC)
            else listOf(CPU_ALL, CPU_BASIC)
    }
}

// Every session borrows its own options. The same stack unwinds a partial
// construction, a failed warmup and normal shutdown in reverse order.
internal class OcrSessions<O : AutoCloseable, S : AutoCloseable>(
    private val options: () -> O,
    private val configure: (O, OcrTier) -> Unit,
    cpuTiers: List<OcrTier> = listOf(OcrTier.CPU_BASIC),
    detectorTiers: List<OcrTier>? = null,
    private val onFailure: (String, OcrTier, Throwable) -> Unit = { _, _, _ -> },
    private val open: (String, O) -> S
) : Closeable {
    private val owned = ArrayDeque<AutoCloseable>()
    val detector: S
    val recognizer: S
    private val dynamicTiers = cpuTiers
    private var dynamic: S? = null
    val dynamicDetector: S
        get() = dynamic ?: create("det.onnx", dynamicTiers).also { dynamic = it }

    // The dynamic detector is the only optional allocation and always
    // owns the last two handles (session and its options) on this stack.
    fun discardDynamic() {
        if (dynamic == null) return
        dynamic = null
        owned.removeLast().closeNative()
        owned.removeLast().closeNative()
    }

    init {
        try {
            detector = create("det.onnx", detectorTiers ?: cpuTiers)
            recognizer = create("rec.onnx", cpuTiers)
        } catch (failure: Throwable) {
            close()
            throw failure
        }
    }

    // An unsupported kernel or missing XNNPACK symbol only invalidates this
    // attempt. Keep the successfully compiled detector alive during rec retries.
    private fun create(file: String, tiers: List<OcrTier>): S {
        val stage = if (file == "det.onnx") "init_det" else "init_rec"
        for ((index, tier) in tiers.withIndex()) {
            try {
                return attempt(file, tier)
            } catch (failure: Throwable) {
                if (failure !is Exception && failure !is LinkageError) throw failure
                onFailure(stage, tier, failure)
                val retry = failure is OrtException || (!tier.qnn && failure is LinkageError)
                if (!retry || index == tiers.lastIndex) throw failure
            }
        }
        error("Missing OCR session configuration")
    }

    private fun attempt(file: String, tier: OcrTier): S {
        val owner = options()
        try {
            configure(owner, tier)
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

private const val SAFE_LIBRARY = """lib(?:Qnn(?:Htp|Gpu|System|HtpPrepare)|cdsprpc|OpenCL)\.so"""

// Spaces are legal in paths. Discard the entire tail from the first path,
// except for an exact known library basename and optional loader error code.
private fun stripDiagnosticPath(line: String): String {
    val path = Regex("""[^\s"'()]*[\\/].*""").find(line) ?: return line
    val basename = path.value.substringAfterLast('/').substringAfterLast('\\')
    val library = Regex("""$SAFE_LIBRARY(?: error (?:0x[a-fA-F0-9]{1,8}|\d{1,6}))?""")
    return line.take(path.range.first) + if (library.matches(basename)) basename else ""
}

// Vendor messages can include installation paths and arbitrary input. Keep only
// diagnostic tokens from the first line, never a raw message or stack trace.
private fun safeOrtDetail(failure: Throwable): String {
    // Even the words before a separator can be part of a relative filename.
    if (failure is IOException) return ""
    val line = failure.message.orEmpty().lineSequence().first().take(1024)
        .substringBefore(" node with name ").substringBefore(" Name:")
        .replace(Regex("""node:'[^']*'"""), "")
    val tokens = Regex(
        """\b(?:unsupported_soc|provider_unavailable|backend_missing|nonfinite_output|no_qnn_nodes|""" +
            """profile_path_empty|profile_path_invalid|profile_missing|profile_empty|endProfiling|""" +
            """FileNotFoundException|IllegalStateException|OrtException|INVALID_ARGUMENT|NOT_IMPLEMENTED|""" +
            """FAIL|RUNTIME_EXCEPTION|EP_FAIL|QNN|QNNExecutionProvider|XnnpackExecutionProvider|CPUExecutionProvider|""" +
            """LayerNormalization|SimplifiedLayerNormalization|SkipLayerNormalization|FusedConv|NhwcFusedConv|""" +
            """FastGelu|Gelu|Conv|MatMul|Gemm|Resize|Cast|Softmax|Clip|Transpose|Unsqueeze|Concat|ReduceMean|""" +
            """(?i:could|implementation|kernel|opset|version|float16|MLFloat16|deterministic|xnnpack|nchwc|""" +
            """shape|output|input|fastrpc|cdsp|htp|opencl|dlopen|$SAFE_LIBRARY|""" +
            """(?:error|code|status)[ :=]+(?:0x[a-f0-9]{1,8}|\d{1,6})))\b"""
    )
    val code = (failure as? OrtException)?.code?.name
    return (listOfNotNull(code) + tokens.findAll(stripDiagnosticPath(line)).map { it.value })
        .distinct().joinToString(" ").take(160)
}

internal fun detectorFailureLog(choice: OcrChoice, failure: Exception): String {
    val cause = when (failure) {
        is OcrInitException, is DynamicDetectorCooldown -> failure.cause ?: failure
        else -> failure
    }
    return "ocr detector failed choice=${choice.key} stage=runtime error=${cause.javaClass.simpleName} ${safeOrtDetail(cause)}"
}

internal fun OcrStats.acceleratorFallbackLog(requested: OcrAccelerator, stage: String, failure: Throwable): String {
    val detail = safeOrtDetail(failure)
    val type = failure.javaClass.simpleName
    fallbackReason = "$stage: ${detail.ifEmpty { type }}"
    return "ocr accel fallback requested=${requested.key} stage=$stage error=$type" +
        if (detail.isEmpty()) "" else ": $detail"
}

// Record the original failure before attempting CPU initialization. Ownership
// transfers to the caller only after the user notification succeeds.
private fun <T : Closeable> recoverCpu(
    cause: Throwable, cpu: () -> T, recordFailure: (Throwable) -> Unit, notifyFallback: (Throwable) -> Unit
): T {
    recordFailure(cause)
    val replacement = cpu()
    try {
        notifyFallback(cause)
        return replacement
    } catch (failure: Throwable) {
        replacement.close()
        throw failure
    }
}

internal fun <T : Closeable> validatedSessions(
    accelerated: () -> T, warmup: (T) -> Unit, cpu: () -> T, notifyFallback: (Throwable) -> Unit,
    recordFailure: (Throwable) -> Unit = {}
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
    return recoverCpu(cause, cpu, recordFailure, notifyFallback)
}

// The detector and recognizer reuse a grow-only scores array. Only this
// detector map's prefix belongs to the current inference.
private fun FloatArray.checkDetectorOutput(width: Int, height: Int) {
    for (i in 0 until minOf(size, width * height)) {
        check(this[i].isFinite()) { "nonfinite_output" }
    }
}

internal class DynamicDetectorCooldown(val delayMs: Long, cause: Throwable? = null) :
    IllegalStateException("Dynamic CPU detector cooling down", cause)

// One serial owner for the warmed pair and its optional, lazily opened CPU
// detector. A failed accelerator pair is discarded even if CPU recovery fails.
internal class DetectorSessions<O : AutoCloseable, S : AutoCloseable>(
    private var pair: OcrSessions<O, S>, private var active: OcrAccelerator,
    private val cpu: () -> OcrSessions<O, S>, private val notifyFallback: (Throwable) -> Unit,
    private val recordFailure: (Throwable) -> Unit = {},
    private val nowMs: () -> Long = { System.nanoTime() / 1_000_000 }
) : Closeable {
    private var terminal: OcrInitException? = null
    val recognizer get() = pair.recognizer
    val resolved get() = active

    private data class Cooldown(val until: Long, val delay: Long)
    private val cooldowns = linkedMapOf<Pair<Int, Int>, Cooldown>()

    private fun detectDynamic(w: Int, h: Int, run: (S, Int, Int) -> FloatArray): FloatArray {
        val shape = w to h
        val prior = cooldowns[shape]
        val now = nowMs()
        if (prior != null && now < prior.until) throw DynamicDetectorCooldown(prior.until - now)
        for (attempt in 0..1) {
            val output = try {
                run(pair.dynamicDetector, w, h).also { it.checkDetectorOutput(w, h) }
            } catch (failure: Throwable) {
                if (failure !is Exception && failure !is LinkageError) throw failure
                if (failure is java.util.concurrent.CancellationException) throw failure
                pair.discardDynamic()
                if (attempt == 0) continue
                val delay = minOf(30_000L, (prior?.delay ?: 1000L) * 2)
                if (prior == null && cooldowns.size >= 32) cooldowns.remove(cooldowns.keys.first())
                cooldowns[shape] = Cooldown(nowMs() + delay, delay)
                throw DynamicDetectorCooldown(delay, failure)
            }
            cooldowns.remove(shape)
            return output
        }
        error("No detector attempt")
    }

    private fun stop(cause: Throwable): Nothing {
        pair.close()
        throw OcrInitException(cause).also { terminal = it }
    }

    fun recognize(run: (S) -> FloatArray): FloatArray {
        terminal?.let { throw it }
        return try {
            run(pair.recognizer)
        } catch (failure: LinkageError) {
            stop(failure)
        }
    }

    fun detect(width: Int, height: Int, run: (S, Int, Int) -> FloatArray): FloatArray {
        terminal?.let { throw it }
        val dynamic = active != OcrAccelerator.CPU && (width != QNN_WIDTH || height != QNN_HEIGHT)
        // A nonstandard crop runs on a separate lazy CPU detector. Report a
        // failed frame without destroying the warmed fixed-shape accelerator.
        if (dynamic) return detectDynamic(width, height, run)
        val output = try {
            run(pair.detector, width, height).also {
                if (active != OcrAccelerator.CPU) it.checkDetectorOutput(width, height)
            }
        } catch (failure: LinkageError) {
            if (active == OcrAccelerator.CPU) stop(failure)
            return retryCpu(failure, width, height, run)
        } catch (failure: Exception) {
            if (active == OcrAccelerator.CPU) throw failure
            return retryCpu(failure, width, height, run)
        }
        if (active == OcrAccelerator.CPU) output.checkDetectorOutput(width, height)
        return output
    }

    private fun retryCpu(cause: Throwable, width: Int, height: Int, run: (S, Int, Int) -> FloatArray): FloatArray {
        pair.close()
        active = OcrAccelerator.CPU
        try {
            pair = recoverCpu(cause, cpu, recordFailure, notifyFallback)
        } catch (failure: LinkageError) {
            stop(failure)
        } catch (failure: Exception) {
            stop(failure)
        }
        val retry = try {
            run(pair.detector, width, height)
        } catch (failure: LinkageError) {
            stop(failure)
        } catch (failure: Exception) {
            stop(failure)
        }
        retry.checkDetectorOutput(width, height)
        return retry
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
    private val context: Context? = null, choice: OcrChoice = OcrChoice.ONNX_V6_SMALL,
    private val cpuEngine: OcrChoice = choice,
    private val map: (String) -> ByteBuffer
) : Closeable {
    private var activeEngine = choice
    private val env = OrtEnvironment.getEnvironment()
    private val input = OcrInput()
    private val db = DbNet()
    private val ctc = CtcDecoder(labels)
    private var source = direct(0)
    private var target = direct(0)
    private var scores = FloatArray(0)
    private val sessions = run {
        require(ctc.classes == 12939) { "v6_small dictionary mismatch" }
        fun record(stage: String, cause: Throwable) {
            val diagnostic = stats.acceleratorFallbackLog(requested, stage, cause)
            if (context != null) Log.d("MadodraCapture", diagnostic)
        }
        var active = requested
        val selected = if (requested == OcrAccelerator.CPU) cpuSessions()
        else {
            val qnn = QnnDetector(context, requested)
            qnn.use {
                var stage = "init_det"
                validatedSessions(
                    accelerated = { openSessions(qnn) { stage = it } },
                    warmup = { pair ->
                        stage = "warmup"
                        val dummy = FloatArray(3 * QNN_WIDTH * QNN_HEIGHT)
                        detect(pair.detector, QNN_WIDTH, QNN_HEIGHT, dummy).checkDetectorOutput(QNN_WIDTH, QNN_HEIGHT)
                        stage = "endProfiling"
                        val reported = pair.detector.endProfiling()
                        stage = "profile"
                        qnn.verifyProfile(reported)
                    },
                    cpu = { active = OcrAccelerator.CPU; cpuSessions() },
                    notifyFallback = { notifyFallback() },
                    recordFailure = { record(stage, it) }
                )
            }
        }
        stats.resolved = active
        DetectorSessions(selected, active, ::cpuSessions, { notifyFallback() },
            recordFailure = { record("runtime", it) })
    }

    // Both ONNX variants share the dictionary and recognizer. Change the detector
    // only on full CPU recovery, never for a dynamic crop of a healthy QNN pair.
    private fun cpuSessions(): OcrSessions<OrtSession.SessionOptions, OrtSession> {
        activeEngine = cpuEngine
        stats.model = activeEngine
        return openSessions()
    }

    private fun openSessions(qnn: QnnDetector? = null, failedStage: (String) -> Unit = {}):
        OcrSessions<OrtSession.SessionOptions, OrtSession> {
        val cpu = OcrTier.cpu(OrtProvider.XNNPACK in OrtEnvironment.getAvailableProviders())
        return OcrSessions({ OrtSession.SessionOptions() }, configure = { options, tier ->
            val threads = configureCpuThreads(options, tier.xnnpack)
            // ORT 1.24.3 sets a session flag here, independently of provider registration.
            options.setDeterministicCompute(true)
            if (tier.optimized) {
                // FP16 cast insertion breaks this fusion in the bundled recognizer.
                options.addConfigEntry("optimization.disable_specified_optimizers", "SimplifiedLayerNormFusion")
                options.setOptimizationLevel(OrtSession.SessionOptions.OptLevel.ALL_OPT)
            } else options.setOptimizationLevel(OrtSession.SessionOptions.OptLevel.BASIC_OPT)
            if (tier.qnn) requireNotNull(qnn).configure(options)
            if (tier.xnnpack) options.addXnnpack(mapOf("intra_op_num_threads" to threads.toString()))
        }, cpuTiers = cpu, detectorTiers = if (qnn == null) null else OcrTier.accelerated,
            onFailure = { stage, tier, failure ->
                failedStage(stage)
                if (context != null) Log.d("MadodraCapture",
                    "ocr session failed stage=$stage tier=$tier error=${failure.javaClass.simpleName} ${safeOrtDetail(failure)}")
            }) { file, options -> env.createSession(map(activeEngine.asset(file)), options) }
    }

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
        val map = try {
            sessions.detect(dw, dh) { detector, width, height ->
                detect(detector, width, height, frame)
            }
        } catch (failure: Exception) {
            if (context != null) Log.d("MadodraCapture", detectorFailureLog(activeEngine, failure))
            throw failure
        }
        stats.resolved = sessions.resolved
        stats.detection(if (dw == QNN_WIDTH && dh == QNN_HEIGHT) sessions.resolved else OcrAccelerator.CPU,
            System.nanoTime() - start)
        if (!valid()) return emptyList()
        val boxes = db.boxes(map, dw, dh, w, h)
        val lines = recognizeBoxes(argb, w, h, boxes, batchLimit, valid).toMutableList()
        if (!valid()) return emptyList()
        val probes = homeProbes(lines, w, h)
        if (probes.isEmpty()) return lines
        val recovered = optionalOcr {
            recognizeBoxes(argb, w, h, probes.map { it.box }, batchLimit, valid)
        } ?: return if (valid()) lines else emptyList()
        for (line in recovered) {
            val probe = probes.firstOrNull { it.box.x == line.x && it.box.y == line.y } ?: continue
            val accepted = probe.accept(line) ?: continue
            val box = probe.box
            lines.removeAll { it.x + it.width / 2 in box.x until box.right &&
                it.y + it.height / 2 in box.y until box.bottom }
            lines.add(accepted)
        }
        return if (valid()) lines.sortedWith(compareBy<Line> { it.y }.thenBy { it.x }) else emptyList()
    }

    private fun recognizeBoxes(argb: IntArray, w: Int, h: Int, boxes: List<Box>, batchLimit: Int,
                               valid: () -> Boolean): List<Line> {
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
            val result = sessions.recognize { recognizer ->
                infer(recognizer, pitch, 48, shape) { slot ->
                    input.resize(argb, w, boxes[i + slot], sizes[i + slot].first, 48, pitch, detect = false)
                }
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
