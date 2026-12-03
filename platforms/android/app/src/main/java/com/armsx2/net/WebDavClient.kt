package com.armsx2.net

import android.net.Uri
import android.util.Xml
import okhttp3.Credentials
import okhttp3.HttpUrl
import okhttp3.HttpUrl.Companion.toHttpUrlOrNull
import okhttp3.MediaType.Companion.toMediaType
import okhttp3.OkHttpClient
import okhttp3.Request
import okhttp3.Response
import okhttp3.RequestBody.Companion.toRequestBody
import org.xmlpull.v1.XmlPullParser
import java.io.IOException
import java.io.InputStream
import java.text.SimpleDateFormat
import java.util.Locale
import java.util.TimeZone
import java.util.concurrent.TimeUnit
import kotlin.math.min

/**
 * A WebDAV (or plain HTTP) folder: PROPFIND lists a directory and a ranged GET reads it, so any
 * server that speaks RFC 4918 — or an nginx/Apache export — works without extra software. Ranged
 * reads are required: the emulator seeks around the image, so a server that ignores `Range` is
 * reported as unsupported instead of silently reading the wrong bytes.
 */
class WebDavClient(private val share: NetShare) : NetClient {
    private val base: HttpUrl = run {
        val scheme = if (share.https) "https" else "http"
        val folder = share.path.trim('/').let { if (it.isEmpty()) "" else "$it/" }
        "$scheme://${share.host}:${share.effectivePort}/$folder".toHttpUrlOrNull()
            ?: throw NetException(NetFailure.UNKNOWN, "invalid network address: ${share.address}")
    }

    private fun authorization(): String? =
        if (share.user.isEmpty()) null else Credentials.basic(share.user, share.password)

    private fun url(path: String, directory: Boolean): HttpUrl {
        val builder = base.newBuilder()
        if (path.isNotEmpty())
            builder.addPathSegments(path)
        val url = builder.build()
        // Collections must end in '/', otherwise servers answer with a redirect and hrefs that are
        // relative to the parent instead of to the folder.
        return if (directory && !url.encodedPath.endsWith("/"))
            url.newBuilder().addPathSegment("").build()
        else
            url
    }

    override fun list(dir: String): List<NetEntry> {
        val url = url(dir, directory = true)
        val properties = propfind(url, "1")
        val self = url.encodedPath.trimEnd('/')
        val out = ArrayList<NetEntry>(properties.size)
        for (property in properties) {
            val href = base.resolve(property.href) ?: continue
            if (href.encodedPath.trimEnd('/') == self)
                continue
            val relative = relativePath(href).trimEnd('/')
            if (relative.isEmpty())
                continue
            val name = Uri.decode(relative.substringAfterLast('/'))
            if (name.isEmpty())
                continue
            out.add(
                NetEntry(
                    name = name,
                    path = relative,
                    isDirectory = property.isDirectory,
                    size = property.size,
                    modified = property.modified,
                ),
            )
        }
        return out.sortedWith(compareBy({ !it.isDirectory }, { it.name.lowercase(Locale.ROOT) }))
    }

    override fun entry(path: String): NetEntry? {
        if (path.isEmpty())
            return NetEntry(name = share.name, path = "", isDirectory = true)
        val property = propfind(url(path, directory = false), "0").firstOrNull() ?: return null
        return NetEntry(
            name = Uri.decode(path.substringAfterLast('/')),
            path = path,
            isDirectory = property.isDirectory,
            size = property.size,
            modified = property.modified,
        )
    }

    override fun open(path: String): NetStream {
        val info = entry(path)
            ?: throw NetException(NetFailure.NOT_FOUND, "not found: ${share.address}/$path")
        if (info.isDirectory)
            throw NetException(NetFailure.UNKNOWN, "is a folder: $path")
        val url = url(path, directory = false)
        return object : ChunkedStream(info.size) {
            override fun fetch(offset: Long, dest: ByteArray, destOff: Int, length: Int): Int {
                if (offset >= size)
                    return 0
                val last = min(size - 1, offset + length - 1)
                val request = Request.Builder()
                    .url(url)
                    .header("Range", "bytes=$offset-$last")
                    .apply { authorization()?.let { header("Authorization", it) } }
                    .build()
                execute(request).use { response ->
                    if (response.code == 200 && offset > 0L)
                        throw NetException(
                            NetFailure.RANGE,
                            "the server ignores byte ranges, so it cannot stream a disc",
                        )
                    if (!response.isSuccessful)
                        throw failure(response.code, path)
                    val body = response.body
                        ?: throw NetException(NetFailure.UNKNOWN, "empty response for $path")
                    val input = body.byteStream()
                    var read = 0
                    while (read < length) {
                        val count = input.read(dest, destOff + read, length - read)
                        if (count <= 0)
                            break
                        read += count
                    }
                    return read
                }
            }
        }
    }

