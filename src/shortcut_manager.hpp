#pragma once

#include <imgui.h>

#include <string>
#include <vector>

enum class ShortcutAction {
	ToggleSimulation,
	StepFrame,
	ClearGrid,
	CameraUp,
	CameraLeft,
	CameraDown,
	CameraRight,
	ZoomIn,
	ZoomOut,
	QuickSelect1,
	QuickSelect2,
	QuickSelect3,
	QuickSelect4,
	QuickSelect5,
	QuickSelect6,
	QuickSelect7,
	QuickSelect8,
	QuickSelect9,
	ToggleCompact,
	Undo,
	Redo,
	Fullscreen,
	CancelOrQuit,
	ToolBrush,
	ToolSelect,
	Copy,
	Cut,
	Paste,
	Fill,
	Delete,
	RotateCW,
	RotateCCW,
	BrushShape,
	ToggleTransparent,
	ToolAttribute,
	IncreaseAttrValue,
	DecreaseAttrValue,
	CycleDisplayMode,
	ToggleBrushOption,
	ToggleAirMask,
	NudgeLeft,
	NudgeRight,
	NudgeUp,
	NudgeDown,
	Count
};

struct ShortcutDef {
	ShortcutAction action;
	std::string id;
	std::string display_name;
	std::string category;
	std::string default_key;
	std::string current_key;
	ImGuiKey key = ImGuiKey_None;
	bool ctrl = false;
	bool shift = false;
	bool alt = false;
};

class ShortcutManager {
public:
	static void init();

	[[nodiscard]] static bool is_action_pressed(ShortcutAction action, bool repeat = false);
	[[nodiscard]] static bool is_action_down(ShortcutAction action);

	[[nodiscard]] static const ShortcutDef& get(ShortcutAction action);
	[[nodiscard]] static std::string get_key_string(ShortcutAction action);
	static bool set_key_string(ShortcutAction action, const std::string& key_str);
	static void reset_to_default(ShortcutAction action);
	static void reset_all_to_defaults();

	[[nodiscard]] static bool is_modified(ShortcutAction action);
	[[nodiscard]] static bool any_modified();

	static void load_from_config(const std::string& id, const std::string& key_str);
	[[nodiscard]] static const std::vector<ShortcutDef>& get_all();

	static bool parse_key_combo(const std::string& str, ImGuiKey& out_key, bool& out_ctrl, bool& out_shift,
								bool& out_alt);
	[[nodiscard]] static std::string format_key_combo(ImGuiKey key, bool ctrl, bool shift, bool alt);
	[[nodiscard]] static ImGuiKey string_to_imgui_key(const std::string& name);
	[[nodiscard]] static std::string imgui_key_to_string(ImGuiKey key);
};