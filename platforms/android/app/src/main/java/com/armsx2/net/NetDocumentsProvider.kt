package com.armsx2.net

import android.content.Context
import android.database.Cursor
import android.database.MatrixCursor
import android.os.CancellationSignal
import android.os.ParcelFileDescriptor
import android.os.ProxyFileDescriptorCallback
import android.os.storage.StorageManager
import android.provider.DocumentsContract
import android.provider.DocumentsContract.Document
import android.provider.DocumentsProvider
import android.provider.DocumentsContract.Root
import android.util.Base64
import android.webkit.MimeTypeMap
import com.armsx2.BuildConfig
import java.io.FileNotFoundException
import java.util.Locale

/**
 * The network shares as a documents tree, so the game library treats a NAS folder exactly like an SD
 * card folder.
 *
 * Why a provider at all: the emulator core opens every disc image as a file descriptor and then seeks
 * around it (ISO/CSO/CHD tables, multi-disc parents). [StorageManager.openProxyFileDescriptor] is the
 * only way to hand out a seekable descriptor that is not backed by a local file, so the reads inside
 * [StreamCallback] go straight to SMB or WebDAV. Everything above this class — library scanning,
 * launching, CHD sibling lookup, BIOS probing — keeps working unchanged through `content://`.
 */
class NetDocumentsProvider : DocumentsProvider() {
    override fun onCreate(): Boolean = true

    override fun queryRoots(projection: Array<out String>?): Cursor {
        val cursor = MatrixCursor(columns(projection, ROOT_COLUMNS))
        val context = context ?: return cursor
        for (share in NetShares.load(context)) {
            cursor.newRow()
                .add(Root.COLUMN_ROOT_ID, share.id)
                .add(Root.COLUMN_DOCUMENT_ID, documentId(share.id, ""))
                .add(Root.COLUMN_TITLE, share.name)
                .add(Root.COLUMN_SUMMARY, share.address)
                .add(Root.COLUMN_MIME_TYPES, "*/*")
        }
        return cursor
    }

    override fun queryDocument(documentId: String, projection: Array<out String>?): Cursor {
        val cursor = MatrixCursor(columns(projection, DOCUMENT_COLUMNS))
        include(cursor, documentId, entryOf(documentId))
        return cursor
    }

    override fun queryChildDocuments(
        parentDocumentId: String,
        projection: Array<out String>?,
        sortOrder: String?,
    ): Cursor {
        val cursor = MatrixCursor(columns(projection, DOCUMENT_COLUMNS))
        val context = context ?: return cursor
        val decoded = decode(parentDocumentId) ?: return cursor
        val share = NetShares.byId(context, decoded.first) ?: return cursor
        val children = runCatching { clientFor(share).list(decoded.second) }.getOrElse { error ->
            // The query still has to answer with a cursor, so remember why it is empty: without
            // this a share that stopped answering looked exactly like an empty folder.
            NetStatus.record(share.id, NetProbe.classify(error))
            return cursor
        }
        NetStatus.clear(share.id)
        for (child in children)
            include(cursor, documentId(share.id, child.path), child)
        return cursor
    }

    override fun querySearchDocuments(
        rootId: String,
        query: String,
        projection: Array<out String>?,
    ): Cursor = MatrixCursor(columns(projection, DOCUMENT_COLUMNS))

    override fun getDocumentType(documentId: String): String {
        val entry = runCatching { entryOf(documentId) }.getOrNull() ?: return "application/octet-stream"
        return if (entry.isDirectory) Document.MIME_TYPE_DIR else mimeType(entry.name)
    }

    override fun openDocument(
        documentId: String,
        mode: String,
        signal: CancellationSignal?,
    ): ParcelFileDescriptor {
        if (mode != "r")
            throw FileNotFoundException("network shares are read-only")
        val context = context ?: throw FileNotFoundException("no context")
        val decoded = decode(documentId) ?: throw FileNotFoundException("unknown document")
        val share = NetShares.byId(context, decoded.first) ?: throw FileNotFoundException("unknown share")
        val manager = context.getSystemService(Context.STORAGE_SERVICE) as? StorageManager
            ?: throw FileNotFoundException("storage service unavailable")
        // Null handler: the callback runs on the thread that reads the descriptor, which is the one
        // that can afford to wait for the network.
        return manager.openProxyFileDescriptor(
            ParcelFileDescriptor.MODE_READ_ONLY,
            StreamCallback(share, decoded.second),
            null,
        )
    }

