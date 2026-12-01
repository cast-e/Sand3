#include "config_manager.hpp"

#include <SDL3/SDL.h>

#include <algorithm>
#include <cmath>
#include <fstream>
#include <iostream>
#include <sstream>

#include "grid.hpp"
#include "sanitize.hpp"
#include "shortcut_manager.hpp"
#include "vulkan.hpp"
#include "window.hpp"
#include "workshop_client.hpp"

Config ConfigManager::config;
const Config ConfigManager::default_config{};
std::unordered_map<std::string, std::string> ConfigManager::color_overrides;

std::string ConfigManager::color_to_hex(const ImVec4& c) {
	int r = std::clamp(static_cast<int>(roundf(c.x * 255.0f)), 0, 255);
	int g = std::clamp(static_cast<int>(roundf(c.y * 255.0f)), 0, 255);
	int b = std::clamp(static_cast<int>(roundf(c.z * 255.0f)), 0, 255);
	int a = std::clamp(static_cast<int>(roundf(c.w * 255.0f)), 0, 255);
	char buf[16];
	std::snprintf(buf, sizeof(buf), "#%02X%02X%02X%02X", r, g, b, a);
	return std::string(buf);
}

bool ConfigManager::parse_color_string(const std::string& str, ImVec4& out_col) {
	std::string s = trim(str);
	if (s.empty())
		return false;

	if (s[0] == '#') {
		s = s.substr(1);
		if (s.length() == 6) {
			try {
				auto val = static_cast<uint32_t>(std::stoul(s, nullptr, 16));
				out_col.x = (static_cast<float>((val >> 16) & 0xFF) / 255.0f);
				out_col.y = (static_cast<float>((val >> 8) & 0xFF) / 255.0f);
				out_col.z = (static_cast<float>(val & 0xFF) / 255.0f);
				out_col.w = 1.0f;
				return true;
			} catch (...) {
				return false;
			}
		} else if (s.length() == 8) {
			try {
				uint32_t val = static_cast<uint32_t>(std::stoul(s, nullptr, 16));
				out_col.x = (static_cast<float>((val >> 24) & 0xFF) / 255.0f);
				out_col.y = (static_cast<float>((val >> 16) & 0xFF) / 255.0f);
				out_col.z = (static_cast<float>((val >> 8) & 0xFF) / 255.0f);
				out_col.w = (static_cast<float>(val & 0xFF) / 255.0f);
				return true;
			} catch (...) {
				return false;
			}
		}
	} else {
		std::string comma_rep = s;
		std::replace(comma_rep.begin(), comma_rep.end(), ',', ' ');
		std::stringstream ss(comma_rep);
		float r = 0.0f, g = 0.0f, b = 0.0f, a = 1.0f;
		if (ss >> r >> g >> b) {
			if (!(ss >> a))
				a = 1.0f;
			out_col = ImVec4(r, g, b, a);
			return true;
		}
	}
	return false;
}

bool ConfigManager::color_differs(const ImVec4& a, const ImVec4& b) {
	return std::fabs(a.x - b.x) > 0.003f || std::fabs(a.y - b.y) > 0.003f || std::fabs(a.z - b.z) > 0.003f ||
		   std::fabs(a.w - b.w) > 0.003f;
}

