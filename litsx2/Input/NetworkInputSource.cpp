// SPDX-FileCopyrightText: 2002-2026 PCSX2 Dev Team
// SPDX-License-Identifier: GPL-3.0+

#include "Input/NetworkInputSource.h"

#include "Input/InputManager.h"

#include "common/StringUtil.h"

#include "IconsPromptFont.h"

#include "fmt/format.h"

#include <algorithm>
#include <array>
#include <iterator>

static const char* s_axis_setting_names[NetworkInputSource::NUM_AXES] = {
	"LeftX",
	"LeftY",
	"RightX",
	"RightY",
	"LeftTrigger",
	"RightTrigger",
};
static const char* s_axis_names[NetworkInputSource::NUM_AXES] = {
	"Left X",
	"Left Y",
	"Right X",
	"Right Y",
	"Left Trigger",
	"Right Trigger",
};
static constexpr const char* s_axis_icons[][2] = {
	{ICON_PF_LEFT_ANALOG_LEFT, ICON_PF_LEFT_ANALOG_RIGHT},
	{ICON_PF_LEFT_ANALOG_UP, ICON_PF_LEFT_ANALOG_DOWN},
	{ICON_PF_RIGHT_ANALOG_LEFT, ICON_PF_RIGHT_ANALOG_RIGHT},
	{ICON_PF_RIGHT_ANALOG_UP, ICON_PF_RIGHT_ANALOG_DOWN},
	{nullptr, ICON_PF_LEFT_TRIGGER_PULL},
	{nullptr, ICON_PF_RIGHT_TRIGGER_PULL},
};
static const GenericInputBinding s_generic_binding_axis_mapping[][2] = {
	{GenericInputBinding::LeftStickLeft, GenericInputBinding::LeftStickRight},
	{GenericInputBinding::LeftStickUp, GenericInputBinding::LeftStickDown},
	{GenericInputBinding::RightStickLeft, GenericInputBinding::RightStickRight},
	{GenericInputBinding::RightStickUp, GenericInputBinding::RightStickDown},
	{GenericInputBinding::Unknown, GenericInputBinding::L2},
	{GenericInputBinding::Unknown, GenericInputBinding::R2},
};

static const char* s_button_setting_names[NetworkInputSource::NUM_BUTTONS] = {
	"DPadUp",
	"DPadDown",
	"DPadLeft",
	"DPadRight",
	"Start",
	"Select",
	"L3",
	"R3",
	"L1",
	"R1",
	"Cross",
	"Circle",
	"Square",
	"Triangle",
	"Guide",
};
static const char* s_button_names[NetworkInputSource::NUM_BUTTONS] = {
	"D-Pad Up",
	"D-Pad Down",
	"D-Pad Left",
	"D-Pad Right",
	"Start",
	"Select",
	"Left Stick",
	"Right Stick",
	"L1",
	"R1",
	"Cross",
	"Circle",
	"Square",
	"Triangle",
	"Guide",
};
static constexpr const char* s_button_icons[NetworkInputSource::NUM_BUTTONS] = {
	ICON_PF_XBOX_DPAD_UP,
	ICON_PF_XBOX_DPAD_DOWN,
	ICON_PF_XBOX_DPAD_LEFT,
	ICON_PF_XBOX_DPAD_RIGHT,
	ICON_PF_BURGER_MENU,
	ICON_PF_SHARE_CAPTURE,
	ICON_PF_LEFT_ANALOG_CLICK,
	ICON_PF_RIGHT_ANALOG_CLICK,
	ICON_PF_LEFT_SHOULDER_LB,
	ICON_PF_RIGHT_SHOULDER_RB,
	ICON_PF_BUTTON_CROSS,
	ICON_PF_BUTTON_CIRCLE,
	ICON_PF_BUTTON_SQUARE,
	ICON_PF_BUTTON_TRIANGLE,
	ICON_PF_XBOX,
};
static const GenericInputBinding s_generic_binding_button_mapping[NetworkInputSource::NUM_BUTTONS] = {
	GenericInputBinding::DPadUp,
	GenericInputBinding::DPadDown,
	GenericInputBinding::DPadLeft,
	GenericInputBinding::DPadRight,
	GenericInputBinding::Start,
	GenericInputBinding::Select,
	GenericInputBinding::L3,
	GenericInputBinding::R3,
	GenericInputBinding::L1,
	GenericInputBinding::R1,
	GenericInputBinding::Cross,
	GenericInputBinding::Circle,
	GenericInputBinding::Square,
	GenericInputBinding::Triangle,
	GenericInputBinding::System,
};

std::mutex NetworkInputSource::s_state_mutex;
NetworkInputSource::PadState NetworkInputSource::s_state[NetworkInputSource::NUM_CONTROLLERS];

