#pragma once

#include <imgui.h>

class UISetManager {
public:
	UISetManager() = delete;

	static void render(int forced_sidebar_tab = -1);
};
