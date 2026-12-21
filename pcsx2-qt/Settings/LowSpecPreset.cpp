// SPDX-FileCopyrightText: 2026 Litsx2 Contributors
// SPDX-License-Identifier: GPL-3.0+

#include "LowSpecPreset.h"

#include "QtHost.h"
#include "pcsx2/Host.h"

#include "common/HostSys.h"

#include <thread>

namespace LowSpecPreset
{
	namespace
	{
		constexpr const char* UI_SECTION = "UI";
		constexpr const char* UI_KEY = "LowSpecMode";

		constexpr const char* SPEEDHACKS = "EmuCore/Speedhacks";
		constexpr const char* GS = "EmuCore/GS";

		// The profile's values. Each one is written when the mode is turned on, and removed (which
		// puts the default back) when it is turned off.
		constexpr int EE_CYCLE_RATE = -2; // 50 % of the EE clock
		constexpr int EE_CYCLE_SKIP = 1; // one frame in six skipped
		constexpr int THREAD_OFF = 2; // ThreadSetting::Off
		constexpr float UPSCALE_NATIVE = 1.0f;
		constexpr int BLENDING_MINIMUM = 0; // AccBlendLevel::Minimum
		constexpr int PRELOAD_OFF = 0; // TexturePreloadingLevel::Off

		void SetOrClearBool(const char* section, const char* key, bool value, bool enabled)
		{
			if (enabled)
				Host::SetBaseBoolSettingValue(section, key, value);
			else
				Host::RemoveBaseSettingValue(section, key);
		}

		void SetOrClearInt(const char* section, const char* key, int value, bool enabled)
		{
			if (enabled)
				Host::SetBaseIntSettingValue(section, key, value);
			else
				Host::RemoveBaseSettingValue(section, key);
		}

		void SetOrClearFloat(const char* section, const char* key, float value, bool enabled)
		{
			if (enabled)
				Host::SetBaseFloatSettingValue(section, key, value);
			else
				Host::RemoveBaseSettingValue(section, key);
		}
	} // namespace

	Machine Detect()
	{
		Machine machine{};
		machine.memory_mb = GetPhysicalMemory() / (1024 * 1024);
		const unsigned int hw_threads = std::thread::hardware_concurrency();
		machine.threads = static_cast<int>(hw_threads);
		machine.low_end = machine.memory_mb <= 3072 || machine.threads < 4;
		return machine;
	}

	bool IsEnabled()
	{
		return Host::GetBaseBoolSettingValue(UI_SECTION, UI_KEY, false);
	}

	void ApplyToBase(bool enabled)
	{
		// Speed hacks: a light EE, no extra CPU threads (a two-core Atom gains nothing from them),
		// and fast disc reads while the governor can lower the EE further if a scene needs it.
		SetOrClearInt(SPEEDHACKS, "EECycleRate", EE_CYCLE_RATE, enabled);
		SetOrClearInt(SPEEDHACKS, "EECycleSkip", EE_CYCLE_SKIP, enabled);
		SetOrClearBool(SPEEDHACKS, "fastCDVD", true, enabled);
		SetOrClearInt(SPEEDHACKS, "VU1ThreadChoice", THREAD_OFF, enabled);
		SetOrClearInt(SPEEDHACKS, "IOPThreadChoice", THREAD_OFF, enabled);
		SetOrClearBool(SPEEDHACKS, "DynamicEECycleRate", true, enabled);
		SetOrClearBool("EmuCore", "AutoTune", true, enabled);

		// Graphics: native resolution, the cheapest blending that still runs the games, and no
		// texture preloading in RAM (which a 2 GB machine cannot spare).
		SetOrClearFloat(GS, "upscale_multiplier", UPSCALE_NATIVE, enabled);
		SetOrClearInt(GS, "accurate_blending_unit", BLENDING_MINIMUM, enabled);
		SetOrClearBool(GS, "fxaa", false, enabled);
		SetOrClearInt(GS, "texture_preloading", PRELOAD_OFF, enabled);

		// Interface: no background picture or animation behind the game list.
		SetOrClearBool(UI_SECTION, "LightInterface", true, enabled);

		Host::SetBaseBoolSettingValue(UI_SECTION, UI_KEY, enabled);
		Host::CommitBaseSettingChanges();
		if (g_emu_thread)
			g_emu_thread->applySettings();
	}
} // namespace LowSpecPreset
