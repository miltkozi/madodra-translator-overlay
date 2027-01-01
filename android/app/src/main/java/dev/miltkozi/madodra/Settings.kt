package dev.miltkozi.madodra

import android.content.Context

enum class OnDeviceAccel(val title: String) {
    AUTO("자동 (NPU 우선)"), CPU("CPU");

    companion object {
        const val PREFERENCE = "on_device.accel"
        fun fromKey(key: String?) = entries.find { it.name == key } ?: AUTO
    }
}

internal fun modelDraft(value: String): String? = value.takeIf {
    it.length <= 4096 && runCatching { it.utf8().size <= 4096 }.getOrDefault(false)
}

internal fun Configuration.validateModel() {
    require(modelDraft(model) != null)
    if (provider == Provider.OPENAI || provider == Provider.PFN_PLAMO) require(model.isNotBlank())
}

enum class OcrChoice(val key: String, val title: String) {
    ONNX_V6_SMALL("onnx_v6_small", "파인튜닝 OCR v6 Small (고정밀)"),
    ONNX_HYBRID_5S("onnx_5s", "파인튜닝 OCR Hybrid 5S (고속 · 경량 검출)"),
    MLKIT("mlkit", "ML Kit 일본어 OCR (초경량 · 호환)");

    fun asset(file: String): String {
        require(this != MLKIT)
        return if (this == ONNX_HYBRID_5S && file == "det.onnx") "ocr_5s/$file" else "ocr_v6_small/$file"
    }

    companion object {
        const val PREFERENCE = "ocr_engine"
        fun fromKey(key: String?) = entries.firstOrNull { it.key == key } ?: ONNX_V6_SMALL
    }
}

enum class OcrAccelerator(val key: String, val title: String) {
    CPU("cpu", "CPU (호환성 우선)"),
    NPU("npu", "NPU (스냅드래곤 QNN · 게임 간섭 최소)"),
    GPU("gpu", "GPU (하드웨어 가속 · 게임 프레임/발열 주의)");

    companion object {
        const val PREFERENCE = "ocr_accelerator"
        fun fromKey(key: String?) = entries.firstOrNull { it.key == key } ?: CPU
    }
}

internal data class OcrSelection(val engine: OcrChoice, val accelerator: OcrAccelerator, val automatic: Boolean) {
    val cpuEngine get() = if (automatic && accelerator == OcrAccelerator.NPU && engine == OcrChoice.ONNX_V6_SMALL)
        OcrChoice.ONNX_HYBRID_5S else engine
}

internal class PreferenceReader(
    private val recommended: OcrSelection = OcrSelection(OcrChoice.ONNX_V6_SMALL, OcrAccelerator.CPU, true),
    private val values: () -> Map<String, *>
) {
    @Volatile var damaged = false
    // A single legacy override also pins the other field to its historical default.
    val selection get(): OcrSelection {
        val snapshot = values()
        if (OcrChoice.PREFERENCE !in snapshot && OcrAccelerator.PREFERENCE !in snapshot) return recommended
        return OcrSelection(
            OcrChoice.fromKey(string(OcrChoice.PREFERENCE, "", snapshot)),
            OcrAccelerator.fromKey(string(OcrAccelerator.PREFERENCE, "", snapshot)), automatic = false)
    }
    val ocrEngine get() = selection.engine
    val ocrAccelerator get() = selection.accelerator
    fun string(name: String, fallback: String, snapshot: Map<String, *> = values()): String {
        val value = snapshot[name] ?: return fallback
        if (value is String) return value
        damaged = true
        return fallback
    }
}

class Settings private constructor(private val context: Context, snapshot: Map<String, *>?) {
    constructor(context: Context) : this(context, null)
    private val prefs = context.getSharedPreferences("translation", Context.MODE_PRIVATE)
    private val secrets = KeyStoreSecretStore(context)
    internal val recommended = defaultOcrSelection(context)
    private val reader = PreferenceReader(recommended) { snapshot ?: prefs.all }
    internal fun captureSnapshot() = Settings(context, prefs.all)
    internal val selection get() = reader.selection
    val needsRepair get() = reader.damaged
    val selected get(): Provider {
        val name = reader.string("provider", Provider.PLAMO.key)
        return Provider.entries.firstOrNull { it.key == name } ?: Provider.PLAMO.also { reader.damaged = true }
    }
    val overrides get() = reader.string("terms", "")
    val ocrEngine get() = reader.ocrEngine
    val ocrAccelerator get() = reader.ocrAccelerator
    val onDeviceAccel get() = OnDeviceAccel.fromKey(reader.string(OnDeviceAccel.PREFERENCE, "AUTO"))
    fun configuration(p: Provider = selected) = if (p == Provider.ON_DEVICE)
        Configuration(p, accel = onDeviceAccel)
    else Configuration(p,
        reader.string(p.key + ".url", p.defaultUrl),
        reader.string(p.key + ".model", p.defaultModel),
        if (p == Provider.AZURE) reader.string("region", "") else "")

