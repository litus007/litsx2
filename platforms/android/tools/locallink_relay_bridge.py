#!/usr/bin/env python3
"""
Pont Local Link <-> Supabase Realtime (implementació de referència + proves).

Què fa
------
L'adaptador natiu "Local Link" (pcsx2/DEV9/LocalLinkAdapter.cpp) parla UDP: els convidats envien
paquets a l'amfitrió i l'amfitrió els retransmet. Aquest pont deixa l'adaptador intacte i només
canvia el camí dels paquets: en lloc d'anar directament d'un dispositiu a l'altre, passen per un
canal "broadcast" de Supabase Realtime.

    adaptador convidat --UDP local--> pont --Realtime--> pont --UDP local--> adaptador amfitrió

  * Convidat: el pont escolta a 127.0.0.1:<port> (l'adaptador té com a "adreça de l'amfitrió"
    127.0.0.1). Tot el que rep ho envia al canal adreçat a l'amfitrió ("H").
  * Amfitrió: per cada convidat remot el pont obre un socket UDP propi (127.0.0.1:efímer) i hi
    parla amb l'adaptador a 127.0.0.1:<port>, de manera que l'adaptador veu cada convidat online
    com un igual normal amb la seva pròpia adreça.

Els paquets ja van autenticats pel codi de sala (SipHash) i fragmentats per l'adaptador, així que
el relé de Supabase no cal que sigui de confiança. El nom del canal deriva d'un hash del codi.

Aquest fitxer és l'espècie de referència de com funciona el pont de Kotlin
(app/src/main/java/com/armsx2/locallink/SupabaseRelayBridge.kt) i serveix per:
  * `--selftest`  proves locals amb un servidor Phoenix simulat (no necessita internet);
  * `--ping`      prova d'anada i tornada contra el teu projecte real de Supabase (latència);
  * `--role host|guest`  fer servir el pont des d'un PC (p. ex. amb PCSX2 d'escriptori).

Ús:
    pip install websockets
    python3 locallink_relay_bridge.py --selftest
    python3 locallink_relay_bridge.py --ping --url https://XXXX.supabase.co --key sb_publishable_...
"""
import argparse
import asyncio
import base64
import hashlib
import json
import random
import secrets
import socket
import sys
import time

import websockets

EVENT = "ll"
HEARTBEAT_S = 25
FLUSH_MS = 8          # finestra d'agrupació de paquets (redueix missatges per segon)
MAX_BATCH_BYTES = 48_000
HOST_ID = "H"


def channel_topic(room: str) -> str:
    digest = hashlib.sha256(room.upper().encode()).hexdigest()[:16]
    return f"realtime:locallink-{digest}"


def ws_url(project_url: str, key: str) -> str:
    base = project_url.rstrip("/").replace("https://", "wss://").replace("http://", "ws://")
    return f"{base}/realtime/v1/websocket?apikey={key}&vsn=1.0.0"


