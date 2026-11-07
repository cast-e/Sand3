#pragma once

#include <imgui.h>

class UIMaterialEditor {
public:
	UIMaterialEditor() = delete;

	static void render(int forced_sidebar_tab = -1);
};