void ConfigManager::load() {
	ShortcutManager::init();

	std::ifstream in("config.ini");
	if (in.is_open()) {
		std::string line;
		std::string section;

		while (std::getline(in, line)) {
			line = trim(line);
			if (line.empty() || line[0] == ';' || line[0] == '#')
				continue;

			if (line.front() == '[' && line.back() == ']') {
				section = line.substr(1, line.size() - 2);
				continue;
			}

			size_t eq_pos = line.find('=');
			if (eq_pos == std::string::npos)
				continue;

			std::string key = trim(line.substr(0, eq_pos));
			std::string val = trim(line.substr(eq_pos + 1));

			if (section == "Window") {
				try {
					if (key == "x")
						config.window_x = std::stoi(val);
					else if (key == "y")
						config.window_y = std::stoi(val);
					else if (key == "width")
						config.window_width = std::stoi(val);
					else if (key == "height")
						config.window_height = std::stoi(val);
					else if (key == "maximized")
						config.is_maximized = (val == "true");
					else if (key == "fullscreen")
						config.is_fullscreen = (val == "true");
				} catch (...) {}
			} else if (section == "Advanced") {
				try {
					if (key == "vsync")
						config.vsync = (val == "true");
					else if (key == "target_fps")
						config.target_fps = std::stoi(val);
					else if (key == "processing_mode")
						config.processing_mode = std::stoi(val);
					else if (key == "thread_count")
						config.thread_count = std::stoi(val);
					else if (key == "prevent_downclock")
						config.prevent_downclock = (val == "true");
					else if (key == "allow_large_neighborhoods")
						config.allow_large_neighborhoods = (val == "true");
					else if (key == "compression_quality")
						config.compression_quality = static_cast<uint32_t>(std::clamp(std::stoi(val), 0, 2));
				} catch (...) {}
			} else if (section == "UI") {
				try {
					if (key == "sidebar_x")
						config.ui.sidebar_x = std::stoi(val);
					else if (key == "sidebar_y")
						config.ui.sidebar_y = std::stoi(val);
					else if (key == "sidebar_width")
						config.ui.sidebar_width = std::stoi(val);
					else if (key == "compact_x")
						config.ui.compact_x = std::stoi(val);
					else if (key == "compact_y")
						config.ui.compact_y = std::stoi(val);
					else if (key == "compact_width")
						config.ui.compact_width = std::stoi(val);
					else if (key == "compact_height")
						config.ui.compact_height = std::stoi(val);
					else if (key == "font_size")
						config.ui.font_size = std::stof(val);
					else if (key == "show_fps")
						config.ui.show_fps = (val == "true");
					else if (key == "show_active_cells")
						config.ui.show_active_cells = (val == "true");
					else if (key == "show_simulation_status")
						config.ui.show_simulation_status = (val == "true");
					else if (key == "zoom_to_cursor")
						config.ui.zoom_to_cursor = (val == "true");
					else if (key == "tutorial_completed")
						config.ui.tutorial_completed = (val == "true");
					else if (key == "base_spacing")
						config.ui.base_spacing = std::stof(val);
					else if (key == "window_padding_x")
						config.ui.window_padding_x = std::stof(val);
					else if (key == "window_padding_y")
						config.ui.window_padding_y = std::stof(val);
					else if (key == "frame_padding_x")
						config.ui.frame_padding_x = std::stof(val);
					else if (key == "frame_padding_y")
						config.ui.frame_padding_y = std::stof(val);
					else if (key == "item_spacing_x")
						config.ui.item_spacing_x = std::stof(val);
					else if (key == "item_spacing_y")
						config.ui.item_spacing_y = std::stof(val);
					else if (key == "item_inner_spacing_x")
						config.ui.item_inner_spacing_x = std::stof(val);
					else if (key == "item_inner_spacing_y")
						config.ui.item_inner_spacing_y = std::stof(val);
					else if (key == "cell_padding_x")
						config.ui.cell_padding_x = std::stof(val);
					else if (key == "cell_padding_y")
						config.ui.cell_padding_y = std::stof(val);
					else if (key == "indent_spacing")
						config.ui.indent_spacing = std::stof(val);
					else if (key == "scrollbar_size")
						config.ui.scrollbar_size = std::stof(val);
					else if (key == "grab_min_size")
						config.ui.grab_min_size = std::stof(val);
					else if (key == "window_rounding")
						config.ui.window_rounding = std::stof(val);
					else if (key == "child_rounding")
						config.ui.child_rounding = std::stof(val);
					else if (key == "frame_rounding")
						config.ui.frame_rounding = std::stof(val);
					else if (key == "popup_rounding")
						config.ui.popup_rounding = std::stof(val);
					else if (key == "scrollbar_rounding")
						config.ui.scrollbar_rounding = std::stof(val);
					else if (key == "grab_rounding")
						config.ui.grab_rounding = std::stof(val);
					else if (key == "tab_rounding")
						config.ui.tab_rounding = std::stof(val);
					else if (key == "window_border_size")
						config.ui.window_border_size = std::stof(val);
					else if (key == "child_border_size")
						config.ui.child_border_size = std::stof(val);
					else if (key == "popup_border_size")
						config.ui.popup_border_size = std::stof(val);
					else if (key == "frame_border_size")
						config.ui.frame_border_size = std::stof(val);
					else if (key == "tab_border_size")
						config.ui.tab_border_size = std::stof(val);
					else if (key == "button_size")
						config.ui.button_size = std::stoi(val);
					else if (key == "icon_size")
						config.ui.icon_size = std::stoi(val);
					else if (key == "material_list_height")
						config.ui.material_list_height = std::stoi(val);
					else if (key == "set_list_height")
						config.ui.set_list_height = std::stoi(val);
					else if (key == "save_list_height")
						config.ui.save_list_height = std::stoi(val);
					else if (key == "stamp_list_height")
						config.ui.stamp_list_height = std::stoi(val);
					else if (key == "background_color")
						parse_color_string(val, config.ui.background_color);
					else if (key == "selection_box_color" || key == "selection_box_border")
						parse_color_string(val, config.ui.selection_box_color);
					else if (key == "selection_box_fill" || key == "selection_box_bg")
						parse_color_string(val, config.ui.selection_box_fill);
					else if (key == "tutorial_highlight_color")
						parse_color_string(val, config.ui.tutorial_highlight_color);
					else if (key == "icon_button_color" || key == "icon_button")
						parse_color_string(val, config.ui.icon_button_color);
					else if (key == "icon_button_hovered")
						parse_color_string(val, config.ui.icon_button_hovered);
					else if (key == "icon_button_active")
						parse_color_string(val, config.ui.icon_button_active);
				} catch (...) {}
			} else if (section == "Shortcuts") {
				ShortcutManager::load_from_config(key, val);
			} else if (section == "Colors") {
				color_overrides[key] = val;
			} else if (section == "Workshop") {
				if (key == "url") {
					config.workshop.url = val;
				} else if (key == "token") {
					config.workshop.token = val;
				} else if (key == "username") {
					config.workshop.username = val;
				}
			} else if (section == "Session") {
				try {
					if (key == "last_session_set")
						config.last_session_set = val;
					else if (key == "last_session_save")
						config.last_session_save = val;
					else if (key == "has_saved_session")
						config.has_saved_session = (val == "true");
					else if (key == "last_session_width")
						config.last_session_width = static_cast<uint32_t>(std::stoul(val));
					else if (key == "last_session_height")
						config.last_session_height = static_cast<uint32_t>(std::stoul(val));
				} catch (...) {}
			}
		}

		in.close();
	}

	if (!config.workshop.url.empty()) {
		WorkshopClient::set_base_url(config.workshop.url);
	}

	if (!config.workshop.token.empty()) {
		WorkshopClient::set_auth_token(config.workshop.token);
		WorkshopClient::check_auth([](bool, const std::string&) {});
	}

	Window::set_background_color(config.ui.background_color);

	Window::set_vsync(config.vsync);
	Window::set_target_fps(static_cast<uint32_t>(config.target_fps));
	Grid::set_processing_mode(static_cast<ProcessingMode>(config.processing_mode));
	uint32_t max_threads = std::max(1u, Grid::get_num_strips_y() / 2);
	uint32_t tc = config.thread_count;
	if (tc == 0 || tc > max_threads) {
		tc = max_threads;
		config.thread_count = tc;
	}
	Grid::configure_threads(tc);
	Vulkan::set_prevent_downclock(config.prevent_downclock);

	SDL_Window* window = Window::get_window();
	if (window) {
		if (config.is_fullscreen) {
			SDL_SetWindowFullscreen(window, true);
		} else if (config.is_maximized) {
			SDL_MaximizeWindow(window);
		} else {
			SDL_RestoreWindow(window);
			if (config.window_width > 200 && config.window_height > 200) {
				int target_w = static_cast<int>(config.window_width);
				int target_h = static_cast<int>(config.window_height);
				SDL_DisplayID disp = SDL_GetDisplayForWindow(window);
				if (disp == 0)
					disp = SDL_GetPrimaryDisplay();
				SDL_Rect usable{0, 0, 0, 0};
				if (disp != 0 && SDL_GetDisplayUsableBounds(disp, &usable) && usable.w > 200 && usable.h > 200) {
					target_w = std::min(target_w, usable.w);
					target_h = std::min(target_h, usable.h);
				}
				SDL_SetWindowSize(window, target_w, target_h);
			}
			if (config.window_x >= 0 && config.window_y >= 0) {
				SDL_SetWindowPosition(window, config.window_x, config.window_y);
			}
		}
	}
}

