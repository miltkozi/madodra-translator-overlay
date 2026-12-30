package dev.miltkozi.madodra

import android.content.Context
import android.security.keystore.KeyGenParameterSpec
import android.security.keystore.KeyProperties
import android.util.Base64
import java.security.KeyStore
import javax.crypto.Cipher
import javax.crypto.KeyGenerator
import javax.crypto.SecretKey
import javax.crypto.spec.GCMParameterSpec

private fun slot(provider: Provider, origin: String) = provider.key + "|" + origin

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
        check(prefs.edit().putString(slot(provider, origin), encoded).commit())
    }
    fun read(provider: Provider, origin: String): String {
        val raw = prefs.all[slot(provider, origin)] ?: return ""
        val encoded = raw as? String ?: throw TranslationError(Failure.Auth)
        return decrypt(provider, origin, Base64.decode(encoded, Base64.NO_WRAP))
    }
    fun remove(provider: Provider, origin: String) {
        check(prefs.edit().remove(slot(provider, origin)).commit())
    }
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
    MLKIT("mlkit", "ML Kit 일본어 OCR (기본 · 가벼움)"),
    ONNX_V6_SMALL("onnx_v6_small", "파인튜닝 모바일 OCR v6 (고정밀 · 게임 폰트 특화)");

    companion object {
        const val PREFERENCE = "ocr_engine"
        fun fromKey(key: String?) = entries.firstOrNull { it.key == key } ?: MLKIT
    }
}

internal class PreferenceReader(private val values: () -> Map<String, *>) {
    @Volatile var damaged = false
    val ocrEngine get() = OcrChoice.fromKey(string(OcrChoice.PREFERENCE, OcrChoice.MLKIT.key))
    fun string(name: String, fallback: String): String {
        val value = values()[name] ?: return fallback
        if (value is String) return value
        damaged = true
        return fallback
    }
}

class Settings(private val context: Context) {
    private val prefs = context.getSharedPreferences("translation", Context.MODE_PRIVATE)
    private val secrets = KeyStoreSecretStore(context)
    private val reader = PreferenceReader { prefs.all }
    val needsRepair get() = reader.damaged
    val selected get(): Provider {
        val name = reader.string("provider", Provider.PLAMO.key)
        return Provider.entries.firstOrNull { it.key == name } ?: Provider.PLAMO.also { reader.damaged = true }
    }
    val overrides get() = reader.string("terms", "")
    val ocrEngine get() = reader.ocrEngine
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

    fun save(config: Configuration, key: String, terms: String, engine: OcrChoice = ocrEngine) = MobileCore().use { core ->
        val ep = core.validate(config)
        core.load(glossary(terms))
        val p = config.provider
        if (p == Provider.OPENAI || p == Provider.PFN_PLAMO) require(config.model.isNotBlank())
        if (key.isNotEmpty()) secrets.save(p, ep.origin, key)
        else if (ep.needsKey && secrets.read(p, ep.origin).isEmpty()) throw TranslationError(Failure.Auth)
        val edit = prefs.edit().putString("provider", p.key).putString(p.key + ".url", config.url)
            .putString(p.key + ".model", config.model).putString("terms", terms)
            .putString(OcrChoice.PREFERENCE, engine.key)
        if (p == Provider.AZURE) edit.putString("region", config.region)
        check(edit.commit())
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
