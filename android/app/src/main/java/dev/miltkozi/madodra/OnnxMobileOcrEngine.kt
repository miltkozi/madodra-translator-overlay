package dev.miltkozi.madodra

import ai.onnxruntime.OnnxTensor
import ai.onnxruntime.OrtEnvironment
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
    cpuEngine: OcrChoice = choice,
    private val notifyShape: (String) -> Unit = {},
    notifyFallback: () -> Unit = {}
) : OcrEngine {
    private var compatibility: OcrEngine? = null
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
        return try {
            model.recognize(argb, w, h, valid = valid)
        } catch (failure: DynamicDetectorFallback) {
            // Only this input shape needs ML Kit. Leave the fixed QNN pair warm.
            val engine = compatibility ?: try {
                MlKitJapaneseOcrEngine().also { compatibility = it }
            } catch (error: Exception) { throw OcrInitException(error) }
            if (failure.first) notifyShape("${failure.width}×${failure.height} 검출 실패 · 이 크기는 ML Kit로 전환됨")
            engine.recognize(bitmap, valid)
        }
    }

    override fun whenIdle(action: () -> Unit) = compatibility?.whenIdle(action) ?: action()

    override fun close() {
        pixels.clear()
        try { model.close() } finally { compatibility?.close() }
    }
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
            if (context != null && (failure !is DynamicDetectorFallback || failure.first))
                Log.d("MadodraCapture", detectorFailureLog(activeEngine, failure))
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
            probe.merge(lines, line)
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
