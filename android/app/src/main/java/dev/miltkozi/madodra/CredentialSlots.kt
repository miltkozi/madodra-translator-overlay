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

// SharedPreferences mutates its memory map even when commit() returns false.
// Serialize writers across activities and the service, restoring touched fields
// before a later unrelated commit can persist a failed pointer change.
internal object SettingsLock

internal class PreferenceFile(
    val values: () -> Map<String, *>,
    private val write: (Map<String, *>) -> Boolean
) {
    @SuppressLint("UseKtx")
    constructor(prefs: SharedPreferences) : this({ prefs.all }, { patch ->
        val editor = prefs.edit()
        for ((name, value) in patch) when (value) {
            null -> editor.remove(name)
            is String -> editor.putString(name, value)
            is Int -> editor.putInt(name, value)
            is Long -> editor.putLong(name, value)
            is Float -> editor.putFloat(name, value)
            is Boolean -> editor.putBoolean(name, value)
            is Set<*> -> editor.putStringSet(name, value.filterIsInstance<String>().toSet())
            else -> error("Invalid preference type")
        }
        editor.commit()
    })

    fun commit(patch: Map<String, String?>) = synchronized(SettingsLock) {
        val before = values()
        try {
            check(write(patch))
        } catch (error: Exception) {
            // Even a second disk failure restores the in-process map.
            runCatching { write(patch.keys.associateWith { before[it] }) }
            throw error
        }
    }
}

internal class CredentialSlots(private val data: PreferenceFile, private val settings: PreferenceFile) {
    private fun pointer(base: String) = "active|$base"
    private fun deleted(base: String) = "deleted|$base"
    private fun active(base: String): String? = when (settings.values()[pointer(base)]) {
        // A missing pointer normally selects the v8.2–v9.0 legacy entry.
        null -> base.takeUnless { settings.values()[deleted(base)] == "1" }
        "1" -> "1|$base"
        "2" -> "2|$base"
        else -> throw TranslationError(Failure.Auth)
    }

    fun read(base: String): String? = synchronized(SettingsLock) {
        val selected = active(base) ?: return null
        val raw = data.values()[selected] ?: return null
        raw as? String ?: throw TranslationError(Failure.Auth)
    }

    private fun entries(base: String) = listOf(base, "1|$base", "2|$base")

    fun status(base: String, decrypt: (String) -> String): StoredKey = synchronized(SettingsLock) {
        val key = storedKeyStatus { read(base)?.let(decrypt).orEmpty() }
        if (key != StoredKey.MISSING) return key
        // Leftovers allow another deletion, never another authentication attempt.
        val stored = data.values()
        if (entries(base).any { it in stored }) StoredKey.ORPHANED else StoredKey.MISSING
    }

    fun cleanupInactive(base: String) = synchronized(SettingsLock) {
        val selected = active(base)
        val stored = data.values()
        val obsolete = entries(base).filter { it != selected && it in stored }
        // A successful save stays committed even if cleanup needs a later retry.
        if (obsolete.isNotEmpty()) try { data.commit(obsolete.associateWith { null }) } catch (_: Exception) { }
    }

    fun replace(base: String, encrypted: String, config: Map<String, String?>) = synchronized(SettingsLock) {
        val next = if (active(base) == "1|$base") "2" else "1"
        data.commit(mapOf("$next|$base" to encrypted))
        settings.commit(config + mapOf(pointer(base) to next, deleted(base) to null))
        cleanupInactive(base)
    }

    fun remove(base: String) = synchronized(SettingsLock) {
        // Hide any legacy ciphertext atomically with deselection. A crash before
        // cleanup must never revive it. The next save clears the marker.
        val marker = if (base in data.values()) "1" else null
        settings.commit(mapOf(pointer(base) to null, deleted(base) to marker))
        data.commit(entries(base).associateWith { null })
    }
}

class KeyStoreSecretStore(context: Context) {
    private val slots = CredentialSlots(
        PreferenceFile(context.getSharedPreferences("credentials", Context.MODE_PRIVATE)),
        PreferenceFile(context.getSharedPreferences("translation", Context.MODE_PRIVATE)))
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

    fun save(provider: Provider, origin: String, value: String, config: Map<String, String?> = emptyMap()) {
        val encoded = Base64.encodeToString(encrypt(provider, origin, value), Base64.NO_WRAP)
        slots.replace(slot(provider, origin), encoded, config)
    }

    private fun decode(provider: Provider, origin: String, encoded: String) =
        decrypt(provider, origin, Base64.decode(encoded, Base64.NO_WRAP))

    fun read(provider: Provider, origin: String): String =
        slots.read(slot(provider, origin))?.let { decode(provider, origin, it) }.orEmpty()

    internal fun cleanupInactive(provider: Provider, origin: String) = slots.cleanupInactive(slot(provider, origin))

    fun remove(provider: Provider, origin: String) = slots.remove(slot(provider, origin))

    internal fun status(provider: Provider, origin: String) =
        slots.status(slot(provider, origin)) { decode(provider, origin, it) }
}

internal enum class StoredKey { MISSING, VALID, DAMAGED, ORPHANED }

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
