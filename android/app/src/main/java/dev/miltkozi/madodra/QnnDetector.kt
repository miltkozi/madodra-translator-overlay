package dev.miltkozi.madodra

import ai.onnxruntime.OrtEnvironment
import ai.onnxruntime.OrtProvider
import ai.onnxruntime.OrtSession
import android.content.Context
import android.os.Build
import android.system.Os
import java.io.File
import java.io.InputStream
import java.nio.file.Files
import java.nio.file.StandardCopyOption
import java.security.MessageDigest
import org.json.JSONArray
import org.json.JSONException
import org.json.JSONTokener

internal const val QNN_WIDTH = 960
internal const val QNN_HEIGHT = 448
private const val HTP_LIBRARY = "libQnnHtp.so"

internal fun defaultOcrSelection(context: Context) = defaultOcrSelection(
    Build.SOC_MANUFACTURER, Build.HARDWARE, Build.BOARD,
    File(context.applicationInfo.nativeLibraryDir, HTP_LIBRARY).isFile
)

internal fun defaultOcrSelection(manufacturer: String, hardware: String, board: String, hasHtpLib: Boolean) =
    if (hasHtpLib && eligibleForQnn(manufacturer, hardware, board))
        OcrSelection(OcrChoice.ONNX_V6_SMALL, OcrAccelerator.NPU, automatic = true)
    else OcrSelection(OcrChoice.ONNX_HYBRID_5S, OcrAccelerator.CPU, automatic = true)

// API 31+ exposes the SoC vendor independently of the handset brand.
internal fun eligibleForQnn(manufacturer: String, hardware: String, board: String): Boolean {
    val vendor = manufacturer.trim().lowercase()
    fun qualcomm(value: String) = value == "qti" || value.contains("qualcomm") || value.contains("qcom") ||
        value.contains("snapdragon")
    if (vendor !in listOf("", "unknown", "n/a")) return qualcomm(vendor)
    val identifiers = listOf(hardware, board).map { it.trim().lowercase() }
    val other = Regex("samsung|exynos|mediatek|mtk|google|tensor|hisilicon|kirin|unisoc|spreadtrum|^(mt|gs|s5e|ums)[0-9]")
    if (identifiers.any(other::containsMatchIn)) return false
    return identifiers.any { qualcomm(it) || it.matches(Regex("(msm|sdm|sm)[0-9]+.*")) ||
        it in listOf("taro", "kalama", "pineapple", "sun", "canoe") }
}

internal fun ensureSkel(file: File, length: Long, sha256: String, open: () -> InputStream) {
    fun valid(candidate: File): Boolean {
        if (!candidate.isFile || candidate.length() != length) return false
        val digest = MessageDigest.getInstance("SHA-256")
        candidate.inputStream().use { input ->
            val buffer = ByteArray(65536)
            while (true) {
                val n = input.read(buffer)
                if (n < 0) break
                digest.update(buffer, 0, n)
            }
        }
        return digest.digest().joinToString("") { "%02x".format(it) } == sha256
    }
    if (valid(file)) return
    val temp = File.createTempFile(file.name, ".tmp", file.parentFile)
    try {
        open().use { input -> temp.outputStream().use { output -> input.copyTo(output) } }
        check(valid(temp))
        Files.move(temp.toPath(), file.toPath(), StandardCopyOption.ATOMIC_MOVE, StandardCopyOption.REPLACE_EXISTING)
    } finally {
        temp.delete()
    }
}

internal fun configureDspPaths(dir: String, get: (String) -> String?, set: (String, String) -> Unit) {
    val defaults = "/vendor/dsp/cdsp;/vendor/lib/rfsa/adsp;/system/lib/rfsa/adsp;/dsp"
    val dsp = get("DSP_LIBRARY_PATH")
    val adsp = get("ADSP_LIBRARY_PATH")
    fun prepend(key: String, old: String?, fallback: String?) {
        val paths = old?.takeIf { it.isNotBlank() } ?: fallback?.takeIf { it.isNotBlank() } ?: defaults
        val value = (listOf(dir) + paths.split(';').map { it.trim() }.filter { it.isNotEmpty() })
            .distinct().joinToString(";")
        if (value != old) set(key, value)
    }
    prepend("DSP_LIBRARY_PATH", dsp, adsp)
    prepend("ADSP_LIBRARY_PATH", adsp, dsp)
}

internal fun fixDetectorShape(options: OrtSession.SessionOptions) {
    options.setSymbolicDimensionValue("DynamicDimension.0", 1L)
    options.setSymbolicDimensionValue("DynamicDimension.1", QNN_HEIGHT.toLong())
    options.setSymbolicDimensionValue("DynamicDimension.2", QNN_WIDTH.toLong())
}

