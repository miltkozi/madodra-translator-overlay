package dev.miltkozi.madodra

import ai.onnxruntime.OrtException
import ai.onnxruntime.OrtSession
import java.io.Closeable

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
internal fun FloatArray.checkDetectorOutput(width: Int, height: Int) {
    for (i in 0 until minOf(size, width * height)) {
        check(this[i].isFinite()) { "nonfinite_output" }
    }
}

internal class DynamicDetectorFallback(val width: Int, val height: Int, val first: Boolean) :
    IllegalStateException("Dynamic detector unavailable for this shape")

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

    private data class Cooldown(val until: Long, val failures: Int)
    private val cooldowns = linkedMapOf<Pair<Int, Int>, Cooldown>()
    // Switched shapes stay on ML Kit for this session, even after cooldown eviction.
    private val switched = mutableSetOf<Pair<Int, Int>>()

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
                val failures = (prior?.failures ?: 0) + 1
                if (failures >= 3) {
                    cooldowns.remove(shape)
                    switched.add(shape)
                    throw DynamicDetectorFallback(w, h, true)
                }
                val delay = 2000L * failures
                if (prior == null && cooldowns.size >= 32) cooldowns.remove(cooldowns.keys.first())
                cooldowns[shape] = Cooldown(nowMs() + delay, failures)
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
        // A later fixed-shape QNN failure may have replaced the entire pair.
        if ((width to height) in switched) throw DynamicDetectorFallback(width, height, false)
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
