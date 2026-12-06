// SPDX-FileCopyrightText: 2002-2026 PCSX2 Dev Team
// SPDX-License-Identifier: GPL-3.0+

#pragma once

#include <QtCore/QByteArray>
#include <QtCore/QMutex>
#include <QtCore/QString>

#include <atomic>
#include <condition_variable>
#include <mutex>
#include <thread>

/// Captures the client area of a native window with DXGI Desktop Duplication,
/// converts it to JPEG on a worker thread, and keeps the latest frame around for
/// the Remote Play server.
class RemotePlayCapture
{
public:
	RemotePlayCapture();
	~RemotePlayCapture();

	/// Checks whether video capture is available on this platform.
	static bool IsSupported();

	/// Starts capturing the given native window handle. Returns false if the
	/// capture could not be initialized.
	bool Start(quintptr window_handle, QString* error);
	void Stop();

	bool IsRunning() const { return m_running.load(std::memory_order_relaxed); }

	/// Returns the last error reported by the capture thread, if any.
	QString LastError();

	/// Copies the most recent frame if it is newer than *sequence.
	bool GetLatestFrame(QByteArray* data, quint64* sequence);

private:
	void ThreadEntry(quintptr window_handle);
	void PublishFrame(const QByteArray& jpeg);
	void SetError(const QString& error);
	void ReportStartResult(bool success, const QString& error);

	std::thread m_thread;
	std::atomic<bool> m_stop_requested{false};
	std::atomic<bool> m_running{false};

	std::mutex m_start_mutex;
	std::condition_variable m_start_cv;
	bool m_start_completed = false;
	bool m_start_success = false;
	QString m_start_error;

	QMutex m_frame_mutex;
	QByteArray m_frame;
	quint64 m_frame_sequence = 0;
	QString m_last_error;
};
