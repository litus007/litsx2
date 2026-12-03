package com.armsx2.net

import jcifs.CIFSContext
import jcifs.config.PropertyConfiguration
import jcifs.context.BaseContext
import jcifs.smb.NtStatus
import jcifs.smb.NtlmPasswordAuthenticator
import jcifs.smb.SmbAuthException
import jcifs.smb.SmbException
import jcifs.smb.SmbFile
import jcifs.smb.SmbRandomAccessFile
import java.io.IOException
import java.io.InterruptedIOException
import java.net.SocketException
import java.net.UnknownHostException
import java.util.Locale
import java.util.Properties
import kotlin.math.min

/**
 * An SMB share (Windows, macOS, NAS), SMB2/3 through jcifs-ng. SMB1 is refused on purpose: it is the
 * only version whose crypto has been broken for years, and every server that still defaults to it can
 * be switched to SMB2.
 */
class SmbClient(private val share: NetShare) : NetClient {
    private val context: CIFSContext = buildContext(share)

    private val root: String = run {
        val path = share.path.trim('/').trimEnd('/')
        "smb://${share.host}:${share.effectivePort}/" + if (path.isEmpty()) "" else "$path/"
    }

    private fun url(path: String, directory: Boolean): String {
        if (path.isEmpty())
            return root
        val encoded = path.split('/').filter { it.isNotEmpty() }.joinToString("/") { encodeSegment(it) }
        return root + encoded + if (directory) "/" else ""
    }

    override fun list(dir: String): List<NetEntry> = guarded {
        val folder = SmbFile(url(dir, directory = true), context)
        val names = folder.list() ?: return@guarded emptyList()
        val out = ArrayList<NetEntry>(names.size)
        for (raw in names) {
            val isDirectory = raw.endsWith("/")
            val name = raw.trimEnd('/')
            if (name.isEmpty() || name == "." || name == "..")
                continue
            val path = if (dir.isEmpty()) name else "$dir/$name"
            var size = 0L
            var modified = 0L
            if (!isDirectory) {
                val file = SmbFile(url(path, directory = false), context)
                size = runCatching { file.length() }.getOrDefault(0L)
                modified = runCatching { file.lastModified() }.getOrDefault(0L)
            }
            out.add(NetEntry(name = name, path = path, isDirectory = isDirectory, size = size, modified = modified))
        }
        out.sortedWith(compareBy({ !it.isDirectory }, { it.name.lowercase(Locale.ROOT) }))
    }

    override fun entry(path: String): NetEntry? = runCatching {
        if (path.isEmpty()) {
            NetEntry(name = share.name, path = "", isDirectory = true)
        } else {
            val file = SmbFile(url(path, directory = false), context)
            val isDirectory = file.isDirectory
            NetEntry(
                name = path.substringAfterLast('/'),
                path = path,
                isDirectory = isDirectory,
                size = if (isDirectory) 0L else file.length(),
                modified = runCatching { file.lastModified() }.getOrDefault(0L),
            )
        }
    }.getOrNull()

    override fun open(path: String): NetStream = guarded {
        val file = SmbFile(url(path, directory = false), context)
        val length = file.length()
        object : ChunkedStream(length) {
            private val handle = SmbRandomAccessFile(file, "r")

            override fun fetch(offset: Long, dest: ByteArray, destOff: Int, length: Int): Int {
                if (offset >= size)
                    return 0
                return guarded {
                    handle.seek(offset)
                    handle.read(dest, destOff, min(length.toLong(), size - offset).toInt())
                }
            }

            override fun close() {
                runCatching { handle.close() }
            }
        }
    }

    override fun close() {
        runCatching { context.close() }
    }

    /**
     * Runs [block], turning jcifs' exceptions into [NetException] with a reason the UI can name
     * (wrong password, folder not found, server unreachable) instead of a bare status number.
     */
    private fun <T> guarded(block: () -> T): T = try {
        block()
    } catch (error: NetException) {
        throw error
    } catch (error: SmbAuthException) {
        throw NetException(NetFailure.AUTH, share.address, error)
    } catch (error: SmbException) {
        throw NetException(failureOf(error), share.address, error)
    } catch (error: UnknownHostException) {
        throw NetException(NetFailure.UNREACHABLE, share.address, error)
    } catch (error: SocketException) {
        throw NetException(NetFailure.UNREACHABLE, share.address, error)
    } catch (error: InterruptedIOException) {
        throw NetException(NetFailure.UNREACHABLE, share.address, error)
    } catch (error: IOException) {
        throw NetException(NetFailure.UNKNOWN, share.address, error)
    }

    private fun failureOf(error: SmbException): NetFailure = when (error.ntStatus) {
        NtStatus.NT_STATUS_LOGON_FAILURE,
        NtStatus.NT_STATUS_WRONG_PASSWORD,
        NtStatus.NT_STATUS_ACCOUNT_RESTRICTION,
        -> NetFailure.AUTH
        NtStatus.NT_STATUS_ACCESS_DENIED,
        NtStatus.NT_STATUS_NETWORK_ACCESS_DENIED,
        -> NetFailure.DENIED
        NtStatus.NT_STATUS_BAD_NETWORK_NAME,
        NtStatus.NT_STATUS_OBJECT_NAME_NOT_FOUND,
        NtStatus.NT_STATUS_OBJECT_PATH_NOT_FOUND,
        NtStatus.NT_STATUS_NO_SUCH_FILE,
        -> NetFailure.NOT_FOUND
        else -> NetFailure.UNKNOWN
    }

    private fun encodeSegment(segment: String): String =
        java.net.URLEncoder.encode(segment, "UTF-8").replace("+", "%20")

    private fun buildContext(share: NetShare): CIFSContext {
        val properties = Properties().apply {
            setProperty("jcifs.smb.client.minVersion", "SMB202")
            setProperty("jcifs.smb.client.maxVersion", "SMB311")
            setProperty("jcifs.smb.client.responseTimeout", "20000")
            setProperty("jcifs.smb.client.soTimeout", "40000")
            // Keep folder attributes for a moment: listing a share asks each child for its size, and a
            // library scan walks the same folders twice in quick succession.
            setProperty("jcifs.smb.client.attrExpirationPeriod", "10000")
        }
        val base = BaseContext(PropertyConfiguration(properties))
        if (share.user.isEmpty())
            return base
        val separator = share.user.indexOf('\\')
        val domain = if (separator > 0) share.user.substring(0, separator) else ""
        val user = if (separator > 0) share.user.substring(separator + 1) else share.user
        return base.withCredentials(NtlmPasswordAuthenticator(domain, user, share.password))
    }
}
