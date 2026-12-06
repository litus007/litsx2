// SPDX-FileCopyrightText: 2002-2026 PCSX2 Dev Team
// SPDX-License-Identifier: GPL-3.0+

#include "RemotePlay/RemotePlayServer.h"

#include "RemotePlay/RemotePlayCapture.h"

#include "Input/NetworkInputSource.h"

#include <QtCore/QCryptographicHash>
#include <QtCore/QJsonDocument>
#include <QtCore/QJsonObject>
#include <QtCore/QJsonParseError>
#include <QtCore/QRandomGenerator>
#include <QtCore/QTimer>
#include <QtNetwork/QAbstractSocket>
#include <QtNetwork/QHostAddress>
#include <QtNetwork/QTcpSocket>

#include <algorithm>
#include <cstring>

static const char* WEBSOCKET_GUID = "258EAFA5-E914-47DA-95CA-C5AB0DC85B11";

static const char* PAGE_HTML = R"HTML(<!DOCTYPE html>
<html lang="en">
<head>
<meta charset="utf-8">
<meta name="viewport" content="width=device-width, initial-scale=1, maximum-scale=1, user-scalable=no, viewport-fit=cover">
<meta name="theme-color" content="#000000">
<title>Litsx2 Remote Play</title>
<style>
html, body { margin: 0; padding: 0; width: 100%; height: 100%; background: #000; overflow: hidden; }
body { font-family: system-ui, -apple-system, "Segoe UI", sans-serif; -webkit-user-select: none; user-select: none; }
#stage { position: fixed; inset: 0; touch-action: none; }
#video { position: absolute; inset: 0; width: 100%; height: 100%; object-fit: contain; background: #000; }
#status { position: absolute; top: 8px; left: 50%; transform: translateX(-50%); color: #fff; background: rgba(0,0,0,0.6);
  padding: 4px 10px; border-radius: 10px; font-size: 12px; opacity: 0.9; pointer-events: none; }
#hud { position: absolute; inset: 0; display: flex; align-items: flex-end; justify-content: space-between;
  padding: 14px; box-sizing: border-box; pointer-events: none; }
.side { display: flex; flex-direction: column; align-items: center; gap: 10px; pointer-events: auto; }
.side.right { align-items: center; }
.mid { display: flex; flex-direction: column; align-items: center; gap: 10px; pointer-events: auto; padding-bottom: 8px; }
.row { display: flex; gap: 10px; align-items: center; }
.btn { display: flex; align-items: center; justify-content: center; color: #fff; font-weight: 600; font-size: 15px;
  background: rgba(255,255,255,0.14); border: 1px solid rgba(255,255,255,0.35); border-radius: 10px;
  width: 54px; height: 44px; box-sizing: border-box; touch-action: none; }
.btn.small { width: 62px; height: 32px; font-size: 11px; border-radius: 8px; }
.btn.trig { background: rgba(255,255,255,0.10); }
.btn.on { background: rgba(120,200,255,0.65); }
.dpad, .face { display: grid; grid-template-columns: repeat(3, 52px); grid-template-rows: repeat(3, 52px); }
.dpad .btn, .face .btn { width: 52px; height: 52px; border-radius: 12px; }
.dpad .u { grid-area: 1 / 2; }
.dpad .l { grid-area: 2 / 1; }
.dpad .r { grid-area: 2 / 3; }
.dpad .dn { grid-area: 3 / 2; }
.face .t { grid-area: 1 / 2; }
.face .l { grid-area: 2 / 1; }
.face .r { grid-area: 2 / 3; }
.face .b { grid-area: 3 / 2; }
.stick { width: 108px; height: 108px; border-radius: 50%; background: rgba(255,255,255,0.10);
  border: 1px solid rgba(255,255,255,0.30); position: relative; touch-action: none; }
.stick .knob { position: absolute; left: 50%; top: 50%; width: 44px; height: 44px; margin: -22px 0 0 -22px;
  border-radius: 50%; background: rgba(255,255,255,0.35); border: 1px solid rgba(255,255,255,0.55); }
