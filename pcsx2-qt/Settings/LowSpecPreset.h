// SPDX-FileCopyrightText: 2026 Litsx2 Contributors
// SPDX-License-Identifier: GPL-3.0+

#pragma once

#include <cstdint>

/**
 * The low-resource profile: one switch that writes a set of settings known to be cheap into the
 * base configuration, so a machine with little RAM and a slow CPU (a 2 GB laptop with an Intel
 * Atom, for example) can still get a playable picture.
 *
 * It turns the emulated EE down (50 % clock plus one frame skip), keeps the IOP and the VU1 on
 * the EE's thread because such machines have only two cores, reads the disc as fast as possible,
 * and puts the GS at native resolution with the minimum blending work. Automatic performance
 * tuning and the live EE governor are switched on as well, so the core can go lower still when a
 * scene asks for it.
 *
 * Turning the mode off removes only the keys it wrote: every one of them goes back to its default.
 */
namespace LowSpecPreset
{
	struct Machine
	{
		std::uint64_t memory_mb;
		int threads;
		bool low_end;
	};

	/// What this machine has. "Low end" means 3 GB of RAM or less, or fewer than four CPU threads.
	Machine Detect();

	/// True when the profile is switched on in the base settings.
	bool IsEnabled();

	/// Writes the profile into the base settings and applies it. With [enabled] false, the keys the
	/// profile owns are removed so their defaults come back. The caller saves the settings.
	void ApplyToBase(bool enabled);
} // namespace LowSpecPreset
