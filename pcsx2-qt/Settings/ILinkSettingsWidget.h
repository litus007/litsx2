// SPDX-FileCopyrightText: 2026 Litsx2 Contributors
// SPDX-License-Identifier: GPL-3.0+

#pragma once

#include "SettingsWidget.h"

class QCheckBox;
class QComboBox;
class QLabel;
class QLineEdit;
class QSpinBox;

// Settings for the emulated i.Link port (HLE of the PS2 `ilink` module, sce1394 API).
// Stored in [EmuCore/iLink]. Two instances link over UDP; the host is node 0 and the
// guest is node 1. The transport is created when a VM starts, so changes apply there.
class ILinkSettingsWidget final : public SettingsWidget
{
	Q_OBJECT

public:
	ILinkSettingsWidget(SettingsWindow* settings_dialog, QWidget* parent);
	~ILinkSettingsWidget() override;

protected:
	void showEvent(QShowEvent* event) override;

private:
	void buildUi();
	void reload();
	void updateEnabledState();

	QCheckBox* m_enabled = nullptr;
	QCheckBox* m_auto = nullptr;
	QComboBox* m_role = nullptr;
	QLabel* m_role_label = nullptr;
	QLineEdit* m_address = nullptr;
	QLabel* m_address_label = nullptr;
	QSpinBox* m_port = nullptr;
	QLabel* m_port_label = nullptr;
	QSpinBox* m_peer_id = nullptr;
	QLabel* m_peer_id_label = nullptr;
};
