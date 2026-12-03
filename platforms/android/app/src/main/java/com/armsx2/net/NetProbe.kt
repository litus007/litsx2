package com.armsx2.net

import java.io.IOException

/** Why a share did not answer, in the few terms the UI can turn into a sentence. */
enum class NetFailure { AUTH, DENIED, NOT_FOUND, UNREACHABLE, RANGE, UNKNOWN }

/**
 * A network error that already carries its [failure], thrown by the SMB/WebDAV clients so the UI
 * can say what went wrong ("wrong password", "the server didn't answer") instead of showing a raw
 * exception message, or nothing at all.
 */
class NetException(
    val failure: NetFailure,
    message: String,
    cause: Throwable? = null,
) : IOException(message, cause)

/** The outcome of [NetProbe.test]: the root was listed, or the reason it could not be. */
sealed interface NetProbeResult {
    data class Ok(val entries: Int) : NetProbeResult
    data class Failed(val failure: NetFailure, val detail: String?) : NetProbeResult
}

object NetProbe {
    /**
     * Opens the share and lists its root folder: one round trip proves the address, the port, the
     * credentials and that the folder exists. A fresh client is used so the test never disturbs the
     * connection the library or a running game is reading through, and it is closed afterwards.
     */
    fun test(share: NetShare): NetProbeResult {
        val client = try {
            when (share.kind) {
                NetShare.Kind.SMB -> SmbClient(share)
                NetShare.Kind.WEBDAV -> WebDavClient(share)
            }
        } catch (error: Throwable) {
            return NetProbeResult.Failed(classify(error), error.message)
        }
        return try {
            NetProbeResult.Ok(client.list("").size)
        } catch (error: Throwable) {
            NetProbeResult.Failed(classify(error), error.message)
        } finally {
            runCatching { client.close() }
        }
    }

    /** The classified reason for [error], looking through the wrappers a transport may have added. */
    fun classify(error: Throwable): NetFailure {
        var cause: Throwable? = error
        while (cause != null) {
            if (cause is NetException)
                return cause.failure
            when (cause.javaClass.simpleName) {
                "SmbAuthException", "AuthenticationException" -> return NetFailure.AUTH
                "UnknownHostException", "ConnectException", "SocketTimeoutException",
                "NoRouteToHostException", "ConnectTimeoutException" -> return NetFailure.UNREACHABLE
            }
            cause = cause.cause?.takeIf { it !== cause }
        }
        return NetFailure.UNKNOWN
    }
}

/**
 * The last failure each share hit while the library or a game was reading through it.
 *
 * The documents provider can't show anything itself — a query has to answer with a cursor — so a
 * share that stops answering looked exactly like an empty folder. Recording the reason here lets
 * the local-network screen say what actually happened when it is opened.
 */
object NetStatus {
    private val failures = HashMap<String, NetFailure>()

    fun record(shareId: String, failure: NetFailure) {
        synchronized(failures) { failures[shareId] = failure }
    }

    fun clear(shareId: String) {
        synchronized(failures) { failures.remove(shareId) }
    }

    fun failureOf(shareId: String): NetFailure? = synchronized(failures) { failures[shareId] }
}
