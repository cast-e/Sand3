#include "ui_tutorial.hpp"

#include <fmt/format.h>
#include <imgui.h>

#include <algorithm>
#include <string>

#include "config_manager.hpp"
#include "set_manager.hpp"
#include "toast_manager.hpp"
#include "ui.hpp"
#include "ui_theme.hpp"

static bool s_tutorial_active = false;
static int s_tutorial_step = 0;
constexpr int TUTORIAL_STEP_COUNT = 10;

struct TutorialStepInfo {
	const char* title;
	const char* description;
	int sidebar_tab;
};

static const TutorialStepInfo s_steps[TUTORIAL_STEP_COUNT] = {
	{"Simulation Canvas",
	 "This is the interactive simulation canvas where the magic happens in "
	 "real-time, powered by Vulkan GPU compute or multithreaded CPU.\n\n"
	 "• Left Click: Paint cells with active material\n"
	 "• Right Click: Erase cells\n"
	 "• Middle Click: Eyedropper (sample material under cursor)\n"
	 "• WASD or Middle-Mouse Drag: Pan viewport across the grid\n"
	 "• Mouse Scroll Wheel: Smooth zoom in and out",
	 -1},

	{"Simulation Status",
	 "This is the top header bar showing real-time performance indicators and execution controls.\n\n"
	 "• FPS & Cell Count: Monitor rendering framerate and active simulated cell counts.\n"
	 "• [Space]: Pause or resume simulation advancing.\n"
	 "• [F]: Single-step exactly 1 simulation tick while paused to inspect reaction physics frame-by-frame.\n"
	 "• [R]: Reset or clear the simulation grid.",
	 -1},

	{"Toolbar & Drawing Brush",
	 "This is the Creative Toolbar for fast switching between drawing tools and shapes:\n\n"
	 "• [B]: Material Brush for freehand cellular drawing.\n"
	 "• [T]: Toggle brush shape between Square and Circle.\n"
	 "• [O]: Toggle Overwrite mode (controls whether painting resets attributes to default).\n"
	 "• Click the arrow button to expand/collapse the tool options drawer.",
	 -1},

	{"Selection & Transform Tool",
	 "The Selection tool allows selecting, transforming, and manipulating regions of cells:\n\n"
	 "• [C]: Activate Selection tool.\n"
	 "• Click & Drag on Canvas: Create a rectangular selection box.\n"
	 "• Drag Selection or Handles: Move or resize the selected region.\n"
	 "• [Ctrl+C] Copy, [Ctrl+X] Cut, [Ctrl+V] Paste into the world.\n"
	 "• [Ctrl+F] Fill with active material, [Del] Clear selection.\n"
	 "• [Q] Rotate Counter-Clockwise, [E] Rotate Clockwise.\n"
	 "• [Alt+T]: Toggle transparent paste mode.",
	 -1},

	{"Configuring Attributes (Sets Tab)",
	 "Cells in Sand3 can carry continuous scalar physical fields (such as Temperature, Pressure, Charge):\n\n"
	 "• Switch to the Sets tab to view and configure up to 8 custom cell attributes per set.\n"
	 "• Click 'Add Attribute' to add a new physical property (Float or Integer) with Min, Max, and Default values.\n"
	 "• Customize the thermal heatmap gradient palette stops at the bottom.",
	 2},

	{"Attribute Brush Tool",
	 "Once a set has attributes configured, the Attribute Brush allows direct interaction:\n\n"
	 "• [V]: Switch to the Attribute Brush tool on the floating toolbar.\n"
	 "• [O]: Toggle between Add mode (injects delta) and Set mode (forces exact value).\n"
	 "• Continuous Checkbox: Hold mouse button to continuously apply values each frame.\n"
	 "• '[' and ']': Decrease or increase attribute injection value.\n"
	 "• [H]: Cycle heatmap visualization overlays across the world.",
	 -1},

	{"Materials Palette",
	 "This is the Materials panel. Each set supports up to 65,535 unique materials.\n\n"
	 "• Click any material in the list to select it for drawing.\n"
	 "• Use quick-select keys [1] through [9] to instantly swap between favorite materials.\n"
	 "• Customize material colors, physical states, densities, and default attribute values.",
	 0},

	{"Cellular Automata Rules",
	 "This is where reaction behaviors are defined in completely custom neighborhoods allowing for emergent "
	 "complexity, or precisely controlled behaviors.\n\n"
	 "• Rules check neighboring cell materials or condition thresholds (e.g. temp > 500 or pressure <= 10).\n"
	 "• Expressions support math (sin, cos, tan, asin, acos, atan, atan2, sqrt, exp, ln, log, log2, abs, min, max, "
	 "clamp, lerp, floor, ceil, round, sign, fract), constants (pi, tau, e), world coordinates (x, y / world.x, "
	 "world.y), and random numbers (rand(), rand(min, max), randi(min, max)).\n"
	 "• Dynamic Expansion ([...]) lets a rule stretch its neighborhood at runtime using any expression.\n"
	 "• If a rule's condition check succeeds, the \"Then\" state is applied to the neighborhood.",
	 0},

	{"Saves & Stamps",
	 "This is the Saves & Stamps manager for preserving and loading prefabs:\n\n"
	 "• Save entire simulation grids or export modular stamps into reusable prefabs.\n"
	 "• Full attributes and custom material properties are preserved.\n"
	 "• High-efficiency compression with Low, Medium, and High quality settings.",
	 1},

	{"Community Workshop",
	 "This is the Community Workshop for discovering, rating, and sharing player creations:\n\n"
	 "• Browse user-created Sets, Saves, Stamps, and Themes.\n"
	 "• Caching lets you try items without cluttering local folders.\n"
	 "• One-click to save your favorites locally if desired.\n\n"
	 "You are now ready to begin creating! Enjoy simulating in Sand3.",
	 4}};

