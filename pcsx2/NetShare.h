// SPDX-FileCopyrightText: 2026 Litsx2 Contributors
// SPDX-License-Identifier: GPL-3.0+

#pragma once

#include "common/Pcsx2Types.h"

/**
 * Shares this machine's game folders with the other Litsx2 instances on the local network.
 *
 * The player already told Litsx2 where the games are (Game List -> Search Directory). This turns
 * those same folders into a read-only WebDAV endpoint, so an Android build can open a disc image
 * from this machine without anybody setting up an SMB share, a user name or a password. The
 * endpoint is announced by a small UDP broadcast, which is what the other device discovers.
 *
 * Off unless "EmuCore/NetShare/Enabled" is true.
 */
namespace NetShare
{
	/// Reads the settings and starts or stops the server. Safe to call as often as wanted.
	void ApplySettings();

	bool IsRunning();

	/// The HTTP port in use, or 0 when the server is off.
	u16 GetPort();
} // namespace NetShare
