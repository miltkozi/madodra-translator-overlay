package dev.miltkozi.madodra

import android.annotation.SuppressLint
import android.content.Context
import android.content.SharedPreferences
import android.security.keystore.KeyGenParameterSpec
import android.security.keystore.KeyProperties
import android.util.Base64
import java.security.KeyStore
import javax.crypto.Cipher
import javax.crypto.KeyGenerator
import javax.crypto.SecretKey
import javax.crypto.spec.GCMParameterSpec

private fun slot(provider: Provider, origin: String) = provider.key + "|" + origin

// KTX edit(commit = true) discards the result. Report failed writes to the caller.
@SuppressLint("UseKtx")
private inline fun SharedPreferences.commitChecked(change: SharedPreferences.Editor.() -> Unit) {
    val editor = edit()
    editor.change()
    check(editor.commit())
}

class KeyStoreSecretStore(context: Context) {
    private val prefs = context.getSharedPreferences("credentials", Context.MODE_PRIVATE)
    private val alias = "madodra.translation.v1"

    private fun key(): SecretKey = synchronized(KeyStoreSecretStore::class.java) {
        val store = KeyStore.getInstance("AndroidKeyStore").apply { load(null) }
        store.getKey(alias, null) as? SecretKey ?: KeyGenerator.getInstance("AES", "AndroidKeyStore").run {
            init(KeyGenParameterSpec.Builder(alias, KeyProperties.PURPOSE_ENCRYPT or KeyProperties.PURPOSE_DECRYPT)
                .setKeySize(256).setBlockModes(KeyProperties.BLOCK_MODE_GCM)
                .setEncryptionPaddings(KeyProperties.ENCRYPTION_PADDING_NONE).build())
            generateKey()
        }
    }

    internal fun encrypt(provider: Provider, origin: String, value: String) =
        SecretCipher(key()).encrypt(provider, origin, value)

    internal fun decrypt(provider: Provider, origin: String, value: ByteArray) =
        SecretCipher(key()).decrypt(provider, origin, value)

    fun save(provider: Provider, origin: String, value: String) {
        val encoded = Base64.encodeToString(encrypt(provider, origin, value), Base64.NO_WRAP)
        prefs.commitChecked { putString(slot(provider, origin), encoded) }
    }
    fun read(provider: Provider, origin: String): String {
        val raw = prefs.all[slot(provider, origin)] ?: return ""
        val encoded = raw as? String ?: throw TranslationError(Failure.Auth)
        return decrypt(provider, origin, Base64.decode(encoded, Base64.NO_WRAP))
    }
    fun remove(provider: Provider, origin: String) {
        prefs.commitChecked { remove(slot(provider, origin)) }
    }

    internal fun status(provider: Provider, origin: String) = storedKeyStatus { read(provider, origin) }
}

internal enum class StoredKey { MISSING, VALID, DAMAGED }

// Only the classification may leave the worker. A broken entry still needs a delete action.
internal fun storedKeyStatus(read: () -> String): StoredKey = try {
    val value = read()
    when {
        value.isEmpty() -> StoredKey.MISSING
        value.isBlank() -> StoredKey.DAMAGED
        else -> StoredKey.VALID
    }
} catch (_: Exception) {
    StoredKey.DAMAGED
}

internal class SecretCipher(private val key: SecretKey) {
    fun encrypt(provider: Provider, origin: String, value: String): ByteArray {
        require(value.all { it.code in 33..126 } && value.length in 1..4096)
        val cipher = Cipher.getInstance("AES/GCM/NoPadding")
        cipher.init(Cipher.ENCRYPT_MODE, key)
        cipher.updateAAD(slot(provider, origin).utf8())
        check(cipher.iv.size == 12)
        return cipher.iv + cipher.doFinal(value.utf8())
    }

    fun decrypt(provider: Provider, origin: String, value: ByteArray): String {
        require(value.size > 28)
        val cipher = Cipher.getInstance("AES/GCM/NoPadding")
        cipher.init(Cipher.DECRYPT_MODE, key, GCMParameterSpec(128, value, 0, 12))
        cipher.updateAAD(slot(provider, origin).utf8())
        return cipher.doFinal(value, 12, value.size - 12).strictText()
    }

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

class Settings(private val context: Context) {
    private val prefs = context.getSharedPreferences("translation", Context.MODE_PRIVATE)
    private val secrets = KeyStoreSecretStore(context)
    internal val recommended = defaultOcrSelection(context)
    private val reader = PreferenceReader(recommended) { prefs.all }
    internal val selection get() = reader.selection
    val needsRepair get() = reader.damaged
    val selected get(): Provider {
        val name = reader.string("provider", Provider.PLAMO.key)
        return Provider.entries.firstOrNull { it.key == name } ?: Provider.PLAMO.also { reader.damaged = true }
    }
    val overrides get() = reader.string("terms", "")
    val ocrEngine get() = reader.ocrEngine
    val ocrAccelerator get() = reader.ocrAccelerator
    fun configuration(p: Provider = selected) = Configuration(p,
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
        val ep = try {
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

    private fun SharedPreferences.Editor.advanced(terms: String, ocr: OcrSelection) {
        putString("terms", terms)
        if (ocr.automatic) {
            remove(OcrChoice.PREFERENCE)
            remove(OcrAccelerator.PREFERENCE)
        } else {
            putString(OcrChoice.PREFERENCE, ocr.engine.key)
            putString(OcrAccelerator.PREFERENCE, ocr.accelerator.key)
        }
    }

    internal fun saveAdvanced(terms: String, ocr: OcrSelection) {
        MobileCore().use { it.load(glossary(terms)) }
        prefs.commitChecked { advanced(terms, ocr) }
    }

    fun save(config: Configuration, key: String, terms: String, engine: OcrChoice? = null,
             accelerator: OcrAccelerator? = null) {
        val ocr = if (engine == null && accelerator == null) selection
            else OcrSelection(engine ?: ocrEngine, accelerator ?: ocrAccelerator, automatic = false)
        saveServer(config, key, terms, ocr)
    }

    internal fun saveServer(config: Configuration, key: String, terms: String = overrides,
                            ocr: OcrSelection = selection) = MobileCore().use { core ->
        val ep = core.validate(config)
        core.load(glossary(terms))
        val p = config.provider
        if (p == Provider.OPENAI || p == Provider.PFN_PLAMO) require(config.model.isNotBlank())
        if (key.isNotEmpty()) secrets.save(p, ep.origin, key)
        else when (secrets.status(p, ep.origin)) {
            StoredKey.DAMAGED -> throw TranslationError(Failure.Auth)
            StoredKey.MISSING -> if (ep.needsKey) throw TranslationError(Failure.Auth)
            StoredKey.VALID -> Unit
        }
        prefs.commitChecked {
            putString("provider", p.key)
            putString(p.key + ".url", config.url)
            putString(p.key + ".model", config.model)
            advanced(terms, ocr)
            if (p == Provider.AZURE) putString("region", config.region)
        }
        reader.damaged = false
    }

    fun forget(config: Configuration) = MobileCore().use {
        secrets.remove(config.provider, it.validate(config).origin)
    }

    fun backend(core: MobileCore): Translator {
        val config = configuration()
        if (needsRepair) throw TranslationError(Failure.Endpoint)
        val ep = try { core.validate(config) } catch (_: IllegalArgumentException) {
            throw TranslationError(Failure.Endpoint)
        }
        return Translator(config, ep, secrets.read(config.provider, ep.origin))
    }
}
