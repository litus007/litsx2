// SPDX-FileCopyrightText: 2026 Litsx2 Contributors
// SPDX-License-Identifier: GPL-3.0+

package com.armsx2.net

import android.content.Context
import android.net.Uri
import android.os.Build
import android.util.Log
import androidx.core.content.edit
import androidx.documentfile.provider.DocumentFile
import com.armsx2.runtime.MainActivityRuntime
import java.io.File
import java.io.RandomAccessFile
import java.net.DatagramPacket
import java.net.DatagramSocket
import java.net.InetAddress
import java.net.ServerSocket
import java.net.Socket
import java.text.SimpleDateFormat
import java.util.Date
import java.util.Locale
import java.util.TimeZone
import java.util.concurrent.atomic.AtomicBoolean
import java.util.concurrent.atomic.AtomicInteger
import kotlin.concurrent.thread

/**
 * Offers this device's game folders to the other Litsx2 instances on the same Wi-Fi.
 *
 * The player already chose the folders for the library, so there is nothing else to set up: this
 * serves those same folders read-only over the WebDAV subset [WebDavClient] speaks (PROPFIND for
 * listings, ranged GET for the disc), and announces itself on UDP port [BEACON_PORT] so the other
 * device lists it under "Find games nearby" without anybody typing an address.
 *
 * The folders are the ones in [MainActivityRuntime.romsDirs]: a `content://` tree from the folder
 * picker or a plain path. Nothing outside them can be read.
 */
object GameShareServer {
    private const val TAG = "GameShare"
    private const val PREFS = "ARMSX2"
    private const val ENABLED_KEY = "netShareEnabled"
    private const val PORT_KEY = "netSharePort"

    const val DEFAULT_PORT = 8090

    /** Where the Android builds look for each other. The desktop build broadcasts the same line. */
    const val BEACON_PORT = 19076

    /** `LITSX2SHARE 1 <port> <name>`, the line both sides send and read. */
    private const val BEACON_TAG = "LITSX2SHARE 1"

    private val running = AtomicBoolean(false)
    private var server: ServerSocket? = null
    private var beacon: DatagramSocket? = null
    private var httpPort = 0

    fun isEnabled(context: Context): Boolean = prefs(context).getBoolean(ENABLED_KEY, false)

    fun port(context: Context): Int = prefs(context).getInt(PORT_KEY, DEFAULT_PORT).coerceIn(1024, 65535)

    fun setEnabled(context: Context, enabled: Boolean, port: Int = port(context)) {
        prefs(context).edit {
            putBoolean(ENABLED_KEY, enabled)
            putInt(PORT_KEY, port.coerceIn(1024, 65535))
        }
        apply(context)
    }

    /** Starts or stops the server to match the saved setting. Safe to call at any time. */
    @Synchronized
    fun apply(context: Context) {
        val app = context.applicationContext
        val wanted = isEnabled(app)
        if (!wanted) {
            stop()
            return
        }
        val wantedPort = port(app)
        if (running.get() && httpPort == wantedPort)
            return
        stop()
        start(app, wantedPort)
    }

    fun isRunning(): Boolean = running.get()

    private fun start(context: Context, port: Int) {
        val socket = try {
            ServerSocket(port)
        } catch (error: Exception) {
            Log.w(TAG, "cannot listen on $port: ${error.message}")
            return
        }
        server = socket
        httpPort = port
        running.set(true)

        thread(name = "GameShareListen", isDaemon = true) {
            while (running.get()) {
                val client = try {
                    socket.accept()
                } catch (_: Exception) {
                    continue
                }
                thread(name = "GameShareClient", isDaemon = true) {
                    try {
                        serve(context, client)
                    } catch (error: Exception) {
                        Log.w(TAG, "request failed: ${error.message}")
                    } finally {
                        runCatching { client.close() }
                    }
                }
            }
        }

        thread(name = "GameShareBeacon", isDaemon = true) {
            val udp = runCatching { DatagramSocket() }.getOrNull() ?: return@thread
            beacon = udp
            runCatching { udp.broadcast = true }
            val line = "$BEACON_TAG $port ${deviceName()}\n".toByteArray()
            val target = runCatching { InetAddress.getByName("255.255.255.255") }.getOrNull()
            while (running.get() && target != null) {
                runCatching { udp.send(DatagramPacket(line, line.size, target, BEACON_PORT)) }
                for (i in 0 until 20) {
                    if (!running.get())
                        break
                    Thread.sleep(100)
                }
            }
            runCatching { udp.close() }
            if (beacon === udp)
                beacon = null
        }
    }

