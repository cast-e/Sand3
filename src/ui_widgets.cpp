#include "ui_widgets.hpp"

#include <imgui_internal.h>

#include <algorithm>
#include <cmath>
#include <string>

#include "config_manager.hpp"
#include "ui_theme.hpp"

static ImU32 to_imu32(const std::array<float, 4>& c) {
	return ImGui::ColorConvertFloat4ToU32(ImVec4(c[0], c[1], c[2], c[3]));
}

bool UIWidgets::button(const char* label, const ImVec2& size) { return button_with_icon(label, nullptr, size); }

bool UIWidgets::button_with_icon(const char* label, SDL_Texture* icon, const ImVec2& size_arg) {
	ImGuiWindow* window = ImGui::GetCurrentWindow();
	if (window->SkipItems)
		return false;

	ImGuiContext& g = *GImGui;
	const ImGuiStyle& style = g.Style;
	const auto& cfg = ConfigManager::get_config();
	const ImGuiID id = window->GetID(label);
	const char* label_end = ImGui::FindRenderedTextEnd(label);
	const ImVec2 text_size = ImGui::CalcTextSize(label, label_end, false);

	const float ui_scale = UITheme::get_ui_scale();
	float default_btn_h = ((cfg.ui.button_size > 0) ? static_cast<float>(cfg.ui.button_size) : 30.0f) * ui_scale;
	float req_h = (size_arg.y > 0.0f) ? size_arg.y : default_btn_h;
	float base_icon_sz = ((cfg.ui.icon_size > 0) ? static_cast<float>(cfg.ui.icon_size) : 16.0f) * ui_scale;
	float icon_sz =
		icon ? std::min(base_icon_sz, std::max(8.0f, (req_h >= base_icon_sz + 2.0f) ? base_icon_sz : (req_h - 2.0f)))
			 : 0.0f;
	const float spacing = (icon && text_size.x > 0.0f) ? 6.0f : 0.0f;
	const float total_content_w = (icon ? icon_sz : 0.0f) + spacing + text_size.x;

	ImVec2 pos = window->DC.CursorPos;
	float req_w;
	if (size_arg.x > 0.0f) {
		req_w = size_arg.x;
	} else {
		req_w = (text_size.x > 0.0f ? (total_content_w + style.FramePadding.x * 2.0f) : req_h);
	}
	ImVec2 size(req_w, req_h);

	const ImRect bb(pos, ImVec2(pos.x + size.x, pos.y + size.y));
	ImGui::ItemSize(size, style.FramePadding.y);
	if (!ImGui::ItemAdd(bb, id))
		return false;

	bool hovered, held;
	bool pressed = ImGui::ButtonBehavior(bb, id, &hovered, &held, ImGuiButtonFlags_None);

	bool btn_col_pushed = false;
	for (int i = 0; i < g.ColorStack.Size; ++i) {
		if (g.ColorStack[i].Col == ImGuiCol_Button) {
			btn_col_pushed = true;
			break;
		}
	}

	ImU32 col;
	if (!btn_col_pushed && icon != nullptr) {
		const ImVec4& ic_col = (held && hovered) ? cfg.ui.icon_button_active
							   : hovered		 ? cfg.ui.icon_button_hovered
												 : cfg.ui.icon_button_color;
		col = ImGui::ColorConvertFloat4ToU32(ic_col);
	} else {
		col = ImGui::GetColorU32((held && hovered) ? ImGuiCol_ButtonActive
								 : hovered		   ? ImGuiCol_ButtonHovered
												   : ImGuiCol_Button);
	}

	ImGui::RenderNavCursor(bb, id);
	ImGui::RenderFrame(bb.Min, bb.Max, col, true, style.FrameRounding);

	float content_start_x = std::round(bb.Min.x + (bb.GetWidth() - total_content_w) * 0.5f);
	if (content_start_x < bb.Min.x + style.FramePadding.x)
		content_start_x = bb.Min.x + style.FramePadding.x;

	if (icon) {
		float icon_x = (text_size.x > 0.0f) ? content_start_x : std::round(bb.Min.x + (bb.GetWidth() - icon_sz) * 0.5f);
		float icon_y = std::round(bb.Min.y + (bb.GetHeight() - icon_sz) * 0.5f);
		ImVec2 icon_min(icon_x, icon_y);
		ImVec2 icon_max(icon_x + icon_sz, icon_y + icon_sz);
		bool is_disabled = (g.CurrentItemFlags & ImGuiItemFlags_Disabled) != 0;

		ImU32 icon_tint = is_disabled ? IM_COL32(180, 180, 180, 130) : IM_COL32(255, 255, 255, 255);
		window->DrawList->AddImage((ImTextureID)(intptr_t)icon, icon_min, icon_max, ImVec2(0, 0), ImVec2(1, 1),
								   icon_tint);
	}

	if (text_size.x > 0.0f) {
		if (icon) {
			float text_x = std::round(content_start_x + icon_sz + spacing);
			ImVec2 text_min(text_x, bb.Min.y + style.FramePadding.y);
			ImVec2 text_max(bb.Max.x - style.FramePadding.x, bb.Max.y - style.FramePadding.y);
			ImGui::RenderTextClipped(text_min, text_max, label, label_end, &text_size, ImVec2(0.0f, 0.5f), &bb);
		} else {
			ImVec2 text_min(bb.Min.x + style.FramePadding.x, bb.Min.y + style.FramePadding.y);
			ImVec2 text_max(bb.Max.x - style.FramePadding.x, bb.Max.y - style.FramePadding.y);
			ImGui::RenderTextClipped(text_min, text_max, label, label_end, &text_size, style.ButtonTextAlign, &bb);
		}
	}

	return pressed;
}

