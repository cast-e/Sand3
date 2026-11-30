#pragma once

#include <vector>

#include "ui.hpp"

class UIShortcuts {
public:
	UIShortcuts() = delete;

	static void render();
	[[nodiscard]] static std::vector<UI::MaterialShortcutItem> get_all_material_shortcuts();
	[[nodiscard]] static std::string get_effective_material_shortcut(MaterialID id);
};