    @Synchronized
    private fun stop() {
        if (!running.getAndSet(false))
            return
        runCatching { server?.close() }
        server = null
        runCatching { beacon?.close() }
        beacon = null
        httpPort = 0
    }

    private fun prefs(context: Context) =
        context.applicationContext.getSharedPreferences(PREFS, Context.MODE_PRIVATE)

    private fun deviceName(): String {
        val raw = "${Build.MANUFACTURER}_${Build.MODEL}"
        return raw.map { if (it.isLetterOrDigit() || it == '-' || it == '.') it else '_' }
            .joinToString("").ifEmpty { "Litsx2" }
    }

    // --- what is shared -------------------------------------------------------------------

    /** One folder of the library, as the root of a URL. */
    private class Root(val name: String, val tree: Uri?, val directory: File?)

    private fun roots(context: Context): List<Root> {
        val out = ArrayList<Root>()
        for (raw in MainActivityRuntime.romsDirs.value) {
            if (raw.isBlank())
                continue
            if (raw.startsWith("content:")) {
                val uri = runCatching { Uri.parse(raw) }.getOrNull() ?: continue
                val document = runCatching { DocumentFile.fromTreeUri(context, uri) }.getOrNull() ?: continue
                if (!document.isDirectory)
                    continue
                out += Root(rootName(document.name ?: "games", out), uri, null)
            } else {
                val path = raw.removePrefix("file://")
                val file = File(path)
                if (!file.isDirectory)
                    continue
                out += Root(rootName(file.name, out), null, file)
            }
        }
        return out
    }

    private fun rootName(base: String, taken: List<Root>): String {
        val clean = base.ifBlank { "games" }
        if (taken.none { it.name == clean })
            return clean
        var n = 2
        while (taken.any { it.name == "$clean ($n)" })
            n++
        return "$clean ($n)"
    }

    /** A file or folder the request asked for. */
    private class Target(val name: String, val isDirectory: Boolean, val document: DocumentFile?, val file: File?)

    private fun resolve(context: Context, path: String): Target? {
        val parts = path.split('/').filter { it.isNotEmpty() }
        if (parts.isEmpty())
            return Target("", true, null, null)
        val root = roots(context).firstOrNull { it.name == parts[0] } ?: return null
        if (parts.size == 1)
            return Target(root.name, true, null, null)

        if (root.directory != null) {
            val target = parts.drop(1).fold(root.directory) { current, part -> File(current, part) }
            // Refuse anything that walks out of the shared folder.
            val canonical = runCatching { target.canonicalFile }.getOrNull() ?: return null
            val base = runCatching { root.directory.canonicalFile }.getOrNull() ?: return null
            if (canonical != base && !canonical.path.startsWith(base.path + File.separator))
                return null
            if (!canonical.exists())
                return null
            return Target(canonical.name, canonical.isDirectory, null, canonical)
        }

        val tree = root.tree ?: return null
        var document = runCatching { DocumentFile.fromTreeUri(context, tree) }.getOrNull() ?: return null
        for (part in parts.drop(1)) {
            document = document.listFiles().firstOrNull { it.name == part } ?: return null
        }
        return Target(document.name ?: parts.last(), document.isDirectory, document, null)
    }

    private fun children(context: Context, path: String, target: Target): List<Target> {
        if (target.file != null) {
            return target.file.listFiles()?.map {
                Target(it.name, it.isDirectory, null, it)
            }.orEmpty().sortedWith(compareBy({ !it.isDirectory }, { it.name.lowercase(Locale.ROOT) }))
        }
        val document = target.document ?: return emptyList()
        return document.listFiles().map {
            Target(it.name ?: "", it.isDirectory, it, null)
        }.sortedWith(compareBy({ !it.isDirectory }, { it.name.lowercase(Locale.ROOT) }))
    }

    private fun sizeOf(target: Target): Long =
        runCatching { target.document?.length() ?: target.file?.length() ?: 0L }.getOrDefault(0L)

    private fun modifiedOf(target: Target): Long =
        runCatching { target.document?.lastModified() ?: target.file?.lastModified() ?: 0L }.getOrDefault(0L)

    /** Random access to one shared file, whichever kind of folder holds it. */
    private interface Reader : AutoCloseable {
        fun readAt(offset: Long, dest: ByteArray, destOff: Int, length: Int): Int
    }

