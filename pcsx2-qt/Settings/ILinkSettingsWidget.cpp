// SPDX-FileCopyrightText: 2026 Litsx2 Contributors
// SPDX-License-Identifier: GPL-3.0+

#include "ILinkSettingsWidget.h"
#include "SettingsWindow.h"

#include <QtCore/QSignalBlocker>
#include <QtWidgets/QCheckBox>
#include <QtWidgets/QComboBox>
#include <QtWidgets/QGridLayout>
#include <QtWidgets/QLabel>
#include <QtWidgets/QLineEdit>
#include <QtWidgets/QSpinBox>
#include <QtWidgets/QVBoxLayout>

#include <cstdio>

namespace
{
	constexpr const char* SECTION = "EmuCore/iLink";
	constexpr bool DEFAULT_ENABLED = true;
	constexpr bool DEFAULT_AUTO = true;
	constexpr bool DEFAULT_HOST = false;
	constexpr const char* DEFAULT_ADDRESS = "127.0.0.1";
	constexpr int DEFAULT_PORT = 19073;
	constexpr int DEFAULT_PEER_ID = 2;

	bool IsValidIPv4(const QString& text)
	{
		unsigned a, b, c, d;
		char tail;
		const QByteArray bytes = text.toLatin1();
		return std::sscanf(bytes.constData(), "%u.%u.%u.%u%c", &a, &b, &c, &d, &tail) == 4 &&
			   a <= 255 && b <= 255 && c <= 255 && d <= 255;
	}
} // namespace

ILinkSettingsWidget::ILinkSettingsWidget(SettingsWindow* settings_dialog, QWidget* parent)
	: SettingsWidget(settings_dialog, parent)
{
	buildUi();
	reload();
}

ILinkSettingsWidget::~ILinkSettingsWidget() = default;

void ILinkSettingsWidget::buildUi()
{
	QWidget* contents = new QWidget(this);
	QVBoxLayout* layout = new QVBoxLayout(contents);

	QLabel* intro = new QLabel(
		tr("Link two copies of Litsx2 over UDP with an emulated i.Link port (HLE of the sce1394 API), for the "
		   "link mode of Time Crisis 2 and 3. It is on by default: start the game on both devices on the same "
		   "network and they find each other. One becomes the host (node 0) and the other the guest (node 1) "
		   "automatically."),
		contents);
	intro->setWordWrap(true);
	layout->addWidget(intro);

	m_enabled = new QCheckBox(tr("Enable the emulated i.Link port"), contents);
	m_enabled->setObjectName(QStringLiteral("iLinkEnabled"));
	layout->addWidget(m_enabled);

	m_auto = new QCheckBox(tr("Automatic connection"), contents);
	m_auto->setObjectName(QStringLiteral("iLinkAuto"));
	m_auto->setToolTip(tr("Choose the role and find the other device on the local network by itself. "
						  "Turn it off only if you need to set the role, address and port by hand."));
	layout->addWidget(m_auto);

	QGridLayout* grid = new QGridLayout();
	grid->setColumnStretch(1, 1);

	m_role_label = new QLabel(tr("Connection role"), contents);
	m_role = new QComboBox(contents);
	m_role->setObjectName(QStringLiteral("iLinkRole"));
	m_role->addItem(tr("Host (node 0)"));
	m_role->addItem(tr("Guest (node 1)"));
	grid->addWidget(m_role_label, 0, 0);
	grid->addWidget(m_role, 0, 1);

	m_address_label = new QLabel(tr("Host IPv4 address"), contents);
	m_address = new QLineEdit(contents);
	m_address->setObjectName(QStringLiteral("iLinkAddress"));
	m_address->setPlaceholderText(QString::fromLatin1(DEFAULT_ADDRESS));
	grid->addWidget(m_address_label, 1, 0);
	grid->addWidget(m_address, 1, 1);

	m_port_label = new QLabel(tr("UDP port"), contents);
	m_port = new QSpinBox(contents);
	m_port->setObjectName(QStringLiteral("iLinkPort"));
	m_port->setRange(1024, 65535);
	m_port->setValue(DEFAULT_PORT);
	grid->addWidget(m_port_label, 2, 0);
	grid->addWidget(m_port, 2, 1);

	m_peer_id_label = new QLabel(tr("Instance ID"), contents);
	m_peer_id = new QSpinBox(contents);
	m_peer_id->setObjectName(QStringLiteral("iLinkPeerId"));
	m_peer_id->setRange(1, 65533);
	m_peer_id->setValue(DEFAULT_PEER_ID);
	m_peer_id->setToolTip(tr("Identity used for the emulated EUI-64. Give each side a different value."));
	grid->addWidget(m_peer_id_label, 3, 0);
	grid->addWidget(m_peer_id, 3, 1);

	layout->addLayout(grid);

	QLabel* note = new QLabel(tr("Changes apply when a game or the BIOS starts."), contents);
	note->setWordWrap(true);
	layout->addWidget(note);
	layout->addStretch(1);

	addTab(QString(), contents);

	connect(m_enabled, &QCheckBox::checkStateChanged, this, [this](Qt::CheckState state) {
		dialog()->setBoolSettingValue(SECTION, "Enabled", state == Qt::Checked);
		updateEnabledState();
	});
	connect(m_auto, &QCheckBox::checkStateChanged, this, [this](Qt::CheckState state) {
		dialog()->setBoolSettingValue(SECTION, "Auto", state == Qt::Checked);
		updateEnabledState();
	});
	connect(m_role, &QComboBox::currentIndexChanged, this, [this](int index) {
		dialog()->setBoolSettingValue(SECTION, "Host", index == 0);
		updateEnabledState();
	});
	connect(m_address, &QLineEdit::editingFinished, this, [this]() {
		QString text = m_address->text().trimmed();
		if (text.isEmpty())
			text = QString::fromLatin1(DEFAULT_ADDRESS);
		if (!IsValidIPv4(text))
		{
			text = QString::fromLatin1(DEFAULT_ADDRESS);
		}
		QSignalBlocker blocker(m_address);
		m_address->setText(text);
		dialog()->setStringSettingValue(SECTION, "Address", text.toLatin1().constData());
	});
	connect(m_port, &QSpinBox::valueChanged, this, [this](int value) {
		dialog()->setIntSettingValue(SECTION, "Port", value);
	});
	connect(m_peer_id, &QSpinBox::valueChanged, this, [this](int value) {
		dialog()->setIntSettingValue(SECTION, "PeerId", value);
	});
}