void UITutorial::init() {}

void UITutorial::start() {
	s_tutorial_active = true;
	set_step(0);
}

void UITutorial::stop() {
	s_tutorial_active = false;
	auto& cfg = ConfigManager::get_config();
	cfg.ui.tutorial_completed = true;
	ConfigManager::save();
}

bool UITutorial::is_active() { return s_tutorial_active; }

int UITutorial::get_step() { return s_tutorial_step; }

void UITutorial::set_step(int step) {
	s_tutorial_step = std::clamp(step, 0, TUTORIAL_STEP_COUNT - 1);
	int tab = s_steps[s_tutorial_step].sidebar_tab;
	if (tab >= 0) {
		UI::set_sidebar_tab(tab);
	}

	if (s_tutorial_step == 2) {
		UI::set_tool_mode(ToolMode::Brush);
	} else if (s_tutorial_step == 3) {
		UI::set_tool_mode(ToolMode::Select);
	} else if (s_tutorial_step == 5) {
		const auto& set_meta = SetManager::get_current_metadata();
		if (!set_meta.attributes.empty()) {
			UI::set_tool_mode(ToolMode::Attribute);
		}
	}
}

void UITutorial::next_step() {
	if (s_tutorial_step < TUTORIAL_STEP_COUNT - 1) {
		set_step(s_tutorial_step + 1);
	} else {
		stop();
		ToastManager::success("Tutorial completed! You can reopen it anytime from the info icon.");
	}
}

void UITutorial::prev_step() {
	if (s_tutorial_step > 0) {
		set_step(s_tutorial_step - 1);
	}
}