@media (max-height: 420px) {
  .stick { width: 88px; height: 88px; }
  .dpad, .face { grid-template-columns: repeat(3, 44px); grid-template-rows: repeat(3, 44px); }
  .dpad .btn, .face .btn { width: 44px; height: 44px; }
  .btn { width: 48px; height: 38px; }
}
</style>
</head>
<body>
<div id="stage">
  <canvas id="video"></canvas>
  <div id="status">Connecting...</div>
  <div id="hud">
    <div class="side left">
      <div class="row"><div class="btn trig" data-axis="lt">L2</div><div class="btn" data-btn="8">L1</div></div>
      <div class="dpad">
        <div class="btn u" data-btn="0">&#9650;</div>
        <div class="btn l" data-btn="2">&#9664;</div>
        <div class="btn r" data-btn="3">&#9654;</div>
        <div class="btn dn" data-btn="1">&#9660;</div>
      </div>
      <div class="stick" id="stick-l"><div class="knob"></div></div>
    </div>
    <div class="mid">
      <div class="row"><div class="btn small" data-btn="5">SELECT</div><div class="btn small" data-btn="4">START</div></div>
      <div class="row"><div class="btn small" data-btn="6">L3</div><div class="btn small" data-btn="7">R3</div></div>
    </div>
    <div class="side right">
      <div class="row"><div class="btn" data-btn="9">R1</div><div class="btn trig" data-axis="rt">R2</div></div>
      <div class="face">
        <div class="btn t" data-btn="13">&#9651;</div>
        <div class="btn l" data-btn="12">&#9633;</div>
        <div class="btn r" data-btn="11">&#9675;</div>
        <div class="btn b" data-btn="10">&#10005;</div>
      </div>
      <div class="stick" id="stick-r"><div class="knob"></div></div>
    </div>
  </div>
