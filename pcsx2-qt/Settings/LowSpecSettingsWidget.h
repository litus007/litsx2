// SPDX-FileCopyrightText: 2026 Litsx2 Contributors
// SPDX-License-Identifier: GPL-3.0+

#pragma once

#include "SettingsWidget.h"

#include <QtWidgets/QCheckBox>
#include <QtWidgets/QLabel>
#include <QtWidgets/QWidget>

/// The low-resource profile: one switch for a machine with little RAM and a slow CPU.
class LowSpecSettingsWidget final : public SettingsWidget
{
	Q_OBJECT

public:
	LowSpecSettingsWidget(SettingsWindow* settings_dialog, QWidget* parent);
	~LowSpecSettingsWidget() override;

protected:
	void showEvent(QShowEvent* event) override;

private:
	void buildUi();
	void reload();
	void updateDetail();

	QCheckBox* m_enabled = nullptr;
	QLabel* m_machine = nullptr;
	QLabel* m_detail = nullptr;
};
