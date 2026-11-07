#pragma once

#include <imgui.h>

class UISaveManager {
public:
	UISaveManager() = delete;

	static void render(int forced_sidebar_tab = -1);
};
