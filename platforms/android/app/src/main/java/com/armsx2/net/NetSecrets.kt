package com.armsx2.net

import android.content.Context
import android.security.keystore.KeyGenParameterSpec
import android.security.keystore.KeyProperties
import android.util.Base64
import androidx.core.content.edit
import java.security.KeyStore
import javax.crypto.Cipher
import javax.crypto.KeyGenerator
import javax.crypto.SecretKey
import javax.crypto.spec.GCMParameterSpec

/**
 * Share passwords, encrypted at rest.
 *
 * The password never goes into the share list itself (that JSON lives in the app's ordinary
 * preferences, where anything with root or a backup can read it). Each one is sealed with AES-GCM
 * under a key that lives in the Android Keystore and cannot be exported, so the file holds only an
 * opaque blob: the key material is in the device's keystore, tied to this app.
 *
 * Decrypted values are cached for the life of the process: [get] is called for every share on
 * every query the documents provider answers (library scans, a running game's reads), and a
 * keystore decrypt there would put the keystore in that hot path for nothing. The cache holds the
 * same plaintext the [NetShare] objects already carry in memory.
 */
object NetSecrets {
    private const val PREFS = "ARMSX2.netSecrets"
    private const val PREFIX = "password."
    private const val KEYSTORE = "AndroidKeyStore"
    private const val ALIAS = "litsx2.net.secrets"
    private const val TRANSFORMATION = "AES/GCM/NoPadding"
    private const val TAG_BITS = 128

    /** id → password; a present key with a null value means "known to have none". */
    private val cache = HashMap<String, String?>()

    /**
     * Stores [password] for [id], or forgets it when it is empty. Returns false only when a
     * non-empty password could not be sealed: in that case whatever is already stored is left
     * untouched, so a failed save never erases a working password.
     */
    fun put(context: Context, id: String, password: String): Boolean {
        val prefs = prefs(context)
        if (password.isEmpty()) {
            prefs.edit { remove(PREFIX + id) }
            synchronized(cache) { cache[id] = null }
            return true
        }
        synchronized(cache) { if (cache.containsKey(id) && cache[id] == password) return true }
        val blob = runCatching { encrypt(password) }.getOrNull() ?: return false
        prefs.edit { putString(PREFIX + id, blob) }
        synchronized(cache) { cache[id] = password }
        return true
    }

    /** The stored password for [id], or null when there is none (or it can no longer be opened). */
    fun get(context: Context, id: String): String? {
        synchronized(cache) { if (cache.containsKey(id)) return cache[id] }
        val blob = prefs(context).getString(PREFIX + id, null)
        if (blob == null) {
            synchronized(cache) { cache[id] = null }
            return null
        }
        // Not cached on failure: an unreadable blob is not the same as "no password", and the
        // keystore may become usable again.
        val value = runCatching { decrypt(blob) }.getOrNull() ?: return null
        synchronized(cache) { cache[id] = value }
        return value
    }

    fun remove(context: Context, id: String) {
        prefs(context).edit { remove(PREFIX + id) }
        synchronized(cache) { cache[id] = null }
    }

    /** IV length, then IV, then ciphertext + GCM tag, all base64. */
    private fun encrypt(value: String): String {
        val cipher = Cipher.getInstance(TRANSFORMATION)
        cipher.init(Cipher.ENCRYPT_MODE, key())
        val encrypted = cipher.doFinal(value.toByteArray(Charsets.UTF_8))
        val iv = cipher.iv
        val blob = ByteArray(1 + iv.size + encrypted.size)
        blob[0] = iv.size.toByte()
        iv.copyInto(blob, 1)
        encrypted.copyInto(blob, 1 + iv.size)
        return Base64.encodeToString(blob, Base64.NO_WRAP)
    }

    private fun decrypt(blob: String): String {
        val bytes = Base64.decode(blob, Base64.NO_WRAP)
        val ivSize = bytes[0].toInt()
        val cipher = Cipher.getInstance(TRANSFORMATION)
        cipher.init(
            Cipher.DECRYPT_MODE,
            key(),
            GCMParameterSpec(TAG_BITS, bytes.copyOfRange(1, 1 + ivSize)),
        )
        return String(cipher.doFinal(bytes, 1 + ivSize, bytes.size - 1 - ivSize), Charsets.UTF_8)
    }

    @Synchronized
    private fun key(): SecretKey {
        val store = KeyStore.getInstance(KEYSTORE).apply { load(null) }
        (store.getEntry(ALIAS, null) as? KeyStore.SecretKeyEntry)?.let { return it.secretKey }
        val generator = KeyGenerator.getInstance(KeyProperties.KEY_ALGORITHM_AES, KEYSTORE)
        generator.init(
            KeyGenParameterSpec.Builder(ALIAS, KeyProperties.PURPOSE_ENCRYPT or KeyProperties.PURPOSE_DECRYPT)
                .setBlockModes(KeyProperties.BLOCK_MODE_GCM)
                .setEncryptionPaddings(KeyProperties.ENCRYPTION_PADDING_NONE)
                .setKeySize(256)
                .build(),
        )
        return generator.generateKey()
    }

    private fun prefs(context: Context) =
        context.applicationContext.getSharedPreferences(PREFS, Context.MODE_PRIVATE)
}
