package dev.miltkozi.madodra

import ai.onnxruntime.OrtException
import java.io.IOException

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
internal fun safeOrtDetail(failure: Throwable): String {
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