void ILinkSettingsWidget::showEvent(QShowEvent* event)
{
	SettingsWidget::showEvent(event);
	reload();
}

void ILinkSettingsWidget::reload()
{
	const QSignalBlocker b0(m_auto);
	const QSignalBlocker b1(m_enabled);
	const QSignalBlocker b2(m_role);
	const QSignalBlocker b3(m_address);
	const QSignalBlocker b4(m_port);
	const QSignalBlocker b5(m_peer_id);

	m_enabled->setChecked(dialog()->getBoolValue(SECTION, "Enabled", DEFAULT_ENABLED).value_or(DEFAULT_ENABLED));
	m_auto->setChecked(dialog()->getBoolValue(SECTION, "Auto", DEFAULT_AUTO).value_or(DEFAULT_AUTO));
	m_role->setCurrentIndex(dialog()->getBoolValue(SECTION, "Host", DEFAULT_HOST).value_or(DEFAULT_HOST) ? 0 : 1);
	m_address->setText(QString::fromUtf8(
		dialog()->getStringValue(SECTION, "Address", DEFAULT_ADDRESS).value_or(DEFAULT_ADDRESS).c_str()));
	m_port->setValue(dialog()->getIntValue(SECTION, "Port", DEFAULT_PORT).value_or(DEFAULT_PORT));
	m_peer_id->setValue(dialog()->getIntValue(SECTION, "PeerId", DEFAULT_PEER_ID).value_or(DEFAULT_PEER_ID));

	updateEnabledState();
}

void ILinkSettingsWidget::updateEnabledState()
{
	const bool enabled = m_enabled->isChecked();
	const bool auto_mode = m_auto->isChecked();
	const bool manual = enabled && !auto_mode;
	const bool guest = m_role->currentIndex() == 1;

	m_auto->setEnabled(enabled);
	m_role_label->setVisible(manual);
	m_role->setVisible(manual);
	m_role->setEnabled(manual);
	m_address_label->setVisible(manual && guest);
	m_address->setVisible(manual && guest);
	m_port_label->setVisible(manual);
	m_port->setVisible(manual);
	m_peer_id_label->setVisible(manual);
	m_peer_id->setVisible(manual);
	// The port is still shown in automatic mode, read-only, so both sides know it is 19073.
	m_port_label->setVisible(enabled);
	m_port->setVisible(enabled);
	m_port->setEnabled(manual);
	m_port_label->setEnabled(enabled);
}

#include "moc_ILinkSettingsWidget.cpp"
