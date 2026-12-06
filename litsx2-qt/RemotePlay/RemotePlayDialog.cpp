// SPDX-FileCopyrightText: 2002-2026 PCSX2 Dev Team
// SPDX-License-Identifier: GPL-3.0+

#include "RemotePlay/RemotePlayDialog.h"

#include "RemotePlay/RemotePlayServer.h"

#include <QtCore/QTimer>
#include <QtCore/QStringList>
#include <QtGui/QCloseEvent>
#include <QtNetwork/QAbstractSocket>
#include <QtNetwork/QHostAddress>
#include <QtNetwork/QNetworkAddressEntry>
#include <QtNetwork/QNetworkInterface>
#include <QtWidgets/QHBoxLayout>
#include <QtWidgets/QLabel>
#include <QtWidgets/QPushButton>
#include <QtWidgets/QSpinBox>
#include <QtWidgets/QVBoxLayout>

static constexpr quint16 DEFAULT_PORT = 8099;

RemotePlayDialog::RemotePlayDialog(std::function<quintptr()> window_handle_getter, QWidget* parent)
	: QDialog(parent)
	, m_window_handle_getter(std::move(window_handle_getter))
{
	setWindowTitle(tr("Remote Play (LAN)"));
	setMinimumWidth(460);

	m_server = new RemotePlayServer(this);

	QLabel* description = new QLabel(
		tr("Streams the game to a browser on the same network and uses that device as a controller.\n\n"
		   "Start a game first, then press Start.\n"
		   "1. Open one of the addresses below on your phone or tablet.\n"
		   "2. In Tools > Controller Settings, use Automatic Mapping for the \"Network-0\" device.\n"
		   "3. Keep the PCSX2 window visible on the desktop; minimized windows cannot be captured."),
		this);
	description->setWordWrap(true);

	m_port_edit = new QSpinBox(this);
	m_port_edit->setRange(1024, 65535);
	m_port_edit->setValue(DEFAULT_PORT);

	m_start_button = new QPushButton(tr("Start"), this);
	m_stop_button = new QPushButton(tr("Stop"), this);
	m_stop_button->setEnabled(false);

	QHBoxLayout* port_layout = new QHBoxLayout();
	port_layout->addWidget(new QLabel(tr("Port:"), this));
	port_layout->addWidget(m_port_edit);
	port_layout->addStretch(1);
	port_layout->addWidget(m_start_button);
	port_layout->addWidget(m_stop_button);

	m_url_label = new QLabel(tr("Not running."), this);
	m_url_label->setTextInteractionFlags(Qt::TextSelectableByMouse);
	m_url_label->setWordWrap(true);

	m_clients_label = new QLabel(tr("Clients: 0"), this);
	m_status_label = new QLabel(QString(), this);
	m_status_label->setWordWrap(true);

	QVBoxLayout* layout = new QVBoxLayout(this);
	layout->addWidget(description);
	layout->addLayout(port_layout);
	layout->addWidget(m_url_label);
	layout->addWidget(m_clients_label);
	layout->addWidget(m_status_label);

	connect(m_start_button, &QPushButton::clicked, this, &RemotePlayDialog::onStartClicked);
	connect(m_stop_button, &QPushButton::clicked, this, &RemotePlayDialog::onStopClicked);
	connect(m_server, &RemotePlayServer::clientCountChanged, this, &RemotePlayDialog::updateStatus);

	m_status_timer = new QTimer(this);
	m_status_timer->setInterval(1000);
	connect(m_status_timer, &QTimer::timeout, this, &RemotePlayDialog::updateStatus);
	m_status_timer->start();
}

RemotePlayDialog::~RemotePlayDialog()
{
	stopServer();
}

void RemotePlayDialog::closeEvent(QCloseEvent* event)
{
	stopServer();
	QDialog::closeEvent(event);
}

void RemotePlayDialog::onStartClicked()
{
	if (m_server->IsRunning())
		return;

	QString error;
	const quintptr window_handle = m_window_handle_getter ? m_window_handle_getter() : 0;
	if (!m_server->Start(static_cast<quint16>(m_port_edit->value()), window_handle, &error))
	{
		m_status_label->setText(tr("Failed to start: %1").arg(error));
		m_url_label->setText(tr("Not running."));
		return;
	}

	m_status_label->clear();
	updateUi();
}

void RemotePlayDialog::onStopClicked()
{
	stopServer();
	updateUi();
}

void RemotePlayDialog::stopServer()
{
	if (m_server)
		m_server->Stop();
}

void RemotePlayDialog::updateStatus()
{
	if (!m_server->IsRunning())
		return;

	m_clients_label->setText(tr("Clients: %1").arg(m_server->ClientCount()));

	const QString capture_error = m_server->LastCaptureError();
	if (!capture_error.isEmpty())
		m_status_label->setText(tr("Capture problem: %1").arg(capture_error));
}

void RemotePlayDialog::updateUi()
{
	const bool running = m_server->IsRunning();
	m_start_button->setEnabled(!running);
	m_stop_button->setEnabled(running);
	m_port_edit->setEnabled(!running);

	if (!running)
	{
		m_url_label->setText(tr("Not running."));
		m_clients_label->setText(tr("Clients: 0"));
		m_status_label->clear();
		return;
	}

	QStringList urls;
	const quint16 port = static_cast<quint16>(m_port_edit->value());
	const QList<QNetworkInterface> interfaces = QNetworkInterface::allInterfaces();
	for (const QNetworkInterface& iface : interfaces)
	{
		const QNetworkInterface::InterfaceFlags flags = iface.flags();
		if (!(flags & QNetworkInterface::IsUp) || !(flags & QNetworkInterface::IsRunning) ||
			(flags & QNetworkInterface::IsLoopBack))
		{
			continue;
		}

		const QList<QNetworkAddressEntry> entries = iface.addressEntries();
		for (const QNetworkAddressEntry& entry : entries)
		{
			if (entry.ip().protocol() != QAbstractSocket::IPv4Protocol || entry.ip().isLoopback())
				continue;

			urls.append(QStringLiteral("http://%1:%2/%3/")
							.arg(entry.ip().toString())
							.arg(port)
							.arg(m_server->Token()));
		}
	}

	if (urls.isEmpty())
		urls.append(tr("No LAN address found. Check your network connection."));

	m_url_label->setText(urls.join(QLatin1Char('\n')));
	updateStatus();
}

#include "moc_RemotePlayDialog.cpp"