</div>
<script>
(function () {
  "use strict";
  var canvas = document.getElementById("video");
  var ctx = canvas.getContext("2d");
  var statusEl = document.getElementById("status");
  var state = { b: 0, lx: 0, ly: 0, rx: 0, ry: 0, lt: 0, rt: 0 };
  var token = location.pathname.split("/").filter(function (p) { return p.length > 0; })[0] || "";
  var wsUrl = (location.protocol === "https:" ? "wss://" : "ws://") + location.host +
    "/ws?t=" + encodeURIComponent(token);
  var ws = null;
  var decoding = false;
  var gotFrame = false;
  var reconnectTimer = null;

  function setStatus(text, error) {
    statusEl.textContent = text;
    statusEl.style.background = error ? "rgba(120,0,0,0.7)" : "rgba(0,0,0,0.6)";
  }

  function connect() {
    setStatus("Connecting...");
    ws = new WebSocket(wsUrl);
    ws.binaryType = "blob";
    ws.onopen = function () { setStatus("Connected"); };
    ws.onclose = function () {
      setStatus("Disconnected - retrying", true);
      if (reconnectTimer) clearTimeout(reconnectTimer);
      reconnectTimer = setTimeout(connect, 2000);
    };
    ws.onerror = function () { setStatus("Connection error", true); };
    ws.onmessage = async function (event) {
      if (typeof event.data === "string") return;
      if (decoding) return;
      decoding = true;
      try {
        var bitmap = await createImageBitmap(event.data);
        if (canvas.width !== bitmap.width || canvas.height !== bitmap.height) {
          canvas.width = bitmap.width;
          canvas.height = bitmap.height;
        }
        ctx.drawImage(bitmap, 0, 0);
        bitmap.close();
        if (!gotFrame) { gotFrame = true; setStatus("Connected"); }
      } catch (e) {
      } finally {
        decoding = false;
      }
    };
  }

  function send() {
    if (ws && ws.readyState === 1) {
      ws.send(JSON.stringify({ t: "pad", pad: 0, b: state.b, lx: state.lx, ly: state.ly,
        rx: state.rx, ry: state.ry, lt: state.lt, rt: state.rt }));
    }
  }

  function bindButton(el) {
    if (el.dataset.btn !== undefined) {
      var bit = 1 << Number(el.dataset.btn);
      var press = function (e) {
        e.preventDefault();
        try { el.setPointerCapture(e.pointerId); } catch (err) {}
        state.b |= bit;
        el.classList.add("on");
      };
      var release = function (e) {
        e.preventDefault();
        state.b &= ~bit;
        el.classList.remove("on");
      };
      el.addEventListener("pointerdown", press);
      el.addEventListener("pointerup", release);
      el.addEventListener("pointercancel", release);
      el.addEventListener("lostpointercapture", release);
      el.addEventListener("contextmenu", function (e) { e.preventDefault(); });
    } else if (el.dataset.axis) {
      var key = el.dataset.axis;
      var pressAxis = function (e) {
        e.preventDefault();
        try { el.setPointerCapture(e.pointerId); } catch (err) {}
        state[key] = 32767;
        el.classList.add("on");
      };
      var releaseAxis = function (e) {
        e.preventDefault();
        state[key] = 0;
        el.classList.remove("on");
      };
      el.addEventListener("pointerdown", pressAxis);
      el.addEventListener("pointerup", releaseAxis);
      el.addEventListener("pointercancel", releaseAxis);
      el.addEventListener("lostpointercapture", releaseAxis);
      el.addEventListener("contextmenu", function (e) { e.preventDefault(); });
    }
  }

  function bindStick(el, xKey, yKey) {
    var knob = el.querySelector(".knob");
    var active = null;
    function update(e) {
      var rect = el.getBoundingClientRect();
      var dx = (e.clientX - (rect.left + rect.width / 2)) / (rect.width / 2);
      var dy = (e.clientY - (rect.top + rect.height / 2)) / (rect.height / 2);
      var len = Math.hypot(dx, dy);
      if (len > 1) { dx /= len; dy /= len; }
      state[xKey] = Math.round(dx * 32767);
      state[yKey] = Math.round(dy * 32767);
      knob.style.transform = "translate(" + (dx * 28) + "px, " + (dy * 28) + "px)";
    }
    el.addEventListener("pointerdown", function (e) {
      e.preventDefault();
      active = e.pointerId;
      try { el.setPointerCapture(e.pointerId); } catch (err) {}
      update(e);
    });
    el.addEventListener("pointermove", function (e) {
      if (active !== e.pointerId) return;
      e.preventDefault();
      update(e);
    });
    var end = function (e) {
      if (active !== e.pointerId) return;
      active = null;
      state[xKey] = 0;
      state[yKey] = 0;
      knob.style.transform = "";
    };
    el.addEventListener("pointerup", end);
    el.addEventListener("pointercancel", end);
    el.addEventListener("lostpointercapture", function (e) {
      if (active !== null) { active = null; state[xKey] = 0; state[yKey] = 0; knob.style.transform = ""; }
    });
  }

  Array.prototype.forEach.call(document.querySelectorAll("[data-btn],[data-axis]"), bindButton);
  bindStick(document.getElementById("stick-l"), "lx", "ly");
  bindStick(document.getElementById("stick-r"), "rx", "ry");

  document.addEventListener("contextmenu", function (e) { e.preventDefault(); });
  document.addEventListener("touchmove", function (e) { e.preventDefault(); }, { passive: false });
  window.addEventListener("resize", function () {
    canvas.style.width = "100%";
    canvas.style.height = "100%";
  });

  function resetInput() {
    state.b = 0; state.lx = 0; state.ly = 0; state.rx = 0; state.ry = 0; state.lt = 0; state.rt = 0;
    var pressed = document.querySelectorAll(".btn.on");
    for (var i = 0; i < pressed.length; i++) pressed[i].classList.remove("on");
    var knobs = document.querySelectorAll(".stick .knob");
    for (var j = 0; j < knobs.length; j++) knobs[j].style.transform = "";
  }
  window.addEventListener("blur", resetInput);
  document.addEventListener("visibilitychange", function () { if (document.hidden) resetInput(); });

  connect();
  setInterval(send, 16);
})();
</script>
</body>
</html>
)HTML";

RemotePlayServer::RemotePlayServer(QObject* parent)
	: QObject(parent)
{
	m_capture = std::make_unique<RemotePlayCapture>();
	m_frame_timer = new QTimer(this);
	m_frame_timer->setInterval(33);
	connect(m_frame_timer, &QTimer::timeout, this, &RemotePlayServer::pushFrame);
	connect(&m_server, &QTcpServer::newConnection, this, &RemotePlayServer::onNewConnection);
}

RemotePlayServer::~RemotePlayServer()
{
	Stop();
}

bool RemotePlayServer::Start(quint16 port, quintptr window_handle, QString* error)
{
	Stop();

	m_token = QString::fromLatin1(
		QByteArray::number(QRandomGenerator::global()->generate64(), 16).rightJustified(16, '0'));

	if (!m_server.listen(QHostAddress::AnyIPv4, port))
	{
		if (error)
			*error = QStringLiteral("Could not listen on port %1: %2").arg(port).arg(m_server.errorString());
		return false;
	}

	m_port = port;

	if (!m_capture->Start(window_handle, error))
	{
		m_server.close();
		m_port = 0;
		return false;
	}

	m_last_sequence = 0;
	m_frame_timer->start();
	return true;
}

