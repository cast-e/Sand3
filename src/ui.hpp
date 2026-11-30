#pragma once

#include <SDL3/SDL.h>
#include <imgui.h>

#include <algorithm>
#include <string>
#include <vector>

#include "gradient.hpp"
#include "grid.hpp"
#include "icon_manager.hpp"

enum class BrushShape : int { Square, Circle, Size };
enum class ToolMode : int { Brush, Select, Attribute };
enum class ResizeHandle : int { None, TopLeft, Top, TopRight, Right, BottomRight, Bottom, BottomLeft, Left };
enum class SelectionState : int { None, Selecting, Selected, Moving, Pasting, Resizing };

struct SelectionBox {
	int start_x = 0;
	int start_y = 0;
	int current_x = 0;
	int current_y = 0;

	[[nodiscard]] int min_x() const { return std::clamp(std::min(start_x, current_x), 0, static_cast<int>(Grid::get_width()) - 1); }
	[[nodiscard]] int max_x() const { return std::clamp(std::max(start_x, current_x), 0, static_cast<int>(Grid::get_width()) - 1); }
	[[nodiscard]] int min_y() const { return std::clamp(std::min(start_y, current_y), 0, static_cast<int>(Grid::get_height()) - 1); }
	[[nodiscard]] int max_y() const { return std::clamp(std::max(start_y, current_y), 0, static_cast<int>(Grid::get_height()) - 1); }
	[[nodiscard]] int width() const { return max_x() - min_x() + 1; }
	[[nodiscard]] int height() const { return max_y() - min_y() + 1; }
	[[nodiscard]] bool contains(int x, int y) const { return x >= min_x() && x <= max_x() && y >= min_y() && y <= max_y(); }
};

struct ClipboardData {
	int width = 0;
	int height = 0;
	std::vector<Cell> cells;
	[[nodiscard]] bool empty() const { return cells.empty() || width <= 0 || height <= 0; }
	void clear() {
		width = 0;
		height = 0;
		cells.clear();
	}
};

class UIRuleEditor;
class UIMaterialEditor;
class UISetManager;
class UISaveManager;
class UIModals;
class SaveManager;

class UI {
	friend class UIRuleEditor;
	friend class UIMaterialEditor;
	friend class UISetManager;
	friend class UISaveManager;
	friend class UIModals;
	friend class SaveManager;

public:
	UI() = delete;

	static void init();
	static void shutdown();

	static void render();
	static void handle_interaction();

	static void trigger_exit();
	static bool has_unsaved_changes() { return unsaved_changes; }
	static void set_unsaved_changes(bool val) { unsaved_changes = val; }
	static void set_material_list_bounds(ImVec2 min, ImVec2 max);
	static bool should_update() { return update; }
	static void pause_simulation() { update = false; }
	static bool should_step() { return step_frame; }
	static void reset_step() { step_frame = false; }
	static void on_step_completed();
	static void reset_stepping_sequence() { stepping_sequence_active = false; }
	static bool is_stepping_sequence_active() { return stepping_sequence_active; }

	static const ImVec4* get_default_colors();
	static void reset_theme_colors();
	static float get_spacing(float offset = 0.0f);
	static float get_button_height(float offset = 0.0f);
	static void apply_theme_style(ImGuiStyle& style, const struct UIConfig& cfg);

	static BrushShape get_brush_shape() { return brush_shape; }
	static MaterialID get_selected_id() { return selected_id; }
	static void set_selected_id(MaterialID id) { selected_id = id; }
	static bool brush_overwrite_attributes;
	static bool brush_air_mask;
	static bool attr_brush_continuous;
	static bool has_attributes;
	static void update_attribute_status();

	static ToolMode get_tool_mode() { return current_tool; }
	static void set_tool_mode(ToolMode mode);
	static SelectionState get_selection_state() { return selection_state; }
	static void set_selection_state(SelectionState state) { selection_state = state; }
	static ResizeHandle get_active_resize_handle() { return active_resize_handle; }
	static const SelectionBox& get_selection_box() { return selection_box; }
	static void set_selection_box(const SelectionBox& box) { selection_box = box; }
	static const ClipboardData& get_clipboard() { return clipboard; }
	static bool get_transparent() { return transparent_mode; }
	static void set_transparent(bool val) { transparent_mode = val; }
	static bool get_transparent_paste() { return transparent_mode; }
	static void set_transparent_paste(bool val) { transparent_mode = val; }
	static int get_floating_width() { return floating_width; }
	static int get_floating_height() { return floating_height; }
	static int get_current_floating_x() { return current_floating_x; }
	static int get_current_floating_y() { return current_floating_y; }