class Bridge:
    def __init__(self, url, key, room, role, port, *, ws_override=None, log=print):
        self.url, self.key, self.room, self.role, self.port = url, key, room, role, port
        self.topic = channel_topic(room)
        self.my_id = HOST_ID if role == "host" else secrets.token_hex(4)
        self.ws_override = ws_override          # per a proves: URL ws:// directa
        self.log = log
        self.ws = None
        self.ref = 1
        self.joined = asyncio.Event()
        self.running = False
        self.outbox = {}                         # destí -> [bytes]
        self.sent_msgs = 0
        self.recv_msgs = 0
        self.guests = {}                         # (amfitrió) id convidat -> GuestSock
        self.guest_endpoint = None               # (convidat) endpoint de l'adaptador
        self.listen_transport = None             # (convidat) socket UDP del pont
        self.tasks = []

    # ---------------------------------------------------------------- Realtime
    def _next_ref(self):
        self.ref += 1
        return str(self.ref)

    async def _send_json(self, obj):
        if self.ws is not None:
            await self.ws.send(json.dumps(obj, separators=(",", ":")))

    async def _connect_loop(self):
        backoff = 1.0
        while self.running:
            try:
                target = self.ws_override or ws_url(self.url, self.key)
                async with websockets.connect(target, max_size=2**20, ping_interval=None) as ws:
                    self.ws = ws
                    self.joined.clear()
                    await self._send_json({
                        "topic": self.topic, "event": "phx_join", "ref": "1", "join_ref": "1",
                        "payload": {"config": {
                            "broadcast": {"ack": False, "self": False},
                            "presence": {"key": ""}, "postgres_changes": [], "private": False}},
                    })
                    hb = asyncio.create_task(self._heartbeat())
                    try:
                        async for raw in ws:
                            await self._on_message(json.loads(raw))
                    finally:
                        hb.cancel()
                        self.joined.clear()
                        self.ws = None
                backoff = 1.0
            except Exception as exc:  # noqa: BLE001 - reconnectem amb qualsevol error de xarxa
                self.log(f"[{self.my_id}] ws caigut ({exc!r}); reintent en {backoff:.0f}s")
            if self.running:
                await asyncio.sleep(backoff)
                backoff = min(backoff * 2, 10.0)

    async def _heartbeat(self):
        while True:
            await asyncio.sleep(HEARTBEAT_S)
            await self._send_json({"topic": "phoenix", "event": "heartbeat", "payload": {},
                                   "ref": self._next_ref()})

    async def _on_message(self, msg):
        event = msg.get("event")
        if event == "phx_reply" and msg.get("topic") == self.topic and msg.get("ref") == "1":
            if msg.get("payload", {}).get("status") == "ok":
                self.joined.set()
                self.log(f"[{self.my_id}] unit al canal {self.topic}")
            else:
                self.log(f"[{self.my_id}] no s'ha pogut unir: {msg.get('payload')}")
        elif event in ("phx_error", "phx_close"):
            raise ConnectionError(event)
        elif event == "broadcast" and msg.get("topic") == self.topic:
            body = msg.get("payload", {})
            if body.get("event") != EVENT:
                return
            p = body.get("payload", {})
            if p.get("t") != self.my_id:
                return
            self.recv_msgs += 1
            sender = p.get("f")
            for b64 in p.get("d", []):
                await self._deliver(sender, base64.b64decode(b64))

    async def _deliver(self, sender, datagram):
        if self.role == "guest":
            if self.guest_endpoint and self.listen_transport:
                self.listen_transport.sendto(datagram, self.guest_endpoint)
        else:
            g = await self._guest_sock(sender)
            g.transport.sendto(datagram, ("127.0.0.1", self.port))
            g.last = time.time()

    # --------------------------------------------------------------- UDP / cua
    def enqueue(self, target, datagram):
        self.outbox.setdefault(target, []).append(datagram)

    async def _flusher(self):
        while self.running:
            await asyncio.sleep(FLUSH_MS / 1000)
            if not self.outbox or not self.joined.is_set():
                continue
            box, self.outbox = self.outbox, {}
            for target, items in box.items():
                batch, size = [], 0
                for d in items:
                    enc = base64.b64encode(d).decode()
                    if batch and size + len(enc) > MAX_BATCH_BYTES:
                        await self._emit(target, batch)
                        batch, size = [], 0
                    batch.append(enc)
                    size += len(enc)
                if batch:
                    await self._emit(target, batch)

    async def _emit(self, target, batch):
        self.sent_msgs += 1
        await self._send_json({
            "topic": self.topic, "event": "broadcast", "ref": self._next_ref(),
            "payload": {"type": "broadcast", "event": EVENT,
                        "payload": {"f": self.my_id, "t": target, "d": batch}}})

    async def _guest_sock(self, guest_id):
        g = self.guests.get(guest_id)
        if g is None:
            loop = asyncio.get_running_loop()
            bridge = self

            class Proto(asyncio.DatagramProtocol):
                def datagram_received(self, data, addr):
                    bridge.enqueue(guest_id, data)

            transport, _ = await loop.create_datagram_endpoint(Proto, local_addr=("127.0.0.1", 0))
            g = self.guests[guest_id] = type("G", (), {})()
            g.transport, g.last = transport, time.time()
            self.log(f"[H] nou convidat online {guest_id} -> 127.0.0.1:{transport.get_extra_info('sockname')[1]}")
        return g

    async def start(self):
        self.running = True
        loop = asyncio.get_running_loop()
        if self.role == "guest":
            bridge = self

            class Proto(asyncio.DatagramProtocol):
                def datagram_received(self, data, addr):
                    bridge.guest_endpoint = addr
                    bridge.enqueue(HOST_ID, data)

            self.listen_transport, _ = await loop.create_datagram_endpoint(
                Proto, local_addr=("127.0.0.1", self.port))
        self.tasks = [asyncio.create_task(self._connect_loop()), asyncio.create_task(self._flusher())]

    async def stop(self):
        self.running = False
        for t in self.tasks:
            t.cancel()
        if self.ws is not None:
            await self.ws.close()
        if self.listen_transport:
            self.listen_transport.close()
        for g in self.guests.values():
            g.transport.close()