    override fun close() {
        // The HTTP client is shared (connection pool reused by every share), so there is nothing to
        // release here.
    }

    private class Property(val href: String, val isDirectory: Boolean, val size: Long, val modified: Long)

    private fun propfind(url: HttpUrl, depth: String): List<Property> {
        val body = """<?xml version="1.0" encoding="utf-8"?>
            <d:propfind xmlns:d="DAV:"><d:prop><d:displayname/><d:getcontentlength/>""" +
            """<d:getlastmodified/><d:resourcetype/></d:prop></d:propfind>"""
        val request = Request.Builder()
            .url(url)
            .method("PROPFIND", body.toRequestBody("application/xml; charset=utf-8".toMediaType()))
            .header("Depth", depth)
            .apply { authorization()?.let { header("Authorization", it) } }
            .build()
        execute(request).use { response ->
            if (!response.isSuccessful)
                throw failure(response.code, url.encodedPath)
            val stream = response.body?.byteStream() ?: return emptyList()
            return parse(stream)
        }
    }

    /** One call, with a transport failure classified as "the server did not answer". */
    private fun execute(request: Request): Response = try {
        http.newCall(request).execute()
    } catch (error: IOException) {
        throw NetException(NetFailure.UNREACHABLE, request.url.toString(), error)
    }

    /** An HTTP status, turned into the reason the user needs to fix. */
    private fun failure(code: Int, target: String): NetException = NetException(
        when (code) {
            401 -> NetFailure.AUTH
            403 -> NetFailure.DENIED
            404 -> NetFailure.NOT_FOUND
            else -> NetFailure.UNKNOWN
        },
        "HTTP $code for $target",
    )

    /** Multistatus document. Namespace prefixes are not processed, so `d:href` and `href` both work. */
    private fun parse(stream: InputStream): List<Property> {
        val parser = Xml.newPullParser()
        parser.setFeature(XmlPullParser.FEATURE_PROCESS_NAMESPACES, false)
        parser.setInput(stream, null)

        val out = ArrayList<Property>()
        val text = StringBuilder()
        var tag: String? = null
        var href: String? = null
        var isDirectory = false
        var size = -1L
        var modified = 0L

        var event = parser.eventType
        while (event != XmlPullParser.END_DOCUMENT) {
            when (event) {
                XmlPullParser.START_TAG -> when (parser.name.lowercase(Locale.ROOT)) {
                    "response" -> {
                        href = null
                        isDirectory = false
                        size = -1L
                        modified = 0L
                    }
                    "collection" -> isDirectory = true
                    "href", "getcontentlength", "getlastmodified" -> {
                        tag = parser.name.lowercase(Locale.ROOT)
                        text.setLength(0)
                    }
                }
                XmlPullParser.TEXT -> if (tag != null) text.append(parser.text ?: "")
                XmlPullParser.END_TAG -> when (parser.name.lowercase(Locale.ROOT)) {
                    "href" -> {
                        href = text.toString().trim()
                        tag = null
                    }
                    "getcontentlength" -> {
                        size = text.toString().trim().toLongOrNull() ?: -1L
                        tag = null
                    }
                    "getlastmodified" -> {
                        modified = parseDate(text.toString().trim())
                        tag = null
                    }
                    "response" -> href?.let { out.add(Property(it, isDirectory, maxOf(size, 0L), modified)) }
                }
            }
            event = parser.next()
        }
        return out
    }

    private fun relativePath(href: HttpUrl): String =
        Uri.decode(href.encodedPath.removePrefix(base.encodedPath))

    private fun parseDate(value: String): Long {
        if (value.isEmpty())
            return 0L
        val format = SimpleDateFormat("EEE, dd MMM yyyy HH:mm:ss zzz", Locale.US)
        format.timeZone = TimeZone.getTimeZone("GMT")
        return runCatching { format.parse(value)?.time ?: 0L }.getOrDefault(0L)
    }

    companion object {
        private val http: OkHttpClient by lazy {
            OkHttpClient.Builder()
                .connectTimeout(15, TimeUnit.SECONDS)
                .readTimeout(60, TimeUnit.SECONDS)
                .retryOnConnectionFailure(true)
                .build()
        }
    }
}