	static void copy_selection();
	static void cut_selection();
	static void fill_selection(MaterialID id);
	static void flood_fill(uint32_t start_x, uint32_t start_y, MaterialID fill_mat);
	static void flood_fill_attribute(uint32_t start_x, uint32_t start_y, uint8_t attr_idx, float val, bool set_exact);
	static void rotate_selection(bool clockwise = true);
	static void paste_clipboard();
	static void clear_clipboard();
	static void load_stamp(const std::vector<Cell>& cells, uint32_t w, uint32_t h);
	static void deselect();
	static void restore_selection_state(ToolMode mode, SelectionState state, const SelectionBox& box);
	static void start_moving_selection(int gx, int gy);
	static void move_floating_selection(int gx, int gy);
	static void drop_moving_selection();

	static bool button_with_icon(const char* label, SDL_Texture* icon, const ImVec2& size = ImVec2(0, 0));
	static bool selectable_with_color(const char* label, const ImVec4& color, bool selected,
									  ImGuiSelectableFlags flags = 0, const ImVec2& size = ImVec2(0, 0),
									  bool show_checkbox = false);
	static bool custom_checkbox(const char* label, bool* val, IconID icon_id = IconID::Count,
								const char* tooltip = nullptr, const ImVec2& size = ImVec2(0.0f, 0.0f));
	static bool gradient_editor(const char* label, ColorGradient& gradient, float min_val = 0.0f, float max_val = 1.0f,
								float width = 0.0f);
	static void render_floating_toolbar();

	static void refresh_workshop_items();
	static void remove_workshop_item(const std::string& item_id);
	static void validate_online_items(bool force = false);
	static void handle_uri(const std::string& uri);
	static std::string generate_thumbnail_base64(int type_idx, const std::string& target_set,
												 const std::string& target_file = "");

	struct MaterialShortcutItem {
		std::string name;
		MaterialID id = 0;
		std::string custom_shortcut;
		std::string effective_shortcut;
		bool is_custom = false;
	};

	static std::vector<MaterialShortcutItem> get_all_material_shortcuts();
	static std::string get_effective_material_shortcut(MaterialID id);

	static void set_sidebar_tab(int tab_idx);
	static int get_sidebar_tab();

	static ImVec2 get_header_min();
	static ImVec2 get_header_max();
	static ImVec2 get_toolbar_min();
	static ImVec2 get_toolbar_max();
	static ImVec2 get_canvas_min();
	static ImVec2 get_canvas_max();
	static ImVec2 get_sidebar_min();
	static ImVec2 get_sidebar_max();
	static ImVec2 get_material_list_min();
	static ImVec2 get_material_list_max();

private:
	static void render_header(ImGuiIO& io);
	static void render_sim_content();
	static void render_material_editor();
	static void render_manage_sets();
	static void render_save_load();
	static void render_mouse_overlay();

	static void handle_zoom_and_pan(ImGuiIO& io);
	static void handle_keyboard_shortcuts(ImGuiIO& io);
	static void handle_mouse_wheel_brush_size(ImGuiIO& io);
	static void handle_canvas_interaction();

	static char save_file_name_buf[128];
	static char save_as_buf[64];
	static char new_set_name_buf[64];

	static int selected_save_id;
	static int selected_stamp_id;
	static MaterialID selected_id;
	static int mouse_size;
	static BrushShape brush_shape;

	static bool duplicate_set_checkbox;
	static bool exit_save_as_new_set;

	static bool update;
	static bool step_frame;
	static bool stepping_sequence_active;

	static bool unsaved_changes;
	static std::string pending_set_switch;
	static std::string pending_save_load;
	static bool ui_compact;

	static float zoom;
	static float pan_x;
	static float pan_y;
	static float target_zoom;
	static float target_pan_x;
	static float target_pan_y;

	static ToolMode current_tool;
	static int attr_tool_target_index;
	static int attr_tool_mode;
	static float attr_tool_value;
	static SelectionState selection_state;
	static ResizeHandle active_resize_handle;
	static SelectionBox selection_box;
	static ClipboardData clipboard;
	static std::vector<Cell> floating_cells;
	static std::vector<Cell> move_initial_cells;
	static int floating_width;
	static int floating_height;
	static int move_initial_width;
	static int move_initial_height;
	static int move_origin_x;
	static int move_origin_y;
	static int move_grab_offset_x;
	static int move_grab_offset_y;
	static int current_floating_x;
	static int current_floating_y;
	static bool transparent_mode;
};