    private fun openReader(context: Context, target: Target): Reader? {
        val file = target.file
        if (file != null) {
            val handle = runCatching { RandomAccessFile(file, "r") }.getOrNull() ?: return null
            return object : Reader {
                override fun readAt(offset: Long, dest: ByteArray, destOff: Int, length: Int): Int {
                    handle.seek(offset)
                    return handle.read(dest, destOff, length)
                }

                override fun close() = handle.close()
            }
        }
        val document = target.document ?: return null
        val descriptor = runCatching {
            context.contentResolver.openFileDescriptor(document.uri, "r")
        }.getOrNull() ?: return null
        val channel = java.io.FileInputStream(descriptor.fileDescriptor).channel
        return object : Reader {
            override fun readAt(offset: Long, dest: ByteArray, destOff: Int, length: Int): Int {
                val buffer = java.nio.ByteBuffer.wrap(dest, destOff, length)
                channel.position(offset)
                val read = channel.read(buffer)
                return if (read < 0) 0 else read
            }

            override fun close() {
                runCatching { channel.close() }
                runCatching { descriptor.close() }
            }
        }
    }

    // --- HTTP -----------------------------------------------------------------------------

    private fun serve(context: Context, socket: Socket) {
        socket.soTimeout = 15_000
        val input = socket.getInputStream()
        val output = socket.getOutputStream()

        val request = StringBuilder()
        val buffer = ByteArray(4096)
        while (!request.contains("\r\n\r\n") && request.length < 16384) {
            val read = input.read(buffer)
            if (read <= 0)
                return
            request.append(String(buffer, 0, read, Charsets.ISO_8859_1))
        }
        val lines = request.split("\r\n")
        val requestLine = lines.firstOrNull()?.split(' ') ?: return
        if (requestLine.size < 2)
            return
        val method = requestLine[0].uppercase(Locale.ROOT)
        val rawPath = requestLine[1].substringBefore('?')
        val path = java.net.URLDecoder.decode(rawPath, "UTF-8")
        val headers = lines.drop(1).mapNotNull { line ->
            val colon = line.indexOf(':')
            if (colon <= 0) null else line.substring(0, colon).trim().lowercase(Locale.ROOT) to line.substring(colon + 1).trim()
        }.toMap()
        val depth = headers["depth"] ?: "1"
        val range = headers["range"]

        when (method) {
            "OPTIONS" -> {
                writeText(
                    output,
                    "HTTP/1.1 200 OK\r\nDAV: 1\r\nAllow: OPTIONS, GET, HEAD, PROPFIND\r\n" +
                        "Content-Length: 0\r\nConnection: close\r\n\r\n",
                )
            }
            "PROPFIND" -> propfind(context, output, path, depth != "0")
            "GET", "HEAD" -> get(context, output, path, method == "HEAD", range)
            else -> writeText(
                output,
                "HTTP/1.1 405 Method Not Allowed\r\nContent-Length: 0\r\nConnection: close\r\n\r\n",
            )
        }
    }

    private fun propfind(context: Context, output: java.io.OutputStream, path: String, depthOne: Boolean) {
        val target = resolve(context, path)
        if (target == null) {
            notFound(output)
            return
        }
        val self = hrefOf(path)
        val body = StringBuilder("<?xml version=\"1.0\" encoding=\"utf-8\"?><d:multistatus xmlns:d=\"DAV:\">")
        body.append(propEntry(self, target.isDirectory, if (target.isDirectory) 0 else sizeOf(target), modifiedOf(target)))
        if (depthOne) {
            if (target.name.isEmpty()) {
                for (root in roots(context))
                    body.append(propEntry("/${encode(root.name)}/", true, 0, 0))
            } else if (target.isDirectory) {
                for (child in children(context, path, target))
                    body.append(propEntry(self + encode(child.name) + if (child.isDirectory) "/" else "",
                        child.isDirectory, if (child.isDirectory) 0 else sizeOf(child), modifiedOf(child)))
            }
        }
        body.append("</d:multistatus>")
        val text = body.toString()
        writeText(
            output,
            "HTTP/1.1 207 Multi-Status\r\nContent-Type: application/xml; charset=utf-8\r\n" +
                "Content-Length: ${text.toByteArray().size}\r\nConnection: close\r\n\r\n" + text,
        )
    }