// Having the provider in ORT is insufficient. Some unsupported devices return
// a working session with every node assigned to CPU. Profile only the dummy run.
internal fun usedQnn(profile: File): Boolean {
    val text = profile.readText()
    if ('\u0000' in text) return false
    val events = try {
        val tokener = JSONTokener(text)
        val root = tokener.nextValue() as? JSONArray ?: return false
        // Android's nextClean() also skips comments. Only JSON whitespace may follow.
        while (tokener.more()) {
            val ch = tokener.next()
            if (ch == '\u0000' && !tokener.more()) break // Literal NULs were rejected above.
            if (ch != ' ' && ch != '\t' && ch != '\r' && ch != '\n') return false
        }
        root
    } catch (_: JSONException) {
        return false
    }
    for (i in 0 until events.length()) {
        val event = events.optJSONObject(i) ?: continue
        if (event.optString("cat") != "Node") continue
        val provider = event.optJSONObject("args")?.optString("provider").orEmpty()
        // Compiled partitions have names such as QNNExecutionProvider_QNN_<hash>_<id>_kernel_time.
        // An explicit assignment to another EP always wins over the node name.
        if (provider == "QNNExecutionProvider" ||
            (provider.isEmpty() && event.optString("name").startsWith("QNNExecutionProvider_"))) return true
    }
    return false
}

internal fun warmupProfile(dir: File, reported: String): File {
    check(reported.isNotBlank()) { "profile_path_empty" }
    // A relative filename belongs to the session's private profile directory.
    val file = dir.resolve(reported).canonicalFile
    check(file.parentFile == dir.canonicalFile) { "profile_path_invalid" }
    check(file.isFile) { "profile_missing" }
    check(file.length() > 0) { "profile_empty" }
    return file
}

internal class QnnDetector(private val context: Context?, private val accelerator: OcrAccelerator) : AutoCloseable {
    private var profileDir: File? = null
    fun verifyProfile(reported: String) {
        val profile = warmupProfile(checkNotNull(profileDir), reported)
        check(usedQnn(profile)) { "no_qnn_nodes" }
    }

    internal fun replaceProfileDir(cacheDir: File): File {
        // A failed ALL_OPT attempt can leave a partial profile. BASIC_OPT
        // must use a separate directory even within the same timestamp.
        close()
        return Files.createTempDirectory(cacheDir.toPath(), "ocr-").toFile().also { profileDir = it }
    }

    fun configure(options: OrtSession.SessionOptions) {
        val context = requireNotNull(context)
        check(eligibleForQnn(Build.SOC_MANUFACTURER, Build.HARDWARE, Build.BOARD)) { "unsupported_soc" }
        check(OrtProvider.QNN in OrtEnvironment.getAvailableProviders()) { "provider_unavailable" }
        val npu = accelerator == OcrAccelerator.NPU
        val backend = File(context.applicationInfo.nativeLibraryDir, if (npu) HTP_LIBRARY else "libQnnGpu.so")
        check(backend.isFile) { "backend_missing" }
        val config = mutableMapOf("backend_path" to backend.absolutePath)
        if (npu) {
            prepareHexagon(context)
            config["htp_performance_mode"] = "burst"
            config["enable_htp_fp16_precision"] = "1"
            config["htp_graph_finalization_optimization_mode"] = "1"
        }
        fixDetectorShape(options)
        options.enableProfiling(replaceProfileDir(context.cacheDir).resolve("warmup").absolutePath)
        options.addQnn(config)
    }

    // ORT appends a timestamp. Isolate simultaneous diagnostics and capture,
    // including partial profiles left behind by failed native initialization.
    override fun close() {
        val dir = profileDir ?: return
        profileDir = null
        dir.listFiles()?.forEach { it.delete() }
        dir.delete()
    }

    companion object {
        // FastRPC reads DSP binaries by name. codeCacheDir is private and
        // invalidated on app update. Atomic rename keeps partial copies invisible.
        @Synchronized private fun prepareHexagon(context: Context) {
            val dir = File(context.codeCacheDir, "hexagon")
            check(dir.isDirectory || dir.mkdirs())
            val manifest = context.assets.open("qnn/hexagon.sha256").bufferedReader().use { it.readLines() }
            check(manifest.isNotEmpty())
            for (entry in manifest) {
                val (asset, length, digest) = entry.split(' ')
                ensureSkel(File(dir, asset.removeSuffix(".bin") + ".so"), length.toLong(), digest) {
                    context.assets.open("hexagon/$asset")
                }
            }
            configureDspPaths(dir.absolutePath, Os::getenv) { key, value -> Os.setenv(key, value, true) }
        }
    }
}