# =============================================================================== proves
class FakeRealtime:
    """Servidor Phoenix mínim: respon al join i reenvia els broadcast als altres clients del topic."""

    def __init__(self):
        self.clients, self.server, self.joins = set(), None, 0

    async def handler(self, ws):
        self.clients.add(ws)
        try:
            async for raw in ws:
                m = json.loads(raw)
                if m["event"] == "phx_join":
                    self.joins += 1
                    await ws.send(json.dumps({"topic": m["topic"], "event": "phx_reply", "ref": m["ref"],
                                              "payload": {"status": "ok", "response": {}}}))
                elif m["event"] == "broadcast":
                    for other in list(self.clients):
                        if other is not ws:
                            await other.send(json.dumps({"topic": m["topic"], "event": "broadcast",
                                                         "payload": m["payload"]}))
        finally:
            self.clients.discard(ws)

    async def start(self):
        self.server = await websockets.serve(self.handler, "127.0.0.1", 0)
        return self.server.sockets[0].getsockname()[1]

    async def kick_all(self):
        for c in list(self.clients):
            await c.close()


class UdpEndpoint(asyncio.DatagramProtocol):
    def __init__(self, on_data=None):
        self.on_data, self.received, self.transport = on_data, [], None

    def connection_made(self, transport):
        self.transport = transport

    def datagram_received(self, data, addr):
        self.received.append((data, addr))
        if self.on_data:
            self.on_data(self, data, addr)


async def selftest():
    ok = True

    def check(name, cond):
        nonlocal ok
        print(("  OK   " if cond else "  FAIL ") + name)
        ok &= bool(cond)

    loop = asyncio.get_running_loop()
    relay = FakeRealtime()
    wport = await relay.start()
    ws = f"ws://127.0.0.1:{wport}/websocket"
    quiet = lambda *_a, **_k: None  # noqa: E731

    # "adaptador" amfitrió: respon a qui li escriu (com RelayDatagram/HELLO_ACK)
    def host_reply(proto, data, addr):
        proto.transport.sendto(b"ACK:" + data, addr)

    host_ad, _ = None, None
    host_proto = UdpEndpoint(host_reply)
    host_tr, _ = await loop.create_datagram_endpoint(lambda: host_proto, local_addr=("127.0.0.1", 0))
    host_port = host_tr.get_extra_info("sockname")[1]

    def free_port():
        s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
        s.bind(("127.0.0.1", 0))
        p = s.getsockname()[1]
        s.close()
        return p

    room = "TESTROOM1"
    host = Bridge("", "", room, "host", host_port, ws_override=ws, log=quiet)
    g1 = Bridge("", "", room, "guest", free_port(), ws_override=ws, log=quiet)
    g2 = Bridge("", "", room, "guest", free_port(), ws_override=ws, log=quiet)
    other = Bridge("", "", "OTHERROOM", "guest", free_port(), ws_override=ws, log=quiet)
    for b in (host, g1, g2, other):
        await b.start()
    for b in (host, g1, g2, other):
        await asyncio.wait_for(b.joined.wait(), 3)
    check("tots els ponts s'uneixen al canal", relay.joins == 4)
    check("el nom del canal depèn del codi de sala", host.topic != other.topic and host.topic == g1.topic)

    # adaptadors convidats (sockets UDP efímers que parlen amb el seu pont)
    a1, a2, ao = UdpEndpoint(), UdpEndpoint(), UdpEndpoint()
    t1, _ = await loop.create_datagram_endpoint(lambda: a1, local_addr=("127.0.0.1", 0))
    t2, _ = await loop.create_datagram_endpoint(lambda: a2, local_addr=("127.0.0.1", 0))
    to, _ = await loop.create_datagram_endpoint(lambda: ao, local_addr=("127.0.0.1", 0))
    for i in range(3):                       # 3 paquets ràpids -> s'han d'agrupar
        t1.sendto(f"g1-{i}".encode(), ("127.0.0.1", g1.port))
    t2.sendto(b"g2-0", ("127.0.0.1", g2.port))
    to.sendto(b"intrus", ("127.0.0.1", other.port))
    await asyncio.sleep(0.4)

    got = sorted(d for d, _ in host_proto.received)
    check("l'amfitrió rep els paquets dels dos convidats", got == [b"g1-0", b"g1-1", b"g1-2", b"g2-0"])
    check("una sala diferent no rep res (aïllament)", b"intrus" not in got)
    srcs = {addr for _, addr in host_proto.received}
    check("l'adaptador veu cada convidat amb un endpoint propi", len(srcs) == 2)
    check("els 3 paquets seguits han viatjat en 1 missatge (agrupació)", g1.sent_msgs == 1)
    check("cada convidat només rep les respostes que li toquen",
          sorted(d for d, _ in a1.received) == [b"ACK:g1-0", b"ACK:g1-1", b"ACK:g1-2"]
          and [d for d, _ in a2.received] == [b"ACK:g2-0"])
    check("la resposta arriba des de l'endpoint del pont (l'adaptador ho exigeix)",
          all(addr == ("127.0.0.1", g1.port) for _, addr in a1.received))
    check("l'intrús d'una altra sala no rep respostes", not ao.received)

    # viatge d'anada i tornada
    a1.received.clear()
    t0 = time.perf_counter()
    t1.sendto(b"ping", ("127.0.0.1", g1.port))
    while not a1.received and time.perf_counter() - t0 < 2:
        await asyncio.sleep(0.001)
    rtt = (time.perf_counter() - t0) * 1000
    check(f"anada i tornada local correcta ({rtt:.1f} ms amb el relé simulat)", bool(a1.received))

    # reconnexió: el servidor talla tots els sockets; els ponts han de tornar sense intervenció
    await relay.kick_all()
    await asyncio.sleep(1.8)
    for b in (host, g1, g2):
        await asyncio.wait_for(b.joined.wait(), 4)
    a1.received.clear()
    t1.sendto(b"despres", ("127.0.0.1", g1.port))
    await asyncio.sleep(0.4)
    check("després d'una caiguda del websocket, el pont es reconnecta i continua",
          [d for d, _ in a1.received] == [b"ACK:despres"])

    for b in (host, g1, g2, other):
        await b.stop()
    for t in (host_tr, t1, t2, to):
        t.close()
    relay.server.close()
    print("\nRESULTAT:", "TOT OK" if ok else "HI HA ERRORS")
    return 0 if ok else 1


