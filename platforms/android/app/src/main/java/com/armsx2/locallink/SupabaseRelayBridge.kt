package com.armsx2.locallink

import android.util.Base64
import okhttp3.OkHttpClient
import okhttp3.Request
import okhttp3.Response
import okhttp3.WebSocket
import okhttp3.WebSocketListener
import org.json.JSONArray
import org.json.JSONObject
import java.net.DatagramPacket
import java.net.DatagramSocket
import java.net.InetAddress
import java.net.InetSocketAddress
import java.net.SocketAddress
import java.security.MessageDigest
import java.util.UUID
import java.util.concurrent.ConcurrentHashMap
import java.util.concurrent.ConcurrentLinkedQueue
import java.util.concurrent.Executors
import java.util.concurrent.ScheduledExecutorService
import java.util.concurrent.TimeUnit
import java.util.concurrent.atomic.AtomicInteger

/**
 * Pont Local Link <-> Supabase Realtime.
 *
 * L'adaptador natiu (pcsx2/DEV9/LocalLinkAdapter.cpp) parla UDP: els convidats envien paquets a
 * l'amfitrió i l'amfitrió els retransmet. Aquest pont NO toca el nucli: només canvia el camí dels
 * paquets perquè passin per un canal "broadcast" de Supabase Realtime en lloc d'anar directament
 * d'un dispositiu a l'altre. Així no cal obrir ports ni fer servir una VPN.
 *
 *   adaptador convidat --UDP local--> pont --Realtime--> pont --UDP local--> adaptador amfitrió
 *
 *  - Convidat: escolta a 127.0.0.1:[port] (l'adaptador té com a adreça de l'amfitrió 127.0.0.1) i
 *    envia tot el que rep al canal, adreçat a l'amfitrió.
 *  - Amfitrió: per cada convidat remot obre un socket UDP propi (127.0.0.1:efímer) i hi parla amb
 *    l'adaptador a 127.0.0.1:[port]; així l'adaptador veu cada convidat online com un igual normal.
 *
 * Els paquets ja van autenticats pel codi de sala (SipHash) i fragmentats per l'adaptador, de
 * manera que el relé no cal que sigui de confiança. El nom del canal deriva d'un hash del codi.
 *
 * Els paquets de poca durada es poden perdre (és UDP): si el websocket cau, se'n descarten i
 * l'adaptador ja reintenta pel seu compte (HELLO periòdic). Reconnecta sol amb espera creixent.
 *
 * La referència en Python (amb proves) és a tools/locallink_relay_bridge.py: mateix protocol.
 */
