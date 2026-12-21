// SPDX-FileCopyrightText: 2026 Litsx2 Contributors
// SPDX-License-Identifier: GPL-3.0+

#include "LowSpecSettingsWidget.h"
#include "LowSpecPreset.h"
#include "SettingsWindow.h"

#include <QtCore/QSignalBlocker>
#include <QtWidgets/QVBoxLayout>

LowSpecSettingsWidget::LowSpecSettingsWidget(SettingsWindow* settings_dialog, QWidget* parent)
	: SettingsWidget(settings_dialog, parent)
{
	buildUi();
	reload();
}

LowSpecSettingsWidget::~LowSpecSettingsWidget() = default;

void LowSpecSettingsWidget::buildUi()
{
	QWidget* contents = new QWidget(this);
	QVBoxLayout* layout = new QVBoxLayout(contents);

	QLabel* intro = new QLabel(
		tr("A cheap profile for old computers with little memory, such as a 2 GB laptop with an Intel Atom "
		   "or another low-power processor. It lowers the emulated CPU clock, keeps the extra emulator "
		   "threads off, reads discs faster and draws at the console's own resolution with the lightest "
		   "blending. Automatic performance tuning is turned on too, so the emulator can lower the clock "
		   "more in heavy scenes."),
		contents);
	intro->setWordWrap(true);
	layout->addWidget(intro);

	const LowSpecPreset::Machine machine = LowSpecPreset::Detect();
	m_machine = new QLabel(
		tr("This computer: %1 GB of RAM, %2 CPU threads.").arg(machine.memory_mb / 1024.0, 0, 'f', 1).arg(machine.threads),
		contents);
	m_machine->setWordWrap(true);
	layout->addWidget(m_machine);

	m_enabled = new QCheckBox(tr("Low-resource mode"), contents);
	m_enabled->setObjectName(QStringLiteral("lowSpecMode"));
	layout->addWidget(m_enabled);

	m_detail = new QLabel(contents);
	m_detail->setWordWrap(true);
	layout->addWidget(m_detail);

	QLabel* note = new QLabel(
		tr("This changes settings on the Emulation, Graphics and Performance pages; the other pages show "
		   "the new values the next time they are opened. Turning it off puts those settings back to their "
		   "defaults. Expect sound and timing glitches in some games: the emulated CPU runs at half its speed."),
		contents);
	note->setWordWrap(true);
	layout->addWidget(note);
	layout->addStretch(1);

	addTab(QString(), contents);

	connect(m_enabled, &QCheckBox::checkStateChanged, this, [this](Qt::CheckState state) {
		const bool enabled = state == Qt::Checked;
		LowSpecPreset::ApplyToBase(enabled);
		updateDetail();
	});
}

void LowSpecSettingsWidget::showEvent(QShowEvent* event)
{
	SettingsWidget::showEvent(event);
	reload();
}

void LowSpecSettingsWidget::reload()
{
	const QSignalBlocker blocker(m_enabled);
	m_enabled->setChecked(LowSpecPreset::IsEnabled());
	updateDetail();
}

void LowSpecSettingsWidget::updateDetail()
{
	m_detail->setText(m_enabled->isChecked()
			? tr("On: half emulated CPU clock, one frame skipped, extra threads off, native resolution, "
				 "minimum blending, no texture preloading, automatic performance tuning on.")
			: tr("Off: the emulator uses its usual settings."));
}

#include "moc_LowSpecSettingsWidget.cpp"