async def ping(url, key, rounds=20):
    """Prova real contra Supabase: dos ponts (amfitrió i convidat) i mesura l'anada i tornada."""
    room = "PING" + secrets.token_hex(3).upper()
    loop = asyncio.get_running_loop()

    def echo(proto, data, addr):
        proto.transport.sendto(data, addr)

    echo_proto = UdpEndpoint(echo)
    etr, _ = await loop.create_datagram_endpoint(lambda: echo_proto, local_addr=("127.0.0.1", 0))
    host = Bridge(url, key, room, "host", etr.get_extra_info("sockname")[1])
    s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    s.bind(("127.0.0.1", 0))
    gport = s.getsockname()[1]
    s.close()
    guest = Bridge(url, key, room, "guest", gport)
    await host.start()
    await guest.start()
    try:
        await asyncio.wait_for(asyncio.gather(host.joined.wait(), guest.joined.wait()), 10)
    except asyncio.TimeoutError:
        print("No s'ha pogut unir al canal. Comprova la URL, la clau i que Realtime accepti canals públics.")
        return 1
    probe = UdpEndpoint()
    ptr, _ = await loop.create_datagram_endpoint(lambda: probe, local_addr=("127.0.0.1", 0))
    rtts = []
    for i in range(rounds):
        probe.received.clear()
        t0 = time.perf_counter()
        ptr.sendto(f"p{i}".encode(), ("127.0.0.1", gport))
        while not probe.received and time.perf_counter() - t0 < 3:
            await asyncio.sleep(0.001)
        if probe.received:
            rtts.append((time.perf_counter() - t0) * 1000)
        await asyncio.sleep(0.05)
    await host.stop()
    await guest.stop()
    if not rtts:
        print("Cap resposta. El canal s'ha unit però els missatges no arriben (revisa les polítiques de Realtime).")
        return 1
    rtts.sort()
    print(f"{len(rtts)}/{rounds} respostes · anada i tornada: mediana {rtts[len(rtts)//2]:.0f} ms, "
          f"mínim {rtts[0]:.0f} ms, màxim {rtts[-1]:.0f} ms")
    print("(una anada i tornada són 4 salts pel relé; la latència d'un sol sentit és ~la meitat)")
    return 0


async def run_bridge(args):
    b = Bridge(args.url, args.key, args.room, args.role, args.port)
    await b.start()
    print(f"Pont {args.role} actiu · sala {args.room} · port UDP local {args.port}. Ctrl+C per aturar.")
    try:
        while True:
            await asyncio.sleep(5)
            print(f"  enviats {b.sent_msgs} · rebuts {b.recv_msgs} missatges Realtime")
    finally:
        await b.stop()


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--selftest", action="store_true")
    ap.add_argument("--ping", action="store_true")
    ap.add_argument("--url")
    ap.add_argument("--key")
    ap.add_argument("--room")
    ap.add_argument("--role", choices=["host", "guest"])
    ap.add_argument("--port", type=int, default=19072)
    a = ap.parse_args()
    if a.selftest:
        sys.exit(asyncio.run(selftest()))
    if a.ping:
        if not (a.url and a.key):
            ap.error("--ping necessita --url i --key")
        sys.exit(asyncio.run(ping(a.url, a.key)))
    if not (a.url and a.key and a.room and a.role):
        ap.error("cal --url --key --room --role (o --selftest / --ping)")
    try:
        asyncio.run(run_bridge(a))
    except KeyboardInterrupt:
        pass


if __name__ == "__main__":
    main()