    /** One open descriptor: keeps a single ranged reader (and its block cache) alive for the read loop. */
    private inner class StreamCallback(private val share: NetShare, private val path: String) :
        ProxyFileDescriptorCallback() {
        private val lock = Any()
        private var stream: NetStream? = null

        private fun open(): NetStream = synchronized(lock) {
            stream ?: clientFor(share).open(path).also { stream = it }
        }

        override fun onGetSize(): Long = open().size

        override fun onRead(offset: Long, size: Int, data: ByteArray): Int = open().readAt(offset, data, 0, size)

        override fun onRelease() {
            synchronized(lock) {
                runCatching { stream?.close() }
                stream = null
            }
        }
    }

    private fun entryOf(documentId: String): NetEntry {
        val context = context ?: throw FileNotFoundException("no context")
        val decoded = decode(documentId) ?: throw FileNotFoundException("unknown document")
        val share = NetShares.byId(context, decoded.first) ?: throw FileNotFoundException("unknown share")
        if (decoded.second.isEmpty())
            return NetEntry(name = share.name, path = "", isDirectory = true)
        return clientFor(share).entry(decoded.second)
            ?: throw FileNotFoundException("${share.address}/${decoded.second}")
    }

    private fun include(cursor: MatrixCursor, documentId: String, entry: NetEntry) {
        val row = cursor.newRow()
        row.add(Document.COLUMN_DOCUMENT_ID, documentId)
        row.add(Document.COLUMN_DISPLAY_NAME, entry.name.ifBlank { "share" })
        row.add(Document.COLUMN_MIME_TYPE, if (entry.isDirectory) Document.MIME_TYPE_DIR else mimeType(entry.name))
        row.add(Document.COLUMN_SIZE, if (entry.isDirectory) null else entry.size)
        if (entry.modified > 0)
            row.add(Document.COLUMN_LAST_MODIFIED, entry.modified)
    }

    /** The projection asked for, plus the columns this provider always fills in. */
    private fun columns(requested: Array<out String>?, default: Array<String>): Array<String> {
        if (requested == null || requested.isEmpty())
            return default
        val missing = default.filterNot { it in requested }
        return (requested.toList() + missing).toTypedArray()
    }

    private fun mimeType(name: String): String =
        MimeTypeMap.getSingleton()
            .getMimeTypeFromExtension(name.substringAfterLast('.', "").lowercase(Locale.ROOT))
            ?: "application/octet-stream"

    companion object {
        /** `${applicationId}.net`, declared in AndroidManifest.xml. */
        const val AUTHORITY: String = BuildConfig.APPLICATION_ID + ".net"

        private val ROOT_COLUMNS = arrayOf(
            Root.COLUMN_ROOT_ID,
            Root.COLUMN_DOCUMENT_ID,
            Root.COLUMN_TITLE,
            Root.COLUMN_SUMMARY,
            Root.COLUMN_MIME_TYPES,
        )
        private val DOCUMENT_COLUMNS = arrayOf(
            Document.COLUMN_DOCUMENT_ID,
            Document.COLUMN_DISPLAY_NAME,
            Document.COLUMN_MIME_TYPE,
            Document.COLUMN_SIZE,
            Document.COLUMN_LAST_MODIFIED,
        )

        /** Opaque, URI-safe id: base64url of "shareId\u0000relative/path". */
        fun documentId(shareId: String, path: String): String = Base64.encodeToString(
            "$shareId\u0000$path".toByteArray(Charsets.UTF_8),
            Base64.URL_SAFE or Base64.NO_WRAP or Base64.NO_PADDING,
        )

        fun decode(documentId: String): Pair<String, String>? = runCatching {
            val raw = String(
                Base64.decode(documentId, Base64.URL_SAFE or Base64.NO_WRAP or Base64.NO_PADDING),
                Charsets.UTF_8,
            )
            val separator = raw.indexOf('\u0000')
            if (separator <= 0) null else raw.substring(0, separator) to raw.substring(separator + 1)
        }.getOrNull()

        /** The tree URI the game library stores in its folder list (what a picked SAF folder would be). */
        fun treeUri(shareId: String): android.net.Uri =
            DocumentsContract.buildTreeDocumentUri(AUTHORITY, documentId(shareId, ""))

        private val clients = HashMap<String, NetClient>()

        fun clientFor(share: NetShare): NetClient = synchronized(clients) {
            clients.getOrPut(clientKey(share)) {
                when (share.kind) {
                    NetShare.Kind.SMB -> SmbClient(share)
                    NetShare.Kind.WEBDAV -> WebDavClient(share)
                }
            }
        }

        /** A share's credentials or address changed (or it was removed): drop its live connection. */
        fun dropClient(shareId: String) {
            synchronized(clients) {
                val keys = clients.keys.filter { it.startsWith("$shareId|") }
                for (key in keys)
                    runCatching { clients.remove(key)?.close() }
            }
        }

        private fun clientKey(share: NetShare): String =
            "${share.id}|${share.address}|${share.user}|${share.password.hashCode()}|${share.kind}"
    }
}