NetworkInputSource::NetworkInputSource() = default;

NetworkInputSource::~NetworkInputSource()
{
	ResetAllPads();
}

bool NetworkInputSource::Initialize(SettingsInterface& si, std::unique_lock<std::mutex>& settings_lock)
{
	// Nothing to open: the pad state is pushed by the Remote Play server.
	(void)si;
	(void)settings_lock;
	m_initialized = true;
	return true;
}

void NetworkInputSource::UpdateSettings(SettingsInterface& si, std::unique_lock<std::mutex>& settings_lock)
{
}

bool NetworkInputSource::ReloadDevices()
{
	return false;
}

void NetworkInputSource::Shutdown()
{
	ResetAllPads();
	m_initialized = false;
}

bool NetworkInputSource::IsInitialized()
{
	return m_initialized;
}

void NetworkInputSource::SetPadState(u32 pad, u32 buttons, const s32 axes[NUM_AXES])
{
	if (pad >= NUM_CONTROLLERS)
		return;

	std::lock_guard<std::mutex> lock(s_state_mutex);
	PadState& state = s_state[pad];
	state.buttons = buttons;
	for (u32 i = 0; i < NUM_AXES; i++)
		state.axes[i] = axes[i];
}

void NetworkInputSource::ResetPad(u32 pad)
{
	if (pad >= NUM_CONTROLLERS)
		return;

	std::lock_guard<std::mutex> lock(s_state_mutex);
	s_state[pad] = {};
}

void NetworkInputSource::ResetAllPads()
{
	std::lock_guard<std::mutex> lock(s_state_mutex);
	for (u32 i = 0; i < NUM_CONTROLLERS; i++)
		s_state[i] = {};
}

NetworkInputSource::PadState NetworkInputSource::GetPadState(u32 pad)
{
	std::lock_guard<std::mutex> lock(s_state_mutex);
	return s_state[pad];
}

void NetworkInputSource::PollEvents()
{
	for (u32 i = 0; i < NUM_CONTROLLERS; i++)
		CheckForStateChanges(i, GetPadState(i));
}

void NetworkInputSource::CheckForStateChanges(u32 index, const PadState& new_state)
{
	PadState& last_state = m_last_state[index];

	const u32 old_buttons = last_state.buttons;
	const u32 new_buttons = new_state.buttons;
	if (old_buttons != new_buttons)
	{
		for (u32 button = 0; button < NUM_BUTTONS; button++)
		{
			const u32 mask = static_cast<u32>(1) << button;
			const bool was_pressed = (old_buttons & mask) != 0;
			const bool is_pressed = (new_buttons & mask) != 0;
			if (was_pressed == is_pressed)
				continue;

			InputManager::InvokeEvents(MakeGenericControllerButtonKey(InputSourceType::Network, index, button),
				is_pressed ? 1.0f : 0.0f, s_generic_binding_button_mapping[button]);
		}
	}

	for (u32 axis = 0; axis < NUM_AXES; axis++)
	{
		const s32 new_value = new_state.axes[axis];
		if (last_state.axes[axis] == new_value)
			continue;

		float value;
		if (axis == AXIS_LEFTTRIGGER || axis == AXIS_RIGHTTRIGGER)
			value = static_cast<float>(new_value) / 32767.0f;
		else
			value = static_cast<float>(new_value) / ((new_value < 0) ? 32768.0f : 32767.0f);

		value = std::clamp(value, -1.0f, 1.0f);
		InputManager::InvokeEvents(MakeGenericControllerAxisKey(InputSourceType::Network, index, axis), value,
			GenericInputBinding::Unknown, s_generic_binding_axis_mapping[axis][0],
			s_generic_binding_axis_mapping[axis][1]);
	}

	last_state = new_state;
}

std::optional<InputBindingKey> NetworkInputSource::ParseKeyString(
	const std::string_view device, const std::string_view binding)
{
	if (!device.starts_with("Network-") || binding.empty())
		return std::nullopt;

	const std::optional<s32> player_id = StringUtil::FromChars<s32>(device.substr(8));
	if (!player_id.has_value() || player_id.value() < 0 ||
		player_id.value() >= static_cast<s32>(NUM_CONTROLLERS))
	{
		return std::nullopt;
	}

	InputBindingKey key = {};
	key.source_type = InputSourceType::Network;
	key.source_index = static_cast<u32>(player_id.value());

	if (binding[0] == '+' || binding[0] == '-')
	{
		const std::string_view axis_name(binding.substr(1));
		for (u32 i = 0; i < std::size(s_axis_setting_names); i++)
		{
			if (axis_name == s_axis_setting_names[i])
			{
				key.source_subtype = InputSubclass::ControllerAxis;
				key.data = i;
				key.modifier = (binding[0] == '-') ? InputModifier::Negate : InputModifier::None;
				return key;
			}
		}
	}
	else
	{
		for (u32 i = 0; i < std::size(s_button_setting_names); i++)
		{
			if (binding == s_button_setting_names[i])
			{
				key.source_subtype = InputSubclass::ControllerButton;
				key.data = i;
				return key;
			}
		}
	}

	return std::nullopt;
}