bool UIWidgets::selectable_with_color(const char* label, const ImVec4& color, bool selected, ImGuiSelectableFlags flags,
									  const ImVec2& size_arg, bool show_checkbox) {
	ImGuiWindow* window = ImGui::GetCurrentWindow();
	if (window->SkipItems)
		return false;

	ImGuiContext& g = *GImGui;
	const ImGuiStyle& style = g.Style;

	const char* label_end = ImGui::FindRenderedTextEnd(label);
	const ImVec2 text_size = ImGui::CalcTextSize(label, label_end, false);

	const float swatch_sz = 14.0f;
	const float check_sz = 14.0f;
	const float spacing = 6.0f;

	float total_content_w =
		(show_checkbox ? (check_sz + spacing) : 0.0f) + (color.w > 0.0f ? (swatch_sz + spacing) : 0.0f) + text_size.x;
	float min_h = std::max(text_size.y, swatch_sz);
	if (show_checkbox) {
		min_h = std::max(min_h, check_sz);
	}
	float req_h = (size_arg.y != 0.0f) ? size_arg.y : (min_h + style.FramePadding.y * 0.5f);

	ImGuiSelectableFlags actual_flags = flags;
	ImVec2 actual_size;
	if (size_arg.x != 0.0f) {
		actual_size = ImVec2(size_arg.x, req_h);
	} else {
		actual_size = ImVec2(total_content_w, req_h);
		actual_flags |= ImGuiSelectableFlags_SpanAvailWidth;
	}

	std::string id_str = "##sel_col_" + std::string(label);
	bool pressed = ImGui::Selectable(id_str.c_str(), selected, actual_flags, actual_size);

	ImVec2 min = ImGui::GetItemRectMin();
	ImVec2 max = ImGui::GetItemRectMax();
	float center_y = std::round(min.y + (max.y - min.y) * 0.5f);
	float cur_x = min.x + std::max(6.0f, style.FramePadding.x);

	if (show_checkbox) {
		ImVec2 check_min(cur_x, std::round(center_y - check_sz * 0.5f));
		ImVec2 check_max(cur_x + check_sz, check_min.y + check_sz);
		ImU32 check_bg = ImGui::GetColorU32(selected ? ImGuiCol_FrameBgActive : ImGuiCol_FrameBg);
		ImGui::RenderFrame(check_min, check_max, check_bg, true, style.FrameRounding);
		if (selected) {
			float pad = std::max(1.0f, IM_TRUNC(check_sz / 6.0f));
			ImGui::RenderCheckMark(window->DrawList, ImVec2(check_min.x + pad, check_min.y + pad),
								   ImGui::GetColorU32(ImGuiCol_CheckMark), check_sz - pad * 2.0f);
		}
		cur_x = check_max.x + spacing;
	}

	if (color.w > 0.0f) {
		ImVec2 swatch_min(cur_x, std::round(center_y - swatch_sz * 0.5f));
		ImVec2 swatch_max(cur_x + swatch_sz, swatch_min.y + swatch_sz);
		window->DrawList->AddRectFilled(swatch_min, swatch_max, ImGui::GetColorU32(color), 2.0f);
		window->DrawList->AddRect(swatch_min, swatch_max, IM_COL32(255, 255, 255, 45), 2.0f);
		window->DrawList->AddRect(swatch_min, swatch_max, ImGui::GetColorU32(style.Colors[ImGuiCol_Border]), 2.0f);
		cur_x = swatch_max.x + spacing;
	}

	if (text_size.x > 0.0f) {
		ImVec2 text_min(cur_x, min.y);
		ImVec2 text_max(max.x - style.FramePadding.x, max.y);
		ImRect clip_rect(min, max);
		ImGui::RenderTextClipped(text_min, text_max, label, label_end, &text_size, ImVec2(0.0f, 0.5f), &clip_rect);
	}

	return pressed;
}

