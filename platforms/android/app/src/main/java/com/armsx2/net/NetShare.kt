package com.armsx2.net

import android.content.SharedPreferences
import android.content.Context
import androidx.core.content.edit
import org.json.JSONArray
import org.json.JSONObject
import java.util.UUID

/**
 * A game folder that lives on the local network instead of on the device: an SMB (SMB2/3) share or
 * a WebDAV/HTTP folder served by a PC or a NAS. The core only ever reads through a file descriptor,
 * so [NetDocumentsProvider] turns these shares into a documents tree and answers reads with
 * `openProxyFileDescriptor`, which gives the emulator the random access it needs without copying
 * the disc image first.
 */
data class NetShare(
    val id: String = UUID.randomUUID().toString(),
    val kind: Kind = Kind.SMB,
    val name: String,
    val host: String,
    /** 0 = the protocol's own default, so a server on the standard port needs nothing typed. */
    val port: Int = 0,
    /** SMB: `share/folder` (the first element is the shared resource's name). WebDAV: `/folder`. */
    val path: String = "",
    val user: String = "",
    val password: String = "",
    val https: Boolean = false,
) {
    enum class Kind { SMB, WEBDAV }

    val effectivePort: Int
        get() = if (port > 0) port else when (kind) {
            Kind.SMB -> 445
            Kind.WEBDAV -> if (https) 443 else 80
        }

    /** `smb://host:port/share/folder` or `http(s)://host:port/folder`, no trailing slash. */
    val address: String
        get() {
            val scheme = when {
                kind == Kind.SMB -> "smb"
                https -> "https"
                else -> "http"
            }
            val rest = path.trim('/').trimEnd('/')
            return "$scheme://$host:$effectivePort" + if (rest.isEmpty()) "" else "/$rest"
        }

    fun toJson(): JSONObject = JSONObject().apply {
        put("id", id)
        put("kind", kind.name)
        put("name", name)
        put("host", host)
        put("port", port)
        put("path", path)
        put("user", user)
        // The password is NOT written here: it goes to NetSecrets, sealed with a keystore key.
        put("https", https)
    }

    companion object {
        fun fromJson(json: JSONObject): NetShare? {
            val host = json.optString("host").trim()
            if (host.isEmpty())
                return null
            return NetShare(
                id = json.optString("id").ifEmpty { UUID.randomUUID().toString() },
                kind = runCatching { Kind.valueOf(json.optString("kind")) }.getOrDefault(Kind.SMB),
                name = json.optString("name").ifBlank { host },
                host = host,
                port = json.optInt("port", 0),
                path = json.optString("path"),
                user = json.optString("user"),
                // Builds before passwords were encrypted stored it in clear; kept only so the first
                // load can move it into NetSecrets and the plaintext copy can be rewritten away.
                password = json.optString("password"),
                https = json.optBoolean("https", false),
            )
        }
    }
}

/**
 * The configured shares. Stored in the app's own preferences file ("ARMSX2", the same one the rest
 * of the runtime uses) rather than through [com.armsx2.runtime.MainActivityRuntime]: the documents
 * provider is created by the system before any activity exists, and it must be able to read this
 * without depending on the runtime being initialised.
 */
object NetShares {
    private const val PREFS = "ARMSX2"
    private const val KEY = "netShares"

    fun load(context: Context): List<NetShare> {
        val raw = prefs(context).getString(KEY, null) ?: return emptyList()
        val stored = runCatching {
            val array = JSONArray(raw)
            buildList {
                repeat(array.length()) { index -> NetShare.fromJson(array.getJSONObject(index))?.let(::add) }
            }
        }.getOrDefault(emptyList())
        var legacy = false
        val shares = stored.map { share ->
            val saved = NetSecrets.get(context, share.id)
            when {
                saved != null -> share.copy(password = saved)
                share.password.isNotEmpty() -> {
                    legacy = true
                    share
                }
                else -> share
            }
        }
        // Upgrading from a build that kept the password in clear: save() writes it through
        // NetSecrets and rewrites the list without it, so the plaintext copy goes away now.
        if (legacy)
            save(context, shares)
        return shares
    }

    /**
     * Seals every password first, then writes the list. If a password cannot be sealed the list is
     * not written at all: the stored entries keep their old passwords and nothing is lost by a
     * save that failed.
     */
    fun save(context: Context, shares: List<NetShare>): Boolean {
        var sealed = true
        for (share in shares) {
            if (!NetSecrets.put(context, share.id, share.password))
                sealed = false
        }
        if (!sealed)
            return false
        val array = JSONArray()
        shares.forEach { array.put(it.toJson()) }
        prefs(context).edit { putString(KEY, array.toString()) }
        return true
    }

    fun add(context: Context, share: NetShare): Boolean =
        save(context, load(context).filterNot { it.id == share.id } + share)

    fun remove(context: Context, id: String): Boolean {
        val saved = save(context, load(context).filterNot { it.id == id })
        // Only forget the secret once the list no longer names it.
        if (saved)
            NetSecrets.remove(context, id)
        return saved
    }

    fun byId(context: Context, id: String): NetShare? = load(context).firstOrNull { it.id == id }

    private fun prefs(context: Context): SharedPreferences =
        context.applicationContext.getSharedPreferences(PREFS, Context.MODE_PRIVATE)
}
