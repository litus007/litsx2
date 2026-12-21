// SPDX-FileCopyrightText: 2026 Litsx2 Contributors
// SPDX-License-Identifier: GPL-3.0+

#pragma once

#include "SettingsWidget.h"

#include <QtWidgets/QCheckBox>
#include <QtWidgets/QLabel>
#include <QtWidgets/QSpinBox>
#include <QtWidgets/QWidget>

/// Shares the folders the game list already scans with the other Litsx2 instances on the local
/// network, so an Android build can open a disc from this computer without an SMB share, a user
/// name or a password.
class NetShareSettingsWidget final : public SettingsWidget
{
	Q_OBJECT

public:
	NetShareSettingsWidget(SettingsWindow* settings_dialog, QWidget* parent);
	~NetShareSettingsWidget() override;

protected:
	void showEvent(QShowEvent* event) override;

private:
	void buildUi();
	void reload();
	void updateEnabledState();

	QCheckBox* m_enabled = nullptr;
	QLabel* m_port_label = nullptr;
	QSpinBox* m_port = nullptr;
	QLabel* m_status = nullptr;
};
