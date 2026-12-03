package com.armsx2.net

import java.io.Closeable
import kotlin.math.min

/** One entry of a network folder. [path] is decoded and relative to the share root ("" is the root). */
data class NetEntry(
    val name: String,
    val path: String,
    val isDirectory: Boolean,
    val size: Long = 0,
    val modified: Long = 0,
)

/** A listable, randomly readable network folder. */
interface NetClient : Closeable {
    fun list(dir: String): List<NetEntry>

    fun entry(path: String): NetEntry?

    fun open(path: String): NetStream
}

/**
 * Random access to one remote file. Only [size] and [readAt] matter to the emulator: a disc image is
 * seeked wherever its own tables say, so the network layer has to answer "give me [len] bytes at
 * [offset]" for any offset, in any order.
 */
interface NetStream : Closeable {
    val size: Long

    fun readAt(offset: Long, dest: ByteArray, destOff: Int, len: Int): Int
}

/**
 * [NetStream] over a remote source that is fetched as whole blocks.
 *
 * One block is kept in memory, so the emulator's sequential reads inside a block cost a single round
 * trip instead of one per read, and the repeated small probes of the same area (ISO header, TOC,
 * CHD/CSO tables) come out of the cache. A block is [CHUNK] bytes: large enough that LAN latency is
 * amortised, small enough that seeking to another part of a disc does not re-fetch megabytes.
 */
abstract class ChunkedStream(override val size: Long) : NetStream {
    /** Reads up to [length] bytes at [offset] into [dest] starting at [destOff]. 0 means EOF. */
    protected abstract fun fetch(offset: Long, dest: ByteArray, destOff: Int, length: Int): Int

    private var chunk = ByteArray(0)
    private var chunkStart = -1L

    @Synchronized
    override fun readAt(offset: Long, dest: ByteArray, destOff: Int, len: Int): Int {
        if (offset < 0 || len <= 0 || offset >= size)
            return 0

        val want = min(len.toLong(), size - offset).toInt()
        var done = 0
        while (done < want) {
            val position = offset + done
            if (chunk.isEmpty() || position < chunkStart || position >= chunkStart + chunk.size) {
                if (!fill(position))
                    return done
            }
            val inBlock = (position - chunkStart).toInt()
            val count = min(want - done, chunk.size - inBlock)
            System.arraycopy(chunk, inBlock, dest, destOff + done, count)
            done += count
        }
        return done
    }

    /** Loads the block holding [position]. False when the server stopped answering. */
    private fun fill(position: Long): Boolean {
        val start = position / CHUNK * CHUNK
        val length = min(CHUNK.toLong(), size - start).toInt()
        if (length <= 0)
            return false
        val buffer = ByteArray(length)
        var got = 0
        while (got < length) {
            val read = fetch(start + got, buffer, got, length - got)
            if (read <= 0)
                break
            got += read
        }
        if (got <= 0)
            return false
        chunk = if (got == length) buffer else buffer.copyOf(got)
        chunkStart = start
        return true
    }

    /** Nothing to release by default: the remote handle belongs to whoever fetches. */
    override fun close() {}

    companion object {
        const val CHUNK: Int = 1 shl 20
    }
}