void UITutorial::render() {
	if (!s_tutorial_active)
		return;

	const auto& style = ImGui::GetStyle();
	const auto& cfg = ConfigManager::get_config();
	ImGuiViewport* vp = ImGui::GetMainViewport();

	ImVec2 target_min, target_max;
	switch (s_tutorial_step) {
		case 0:
			target_min = UI::get_canvas_min();
			target_max = UI::get_canvas_max();
			break;
		case 1:
			target_min = UI::get_header_min();
			target_max = UI::get_header_max();
			break;
		case 2:
		case 3:
		case 5:
			target_min = UI::get_toolbar_min();
			target_max = UI::get_toolbar_max();
			break;
		case 4:
			target_min = UI::get_sidebar_min();
			target_max = UI::get_sidebar_max();
			break;
		case 6:
			target_min = UI::get_material_list_min();
			target_max = UI::get_material_list_max();
			if (target_max.x - target_min.x < 10.0f) {
				target_min = UI::get_sidebar_min();
				target_max = ImVec2(UI::get_sidebar_max().x, UI::get_sidebar_min().y + 260.0f);
			}
			break;
		case 7:
			target_min = ImVec2(UI::get_sidebar_min().x, UI::get_sidebar_min().y + 260.0f);
			target_max = UI::get_sidebar_max();
			break;
		case 8:
		case 9:
		default:
			target_min = UI::get_sidebar_min();
			target_max = UI::get_sidebar_max();
			break;
	}

	if (target_max.x <= target_min.x || target_max.y <= target_min.y) {
		target_min = ImVec2(vp->WorkPos.x + 100.0f, vp->WorkPos.y + 100.0f);
		target_max = ImVec2(vp->WorkPos.x + vp->WorkSize.x - 100.0f, vp->WorkPos.y + vp->WorkSize.y - 100.0f);
	}

	ImDrawList* fg = ImGui::GetForegroundDrawList();
	ImU32 highlight_col = ImGui::ColorConvertFloat4ToU32(cfg.ui.tutorial_highlight_color);
	float pad = 3.0f;
	ImVec2 box_min(target_min.x - pad, target_min.y - pad);
	ImVec2 box_max(target_max.x + pad, target_max.y + pad);
	fg->AddRect(box_min, box_max, highlight_col, style.WindowRounding, 0, 2.0f);

	float callout_w = 460.0f;
	float callout_h = 240.0f;
	ImVec2 callout_pos;

	if (s_tutorial_step == 0) {
		callout_pos =
			ImVec2(target_min.x + (target_max.x - target_min.x - callout_w) * 0.5f, target_max.y - callout_h - 24.0f);
	} else if (s_tutorial_step == 1) {
		callout_pos = ImVec2(std::max(vp->WorkPos.x + 16.0f, target_min.x + 10.0f), target_max.y + 12.0f);
	} else if (s_tutorial_step == 2 || s_tutorial_step == 3 || s_tutorial_step == 5) {
		callout_pos = ImVec2(target_min.x - callout_w - 14.0f, target_min.y);
	} else {
		callout_pos = ImVec2(target_max.x + 14.0f, std::max(vp->WorkPos.y + 40.0f, target_min.y));
	}

	callout_pos.x =
		std::clamp(callout_pos.x, vp->WorkPos.x + 12.0f, vp->WorkPos.x + vp->WorkSize.x - callout_w - 12.0f);
	callout_pos.y =
		std::clamp(callout_pos.y, vp->WorkPos.y + 12.0f, vp->WorkPos.y + vp->WorkSize.y - callout_h - 12.0f);

	ImGui::SetNextWindowPos(callout_pos, ImGuiCond_Always);
	ImGui::SetNextWindowSize(ImVec2(callout_w, 0.0f), ImGuiCond_Always);
	ImGuiWindowFlags flags = ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_AlwaysAutoResize |
							 ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoFocusOnAppearing |
							 ImGuiWindowFlags_NoNav;

	ImGui::PushStyleColor(ImGuiCol_WindowBg, style.Colors[ImGuiCol_PopupBg]);
	ImGui::PushStyleColor(ImGuiCol_Border, style.Colors[ImGuiCol_Border]);
	ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, style.WindowRounding);
	ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(14.0f, 12.0f));

	if (ImGui::Begin("##TutorialCallout", nullptr, flags)) {
		const auto& cur = s_steps[s_tutorial_step];

		ImGui::TextColored(style.Colors[ImGuiCol_HeaderActive], "SAND3 GUIDE - STEP %d OF %d", s_tutorial_step + 1,
						   TUTORIAL_STEP_COUNT);
		ImGui::TextUnformatted(cur.title);
		ImGui::Spacing();
		ImGui::Separator();
		ImGui::Spacing();

		ImGui::TextWrapped("%s", cur.description);

		ImGui::Spacing();
		ImGui::Spacing();

		bool is_last = (s_tutorial_step == TUTORIAL_STEP_COUNT - 1);
		const char* main_btn_label = is_last ? "Finish" : "Continue";
		float main_btn_h = UITheme::get_button_height(0.0f);
		float sub_btn_h = UITheme::get_button_height(-6.0f);

		ImGui::PushStyleColor(ImGuiCol_Button, style.Colors[ImGuiCol_ButtonActive]);
		ImGui::PushStyleColor(ImGuiCol_ButtonHovered, style.Colors[ImGuiCol_ButtonHovered]);
		if (ImGui::Button(main_btn_label, ImVec2(-1.0f, main_btn_h))) {
			next_step();
		}
		ImGui::PopStyleColor(2);

		ImGui::Spacing();
		if (s_tutorial_step > 0) {
			if (ImGui::Button("Back", ImVec2(70.0f, sub_btn_h))) {
				prev_step();
			}
			ImGui::SameLine(0.0f, UITheme::get_spacing());
		}

		if (ImGui::Button("Skip Tutorial", ImVec2(100.0f, sub_btn_h))) {
			stop();
			ToastManager::info("Tutorial closed. Click '?' in the header anytime to reopen.");
		}

		ImGui::End();
	}

	ImGui::PopStyleVar(2);
	ImGui::PopStyleColor(2);
}