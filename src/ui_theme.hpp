#pragma once

#include <imgui.h>

#include <string>

struct UIConfig;

enum CustomThemeColor : int {
	CustomCol_None = -100,
	CustomCol_CanvasBackground = -1,
	CustomCol_SelectionBoxBorder = -2,
	CustomCol_SelectionBoxFill = -3,
	CustomCol_TutorialHighlight = -4,
	CustomCol_IconButton = -5,
	CustomCol_IconButtonHovered = -6,
	CustomCol_IconButtonActive = -7,
};

struct CuratedColor {
	int col;
	const char* category;
	const char* label;
};

class UITheme {
public:
	UITheme() = delete;

	static void init_style();
	static void apply_theme_style(ImGuiStyle& style, const UIConfig& cfg);
	[[nodiscard]] static float get_ui_scale();
	[[nodiscard]] static float get_spacing(float offset = 0.0f);
	[[nodiscard]] static float get_button_height(float offset = 0.0f);
	[[nodiscard]] static const ImVec4* get_default_colors();
	static const ImVec4& get_icon_button_color();
	static const ImVec4& get_icon_button_hovered_color();
	static const ImVec4& get_icon_button_active_color();
	static void reset_theme_colors();
	static bool apply_theme_from_file(const std::string& theme_path, const std::string& title = "");
	static void render_theme_editor();
	static void render_theme_preview_window();

private:
	static ImVec4 default_colors[ImGuiCol_COUNT];
	static bool default_colors_initialized;
};