    fun glossary(custom: String = overrides): ByteArray {
        val bundled = MobileCore.bundled(context)
        if (custom.isBlank()) return bundled
        require(custom.length <= 65536 && custom.lineSequence().filter { it.isNotBlank() }.all {
            val pair = it.split("=>")
            pair.size == 2 && pair.all(String::isNotBlank) && !it.trimStart().startsWith("#") && "<|" !in it
        })
        return (custom + "\n").utf8() + bundled.strictText().removePrefix("\uFEFF").utf8()
    }

    @androidx.annotation.WorkerThread
    internal fun serverState(config: Configuration): ServerState {
        if (config.provider == Provider.ON_DEVICE) return ServerState(
            config == configuration() && onDeviceSupported(context) && OnDeviceModelManager(context.filesDir).isModelReady())
        val ep = try {
            config.validateModel()
            MobileCore().use { it.validate(config) }
        } catch (_: Exception) {
            return ServerState()
        } catch (_: LinkageError) {
            return ServerState()
        }
        // The local loopback placeholder alone does not mean the user has set up a server.
        val saved = config == configuration() && (ep.needsKey || prefs.contains(config.provider.key + ".url"))
        return ServerState(saved, ep.needsKey, secrets.status(config.provider, ep.origin))
    }

    private fun advanced(terms: String, ocr: OcrSelection) = mapOf(
        "terms" to terms,
        OcrChoice.PREFERENCE to ocr.engine.key.takeUnless { ocr.automatic },
        OcrAccelerator.PREFERENCE to ocr.accelerator.key.takeUnless { ocr.automatic }
    )

    internal fun saveAdvanced(terms: String, ocr: OcrSelection) {
        MobileCore().use { it.load(glossary(terms)) }
        PreferenceFile(prefs).commit(advanced(terms, ocr))
    }

    fun save(config: Configuration, key: String, terms: String, engine: OcrChoice? = null,
             accelerator: OcrAccelerator? = null) {
        val ocr = if (engine == null && accelerator == null) selection
            else OcrSelection(engine ?: ocrEngine, accelerator ?: ocrAccelerator, automatic = false)
        saveServer(config, key, terms, ocr)
    }

    internal fun saveServer(config: Configuration, key: String, terms: String = overrides,
                            ocr: OcrSelection = selection) = MobileCore().use { core ->
        config.validateModel()
        val ep = core.validate(config)
        core.load(glossary(terms))
        val p = config.provider
        val changes = advanced(terms, ocr).toMutableMap().apply {
            put("provider", p.key)
        }
        if (p == Provider.ON_DEVICE) {
            if (!onDeviceSupported(context) || !OnDeviceModelManager(context.filesDir).isModelReady())
                throw TranslationError(Failure.OnDevice)
            changes[OnDeviceAccel.PREFERENCE] = config.accel.name
            PreferenceFile(prefs).commit(changes)
            reader.damaged = false
            return@use
        }
        changes.apply {
            put(p.key + ".url", config.url)
            put(p.key + ".model", config.model)
            if (p == Provider.AZURE) put("region", config.region)
        }
        if (key.isNotEmpty()) secrets.save(p, ep.origin, key, changes)
        else synchronized(SettingsLock) {
            when (secrets.status(p, ep.origin)) {
                StoredKey.DAMAGED -> throw TranslationError(Failure.Auth)
                StoredKey.MISSING, StoredKey.ORPHANED -> if (ep.needsKey) throw TranslationError(Failure.Auth)
                StoredKey.VALID -> Unit
            }
            PreferenceFile(prefs).commit(changes)
            secrets.cleanupInactive(p, ep.origin)
        }
        reader.damaged = false
    }

    fun forget(config: Configuration) = MobileCore().use {
        secrets.remove(config.provider, it.validate(config).origin)
    }

    fun backend(core: MobileCore, suspendSession: (Failure) -> Unit = {}): Translator = synchronized(SettingsLock) {
        val config = configuration()
        if (needsRepair) throw TranslationError(Failure.Endpoint)
        val ep = try {
            config.validateModel()
            core.validate(config)
        } catch (_: IllegalArgumentException) {
            throw TranslationError(Failure.Endpoint)
        }
        if (config.provider == Provider.ON_DEVICE) Translator(config, ep, "",
            local = OnDeviceTranslator(context.applicationContext, config.accel), suspendSession = suspendSession)
        else Translator(config, ep, secrets.read(config.provider, ep.origin), suspendSession = suspendSession)
    }
}
