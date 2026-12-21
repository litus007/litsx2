// SPDX-FileCopyrightText: 2026 Litsx2 Contributors
// SPDX-License-Identifier: GPL-3.0+

package com.armsx2.net

import java.net.DatagramPacket
import java.net.DatagramSocket
import java.net.InetSocketAddress
import java.net.SocketTimeoutException

/** A device on this Wi-Fi that is offering its game folders. */
data class NearbyShare(val name: String, val host: String, val port: Int) {
    /** The share this device stands for: WebDAV, no credentials, its folders at the root. */
    fun toShare(): NetShare = NetShare(
        kind = NetShare.Kind.WEBDAV,
        name = name,
        host = host,
        port = port,
        path = "",
    )
}

/**
 * Finds the other Litsx2 instances on this Wi-Fi.
 *
 * Every instance that shares its game folders broadcasts `LITSX2SHARE 1 <port> <name>` on UDP port
 * [GameShareServer.BEACON_PORT] every couple of seconds, so a listen of a few seconds is enough to
 * list them. Blocking: call it from a background thread.
 */
object GameShareDiscovery {
    /** Long enough for two broadcasts from every device, short enough not to feel stuck. */
    const val DEFAULT_TIMEOUT_MS = 3500

    fun browse(timeoutMs: Int = DEFAULT_TIMEOUT_MS): List<NearbyShare> {
        val found = LinkedHashMap<String, NearbyShare>()
        val socket = runCatching {
            DatagramSocket(null).apply {
                reuseAddress = true
                bind(InetSocketAddress(GameShareServer.BEACON_PORT))
                soTimeout = 500
            }
        }.getOrNull() ?: return emptyList()

        val deadline = System.currentTimeMillis() + timeoutMs
        val buffer = ByteArray(256)
        try {
            while (System.currentTimeMillis() < deadline) {
                val packet = DatagramPacket(buffer, buffer.size)
                try {
                    socket.receive(packet)
                } catch (_: SocketTimeoutException) {
                    continue
                } catch (_: Exception) {
                    break
                }
                val line = String(packet.data, 0, packet.length, Charsets.UTF_8).trim()
                val parts = line.split(' ')
                if (parts.size < 4 || parts[0] != "LITSX2SHARE")
                    continue
                val port = parts[2].toIntOrNull() ?: continue
                val name = parts.drop(3).joinToString(" ").ifBlank { packet.address.hostAddress }
                val host = packet.address?.hostAddress ?: continue
                if (host.startsWith("::"))
                    continue
                found[host] = NearbyShare(name, host, port)
            }
        } finally {
            runCatching { socket.close() }
        }
        return found.values.toList()
    }
}