TinyString NetworkInputSource::ConvertKeyToString(InputBindingKey key, bool display, bool migration)
{
	TinyString ret;

	if (key.source_type != InputSourceType::Network)
		return ret;

	if (key.source_subtype == InputSubclass::ControllerAxis && key.data < std::size(s_axis_setting_names))
	{
		const char modifier = (key.modifier == InputModifier::Negate) ? '-' : '+';
		if (display)
			ret.format("Network-{} {}{}", static_cast<u32>(key.source_index), modifier, s_axis_names[key.data]);
		else
			ret.format("Network-{}/{}{}", static_cast<u32>(key.source_index), modifier, s_axis_setting_names[key.data]);
	}
	else if (key.source_subtype == InputSubclass::ControllerButton && key.data < std::size(s_button_setting_names))
	{
		if (display)
			ret.format("Network-{} {}", static_cast<u32>(key.source_index), s_button_names[key.data]);
		else
			ret.format("Network-{}/{}", static_cast<u32>(key.source_index), s_button_setting_names[key.data]);
	}

	return ret;
}

TinyString NetworkInputSource::ConvertKeyToIcon(InputBindingKey key)
{
	TinyString ret;

	if (key.source_type != InputSourceType::Network)
		return ret;

	if (key.source_subtype == InputSubclass::ControllerAxis)
	{
		if (key.data < std::size(s_axis_icons) && key.modifier != InputModifier::FullAxis &&
			s_axis_icons[key.data][key.modifier == InputModifier::None] != nullptr)
		{
			ret.format("Network-{}  {}", static_cast<u32>(key.source_index),
				s_axis_icons[key.data][key.modifier == InputModifier::None]);
		}
	}
	else if (key.source_subtype == InputSubclass::ControllerButton)
	{
		if (key.data < std::size(s_button_icons))
			ret.format("Network-{}  {}", static_cast<u32>(key.source_index), s_button_icons[key.data]);
	}

	return ret;
}

std::vector<std::pair<std::string, std::string>> NetworkInputSource::EnumerateDevices()
{
	std::vector<std::pair<std::string, std::string>> ret;
	ret.reserve(NUM_CONTROLLERS);
	for (u32 i = 0; i < NUM_CONTROLLERS; i++)
	{
		ret.emplace_back(fmt::format("Network-{}", i), fmt::format("Remote Play Pad {}", i));
	}
	return ret;
}

std::vector<InputBindingKey> NetworkInputSource::EnumerateMotors()
{
	return {};
}

bool NetworkInputSource::GetGenericBindingMapping(
	const std::string_view device, InputManager::GenericInputBindingMapping* mapping)
{
	if (!device.starts_with("Network-"))
		return false;

	const std::optional<s32> player_id = StringUtil::FromChars<s32>(device.substr(8));
	if (!player_id.has_value() || player_id.value() < 0 ||
		player_id.value() >= static_cast<s32>(NUM_CONTROLLERS))
	{
		return false;
	}

	const s32 pid = player_id.value();
	for (u32 i = 0; i < std::size(s_generic_binding_axis_mapping); i++)
	{
		const GenericInputBinding negative = s_generic_binding_axis_mapping[i][0];
		const GenericInputBinding positive = s_generic_binding_axis_mapping[i][1];
		if (negative != GenericInputBinding::Unknown)
			mapping->emplace_back(negative, fmt::format("Network-{}/-{}", pid, s_axis_setting_names[i]));
		if (positive != GenericInputBinding::Unknown)
			mapping->emplace_back(positive, fmt::format("Network-{}/+{}", pid, s_axis_setting_names[i]));
	}

	for (u32 i = 0; i < std::size(s_generic_binding_button_mapping); i++)
	{
		const GenericInputBinding binding = s_generic_binding_button_mapping[i];
		if (binding != GenericInputBinding::Unknown)
			mapping->emplace_back(binding, fmt::format("Network-{}/{}", pid, s_button_setting_names[i]));
	}

	return true;
}

InputLayout NetworkInputSource::GetControllerLayout(u32 index)
{
	return InputLayout::Playstation;
}

void NetworkInputSource::UpdateMotorState(InputBindingKey key, float intensity)
{
	// No vibration support: the phone has no rumble.
}

void NetworkInputSource::UpdateMotorState(
	InputBindingKey large_key, InputBindingKey small_key, float large_intensity, float small_intensity)
{
}