void RemotePlayServer::Stop()
{
	if (m_frame_timer)
		m_frame_timer->stop();

	for (auto it = m_clients.begin(); it != m_clients.end(); ++it)
	{
		it.key()->disconnect(this);
		it.key()->abort();
		it.key()->deleteLater();
	}
	m_clients.clear();

	if (m_server.isListening())
		m_server.close();

	if (m_capture)
		m_capture->Stop();

	resetPads();
	m_token.clear();
	m_port = 0;
	m_last_sequence = 0;
}

bool RemotePlayServer::IsRunning() const
{
	return m_server.isListening();
}

QStringList RemotePlayServer::ClientAddresses() const
{
	QStringList ret;
	for (auto it = m_clients.begin(); it != m_clients.end(); ++it)
	{
		if (it->upgraded)
			ret.append(it.key()->peerAddress().toString());
	}
	return ret;
}

QString RemotePlayServer::LastCaptureError() const
{
	return m_capture ? m_capture->LastError() : QString();
}

void RemotePlayServer::onNewConnection()
{
	while (m_server.hasPendingConnections())
	{
		QTcpSocket* socket = m_server.nextPendingConnection();
		if (!socket)
			break;

		if (m_clients.size() >= 8)
		{
			socket->disconnectFromHost();
			socket->deleteLater();
			continue;
		}

		connectClient(socket);
	}
}

void RemotePlayServer::connectClient(QTcpSocket* socket)
{
	m_clients.insert(socket, ClientState());

	connect(socket, &QTcpSocket::readyRead, this, [this, socket]() { processClientData(socket); });
	connect(socket, &QTcpSocket::disconnected, this, [this, socket]() {
		auto it = m_clients.find(socket);
		if (it != m_clients.end())
		{
			if (it->pad >= 0)
				NetworkInputSource::ResetPad(static_cast<u32>(it->pad));
			m_clients.erase(it);
		}
		socket->deleteLater();
		Q_EMIT clientCountChanged(static_cast<int>(m_clients.size()));
	});

	Q_EMIT clientCountChanged(static_cast<int>(m_clients.size()));
}

void RemotePlayServer::processClientData(QTcpSocket* socket)
{
	auto it = m_clients.find(socket);
	if (it == m_clients.end())
		return;

	ClientState& state = it.value();
	state.buffer.append(socket->readAll());

	if (state.upgraded)
	{
		processWebSocketData(socket, state);
		return;
	}

	const int header_end = state.buffer.indexOf("\r\n\r\n");
	if (header_end < 0)
	{
		if (state.buffer.size() > 16384)
			socket->abort();
		return;
	}

	const QByteArray request = state.buffer.left(header_end + 4);
	state.buffer.remove(0, header_end + 4);
	handleHttpRequest(socket, state, request);

	if (state.upgraded)
		processWebSocketData(socket, state);
}

void RemotePlayServer::handleHttpRequest(QTcpSocket* socket, ClientState& state, const QByteArray& request)
{
	const QList<QByteArray> lines = request.split('\n');
	if (lines.isEmpty())
	{
		sendHttpResponse(socket, 400, "Bad Request", "text/plain", "Bad Request");
		return;
	}

	QByteArray request_line = lines.first().trimmed();
	const QList<QByteArray> request_parts = request_line.split(' ');
	if (request_parts.size() < 2 || request_parts[0] != "GET")
	{
		sendHttpResponse(socket, 400, "Bad Request", "text/plain", "Bad Request");
		return;
	}

	const QByteArray path = request_parts[1];

	QHash<QByteArray, QByteArray> headers;
	for (int i = 1; i < lines.size(); i++)
	{
		const QByteArray line = lines[i].trimmed();
		if (line.isEmpty())
			continue;
		const int colon = line.indexOf(':');
		if (colon <= 0)
			continue;
		headers.insert(line.left(colon).trimmed().toLower(), line.mid(colon + 1).trimmed());
	}

	const bool upgrade = headers.value("upgrade").toLower() == "websocket";

	if (upgrade)
	{
		const QByteArray key = headers.value("sec-websocket-key");
		const QByteArray token_prefix = ("/ws?t=" + m_token.toUtf8());
		if (key.isEmpty() || path != token_prefix)
		{
			sendHttpResponse(socket, 403, "Forbidden", "text/plain", "Forbidden");
			return;
		}

		sendWebSocketHandshake(socket, key);
		state.upgraded = true;
		return;
	}

	const QByteArray page_path = "/" + m_token.toUtf8() + "/";
	if (path == page_path || path == page_path.left(page_path.size() - 1))
	{
		sendHttpResponse(socket, 200, "OK", "text/html; charset=utf-8", QByteArray(PAGE_HTML));
	}
	else if (path == "/")
	{
		QByteArray redirect = "HTTP/1.1 302 Found\r\nLocation: " + page_path + "\r\nContent-Length: 0\r\nConnection: close\r\n\r\n";
		socket->write(redirect);
		socket->disconnectFromHost();
	}
	else
	{
		sendHttpResponse(socket, 404, "Not Found", "text/plain", "Not Found");
	}
}

