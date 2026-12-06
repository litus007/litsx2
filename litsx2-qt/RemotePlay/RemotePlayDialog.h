// SPDX-FileCopyrightText: 2002-2026 PCSX2 Dev Team
// SPDX-License-Identifier: GPL-3.0+

#pragma once

#include <QtWidgets/QDialog>

#include <functional>

class QCloseEvent;
class QLabel;
class QPushButton;
class QSpinBox;
class QTimer;

class RemotePlayServer;

/// Small dialog which starts the Remote Play server for the current render
/// window and shows the URL to open on the phone or tablet.
class RemotePlayDialog final : public QDialog
{
	Q_OBJECT

public:
	explicit RemotePlayDialog(std::function<quintptr()> window_handle_getter, QWidget* parent = nullptr);
	~RemotePlayDialog() override;

protected:
	void closeEvent(QCloseEvent* event) override;

private Q_SLOTS:
	void onStartClicked();
	void onStopClicked();
	void updateStatus();

private:
	void updateUi();
	void stopServer();

	RemotePlayServer* m_server;
	std::function<quintptr()> m_window_handle_getter;

	QSpinBox* m_port_edit;
	QLabel* m_url_label;
	QLabel* m_clients_label;
	QLabel* m_status_label;
	QPushButton* m_start_button;
	QPushButton* m_stop_button;
	QTimer* m_status_timer;
};