class SupabaseRelayBridge(
    private val projectUrl: String,
    private val apiKey: String,
    room: String,
    private val isHost: Boolean,
    private val port: Int,
    private val onState: (State) -> Unit = {},
    private val log: (String) -> Unit = {},
) {
    enum class State { STOPPED, CONNECTING, ONLINE, RECONNECTING }

    private val topic = "realtime:locallink-" + sha256Hex(room.uppercase()).take(16)
    private val myId = if (isHost) HOST_ID else UUID.randomUUID().toString().replace("-", "").take(8)
    private val loopback: InetAddress = InetAddress.getByAddress(byteArrayOf(127, 0, 0, 1))

    private val client = OkHttpClient.Builder()
        .readTimeout(0, TimeUnit.MILLISECONDS) // websocket de llarga durada: sense timeout de lectura
        .retryOnConnectionFailure(true)
        .build()
    private val scheduler: ScheduledExecutorService = Executors.newScheduledThreadPool(2)

    @Volatile private var running = false
    @Volatile private var ws: WebSocket? = null
    @Volatile private var joined = false
    @Volatile private var backoffMs = 1_000L
    private val ref = AtomicInteger(1)

    // Cua de sortida agrupada per destí: menys missatges per segon al relé (el pla gratuït en
    // limita el volum) a canvi d'uns pocs ms de latència.
    private val outbox = ConcurrentHashMap<String, ConcurrentLinkedQueue<ByteArray>>()

    // Convidat: socket on escolta l'adaptador i l'endpoint des d'on parla.
    private var listenSocket: DatagramSocket? = null
    @Volatile private var adapterEndpoint: SocketAddress? = null

    // Amfitrió: un socket per convidat remot.
    private class GuestSock(val socket: DatagramSocket) { @Volatile var lastSeen = System.currentTimeMillis() }
    private val guests = ConcurrentHashMap<String, GuestSock>()

    @Volatile var sentMessages = 0L; private set
    @Volatile var receivedMessages = 0L; private set

    fun start() {
        if (running) return
        running = true
        onState(State.CONNECTING)
        if (!isHost) startGuestListener()
        scheduler.scheduleWithFixedDelay(::flush, FLUSH_MS, FLUSH_MS, TimeUnit.MILLISECONDS)
        scheduler.scheduleWithFixedDelay(::heartbeat, HEARTBEAT_S, HEARTBEAT_S, TimeUnit.SECONDS)
        scheduler.scheduleWithFixedDelay(::purgeIdleGuests, 30, 30, TimeUnit.SECONDS)
        connect()
    }

    fun stop() {
        if (!running) return
        running = false
        joined = false
        runCatching { ws?.close(1000, "stop") }
        ws = null
        runCatching { listenSocket?.close() }
        guests.values.forEach { runCatching { it.socket.close() } }
        guests.clear()
        scheduler.shutdownNow()
        client.dispatcher.executorService.shutdown()
        onState(State.STOPPED)
    }

    // ------------------------------------------------------------------------------ Realtime
    private fun wsUrl(): String {
        val base = projectUrl.trimEnd('/').replace("https://", "wss://").replace("http://", "ws://")
        return "$base/realtime/v1/websocket?apikey=$apiKey&vsn=1.0.0"
    }

    private fun connect() {
        if (!running) return
        ws = client.newWebSocket(Request.Builder().url(wsUrl()).build(), object : WebSocketListener() {
            override fun onOpen(webSocket: WebSocket, response: Response) {
                val config = JSONObject()
                    .put("broadcast", JSONObject().put("ack", false).put("self", false))
                    .put("presence", JSONObject().put("key", ""))
                    .put("postgres_changes", JSONArray())
                    .put("private", false)
                webSocket.send(
                    JSONObject().put("topic", topic).put("event", "phx_join").put("ref", "1").put("join_ref", "1")
                        .put("payload", JSONObject().put("config", config)).toString(),
                )
            }

            override fun onMessage(webSocket: WebSocket, text: String) {
                runCatching { handleMessage(JSONObject(text)) }.onFailure { log("missatge il·legible: $it") }
            }

            override fun onClosed(webSocket: WebSocket, code: Int, reason: String) = lost("tancat ($code)")
            override fun onFailure(webSocket: WebSocket, t: Throwable, response: Response?) = lost(t.toString())
        })
    }

    private fun lost(why: String) {
        joined = false
        if (!running) return
        onState(State.RECONNECTING)
        log("[$myId] websocket caigut ($why); reintent en ${backoffMs / 1000}s")
        val wait = backoffMs
        backoffMs = (backoffMs * 2).coerceAtMost(10_000L)
        runCatching { scheduler.schedule(::connect, wait, TimeUnit.MILLISECONDS) }
    }

    private fun handleMessage(msg: JSONObject) {
        when (msg.optString("event")) {
            "phx_reply" -> if (msg.optString("topic") == topic && msg.optString("ref") == "1") {
                if (msg.optJSONObject("payload")?.optString("status") == "ok") {
                    joined = true
                    backoffMs = 1_000L
                    onState(State.ONLINE)
                    log("[$myId] unit al canal $topic")
                } else {
                    log("[$myId] no s'ha pogut unir al canal: ${msg.optJSONObject("payload")}")
                }
            }
            "phx_error", "phx_close" -> ws?.cancel() // dispara onFailure i la reconnexió
            "broadcast" -> if (msg.optString("topic") == topic) {
                val body = msg.optJSONObject("payload") ?: return
                if (body.optString("event") != EVENT) return
                val p = body.optJSONObject("payload") ?: return
                if (p.optString("t") != myId) return
                receivedMessages++
                val from = p.optString("f")
                val data = p.optJSONArray("d") ?: return
                for (i in 0 until data.length()) deliver(from, Base64.decode(data.getString(i), Base64.NO_WRAP))
            }
        }
    }

    private fun heartbeat() {
        val socket = ws ?: return
        socket.send(
            JSONObject().put("topic", "phoenix").put("event", "heartbeat").put("payload", JSONObject())
                .put("ref", ref.incrementAndGet().toString()).toString(),
        )
    }

    // ----------------------------------------------------------------------- UDP <-> Realtime
    private fun deliver(from: String, datagram: ByteArray) {
        if (isHost) {
            val g = guestSock(from) ?: return
            g.lastSeen = System.currentTimeMillis()
            runCatching { g.socket.send(DatagramPacket(datagram, datagram.size, loopback, port)) }
        } else {
            val endpoint = adapterEndpoint ?: return
            runCatching { listenSocket?.send(DatagramPacket(datagram, datagram.size, endpoint)) }
        }
    }

    private fun enqueue(target: String, datagram: ByteArray) {
        outbox.getOrPut(target) { ConcurrentLinkedQueue() }.add(datagram)
    }

    private fun flush() {
        if (outbox.isEmpty()) return
        val socket = ws
        for ((target, queue) in outbox) {
            var batch = JSONArray()
            var size = 0
            while (true) {
                val d = queue.poll() ?: break
                if (socket == null || !joined) continue // sense canal: es descarta (és UDP)
                val enc = Base64.encodeToString(d, Base64.NO_WRAP)
                if (batch.length() > 0 && size + enc.length > MAX_BATCH_CHARS) {
                    emit(socket, target, batch)
                    batch = JSONArray()
                    size = 0
                }
                batch.put(enc)
                size += enc.length
            }
            if (batch.length() > 0 && socket != null) emit(socket, target, batch)
        }
    }

    private fun emit(socket: WebSocket, target: String, batch: JSONArray) {
        sentMessages++
        val payload = JSONObject().put("f", myId).put("t", target).put("d", batch)
        socket.send(
            JSONObject().put("topic", topic).put("event", "broadcast").put("ref", ref.incrementAndGet().toString())
                .put("payload", JSONObject().put("type", "broadcast").put("event", EVENT).put("payload", payload))
                .toString(),
        )
    }

    private fun startGuestListener() {
        val socket = DatagramSocket(null).apply {
            reuseAddress = true
            bind(InetSocketAddress(loopback, port))
        }
        listenSocket = socket
        Thread({
            val buf = ByteArray(2048)
            while (running && !socket.isClosed) {
                val packet = DatagramPacket(buf, buf.size)
                try {
                    socket.receive(packet)
                } catch (_: Exception) {
                    break
                }
                adapterEndpoint = packet.socketAddress
                enqueue(HOST_ID, packet.data.copyOfRange(packet.offset, packet.offset + packet.length))
            }
        }, "locallink-guest-udp").apply { isDaemon = true }.start()
    }

    private fun guestSock(guestId: String): GuestSock? {
        guests[guestId]?.let { return it }
        return synchronized(guests) {
            guests[guestId] ?: runCatching {
                val socket = DatagramSocket(0, loopback)
                val g = GuestSock(socket)
                guests[guestId] = g
                log("[H] nou convidat online $guestId -> 127.0.0.1:${socket.localPort}")
                Thread({
                    val buf = ByteArray(2048)
                    while (running && !socket.isClosed) {
                        val packet = DatagramPacket(buf, buf.size)
                        try {
                            socket.receive(packet)
                        } catch (_: Exception) {
                            break
                        }
                        enqueue(guestId, packet.data.copyOfRange(packet.offset, packet.offset + packet.length))
                    }
                }, "locallink-host-udp-$guestId").apply { isDaemon = true }.start()
                g
            }.getOrNull()
        }
    }

    private fun purgeIdleGuests() {
        val now = System.currentTimeMillis()
        guests.entries.removeAll { (id, g) ->
            val idle = now - g.lastSeen > GUEST_IDLE_MS
            if (idle) { runCatching { g.socket.close() }; log("[H] convidat $id inactiu: tancat") }
            idle
        }
    }

    private companion object {
        const val EVENT = "ll"
        const val HOST_ID = "H"
        const val FLUSH_MS = 5L
        const val HEARTBEAT_S = 25L
        const val MAX_BATCH_CHARS = 48_000
        const val GUEST_IDLE_MS = 120_000L

        fun sha256Hex(text: String): String =
            MessageDigest.getInstance("SHA-256").digest(text.toByteArray()).joinToString("") { "%02x".format(it) }
    }
}