void RemotePlayServer::processWebSocketData(QTcpSocket* socket, ClientState& state)
{
	for (;;)
	{
		if (state.buffer.size() < 2)
			return;

		const quint8 first = static_cast<quint8>(state.buffer.at(0));
		const quint8 second = static_cast<quint8>(state.buffer.at(1));
		const quint8 opcode = first & 0x0F;
		const bool masked = (second & 0x80) != 0;
		quint64 payload_length = second & 0x7F;
		int offset = 2;

		if (payload_length == 126)
		{
			if (state.buffer.size() < offset + 2)
				return;
			payload_length = (static_cast<quint8>(state.buffer.at(offset)) << 8) |
							 static_cast<quint8>(state.buffer.at(offset + 1));
			offset += 2;
		}
		else if (payload_length == 127)
		{
			if (state.buffer.size() < offset + 8)
				return;
			payload_length = 0;
			for (int i = 0; i < 8; i++)
				payload_length = (payload_length << 8) | static_cast<quint8>(state.buffer.at(offset + i));
			offset += 8;
		}

		if (payload_length > 65536)
		{
			socket->abort();
			return;
		}

		quint8 mask[4] = {0, 0, 0, 0};
		if (masked)
		{
			if (state.buffer.size() < offset + 4)
				return;
			std::memcpy(mask, state.buffer.constData() + offset, 4);
			offset += 4;
		}

		if (static_cast<quint64>(state.buffer.size()) < static_cast<quint64>(offset) + payload_length)
			return;

		QByteArray payload = state.buffer.mid(offset, static_cast<int>(payload_length));
		state.buffer.remove(0, offset + static_cast<int>(payload_length));

		if (masked)
		{
			for (int i = 0; i < payload.size(); i++)
				payload[i] = static_cast<char>(payload.at(i) ^ static_cast<char>(mask[i % 4]));
		}

		switch (opcode)
		{
			case 0x1:
				handleClientMessage(socket, state, payload);
				break;

			case 0x8:
				sendWebSocketFrame(socket, 0x8, QByteArray());
				socket->disconnectFromHost();
				return;

			case 0x9:
				sendWebSocketFrame(socket, 0xA, payload);
				break;

			default:
				break;
		}
	}
}

void RemotePlayServer::handleClientMessage(QTcpSocket* socket, ClientState& state, const QByteArray& payload)
{
	(void)socket;
	QJsonParseError parse_error;
	const QJsonDocument document = QJsonDocument::fromJson(payload, &parse_error);
	if (parse_error.error != QJsonParseError::NoError || !document.isObject())
		return;

	const QJsonObject object = document.object();
	if (object.value(QStringLiteral("t")).toString() != QStringLiteral("pad"))
		return;

	handlePadMessage(object, &state.pad);
}

