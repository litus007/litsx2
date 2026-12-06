// SPDX-FileCopyrightText: 2002-2026 PCSX2 Dev Team
// SPDX-License-Identifier: GPL-3.0+

#pragma once

#include "Input/InputSource.h"

#include <mutex>

class SettingsInterface;

/// Input source which receives controller state from the Remote Play web server.
/// The server (running in the UI process) writes the state from the network thread
/// through the static helpers below, and PollEvents() converts the changes into
/// regular controller events on the input thread.
class NetworkInputSource final : public InputSource
{
public:
	enum : u32
	{
		NUM_CONTROLLERS = 4,
		NUM_BUTTONS = 15,
	};

	enum : u32
	{
		AXIS_LEFTX,
		AXIS_LEFTY,
		AXIS_RIGHTX,
		AXIS_RIGHTY,
		AXIS_LEFTTRIGGER,
		AXIS_RIGHTTRIGGER,
		NUM_AXES,
	};

	enum : u32
	{
		BUTTON_DPAD_UP,
		BUTTON_DPAD_DOWN,
		BUTTON_DPAD_LEFT,
		BUTTON_DPAD_RIGHT,
		BUTTON_START,
		BUTTON_SELECT,
		BUTTON_L3,
		BUTTON_R3,
		BUTTON_L1,
		BUTTON_R1,
		BUTTON_CROSS,
		BUTTON_CIRCLE,
		BUTTON_SQUARE,
		BUTTON_TRIANGLE,
		BUTTON_GUIDE,
	};

	NetworkInputSource();
	~NetworkInputSource() override;

	bool Initialize(SettingsInterface& si, std::unique_lock<std::mutex>& settings_lock) override;
	void UpdateSettings(SettingsInterface& si, std::unique_lock<std::mutex>& settings_lock) override;
	bool ReloadDevices() override;
	void Shutdown() override;
	bool IsInitialized() override;

	void PollEvents() override;

	std::vector<std::pair<std::string, std::string>> EnumerateDevices() override;
	std::vector<InputBindingKey> EnumerateMotors() override;
	bool GetGenericBindingMapping(const std::string_view device, InputManager::GenericInputBindingMapping* mapping) override;
	InputLayout GetControllerLayout(u32 index) override;
	void UpdateMotorState(InputBindingKey key, float intensity) override;
	void UpdateMotorState(InputBindingKey large_key, InputBindingKey small_key, float large_intensity,
		float small_intensity) override;

	std::optional<InputBindingKey> ParseKeyString(const std::string_view device, const std::string_view binding) override;
	TinyString ConvertKeyToString(InputBindingKey key, bool display = false, bool migration = false) override;
	TinyString ConvertKeyToIcon(InputBindingKey key) override;

	/// Called by the Remote Play server. Buttons is a bitmask of the BUTTON_* constants,
	/// axes are in XInput units (-32768..32767 for sticks, 0..32767 for triggers).
	static void SetPadState(u32 pad, u32 buttons, const s32 axes[NUM_AXES]);

	/// Releases every button and centers the axes for the given pad.
	static void ResetPad(u32 pad);

	/// Releases every pad.
	static void ResetAllPads();

private:
	struct PadState
	{
		u32 buttons = 0;
		s32 axes[NUM_AXES] = {};
	};

	static PadState GetPadState(u32 pad);

	void CheckForStateChanges(u32 index, const PadState& new_state);

	PadState m_last_state[NUM_CONTROLLERS] = {};
	bool m_initialized = false;

	static std::mutex s_state_mutex;
	static PadState s_state[NUM_CONTROLLERS];
};
