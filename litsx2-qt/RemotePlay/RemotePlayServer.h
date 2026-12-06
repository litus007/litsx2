// SPDX-FileCopyrightText: 2002-2026 PCSX2 Dev Team
// SPDX-License-Identifier: GPL-3.0+

#pragma once

#include <QtCore/QByteArray>
#include <QtCore/QHash>
#include <QtCore/QObject>
#include <QtCore/QString>
#include <QtCore/QStringList>
#include <QtNetwork/QTcpServer>

#include <memory>

class QJsonObject;
class QTcpSocket;
class QTimer;
class RemotePlayCapture;

/// Serves the Remote Play web page and streams the captured video over a
/// WebSocket, while turning the messages received from the browser into
/// NetworkInputSource pad state.
class RemotePlayServer final : public QObject
{
	Q_OBJECT

public:
	explicit RemotePlayServer(QObject* parent = nullptr);
	~RemotePlayServer() override;

	bool Start(quint16 port, quintptr window_handle, QString* error);
	void Stop();

	bool IsRunning() const;
	QString Token() const { return m_token; }
	int ClientCount() const { return m_clients.size(); }
	QStringList ClientAddresses() const;
	QString LastCaptureError() const;

Q_SIGNALS:
	void clientCountChanged(int count);

private Q_SLOTS:
	void onNewConnection();
	void pushFrame();

private:
	struct ClientState
	{
		QByteArray buffer;
		bool upgraded = false;
		int pad = -1;
	};

	void connectClient(QTcpSocket* socket);
	void processClientData(QTcpSocket* socket);
	void handleHttpRequest(QTcpSocket* socket, ClientState& state, const QByteArray& request);
	void processWebSocketData(QTcpSocket* socket, ClientState& state);
	void handleClientMessage(QTcpSocket* socket, ClientState& state, const QByteArray& payload);
	void handlePadMessage(const QJsonObject& object, int* pad_index);

	static void sendHttpResponse(QTcpSocket* socket, int status, const char* reason, const QByteArray& content_type,
		const QByteArray& body);
	static void sendWebSocketHandshake(QTcpSocket* socket, const QByteArray& client_key);
	static void sendWebSocketFrame(QTcpSocket* socket, quint8 opcode, const QByteArray& payload);
	static QByteArray MakeFrame(quint8 opcode, const QByteArray& payload);

	void resetPads();

	QTcpServer m_server;
	QTimer* m_frame_timer = nullptr;
	QHash<QTcpSocket*, ClientState> m_clients;
	std::unique_ptr<RemotePlayCapture> m_capture;

	QString m_token;
	quint16 m_port = 0;
	quint64 m_last_sequence = 0;
};