bool UIWidgets::custom_checkbox(const char* label, bool* val, IconID icon_id, const char* tooltip,
								const ImVec2& size_arg) {
	const auto& cfg = ConfigManager::get_config();
	if (*val) {
		const ImVec4& active_col = cfg.ui.icon_button_active;
		ImVec4 hover_col = ImVec4(std::min(1.0f, active_col.x * 1.25f), std::min(1.0f, active_col.y * 1.25f),
								  std::min(1.0f, active_col.z * 1.25f), 1.0f);
		ImGui::PushStyleColor(ImGuiCol_Button, active_col);
		ImGui::PushStyleColor(ImGuiCol_ButtonHovered, hover_col);
		ImGui::PushStyleColor(ImGuiCol_ButtonActive, active_col);
	} else {
		ImGui::PushStyleColor(ImGuiCol_Button, cfg.ui.icon_button_color);
		ImGui::PushStyleColor(ImGuiCol_ButtonHovered, cfg.ui.icon_button_hovered);
		ImGui::PushStyleColor(ImGuiCol_ButtonActive, cfg.ui.icon_button_active);
	}

	SDL_Texture* tex = (icon_id != IconID::Count) ? IconManager::get(icon_id) : nullptr;
	bool clicked = button_with_icon(label, tex, size_arg);
	ImGui::PopStyleColor(3);

	if (clicked) {
		*val = !*val;
	}
	if (tooltip && tooltip[0] != '\0' && ImGui::IsItemHovered()) {
		ImGui::SetTooltip("%s", tooltip);
	}
	return clicked;
}

struct GradZoomState {
	float zoom = 1.0f;
	float view_center = 0.0f;
	bool initialized = false;
};
static std::unordered_map<ImGuiID, GradZoomState> s_grad_zoom_states;

static int s_drag_stop_idx = -1;
static float s_drag_start_mouse_x = 0.0f;
static float s_drag_start_stop_pos = 0.0f;
static bool s_is_dragging = false;
static bool s_is_panning_rmb = false;
static ImGuiID s_active_grad_id = 0;