    private fun get(
        context: Context,
        output: java.io.OutputStream,
        path: String,
        headOnly: Boolean,
        range: String?,
    ) {
        val target = resolve(context, path)
        if (target == null) {
            notFound(output)
            return
        }
        if (target.isDirectory) {
            writeText(output, "HTTP/1.1 405 Method Not Allowed\r\nContent-Length: 0\r\nConnection: close\r\n\r\n")
            return
        }
        val total = sizeOf(target)
        var first = 0L
        var last = (total - 1).coerceAtLeast(0L)
        var partial = false
        if (!range.isNullOrEmpty() && range.startsWith("bytes=")) {
            val spec = range.removePrefix("bytes=")
            val dash = spec.indexOf('-')
            if (dash < 0) {
                writeText(output, "HTTP/1.1 416 Range Not Satisfiable\r\nContent-Length: 0\r\nConnection: close\r\n\r\n")
                return
            }
            val firstText = spec.substring(0, dash).trim()
            val lastText = spec.substring(dash + 1).trim()
            if (firstText.isEmpty()) {
                val suffix = lastText.toLongOrNull() ?: 0L
                first = (total - suffix).coerceAtLeast(0L)
                last = total - 1
            } else {
                first = firstText.toLongOrNull() ?: 0L
                last = lastText.toLongOrNull()?.coerceAtMost(total - 1) ?: (total - 1)
            }
            if (first < 0 || first >= total || last < first) {
                writeText(
                    output,
                    "HTTP/1.1 416 Range Not Satisfiable\r\nContent-Range: bytes */$total\r\n" +
                        "Content-Length: 0\r\nConnection: close\r\n\r\n",
                )
                return
            }
            partial = true
        }

        val length = last - first + 1
        val header = StringBuilder(if (partial) "HTTP/1.1 206 Partial Content\r\n" else "HTTP/1.1 200 OK\r\n")
        header.append("Content-Type: application/octet-stream\r\nAccept-Ranges: bytes\r\n")
        if (partial)
            header.append("Content-Range: bytes $first-$last/$total\r\n")
        header.append("Content-Length: $length\r\nConnection: close\r\n\r\n")
        writeText(output, header.toString())
        if (headOnly)
            return

        val reader = openReader(context, target) ?: run {
            notFound(output)
            return
        }
        reader.use {
            var position = first
            val buffer = ByteArray(64 * 1024)
            while (position <= last) {
                val want = minOf(buffer.size.toLong(), last - position + 1).toInt()
                val read = reader.readAt(position, buffer, 0, want)
                if (read <= 0)
                    break
                output.write(buffer, 0, read)
                position += read
            }
            output.flush()
        }
    }

    private fun propEntry(href: String, directory: Boolean, size: Long, modified: Long): String {
        val builder = StringBuilder("<d:response><d:href>${escape(href)}</d:href><d:propstat><d:prop>")
        if (directory)
            builder.append("<d:resourcetype><d:collection/></d:resourcetype>")
        else
            builder.append("<d:resourcetype/><d:getcontentlength>$size</d:getcontentlength>")
        builder.append("<d:getlastmodified>${httpDate(modified)}</d:getlastmodified>")
        builder.append("</d:prop><d:status>HTTP/1.1 200 OK</d:status></d:propstat></d:response>")
        return builder.toString()
    }

    private fun hrefOf(path: String): String {
        val parts = path.split('/').filter { it.isNotEmpty() }
        if (parts.isEmpty())
            return "/"
        return "/" + parts.joinToString("/") { encode(it) } + "/"
    }

    private fun writeText(output: java.io.OutputStream, text: String) {
        output.write(text.toByteArray(Charsets.UTF_8))
        output.flush()
    }

    private fun notFound(output: java.io.OutputStream) {
        val body = "not found"
        writeText(
            output,
            "HTTP/1.1 404 Not Found\r\nContent-Type: text/plain; charset=utf-8\r\n" +
                "Content-Length: ${body.length}\r\nConnection: close\r\n\r\n$body",
        )
    }

    private fun encode(text: String): String = java.net.URLEncoder.encode(text, "UTF-8").replace("+", "%20")

    private fun escape(text: String): String = text
        .replace("&", "&amp;").replace("<", "&lt;").replace(">", "&gt;").replace("\"", "&quot;")

    private fun httpDate(whenMs: Long): String {
        val format = SimpleDateFormat("EEE, dd MMM yyyy HH:mm:ss 'GMT'", Locale.US)
        format.timeZone = TimeZone.getTimeZone("GMT")
        return format.format(Date(if (whenMs > 0) whenMs else System.currentTimeMillis()))
    }

    /** The folders being offered, for the settings screen. */
    fun folderNames(context: Context): List<String> = roots(context).map { it.name }
}
