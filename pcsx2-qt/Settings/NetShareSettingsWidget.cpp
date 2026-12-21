// SPDX-FileCopyrightText: 2026 Litsx2 Contributors
// SPDX-License-Identifier: GPL-3.0+

#include "NetShareSettingsWidget.h"
#include "SettingsWindow.h"

#include "pcsx2/NetShare.h"

#include <QtCore/QSignalBlocker>
#include <QtWidgets/QHBoxLayout>
#include <QtWidgets/QVBoxLayout>

namespace
{
	constexpr const char* SECTION = "EmuCore/NetShare";
	constexpr bool DEFAULT_ENABLED = false;
	constexpr int DEFAULT_PORT = 8090;
} // namespace

NetShareSettingsWidget::NetShareSettingsWidget(SettingsWindow* settings_dialog, QWidget* parent)
	: SettingsWidget(settings_dialog, parent)
{
	buildUi();
	reload();
}

NetShareSettingsWidget::~NetShareSettingsWidget() = default;

void NetShareSettingsWidget::buildUi()
{
	QWidget* contents = new QWidget(this);
	QVBoxLayout* layout = new QVBoxLayout(contents);

	QLabel* intro = new QLabel(
		tr("Offer the folders your game list already scans to the other Litsx2 instances on the local "
		   "network. Another device finds this one in Settings > Network > Find games nearby and plays "
		   "a disc straight from here: nothing is copied, and no share, user name or password is needed."),
		contents);
	intro->setWordWrap(true);
	layout->addWidget(intro);

	m_enabled = new QCheckBox(tr("Share this computer's game folders on the local network"), contents);
	m_enabled->setObjectName(QStringLiteral("netShareEnabled"));
	layout->addWidget(m_enabled);

	m_port_label = new QLabel(tr("Port"), contents);
	m_port = new QSpinBox(contents);
	m_port->setObjectName(QStringLiteral("netSharePort"));
	m_port->setRange(1024, 65535);
	m_port->setValue(DEFAULT_PORT);
	m_port->setToolTip(tr("The other device finds this port on its own. Change it only when something else uses it."));
	QHBoxLayout* row = new QHBoxLayout();
	row->addWidget(m_port_label);
	row->addWidget(m_port);
	row->addStretch(1);
	layout->addLayout(row);

	m_status = new QLabel(contents);
	m_status->setWordWrap(true);
	layout->addWidget(m_status);

	QLabel* note = new QLabel(
		tr("Only this network can reach it while Litsx2 is open. The folders are read-only for the other device."),
		contents);
	note->setWordWrap(true);
	layout->addWidget(note);
	layout->addStretch(1);

	addTab(QString(), contents);

	connect(m_enabled, &QCheckBox::checkStateChanged, this, [this](Qt::CheckState state) {
		dialog()->setBoolSettingValue(SECTION, "Enabled", state == Qt::Checked);
		NetShare::ApplySettings();
		updateEnabledState();
	});
	connect(m_port, &QSpinBox::valueChanged, this, [this](int value) {
		dialog()->setIntSettingValue(SECTION, "Port", value);
		NetShare::ApplySettings();
	});
}

void NetShareSettingsWidget::showEvent(QShowEvent* event)
{
	SettingsWidget::showEvent(event);
	reload();
}

void NetShareSettingsWidget::reload()
{
	const QSignalBlocker b1(m_enabled);
	const QSignalBlocker b2(m_port);
	m_enabled->setChecked(dialog()->getBoolValue(SECTION, "Enabled", DEFAULT_ENABLED).value_or(DEFAULT_ENABLED));
	m_port->setValue(dialog()->getIntValue(SECTION, "Port", DEFAULT_PORT).value_or(DEFAULT_PORT));
	updateEnabledState();
}

void NetShareSettingsWidget::updateEnabledState()
{
	const bool enabled = m_enabled->isChecked();
	m_port_label->setEnabled(enabled);
	m_port->setEnabled(enabled);
	m_status->setText(enabled ? tr("Sharing while Litsx2 is open, on port %1.").arg(m_port->value())
							  : tr("Off. Nothing is shared."));
}

#include "moc_NetShareSettingsWidget.cpp"