bool UIWidgets::gradient_editor(const char* label, ColorGradient& gradient, float min_val, float max_val, float width) {
	if (max_val <= min_val) {
		max_val = min_val + 1.0f;
	}
	float range_span = max_val - min_val;

	if (gradient.stops.empty()) {
		gradient.stops = {{min_val, {0.0f, 0.0f, 0.0f, 1.0f}}, {max_val, {1.0f, 1.0f, 1.0f, 1.0f}}};
		gradient.selected_stop = 0;
	} else {
		bool all_01 = true;
		for (const auto& s : gradient.stops) {
			if (s.pos < 0.0f || s.pos > 1.0f) {
				all_01 = false;
				break;
			}
		}
		if (all_01 && range_span > 1.5f) {
			for (auto& s : gradient.stops) {
				s.pos = min_val + s.pos * range_span;
			}
			gradient.sort_stops();
		}
	}

	bool changed = false;
	ImGui::PushID(label);

	ImGuiID widget_id = ImGui::GetID("##grad_widget");
	auto& zoom_state = s_grad_zoom_states[widget_id];
	if (!zoom_state.initialized) {
		zoom_state.zoom = 1.0f;
		zoom_state.view_center = (min_val + max_val) * 0.5f;
		zoom_state.initialized = true;
	}

	float total_span = range_span;
	float visible_span = total_span / zoom_state.zoom;
	float half_span = visible_span * 0.5f;

	if (visible_span >= total_span) {
		zoom_state.zoom = 1.0f;
		zoom_state.view_center = (min_val + max_val) * 0.5f;
	} else {
		zoom_state.view_center = std::clamp(zoom_state.view_center, min_val + half_span, max_val - half_span);
	}
	float view_min = zoom_state.view_center - half_span;
	float view_max = zoom_state.view_center + half_span;

	float avail_w = (width > 0.0f) ? width : ImGui::GetContentRegionAvail().x;
	if (avail_w < 160.0f)
		avail_w = 160.0f;

	const float bar_h = 38.0f;
	const float spacing = 4.0f;
	const float zoom_btn_w = 26.0f;
	const float reset_btn_w = 30.0f;
	const float swatch_w = bar_h;
	const float side_controls_w = zoom_btn_w + spacing + zoom_btn_w + spacing + reset_btn_w + spacing + swatch_w;
	const float bar_w = std::max(60.0f, avail_w - side_controls_w - spacing);

	ImVec2 bar_p0 = ImGui::GetCursorScreenPos();
	ImVec2 bar_p1(bar_p0.x + bar_w, bar_p0.y + bar_h);

	ImGui::InvisibleButton("grad_bar", ImVec2(bar_w, bar_h));
	bool is_hovered = ImGui::IsItemHovered();
	ImGuiIO& io = ImGui::GetIO();
	ImDrawList* draw_list = ImGui::GetWindowDrawList();

	if (gradient.selected_stop < 0 || gradient.selected_stop >= static_cast<int>(gradient.stops.size())) {
		gradient.selected_stop = 0;
	}

	ImGuiID current_grad_id = ImGui::GetID("grad_bar");

	const float handle_w = 10.0f;
	const float handle_h = 20.0f;

	auto pos_to_x = [&](float p) -> float {
		float u = (p - view_min) / visible_span;
		return bar_p0.x + u * bar_w;
	};

	auto x_to_pos = [&](float x) -> float {
		float u = std::clamp((x - bar_p0.x) / bar_w, 0.0f, 1.0f);
		return view_min + u * visible_span;
	};

	const int check_sz = 6;
	draw_list->PushClipRect(bar_p0, bar_p1, true);
	for (int y = 0; y < static_cast<int>(bar_h); y += check_sz) {
		for (int x = 0; x < static_cast<int>(bar_w); x += check_sz) {
			int ix = x / check_sz;
			int iy = y / check_sz;
			ImU32 c = ((ix + iy) & 1) ? IM_COL32(50, 50, 50, 255) : IM_COL32(35, 35, 35, 255);
			draw_list->AddRectFilled(
				ImVec2(bar_p0.x + static_cast<float>(x), bar_p0.y + static_cast<float>(y)),
				ImVec2(bar_p0.x + static_cast<float>(std::min(x + check_sz, static_cast<int>(bar_w))),
					   bar_p0.y + static_cast<float>(std::min(y + check_sz, static_cast<int>(bar_h)))),
				c);
		}
	}

	const int segs = 96;
	float step_px = bar_w / static_cast<float>(segs);
	for (int i = 0; i < segs; ++i) {
		float xA = bar_p0.x + static_cast<float>(i) * step_px;
		float xB = (i == segs - 1) ? bar_p1.x : (xA + step_px);
		float valA = x_to_pos(xA);
		float valB = x_to_pos(xB);
		ImU32 colA = to_imu32(gradient.sample(valA));
		ImU32 colB = to_imu32(gradient.sample(valB));
		draw_list->AddRectFilledMultiColor(ImVec2(xA, bar_p0.y), ImVec2(xB, bar_p1.y), colA, colB, colB, colA);
	}

	bool offscreen_left = false;
	bool offscreen_right = false;
	for (const auto& s : gradient.stops) {
		if (s.pos < view_min)
			offscreen_left = true;
		if (s.pos > view_max)
			offscreen_right = true;
	}
	if (offscreen_left) {
		draw_list->AddTriangleFilled(
			ImVec2(bar_p0.x + 1.0f, bar_p0.y + bar_h * 0.5f), ImVec2(bar_p0.x + 7.0f, bar_p0.y + bar_h * 0.5f - 6.0f),
			ImVec2(bar_p0.x + 7.0f, bar_p0.y + bar_h * 0.5f + 6.0f), IM_COL32(255, 255, 255, 200));
	}
	if (offscreen_right) {
		draw_list->AddTriangleFilled(
			ImVec2(bar_p1.x - 1.0f, bar_p0.y + bar_h * 0.5f), ImVec2(bar_p1.x - 7.0f, bar_p0.y + bar_h * 0.5f - 6.0f),
			ImVec2(bar_p1.x - 7.0f, bar_p0.y + bar_h * 0.5f + 6.0f), IM_COL32(255, 255, 255, 200));
	}

	if (is_hovered) {
		if (io.MouseWheel != 0.0f && io.KeyShift) {
			float zoom_factor = (io.MouseWheel > 0.0f) ? 1.25f : (1.0f / 1.25f);
			float mouse_pos_val = x_to_pos(io.MousePos.x);
			float new_zoom = std::clamp(zoom_state.zoom * zoom_factor, 1.0f, 50.0f);
			if (new_zoom <= 1.05f) {
				new_zoom = 1.0f;
				zoom_state.view_center = (min_val + max_val) * 0.5f;
			} else {
				float u = std::clamp((io.MousePos.x - bar_p0.x) / bar_w, 0.0f, 1.0f);
				float new_span = total_span / new_zoom;
				zoom_state.view_center = mouse_pos_val + (0.5f - u) * new_span;
			}
			zoom_state.zoom = new_zoom;
		}

		if (ImGui::IsMouseDragging(ImGuiMouseButton_Middle)) {
			float dx = io.MouseDelta.x;
			zoom_state.view_center -= (dx / bar_w) * visible_span;
		}

		if (ImGui::IsKeyPressed(ImGuiKey_Equal) || ImGui::IsKeyPressed(ImGuiKey_KeypadAdd)) {
			zoom_state.zoom = std::min(50.0f, zoom_state.zoom * 1.35f);
			if (gradient.selected_stop >= 0 && gradient.selected_stop < static_cast<int>(gradient.stops.size())) {
				zoom_state.view_center = gradient.stops[gradient.selected_stop].pos;
			}
		}
		if (ImGui::IsKeyPressed(ImGuiKey_Minus) || ImGui::IsKeyPressed(ImGuiKey_KeypadSubtract)) {
			float new_zoom = std::max(1.0f, zoom_state.zoom / 1.35f);
			zoom_state.zoom = (new_zoom <= 1.05f) ? 1.0f : new_zoom;
			if (zoom_state.zoom == 1.0f) {
				zoom_state.view_center = (min_val + max_val) * 0.5f;
			}
		}
		if (ImGui::IsKeyPressed(ImGuiKey_0) || ImGui::IsKeyPressed(ImGuiKey_R)) {
			zoom_state.zoom = 1.0f;
			zoom_state.view_center = (min_val + max_val) * 0.5f;
		}
		if (ImGui::IsKeyPressed(ImGuiKey_Delete) && gradient.stops.size() > 1) {
			gradient.remove_stop(gradient.selected_stop);
			changed = true;
		}
	}

	if (is_hovered && !s_is_dragging && !s_is_panning_rmb) {
		if (gradient.stops.size() >= ColorGradient::MAX_STOPS) {
			ImGui::SetTooltip("Click to select/drag stop (Max %zu stops reached)\nRight-click stop or Del to delete",
							  ColorGradient::MAX_STOPS);
		} else {
			ImGui::SetTooltip("Click to add stop or select/drag existing\nRight-click stop or Del to delete");
		}
	}

	if (is_hovered && ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
		int closest_stop = -1;
		float min_dist = 1e9f;
		for (int i = 0; i < static_cast<int>(gradient.stops.size()); ++i) {
			float px = pos_to_x(gradient.stops[i].pos);
			float dist = std::abs(io.MousePos.x - px);
			if (dist < min_dist) {
				min_dist = dist;
				closest_stop = i;
			}
		}

		if (min_dist <= 12.0f && closest_stop >= 0) {
			gradient.selected_stop = closest_stop;
			s_drag_stop_idx = closest_stop;
			s_drag_start_mouse_x = io.MousePos.x;
			s_drag_start_stop_pos = gradient.stops[closest_stop].pos;
			s_is_dragging = false;
			s_active_grad_id = current_grad_id;
			changed = true;
		} else if (gradient.stops.size() < ColorGradient::MAX_STOPS) {
			float new_pos = x_to_pos(io.MousePos.x);
			std::array<float, 4> new_col = gradient.sample(new_pos);
			int new_idx = gradient.add_stop(new_pos, new_col);
			gradient.selected_stop = new_idx;
			s_drag_stop_idx = new_idx;
			s_drag_start_mouse_x = io.MousePos.x;
			s_drag_start_stop_pos = new_pos;
			s_is_dragging = false;
			s_active_grad_id = current_grad_id;
			changed = true;
		}
	}

	if (is_hovered && ImGui::IsMouseClicked(ImGuiMouseButton_Right)) {
		s_is_panning_rmb = false;
	}
	if (is_hovered && ImGui::IsMouseDragging(ImGuiMouseButton_Right, 3.0f)) {
		s_is_panning_rmb = true;
		float dx = io.MouseDelta.x;
		zoom_state.view_center -= (dx / bar_w) * visible_span;
	}
	if (is_hovered && ImGui::IsMouseReleased(ImGuiMouseButton_Right)) {
		if (!s_is_panning_rmb && gradient.stops.size() > 1) {
			int del_idx = -1;
			float min_dist = 1e9f;
			for (int i = 0; i < static_cast<int>(gradient.stops.size()); ++i) {
				float px = pos_to_x(gradient.stops[i].pos);
				float dist = std::abs(io.MousePos.x - px);
				if (dist < min_dist) {
					min_dist = dist;
					del_idx = i;
				}
			}
			if (min_dist <= 12.0f && del_idx >= 0) {
				gradient.remove_stop(del_idx);
				changed = true;
			}
		}
		s_is_panning_rmb = false;
	}

	if (s_drag_stop_idx >= 0 && s_active_grad_id == current_grad_id) {
		if (ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
			float mouse_dx = io.MousePos.x - s_drag_start_mouse_x;
			if (!s_is_dragging && std::abs(mouse_dx) >= 3.0f) {
				s_is_dragging = true;
			}
			if (s_is_dragging && s_drag_stop_idx < static_cast<int>(gradient.stops.size())) {
				float pos_delta = (mouse_dx / bar_w) * visible_span;
				float new_pos = std::clamp(s_drag_start_stop_pos + pos_delta, min_val, max_val);
				if (gradient.stops[s_drag_stop_idx].pos != new_pos) {
					gradient.stops[s_drag_stop_idx].pos = new_pos;
					changed = true;
				}
			}
		} else {
			if (s_is_dragging) {
				gradient.sort_stops();
			}
			s_drag_stop_idx = -1;
			s_is_dragging = false;
			s_active_grad_id = 0;
		}
	}

	for (int i = 0; i < static_cast<int>(gradient.stops.size()); ++i) {
		float px = std::round(pos_to_x(gradient.stops[i].pos));
		if (px < bar_p0.x - handle_w || px > bar_p1.x + handle_w)
			continue;

		bool is_sel = (i == gradient.selected_stop);
		ImVec2 h_min(px - handle_w * 0.5f, bar_p1.y - handle_h);
		ImVec2 h_max(px + handle_w * 0.5f, bar_p1.y - 1.0f);

		ImVec2 p_tip(px, bar_p1.y - handle_h - 4.0f);
		ImVec2 p_left(px - handle_w * 0.5f, bar_p1.y - handle_h);
		ImVec2 p_right(px + handle_w * 0.5f, bar_p1.y - handle_h);

		ImU32 stop_u32 = to_imu32(gradient.stops[i].color);
		draw_list->AddRectFilled(h_min, h_max, stop_u32, 2.0f);
		draw_list->AddTriangleFilled(p_tip, p_left, p_right, stop_u32);

		ImU32 outline_col = is_sel ? IM_COL32(255, 255, 255, 255) : IM_COL32(20, 20, 20, 255);
		float outline_thick = is_sel ? 2.0f : 1.0f;
		draw_list->AddRect(ImVec2(h_min.x - 1.0f, h_min.y - 1.0f), ImVec2(h_max.x + 1.0f, h_max.y + 1.0f), outline_col,
						   2.0f, 0, outline_thick);
		draw_list->AddTriangle(p_tip, p_left, p_right, outline_col, outline_thick);

		if (is_sel) {
			draw_list->AddLine(ImVec2(px, bar_p0.y), ImVec2(px, bar_p1.y - handle_h - 4.0f),
							   IM_COL32(255, 255, 255, 120), 1.0f);
			draw_list->AddRect(h_min, h_max, IM_COL32(255, 70, 50, 255), 2.0f, 0, 1.5f);
		}
	}

	draw_list->AddRect(bar_p0, bar_p1, IM_COL32(80, 80, 80, 255), 0.0f, 0, 1.0f);
	draw_list->PopClipRect();

	ImGui::SameLine(0.0f, spacing);
	if (UIWidgets::button("-##zoom_out", ImVec2(zoom_btn_w, bar_h))) {
		float new_zoom = std::max(1.0f, zoom_state.zoom / 1.35f);
		zoom_state.zoom = (new_zoom <= 1.05f) ? 1.0f : new_zoom;
		if (zoom_state.zoom == 1.0f) {
			zoom_state.view_center = (min_val + max_val) * 0.5f;
		}
	}
	if (ImGui::IsItemHovered()) {
		ImGui::SetTooltip("Zoom out gradient view ( - / Shift + Scroll down)");
	}

	ImGui::SameLine(0.0f, spacing);
	if (UIWidgets::button("+##zoom_in", ImVec2(zoom_btn_w, bar_h))) {
		zoom_state.zoom = std::min(50.0f, zoom_state.zoom * 1.35f);
		if (gradient.selected_stop >= 0 && gradient.selected_stop < static_cast<int>(gradient.stops.size())) {
			zoom_state.view_center = gradient.stops[gradient.selected_stop].pos;
		}
	}
	if (ImGui::IsItemHovered()) {
		ImGui::SetTooltip("Zoom in gradient view ( + / Shift + Scroll up)");
	}

	ImGui::SameLine(0.0f, spacing);
	auto& sel_stop = gradient.stops[gradient.selected_stop];
	ImVec4 cur_col(sel_stop.color[0], sel_stop.color[1], sel_stop.color[2], sel_stop.color[3]);
	if (ImGui::ColorButton("##stop_color_btn", cur_col,
						   ImGuiColorEditFlags_AlphaPreviewHalf | ImGuiColorEditFlags_AlphaBar, ImVec2(bar_h, bar_h))) {
		ImGui::OpenPopup("##stop_color_picker_popup");
	}
	if (ImGui::IsItemHovered()) {
		ImGui::SetTooltip("Edit selected stop RGBA color and alpha");
	}
	if (ImGui::BeginPopup("##stop_color_picker_popup")) {
		if (ImGui::ColorPicker4("##picker", sel_stop.color.data(),
								ImGuiColorEditFlags_AlphaBar | ImGuiColorEditFlags_AlphaPreviewHalf)) {
			for (float& ch : sel_stop.color) {
				ch = std::round(std::clamp(ch, 0.0f, 1.0f) * 255.0f) / 255.0f;
			}
			changed = true;
		}
		ImGui::EndPopup();
	}

	if (zoom_state.zoom > 1.05f) {
		float scroll_h = 5.0f;
		ImVec2 scroll_p0(bar_p0.x, bar_p1.y + 2.0f);
		ImVec2 scroll_p1(bar_p1.x, scroll_p0.y + scroll_h);

		ImGui::SetCursorScreenPos(scroll_p0);
		ImGui::InvisibleButton("##grad_scrollbar", ImVec2(bar_w, scroll_h));
		bool sb_active = ImGui::IsItemActive();
		bool sb_hovered = ImGui::IsItemHovered();

		draw_list->AddRectFilled(scroll_p0, scroll_p1, IM_COL32(35, 35, 35, 200), 2.0f);

		float u0 = std::clamp((view_min - min_val) / total_span, 0.0f, 1.0f);
		float u1 = std::clamp((view_max - min_val) / total_span, 0.0f, 1.0f);
		float thumb_x0 = scroll_p0.x + u0 * bar_w;
		float thumb_x1 = scroll_p0.x + u1 * bar_w;
		if (thumb_x1 - thumb_x0 < 8.0f) {
			float mid = (thumb_x0 + thumb_x1) * 0.5f;
			thumb_x0 = mid - 4.0f;
			thumb_x1 = mid + 4.0f;
		}

		ImU32 thumb_col = sb_active	   ? IM_COL32(200, 200, 200, 230)
						  : sb_hovered ? IM_COL32(160, 160, 160, 200)
									   : IM_COL32(110, 110, 110, 180);
		draw_list->AddRectFilled(ImVec2(thumb_x0, scroll_p0.y), ImVec2(thumb_x1, scroll_p1.y), thumb_col, 2.0f);

		if (sb_active && ImGui::IsMouseDragging(ImGuiMouseButton_Left)) {
			float delta_u = io.MouseDelta.x / bar_w;
			zoom_state.view_center += delta_u * total_span;
		}
	}

	ImGui::Spacing();
	ImGui::Text("Position:");
	ImGui::SameLine(0.0f, UITheme::get_spacing());
	float del_btn_w = 26.0f;
	float pos_w = std::max(60.0f, avail_w - 75.0f - del_btn_w);
	ImGui::SetNextItemWidth(pos_w);
	float pos_val = sel_stop.pos;
	float drag_step = visible_span * 0.005f;
	const char* fmt = (visible_span >= 50.0f) ? "%.0f" : (visible_span >= 5.0f ? "%.1f" : "%.2f");
	if (ImGui::DragFloat("##stop_pos", &pos_val, drag_step, min_val, max_val, fmt)) {
		sel_stop.pos = std::clamp(pos_val, min_val, max_val);
		gradient.sort_stops();
		changed = true;
	}
	if (ImGui::IsItemHovered()) {
		ImGui::SetTooltip("Position of selected stop [%.1f - %.1f]", min_val, max_val);
	}

	ImGui::SameLine(0.0f, UITheme::get_spacing());
	bool can_delete = gradient.stops.size() > 1;
	if (!can_delete) {
		ImGui::BeginDisabled();
	}
	if (button_with_icon("##del_stop", IconManager::get(IconID::Delete), ImVec2(24.0f, 22.0f))) {
		gradient.remove_stop(gradient.selected_stop);
		changed = true;
	}
	if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
		ImGui::SetTooltip(can_delete ? "Delete selected stop (or right-click stop / Del)" : "Cannot delete last stop");
	}
	if (!can_delete) {
		ImGui::EndDisabled();
	}

	ImGui::PopID();
	return changed;
}
