package dev.miltkozi.madodra

import android.content.Context
import android.util.Log

// Serial worker only. Sum subtitle polarity retries and second-line reads
// into their original ticket. Neither recognized strings nor pixels enter logs.
internal class OcrStats {
    var resolved = OcrAccelerator.CPU
    var fallbackReason: String? = null
    var model = OcrChoice.ONNX_V6_SMALL
    private var requested = OcrAccelerator.CPU
    var initMs = 0L
    private var detNs = 0L
    var recNs = 0L
    private val detectors = mutableSetOf<OcrAccelerator>()

    fun beginTicket() {
        detNs = 0
        recNs = 0
        detectors.clear()
    }

    fun detection(backend: OcrAccelerator, ns: Long) {
        detectors += backend
        detNs += ns
    }

    private fun name(accelerator: OcrAccelerator) = when (accelerator) {
        OcrAccelerator.CPU -> "cpu"
        OcrAccelerator.NPU -> "npu_qnn"
        OcrAccelerator.GPU -> "gpu_qnn"
    }

    private fun status(): String {
        val backend = if (detectors.isEmpty()) name(resolved) else detectors.joinToString("+", transform = ::name)
        return "model=${model.key} requested=${requested.key} resolved=$backend"
    }

    private fun timings() = "detMs=${detNs / 1_000_000} recMs=${recNs / 1_000_000}"

    fun report(ticket: Long) {
        if (BuildConfig.DEBUG) Log.d("MadodraCapture", "ticket=$ticket ${status()} ${timings()}")
    }

    fun diagnostic() = "${status()}\ninitMs=$initMs ${timings()}" +
        fallbackReason?.let { "\nCPU 폴백 ($it)" }.orEmpty()

    internal fun beginOpen(choice: OcrChoice, accelerator: OcrAccelerator) {
        beginTicket()
        initMs = 0L
        model = choice
        requested = accelerator
        resolved = OcrAccelerator.CPU
        fallbackReason = null
    }

    fun open(context: Context, selection: OcrSelection, notify: (String) -> Unit): OcrEngine {
        val (choice, accelerator) = selection
        beginOpen(choice, accelerator)
        fun start(actual: OcrChoice): OcrEngine {
            val start = System.nanoTime()
            model = actual
            val engine = if (actual == OcrChoice.MLKIT) {
                resolved = OcrAccelerator.CPU
                MlKitJapaneseOcrEngine().also { it.stats = this }
            } else OnnxMobileOcrEngine(context, actual, accelerator, this, selection.cpuEngine, notify) {
                val cpu = if (selection.cpuEngine != actual) "Hybrid 5S · CPU" else "CPU"
                notify("${accelerator.name} 가속 미지원/실패 · $cpu 모드로 전환됨")
            }
            initMs = (System.nanoTime() - start) / 1_000_000
            if (BuildConfig.DEBUG) Log.d("MadodraCapture", "${status()} initMs=$initMs")
            return engine
        }
        return if (choice == OcrChoice.MLKIT) start(choice)
        else FallbackOcrEngine({ start(choice) }, { start(OcrChoice.MLKIT) }) {
            notify("파인튜닝 OCR 초기화 실패 · ML Kit OCR로 전환됨")
        }
    }
}