void RemotePlayServer::handlePadMessage(const QJsonObject& object, int* pad_index)
{
	const int pad = std::clamp(object.value(QStringLiteral("pad")).toInt(0), 0,
		static_cast<int>(NetworkInputSource::NUM_CONTROLLERS) - 1);
	const u32 buttons = static_cast<u32>(std::clamp(object.value(QStringLiteral("b")).toInt(0), 0,
		(1 << NetworkInputSource::NUM_BUTTONS) - 1));

	s32 axes[NetworkInputSource::NUM_AXES];
	axes[NetworkInputSource::AXIS_LEFTX] =
		std::clamp(object.value(QStringLiteral("lx")).toInt(0), -32768, 32767);
	axes[NetworkInputSource::AXIS_LEFTY] =
		std::clamp(object.value(QStringLiteral("ly")).toInt(0), -32768, 32767);
	axes[NetworkInputSource::AXIS_RIGHTX] =
		std::clamp(object.value(QStringLiteral("rx")).toInt(0), -32768, 32767);
	axes[NetworkInputSource::AXIS_RIGHTY] =
		std::clamp(object.value(QStringLiteral("ry")).toInt(0), -32768, 32767);
	axes[NetworkInputSource::AXIS_LEFTTRIGGER] =
		std::clamp(object.value(QStringLiteral("lt")).toInt(0), 0, 32767);
	axes[NetworkInputSource::AXIS_RIGHTTRIGGER] =
		std::clamp(object.value(QStringLiteral("rt")).toInt(0), 0, 32767);

	*pad_index = pad;
	NetworkInputSource::SetPadState(static_cast<u32>(pad), buttons, axes);
}

void RemotePlayServer::resetPads()
{
	NetworkInputSource::ResetAllPads();
}

void RemotePlayServer::pushFrame()
{
	if (!m_capture)
		return;

	quint64 sequence = m_last_sequence;
	QByteArray frame;
	if (!m_capture->GetLatestFrame(&frame, &sequence))
		return;
	m_last_sequence = sequence;

	if (m_clients.isEmpty())
		return;

	const QByteArray websocket_frame = MakeFrame(0x2, frame);
	for (auto it = m_clients.begin(); it != m_clients.end(); ++it)
	{
		QTcpSocket* socket = it.key();
		if (!it->upgraded || socket->state() != QAbstractSocket::ConnectedState)
			continue;

		// Drop frames rather than queueing them up if the phone cannot keep up.
		if (socket->bytesToWrite() > (2 * 1024 * 1024))
			continue;

		socket->write(websocket_frame);
	}
}

void RemotePlayServer::sendHttpResponse(QTcpSocket* socket, int status, const char* reason,
	const QByteArray& content_type, const QByteArray& body)
{
	QByteArray response;
	response.reserve(body.size() + 128);
	response.append("HTTP/1.1 ");
	response.append(QByteArray::number(status));
	response.append(' ');
	response.append(reason);
	response.append("\r\nContent-Type: ");
	response.append(content_type);
	response.append("\r\nContent-Length: ");
	response.append(QByteArray::number(body.size()));
	response.append("\r\nCache-Control: no-store\r\nConnection: close\r\n\r\n");
	response.append(body);
	socket->write(response);
	socket->disconnectFromHost();
}

void RemotePlayServer::sendWebSocketHandshake(QTcpSocket* socket, const QByteArray& client_key)
{
	const QByteArray accept =
		QCryptographicHash::hash(client_key + WEBSOCKET_GUID, QCryptographicHash::Sha1).toBase64();

	QByteArray response;
	response.append("HTTP/1.1 101 Switching Protocols\r\n");
	response.append("Upgrade: websocket\r\n");
	response.append("Connection: Upgrade\r\n");
	response.append("Sec-WebSocket-Accept: ");
	response.append(accept);
	response.append("\r\n\r\n");
	socket->write(response);
}

QByteArray RemotePlayServer::MakeFrame(quint8 opcode, const QByteArray& payload)
{
	QByteArray frame;
	const quint64 length = static_cast<quint64>(payload.size());
	frame.reserve(static_cast<int>(length) + 10);
	frame.append(static_cast<char>(0x80 | opcode));

	if (length < 126)
	{
		frame.append(static_cast<char>(length));
	}
	else if (length <= 0xFFFF)
	{
		frame.append(static_cast<char>(126));
		frame.append(static_cast<char>((length >> 8) & 0xFF));
		frame.append(static_cast<char>(length & 0xFF));
	}
	else
	{
		frame.append(static_cast<char>(127));
		for (int i = 7; i >= 0; i--)
			frame.append(static_cast<char>((length >> (i * 8)) & 0xFF));
	}

	frame.append(payload);
	return frame;
}

void RemotePlayServer::sendWebSocketFrame(QTcpSocket* socket, quint8 opcode, const QByteArray& payload)
{
	if (socket->state() != QAbstractSocket::ConnectedState)
		return;

	socket->write(MakeFrame(opcode, payload));
}

#include "moc_RemotePlayServer.cpp"