void ConfigManager::save() {
	SDL_Window* window = Window::get_window();
	if (window) {
		Uint32 flags = SDL_GetWindowFlags(window);
		config.is_maximized = (flags & SDL_WINDOW_MAXIMIZED) != 0;
		config.is_fullscreen = (flags & SDL_WINDOW_FULLSCREEN) != 0;

		if (!config.is_maximized && !config.is_fullscreen) {
			SDL_GetWindowPosition(window, &config.window_x, &config.window_y);
			SDL_GetWindowSize(window, reinterpret_cast<int*>(&config.window_width),
							  reinterpret_cast<int*>(&config.window_height));
		}
	}

	config.vsync = Window::get_vsync();
	config.target_fps = static_cast<uint32_t>(Window::get_target_fps());
	config.processing_mode = static_cast<uint32_t>(Grid::get_processing_mode());
	uint32_t saved_tc = Grid::get_thread_count();
	if (saved_tc == 0) {
		saved_tc = std::max(1u, Grid::get_num_strips_y() / 2);
	}
	config.thread_count = saved_tc;
	config.prevent_downclock = Vulkan::is_prevent_downclock_enabled();

	std::ofstream out("config.ini");
	if (!out.is_open())
		return;

	std::vector<std::string> win_lines;
	if (config.window_x >= 0 && config.window_x != default_config.window_x)
		win_lines.push_back("x = " + std::to_string(config.window_x));
	if (config.window_y >= 0 && config.window_y != default_config.window_y)
		win_lines.push_back("y = " + std::to_string(config.window_y));
	if (config.window_width != default_config.window_width)
		win_lines.push_back("width = " + std::to_string(config.window_width));
	if (config.window_height != default_config.window_height)
		win_lines.push_back("height = " + std::to_string(config.window_height));
	if (config.is_maximized != default_config.is_maximized)
		win_lines.push_back(std::string("maximized = ") + (config.is_maximized ? "true" : "false"));
	if (config.is_fullscreen != default_config.is_fullscreen)
		win_lines.push_back(std::string("fullscreen = ") + (config.is_fullscreen ? "true" : "false"));

	if (!win_lines.empty()) {
		out << "[Window]\n";
		for (const auto& l : win_lines)
			out << l << "\n";
		out << "\n";
	}

	std::vector<std::string> adv_lines;
	if (config.vsync != default_config.vsync)
		adv_lines.push_back(std::string("vsync = ") + (config.vsync ? "true" : "false"));
	if (config.target_fps != default_config.target_fps)
		adv_lines.push_back("target_fps = " + std::to_string(config.target_fps));
	if (config.processing_mode != default_config.processing_mode)
		adv_lines.push_back("processing_mode = " + std::to_string(config.processing_mode));
	if (config.thread_count != default_config.thread_count)
		adv_lines.push_back("thread_count = " + std::to_string(config.thread_count));
	if (config.prevent_downclock != default_config.prevent_downclock)
		adv_lines.push_back(std::string("prevent_downclock = ") + (config.prevent_downclock ? "true" : "false"));
	if (config.allow_large_neighborhoods != default_config.allow_large_neighborhoods)
		adv_lines.push_back(std::string("allow_large_neighborhoods = ") +
							(config.allow_large_neighborhoods ? "true" : "false"));
	if (config.compression_quality != default_config.compression_quality)
		adv_lines.push_back("compression_quality = " + std::to_string(config.compression_quality));

	if (!adv_lines.empty()) {
		out << "[Advanced]\n";
		for (const auto& l : adv_lines)
			out << l << "\n";
		out << "\n";
	}

	std::vector<std::string> ui_lines;
	if (config.ui.sidebar_x != default_config.ui.sidebar_x)
		ui_lines.push_back("sidebar_x = " + std::to_string(config.ui.sidebar_x));
	if (config.ui.sidebar_y != default_config.ui.sidebar_y)
		ui_lines.push_back("sidebar_y = " + std::to_string(config.ui.sidebar_y));
	if (config.ui.sidebar_width != default_config.ui.sidebar_width)
		ui_lines.push_back("sidebar_width = " + std::to_string(config.ui.sidebar_width));
	if (config.ui.compact_x != default_config.ui.compact_x)
		ui_lines.push_back("compact_x = " + std::to_string(config.ui.compact_x));
	if (config.ui.compact_y != default_config.ui.compact_y)
		ui_lines.push_back("compact_y = " + std::to_string(config.ui.compact_y));
	if (config.ui.compact_width != default_config.ui.compact_width)
		ui_lines.push_back("compact_width = " + std::to_string(config.ui.compact_width));
	if (config.ui.compact_height != default_config.ui.compact_height)
		ui_lines.push_back("compact_height = " + std::to_string(config.ui.compact_height));
	if (std::fabs(config.ui.font_size - default_config.ui.font_size) > 0.01f)
		ui_lines.push_back("font_size = " + std::to_string(config.ui.font_size));
	if (config.ui.show_fps != default_config.ui.show_fps)
		ui_lines.push_back(std::string("show_fps = ") + (config.ui.show_fps ? "true" : "false"));
	if (config.ui.show_active_cells != default_config.ui.show_active_cells)
		ui_lines.push_back(std::string("show_active_cells = ") + (config.ui.show_active_cells ? "true" : "false"));
	if (config.ui.show_simulation_status != default_config.ui.show_simulation_status)
		ui_lines.push_back(std::string("show_simulation_status = ") +
						   (config.ui.show_simulation_status ? "true" : "false"));
	if (config.ui.zoom_to_cursor != default_config.ui.zoom_to_cursor)
		ui_lines.push_back(std::string("zoom_to_cursor = ") + (config.ui.zoom_to_cursor ? "true" : "false"));
	if (config.ui.tutorial_completed != default_config.ui.tutorial_completed)
		ui_lines.push_back(std::string("tutorial_completed = ") + (config.ui.tutorial_completed ? "true" : "false"));
	if (std::fabs(config.ui.base_spacing - default_config.ui.base_spacing) > 0.01f)
		ui_lines.push_back("base_spacing = " + std::to_string(config.ui.base_spacing));
	if (std::fabs(config.ui.window_padding_x - default_config.ui.window_padding_x) > 0.01f)
		ui_lines.push_back("window_padding_x = " + std::to_string(config.ui.window_padding_x));
	if (std::fabs(config.ui.window_padding_y - default_config.ui.window_padding_y) > 0.01f)
		ui_lines.push_back("window_padding_y = " + std::to_string(config.ui.window_padding_y));
	if (std::fabs(config.ui.frame_padding_x - default_config.ui.frame_padding_x) > 0.01f)
		ui_lines.push_back("frame_padding_x = " + std::to_string(config.ui.frame_padding_x));
	if (std::fabs(config.ui.frame_padding_y - default_config.ui.frame_padding_y) > 0.01f)
		ui_lines.push_back("frame_padding_y = " + std::to_string(config.ui.frame_padding_y));
	if (std::fabs(config.ui.item_spacing_x - default_config.ui.item_spacing_x) > 0.01f)
		ui_lines.push_back("item_spacing_x = " + std::to_string(config.ui.item_spacing_x));
	if (std::fabs(config.ui.item_spacing_y - default_config.ui.item_spacing_y) > 0.01f)
		ui_lines.push_back("item_spacing_y = " + std::to_string(config.ui.item_spacing_y));
	if (std::fabs(config.ui.item_inner_spacing_x - default_config.ui.item_inner_spacing_x) > 0.01f)
		ui_lines.push_back("item_inner_spacing_x = " + std::to_string(config.ui.item_inner_spacing_x));
	if (std::fabs(config.ui.item_inner_spacing_y - default_config.ui.item_inner_spacing_y) > 0.01f)
		ui_lines.push_back("item_inner_spacing_y = " + std::to_string(config.ui.item_inner_spacing_y));
	if (std::fabs(config.ui.cell_padding_x - default_config.ui.cell_padding_x) > 0.01f)
		ui_lines.push_back("cell_padding_x = " + std::to_string(config.ui.cell_padding_x));
	if (std::fabs(config.ui.cell_padding_y - default_config.ui.cell_padding_y) > 0.01f)
		ui_lines.push_back("cell_padding_y = " + std::to_string(config.ui.cell_padding_y));
	if (std::fabs(config.ui.indent_spacing - default_config.ui.indent_spacing) > 0.01f)
		ui_lines.push_back("indent_spacing = " + std::to_string(config.ui.indent_spacing));
	if (std::fabs(config.ui.scrollbar_size - default_config.ui.scrollbar_size) > 0.01f)
		ui_lines.push_back("scrollbar_size = " + std::to_string(config.ui.scrollbar_size));
	if (std::fabs(config.ui.grab_min_size - default_config.ui.grab_min_size) > 0.01f)
		ui_lines.push_back("grab_min_size = " + std::to_string(config.ui.grab_min_size));
	if (std::fabs(config.ui.window_rounding - default_config.ui.window_rounding) > 0.01f)
		ui_lines.push_back("window_rounding = " + std::to_string(config.ui.window_rounding));
	if (std::fabs(config.ui.child_rounding - default_config.ui.child_rounding) > 0.01f)
		ui_lines.push_back("child_rounding = " + std::to_string(config.ui.child_rounding));
	if (std::fabs(config.ui.frame_rounding - default_config.ui.frame_rounding) > 0.01f)
		ui_lines.push_back("frame_rounding = " + std::to_string(config.ui.frame_rounding));
	if (std::fabs(config.ui.popup_rounding - default_config.ui.popup_rounding) > 0.01f)
		ui_lines.push_back("popup_rounding = " + std::to_string(config.ui.popup_rounding));
	if (std::fabs(config.ui.scrollbar_rounding - default_config.ui.scrollbar_rounding) > 0.01f)
		ui_lines.push_back("scrollbar_rounding = " + std::to_string(config.ui.scrollbar_rounding));
	if (std::fabs(config.ui.grab_rounding - default_config.ui.grab_rounding) > 0.01f)
		ui_lines.push_back("grab_rounding = " + std::to_string(config.ui.grab_rounding));
	if (std::fabs(config.ui.tab_rounding - default_config.ui.tab_rounding) > 0.01f)
		ui_lines.push_back("tab_rounding = " + std::to_string(config.ui.tab_rounding));
	if (std::fabs(config.ui.window_border_size - default_config.ui.window_border_size) > 0.01f)
		ui_lines.push_back("window_border_size = " + std::to_string(config.ui.window_border_size));
	if (std::fabs(config.ui.child_border_size - default_config.ui.child_border_size) > 0.01f)
		ui_lines.push_back("child_border_size = " + std::to_string(config.ui.child_border_size));
	if (std::fabs(config.ui.popup_border_size - default_config.ui.popup_border_size) > 0.01f)
		ui_lines.push_back("popup_border_size = " + std::to_string(config.ui.popup_border_size));
	if (std::fabs(config.ui.frame_border_size - default_config.ui.frame_border_size) > 0.01f)
		ui_lines.push_back("frame_border_size = " + std::to_string(config.ui.frame_border_size));
	if (std::fabs(config.ui.tab_border_size - default_config.ui.tab_border_size) > 0.01f)
		ui_lines.push_back("tab_border_size = " + std::to_string(config.ui.tab_border_size));
	if (config.ui.button_size != default_config.ui.button_size)
		ui_lines.push_back("button_size = " + std::to_string(config.ui.button_size));
	if (config.ui.icon_size != default_config.ui.icon_size)
		ui_lines.push_back("icon_size = " + std::to_string(config.ui.icon_size));
	if (config.ui.material_list_height != default_config.ui.material_list_height)
		ui_lines.push_back("material_list_height = " + std::to_string(config.ui.material_list_height));
	if (config.ui.set_list_height != default_config.ui.set_list_height)
		ui_lines.push_back("set_list_height = " + std::to_string(config.ui.set_list_height));
	if (config.ui.save_list_height != default_config.ui.save_list_height)
		ui_lines.push_back("save_list_height = " + std::to_string(config.ui.save_list_height));
	if (config.ui.stamp_list_height != default_config.ui.stamp_list_height)
		ui_lines.push_back("stamp_list_height = " + std::to_string(config.ui.stamp_list_height));
	if (color_differs(config.ui.background_color, default_config.ui.background_color))
		ui_lines.push_back("background_color = " + color_to_hex(config.ui.background_color));
	if (color_differs(config.ui.selection_box_color, default_config.ui.selection_box_color))
		ui_lines.push_back("selection_box_color = " + color_to_hex(config.ui.selection_box_color));
	if (color_differs(config.ui.selection_box_fill, default_config.ui.selection_box_fill))
		ui_lines.push_back("selection_box_fill = " + color_to_hex(config.ui.selection_box_fill));
		if (color_differs(config.ui.tutorial_highlight_color, default_config.ui.tutorial_highlight_color))
		ui_lines.emplace_back("tutorial_highlight_color = " + color_to_hex(config.ui.tutorial_highlight_color));
	if (color_differs(config.ui.icon_button_color, default_config.ui.icon_button_color))
		ui_lines.emplace_back("icon_button_color = " + color_to_hex(config.ui.icon_button_color));
	if (color_differs(config.ui.icon_button_hovered, default_config.ui.icon_button_hovered))
		ui_lines.emplace_back("icon_button_hovered = " + color_to_hex(config.ui.icon_button_hovered));
	if (color_differs(config.ui.icon_button_active, default_config.ui.icon_button_active))
		ui_lines.emplace_back("icon_button_active = " + color_to_hex(config.ui.icon_button_active));

	if (!ui_lines.empty()) {
		out << "[UI]\n";
		for (const auto& l : ui_lines)
			out << l << "\n";
		out << "\n";
	}

	if (ShortcutManager::any_modified()) {
		out << "[Shortcuts]\n";
		for (const auto& s : ShortcutManager::get_all()) {
			if (s.current_key != s.default_key) {
				out << s.id << " = " << s.current_key << "\n";
			}
		}
		out << "\n";
	}

	if (!color_overrides.empty()) {
		out << "[Colors]\n";
		for (const auto& [name, val] : color_overrides) {
			out << name << " = " << val << "\n";
		}
		out << "\n";
	}

	if (!config.workshop.url.empty() || !config.workshop.token.empty() || !config.workshop.username.empty()) {
		out << "[Workshop]\n";
		if (!config.workshop.url.empty())
			out << "url = " << config.workshop.url << "\n";
		if (!config.workshop.token.empty())
			out << "token = " << config.workshop.token << "\n";
		if (!config.workshop.username.empty())
			out << "username = " << config.workshop.username << "\n";
		out << "\n";
	}

	out << "[Session]\n";
	if (!config.last_session_set.empty())
		out << "last_session_set = " << config.last_session_set << "\n";
	if (!config.last_session_save.empty())
		out << "last_session_save = " << config.last_session_save << "\n";
	out << "has_saved_session = " << (config.has_saved_session ? "true" : "false") << "\n";
	if (config.last_session_width > 0)
		out << "last_session_width = " << config.last_session_width << "\n";
	if (config.last_session_height > 0)
		out << "last_session_height = " << config.last_session_height << "\n\n";

	out.close();
}