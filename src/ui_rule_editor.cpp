#include "ui_rule_editor.hpp"

#include <fmt/format.h>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstring>
#include <string>
#include <unordered_map>
#include <vector>

#include "icon_manager.hpp"
#include "set_manager.hpp"
#include "ui.hpp"
#include "ui_theme.hpp"
#include "ui_widgets.hpp"
#include "undo_manager.hpp"

enum class ActiveEqTarget { None, When, Then };
static CopiedRuleCell s_copied_rule_cell;
static ActiveEqTarget s_active_eq_target = ActiveEqTarget::None;
static int s_active_eq_rule_id = -1;
static int s_active_eq_cell_id = -1;
static int s_active_eq_attr_idx = -1;
static ImGuiID s_active_eq_popup_imgui_id = 0;
static std::string s_active_eq_popup_id;
static ImRect s_active_popup_rect;
static int s_active_raw_edit_attr = -1;
static bool s_keep_eq_popup_open = false;
static std::unordered_map<int, ImRect> s_rule_when_rect;
static std::unordered_map<int, ImRect> s_rule_then_rect;
static char s_cell_picker_filter[64] = "";

static int s_pending_open_rule_id = -1;
static int s_pending_open_vcell_id = -1;
static bool s_pending_open_is_then = false;
static int s_dyn_expr_active_side = -1;

static bool filter_matches(std::string_view name, std::string_view query) {
	if (query.empty())
		return true;
	auto it = std::search(name.begin(), name.end(), query.begin(), query.end(), [](char a, char b) {
		return std::tolower(static_cast<unsigned char>(a)) == std::tolower(static_cast<unsigned char>(b));
	});
	return it != name.end();
}

static ImVec4 vec4_with_alpha(const ImVec4& c, float alpha_mul) {
	return ImVec4(c.x, c.y, c.z, std::clamp(c.w * alpha_mul, 0.0f, 1.0f));
}

static ImU32 color_with_alpha(const ImVec4& c, float alpha_mul) {
	return ImGui::ColorConvertFloat4ToU32(vec4_with_alpha(c, alpha_mul));
}

static ImU32 contrast_color_u32(float r01, float g01, float b01, float alpha = 0.90f) {
	float lum = 0.299f * r01 + 0.587f * g01 + 0.114f * b01;
	uint8_t a = static_cast<uint8_t>(std::clamp(alpha * 255.0f, 0.0f, 255.0f));
	return (lum > 0.52f) ? IM_COL32(15, 15, 18, a) : IM_COL32(250, 250, 252, a);
}

static ImU32 contrast_color_u32(const ImVec4& c, float alpha = 0.95f) {
	return contrast_color_u32(c.x, c.y, c.z, alpha);
}

static void draw_dnd_insertion_line(const ImVec2& min_pos, const ImVec2& max_pos, bool insert_before) {
	ImDrawList* draw_list = ImGui::GetWindowDrawList();
	const ImU32 line_col = ImGui::GetColorU32(ImGuiCol_DragDropTarget);
	const float y = insert_before ? min_pos.y : max_pos.y;
	const float thickness = 3.0f;
	draw_list->AddLine(ImVec2(min_pos.x, y), ImVec2(max_pos.x, y), line_col, thickness);
	draw_list->AddCircleFilled(ImVec2(min_pos.x, y), 4.5f, line_col);
	draw_list->AddCircleFilled(ImVec2(max_pos.x, y), 4.5f, line_col);
}

static std::string format_slot_axis(const VirtualSlot& s, bool is_y) {
	if (!is_y) {
		if (s.mode == CoordMode::NegFar)
			return "L";
		if (s.mode == CoordMode::PosFar)
			return "R";
		if (s.mode == CoordMode::NegGap || s.mode == CoordMode::PosGap)
			return "...";
	} else {
		if (s.mode == CoordMode::NegFar)
			return "T";
		if (s.mode == CoordMode::PosFar)
			return "B";
		if (s.mode == CoordMode::NegGap || s.mode == CoordMode::PosGap)
			return "...";
	}
	return std::to_string(s.fixed_offset);
}

static std::string format_slot_coord(const VirtualSlot& xs, const VirtualSlot& ys) {
	return fmt::format("[{},{}]", format_slot_axis(xs, false), format_slot_axis(ys, true));
}

static void draw_ellipsis_dots(ImDrawList* dl, ImVec2 c_min, ImVec2 c_max, int orient, ImU32 col) {
	float w = c_max.x - c_min.x;
	float h = c_max.y - c_min.y;
	float cx = (c_min.x + c_max.x) * 0.5f;
	float cy = (c_min.y + c_max.y) * 0.5f;
	float radius = std::clamp(std::min(w, h) * 0.095f, 1.25f, 2.6f);
	float step_x = std::max(radius * 2.5f, w * 0.24f);
	float step_y = std::max(radius * 2.5f, h * 0.24f);

	if (orient == 0) {
		dl->AddCircleFilled(ImVec2(cx - step_x, cy), radius, col);
		dl->AddCircleFilled(ImVec2(cx, cy), radius, col);
		dl->AddCircleFilled(ImVec2(cx + step_x, cy), radius, col);
	} else if (orient == 1) {
		dl->AddCircleFilled(ImVec2(cx, cy - step_y), radius, col);
		dl->AddCircleFilled(ImVec2(cx, cy), radius, col);
		dl->AddCircleFilled(ImVec2(cx, cy + step_y), radius, col);
	} else if (orient == 2) {
		float d = std::min(step_x, step_y) * 0.85f;
		dl->AddCircleFilled(ImVec2(cx - d, cy - d), radius, col);
		dl->AddCircleFilled(ImVec2(cx, cy), radius, col);
		dl->AddCircleFilled(ImVec2(cx + d, cy + d), radius, col);
	} else {
		float d = std::min(step_x, step_y) * 0.85f;
		dl->AddCircleFilled(ImVec2(cx - d, cy + d), radius, col);
		dl->AddCircleFilled(ImVec2(cx, cy), radius, col);
		dl->AddCircleFilled(ImVec2(cx + d, cy - d), radius, col);
	}
}

static void draw_matrix_brackets(ImDrawList* dl, ImVec2 g_min, ImVec2 g_max, float pad, float scale, ImU32 col) {
	float thickness = std::max(1.25f, 1.5f * scale);
	float serif = std::max(3.5f, 4.5f * scale);
	float lx = g_min.x - pad + 1.0f;
	float rx = g_max.x + pad - 1.0f;
	float ty = g_min.y - 1.0f;
	float by = g_max.y + 1.0f;

	dl->AddLine(ImVec2(lx, ty), ImVec2(lx, by), col, thickness);
	dl->AddLine(ImVec2(lx, ty), ImVec2(lx + serif, ty), col, thickness);
	dl->AddLine(ImVec2(lx, by), ImVec2(lx + serif, by), col, thickness);

	dl->AddLine(ImVec2(rx, ty), ImVec2(rx, by), col, thickness);
	dl->AddLine(ImVec2(rx, ty), ImVec2(rx - serif, ty), col, thickness);
	dl->AddLine(ImVec2(rx, by), ImVec2(rx - serif, by), col, thickness);
}

static bool render_dyn_toggle_btn(const char* id, bool enabled, bool vertical_dots, const ImVec2& sz,
								  const char* tooltip) {
	const auto& style = ImGui::GetStyle();
	if (enabled) {
		const ImVec4& active_col = style.Colors[ImGuiCol_ButtonActive];
		ImVec4 hover_col = ImVec4(std::min(1.0f, active_col.x * 1.2f), std::min(1.0f, active_col.y * 1.2f),
								  std::min(1.0f, active_col.z * 1.2f), active_col.w);
		ImGui::PushStyleColor(ImGuiCol_Button, active_col);
		ImGui::PushStyleColor(ImGuiCol_ButtonHovered, hover_col);
		ImGui::PushStyleColor(ImGuiCol_ButtonActive, active_col);
	}
	bool clicked = UIWidgets::button(id, sz);
	ImVec2 b_min = ImGui::GetItemRectMin();
	ImVec2 b_max = ImGui::GetItemRectMax();
	if (enabled) {
		ImGui::PopStyleColor(3);
	}

	ImDrawList* dl = ImGui::GetWindowDrawList();
	ImU32 dot_col =
		enabled ? contrast_color_u32(style.Colors[ImGuiCol_ButtonActive]) : ImGui::GetColorU32(ImGuiCol_Text);
	draw_ellipsis_dots(dl, b_min, b_max, vertical_dots ? 1 : 0, dot_col);

	if (tooltip && tooltip[0] != '\0' && ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
		ImGui::SetTooltip("%s", tooltip);
	}
	return clicked;
}

static void draw_cell_corner_badge(ImDrawList* dl, ImVec2 pos_min, float bsz, const ImVec4& bg_col, const char* glyph) {
	ImVec2 pos_max(pos_min.x + bsz, pos_min.y + bsz);
	dl->AddRectFilled(pos_min, pos_max, ImGui::ColorConvertFloat4ToU32(bg_col), 2.5f);
	ImVec2 txt_sz = ImGui::CalcTextSize(glyph);
	ImVec2 txt_pos(pos_min.x + (bsz - txt_sz.x) * 0.5f, pos_min.y + (bsz - txt_sz.y) * 0.5f);
	dl->AddText(txt_pos, contrast_color_u32(bg_col), glyph);
}

CopiedRuleCell& UIRuleEditor::get_copied_rule_cell() { return s_copied_rule_cell; }

void UIRuleEditor::reset_equation_state() {
	s_active_eq_target = ActiveEqTarget::None;
	s_active_eq_rule_id = -1;
	s_active_eq_cell_id = -1;
	s_active_eq_attr_idx = -1;
	s_active_eq_popup_imgui_id = 0;
	s_active_eq_popup_id.clear();
	s_active_popup_rect = ImRect();
	s_active_raw_edit_attr = -1;
	s_keep_eq_popup_open = false;
}

bool UIRuleEditor::is_equation_picking_active() {
	return UI::has_attributes && s_active_eq_cell_id >= 0 && s_active_eq_target != ActiveEqTarget::None &&
		   s_active_eq_attr_idx >= 0;
}

struct ExprBadgeRef {
	std::string label;
	bool is_relative = false;
	bool is_dynamic = false;
	size_t start_pos = 0;
	size_t length = 0;
};

static bool is_valid_badge_axis(const std::string& raw, bool is_y, bool& out_is_sym) {
	size_t s = 0;
	while (s < raw.size() && std::isspace(static_cast<unsigned char>(raw[s])))
		s++;
	size_t e = raw.size();
	while (e > s && std::isspace(static_cast<unsigned char>(raw[e - 1])))
		e--;
	if (s >= e)
		return false;
	std::string t = raw.substr(s, e - s);
	if (!is_y && (t == "L" || t == "l" || t == "R" || t == "r")) {
		out_is_sym = true;
		return true;
	}
	if (is_y && (t == "T" || t == "t" || t == "B" || t == "b")) {
		out_is_sym = true;
		return true;
	}
	out_is_sym = false;
	size_t idx = (t[0] == '+' || t[0] == '-') ? 1 : 0;
	if (idx >= t.size())
		return false;
	for (; idx < t.size(); ++idx) {
		if (!std::isdigit(static_cast<unsigned char>(t[idx])))
			return false;
	}
	return true;
}

static std::vector<ExprBadgeRef> extract_cell_badges(const std::string& expr) {
	std::vector<ExprBadgeRef> badges;
	size_t i = 0;
	size_t n = expr.size();
	while (i < n) {
		char c = expr[i];
		if (c == '~' && i + 1 < n && expr[i + 1] == '[') {
			size_t close = expr.find(']', i + 1);
			if (close != std::string::npos) {
				std::string inner = expr.substr(i + 2, close - i - 2);
				size_t comma = inner.find(',');
				if (comma != std::string::npos) {
					bool sx = false, sy = false;
					if (is_valid_badge_axis(inner.substr(0, comma), false, sx) && !sx &&
						is_valid_badge_axis(inner.substr(comma + 1), true, sy) && !sy) {
						size_t end_pos = close + 1;
						if (end_pos < n && expr[end_pos] == '.') {
							size_t a_end = end_pos + 1;
							while (a_end < n &&
								   (std::isalnum(static_cast<unsigned char>(expr[a_end])) || expr[a_end] == '_')) {
								a_end++;
							}
							if (a_end > end_pos + 1)
								end_pos = a_end;
						}
						badges.push_back({expr.substr(i, end_pos - i), true, false, i, end_pos - i});
						i = end_pos;
						continue;
					}
				}
			}
		}
		if (c == '[') {
			size_t close = expr.find(']', i);
			if (close != std::string::npos) {
				std::string inner = expr.substr(i + 1, close - i - 1);
				size_t comma = inner.find(',');
				if (comma != std::string::npos) {
					bool sx = false, sy = false;
					if (is_valid_badge_axis(inner.substr(0, comma), false, sx) &&
						is_valid_badge_axis(inner.substr(comma + 1), true, sy)) {
						size_t end_pos = close + 1;
						if (end_pos < n && expr[end_pos] == '.') {
							size_t a_end = end_pos + 1;
							while (a_end < n &&
								   (std::isalnum(static_cast<unsigned char>(expr[a_end])) || expr[a_end] == '_')) {
								a_end++;
							}
							if (a_end > end_pos + 1)
								end_pos = a_end;
						}
						badges.push_back({expr.substr(i, end_pos - i), false, sx || sy, i, end_pos - i});
						i = end_pos;
						continue;
					}
				}
			}
		}
		if (c == '(') {
			size_t close = expr.find(')', i);
			if (close != std::string::npos) {
				std::string inner = expr.substr(i + 1, close - i - 1);
				size_t comma = inner.find(',');
				if (comma != std::string::npos) {
					bool sx = false, sy = false;
					if (is_valid_badge_axis(inner.substr(0, comma), false, sx) && !sx &&
						is_valid_badge_axis(inner.substr(comma + 1), true, sy) && !sy) {
						badges.push_back({expr.substr(i, close - i + 1), false, false, i, close - i + 1});
						i = close + 1;
						continue;
					}
				}
			}
		}
		i++;
	}
	return badges;
}

struct ExprSegment {
	bool is_badge = false;
	std::string text;
	ExprBadgeRef badge;
};

static std::vector<ExprSegment> split_expr_segments(const std::string& expr) {
	std::vector<ExprSegment> segs;
	auto badges = extract_cell_badges(expr);
	size_t cursor = 0;
	for (const auto& b : badges) {
		if (b.start_pos > cursor) {
			segs.push_back({false, expr.substr(cursor, b.start_pos - cursor), {}});
		}
		segs.push_back({true, expr.substr(b.start_pos, b.length), b});
		cursor = b.start_pos + b.length;
	}
	if (cursor < expr.size()) {
		segs.push_back({false, expr.substr(cursor), {}});
	}
	return segs;
}

static void append_token_to_equation(std::string& expr, const std::string& token_str) {
	std::string trimmed = expr;
	while (!trimmed.empty() && std::isspace(static_cast<unsigned char>(trimmed.back())))
		trimmed.pop_back();

	if (!trimmed.empty()) {
		char last_c = trimmed.back();
		if (last_c != '+' && last_c != '-' && last_c != '*' && last_c != '/' && last_c != '%' && last_c != '^' &&
			last_c != '(' && last_c != ',' && last_c != '=' && last_c != '<' && last_c != '>' && last_c != '!') {
			expr += " + ";
		} else if (last_c != '(' && last_c != ' ') {
			expr += ' ';
		}
	}
	expr += token_str;
}

static int eval_dyn_side_status(const DynamicSideExpansion& side, std::string& out_error, int& out_lo, int& out_hi,
								int& out_eff_max) {
	out_error.clear();
	out_lo = 0;
	out_hi = 0;
	out_eff_max = 0;
	if (!side.enabled)
		return 0;
	if (side.expr.empty())
		return 1;  // empty (needs formula)

	std::vector<ExprOp> ops;
	if (!ExpressionManager::parse_and_compile(side.expr, ATTR_TARGET_NONE, ops, &out_error, 0, 0, false)) {
		return -1;	// syntax error
	}
	auto [lo, hi] = ExpressionManager::estimate_bounds(ops, ATTR_TARGET_NONE);
	out_lo = static_cast<int>(std::floor(lo));
	out_hi = static_cast<int>(std::ceil(hi));
	out_eff_max = std::clamp(static_cast<int>(std::ceil(std::max(0.0f, hi))), 0, side.max_dist);
	return 2;  // valid
}

static void render_dyn_side_formula_section(const char* side_name, int side_id, DynamicSideExpansion& side,
											bool& rebuild_needed, bool& unsaved_changes, int& remove_side_request,
											float scale) {
	const auto& style = ImGui::GetStyle();
	ImGui::PushID(side_id + 9000);

	ImGui::TextColored(style.Colors[ImGuiCol_CheckMark], "%s Expansion Formula", side_name);
	float remove_w = ImGui::CalcTextSize("Remove").x + style.FramePadding.x * 2.0f;
	float avail = ImGui::GetContentRegionAvail().x;
	if (avail > remove_w + 8.0f) {
		ImGui::SameLine(ImGui::GetWindowContentRegionMax().x - remove_w);
	} else {
		ImGui::SameLine();
	}
	ImGui::PushStyleColor(ImGuiCol_Button, color_with_alpha(style.Colors[ImGuiCol_PlotLinesHovered], 0.35f));
	ImGui::PushStyleColor(ImGuiCol_ButtonHovered, color_with_alpha(style.Colors[ImGuiCol_PlotLinesHovered], 0.65f));
	ImGui::PushStyleColor(ImGuiCol_ButtonActive, style.Colors[ImGuiCol_PlotLinesHovered]);
	if (ImGui::SmallButton("Remove")) {
		remove_side_request = side_id;
	}
	ImGui::PopStyleColor(3);
	if (ImGui::IsItemHovered()) {
		ImGui::SetTooltip("Disable dynamic expansion on the %s side", side_name);
	}

	char expr_buf[256];
	std::strncpy(expr_buf, side.expr.c_str(), sizeof(expr_buf));
	expr_buf[sizeof(expr_buf) - 1] = '\0';

	ImGui::SetNextItemWidth(-1.0f);
	if (ImGui::InputTextWithHint("##dyn_expr", "Formula (e.g. vy, abs(vx), 4)", expr_buf, sizeof(expr_buf))) {
		if (s_dyn_expr_active_side != side_id) {
			UndoManager::push_snapshot("Edit Dynamic Expansion Formula");
			s_dyn_expr_active_side = side_id;
		}
		side.expr = expr_buf;
		rebuild_needed = true;
		unsaved_changes = true;
	}
	if (!ImGui::IsItemActive() && s_dyn_expr_active_side == side_id) {
		s_dyn_expr_active_side = -1;
	}
	if (ImGui::IsItemHovered()) {
		ImGui::SetTooltip("Distance in cells to expand the %s side at runtime.\n"
						  "Evaluated at center cell (0,0) using any attribute name (e.g. vx, vy),\n"
						  "world position (x, y), neighbor attributes ([0,1].temp),\n"
						  "math (sin, cos, tan, sqrt, ln, log, abs, min, max, clamp, lerp, floor, ceil, round),\n"
						  "and random functions (rand, randi). Negative values prevent the rule from matching.",
						  side_name);
	}

	if (UI::has_attributes) {
		const auto& meta = SetManager::get_current_metadata();
		if (!meta.attributes.empty()) {
			ImGui::TextDisabled("Attributes:");
			ImGui::SameLine();
			float max_x = ImGui::GetWindowPos().x + ImGui::GetWindowContentRegionMax().x;
			for (size_t a = 0; a < meta.attributes.size(); ++a) {
				const std::string& aname = meta.attributes[a].name;
				if (aname.empty())
					continue;
				float chip_w = ImGui::CalcTextSize(aname.c_str()).x + style.FramePadding.x * 2.0f;
				if (a > 0) {
					float next_x = ImGui::GetItemRectMax().x + style.ItemInnerSpacing.x + chip_w;
					if (next_x < max_x) {
						ImGui::SameLine(0.0f, style.ItemInnerSpacing.x);
					}
				}
				ImGui::PushID(static_cast<int>(a));
				if (ImGui::SmallButton(aname.c_str())) {
					UndoManager::push_snapshot("Insert Attribute in Expansion Formula");
					append_token_to_equation(side.expr, aname);
					rebuild_needed = true;
					unsaved_changes = true;
				}
				if (ImGui::IsItemHovered()) {
					ImGui::SetTooltip("Insert '%s' (range: %.4g..%.4g)", aname.c_str(), meta.attributes[a].min_val,
									  meta.attributes[a].max_val);
				}
				ImGui::PopID();
			}
		}
	} else {
		ImGui::TextDisabled("Tip: Add attributes in the Sets tab to expand by attributes.");
	}

	ImGui::AlignTextToFramePadding();
	ImGui::TextUnformatted("Max Limit");
	ImGui::SameLine();
	ImGui::SetNextItemWidth(std::round(105.0f * scale));
	int max_d = side.max_dist;
	if (ImGui::InputInt("##dyn_max_dist", &max_d, 1, 4)) {
		if (max_d != side.max_dist) {
			UndoManager::push_snapshot("Edit Dynamic Expansion Max Limit");
			side.max_dist = max_d;
			rebuild_needed = true;
			unsaved_changes = true;
		}
	}
	if (ImGui::IsItemHovered()) {
		ImGui::SetTooltip("Maximum cells this side can expand (0..%d).\n"
						  "Automatically tightened if the attribute's max value is smaller.\n"
						  "Smaller limits run faster, especially on GPU.",
						  side.max_dist);
	}

	std::string err_msg;
	int est_lo = 0, est_hi = 0, eff_max = 0;
	int status = eval_dyn_side_status(side, err_msg, est_lo, est_hi, eff_max);
	if (status == -1) {
		ImGui::TextColored(style.Colors[ImGuiCol_PlotLinesHovered], "Error: %s", err_msg.c_str());
	} else if (status == 1) {
		ImGui::TextColored(style.Colors[ImGuiCol_PlotHistogram], "Enter a formula (or click an attribute above).");
	} else if (status == 2) {
		if (est_hi > side.max_dist) {
			ImGui::TextDisabled("Effective reach: 0..%d (formula up to %d, capped)", eff_max, est_hi);
		} else {
			ImGui::TextDisabled("Effective reach: 0..%d cells (formula range: %d..%d)", eff_max, est_lo, est_hi);
		}
	}

	ImGui::PopID();
}

static void render_attr_expr_row(ActiveEqTarget target_kind, int r_id, int c_id, size_t a_idx,
								 const std::string& popup_id, const std::string& attr_name, std::string& expr_ref,
								 const char* raw_hint, const char* snapshot_name, bool& rebuild_needed,
								 bool& unsaved_changes) {
	const auto& style = ImGui::GetStyle();
	const bool is_when = (target_kind == ActiveEqTarget::When);
	ImGui::PushID(static_cast<int>(a_idx + (is_when ? 3000 : 4000)));

	bool is_active_attr = (s_active_eq_target == target_kind && s_active_eq_attr_idx == static_cast<int>(a_idx));
	std::string lbl_txt = is_when ? attr_name : (attr_name + " =");

	ImGui::AlignTextToFramePadding();
	if (is_active_attr) {
		ImGui::TextColored(style.Colors[ImGuiCol_CheckMark], "%s", lbl_txt.c_str());
	} else {
		ImGui::TextUnformatted(lbl_txt.c_str());
	}
	if (ImGui::IsItemClicked()) {
		s_active_eq_target = target_kind;
		s_active_eq_attr_idx = static_cast<int>(a_idx);
		s_active_eq_popup_imgui_id = ImGui::GetID(popup_id.c_str());
		s_active_eq_popup_id = popup_id;
		s_active_eq_rule_id = r_id;
		s_active_eq_cell_id = c_id;
	}
	ImGui::SameLine();

	const float clear_sz = ImGui::GetFrameHeight();
	const float avail_expr_w = std::max(120.0f, ImGui::GetContentRegionAvail().x - clear_sz - style.ItemSpacing.x);

	bool is_raw_editing = (s_active_eq_target == target_kind && s_active_raw_edit_attr == static_cast<int>(a_idx));
	char buf[256];
	std::strncpy(buf, expr_ref.c_str(), sizeof(buf));
	buf[sizeof(buf) - 1] = '\0';

	if (is_raw_editing) {
		float done_w = ImGui::CalcTextSize("Done").x + style.FramePadding.x * 2.0f + style.ItemSpacing.x;
		ImGui::SetNextItemWidth(std::max(90.0f, avail_expr_w - done_w));
		if (ImGui::InputTextWithHint("##expr_raw", raw_hint, buf, sizeof(buf), ImGuiInputTextFlags_EnterReturnsTrue)) {
			UndoManager::push_snapshot(snapshot_name);
			expr_ref = buf;
			s_active_raw_edit_attr = -1;
			rebuild_needed = true;
			unsaved_changes = true;
		}
		if (expr_ref != buf) {
			UndoManager::push_snapshot(snapshot_name);
			expr_ref = buf;
			rebuild_needed = true;
			unsaved_changes = true;
		}
		ImGui::SameLine();
		if (ImGui::SmallButton("Done")) {
			s_active_raw_edit_attr = -1;
		}
	} else {
		float frame_h = ImGui::GetFrameHeight();
		ImVec2 frame_min = ImGui::GetCursorScreenPos();
		ImVec2 frame_max = ImVec2(frame_min.x + avail_expr_w, frame_min.y + frame_h);

		ImGui::InvisibleButton("##expr_box", ImVec2(avail_expr_w, frame_h));
		bool box_hovered = ImGui::IsItemHovered();
		bool box_double_clicked = box_hovered && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left);

		if (box_double_clicked) {
			s_active_eq_target = target_kind;
			s_active_eq_attr_idx = static_cast<int>(a_idx);
			s_active_raw_edit_attr = static_cast<int>(a_idx);
			s_active_eq_popup_imgui_id = ImGui::GetID(popup_id.c_str());
			s_active_eq_popup_id = popup_id;
			s_active_eq_rule_id = r_id;
			s_active_eq_cell_id = c_id;
		} else if (box_hovered && ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
			s_active_eq_target = target_kind;
			s_active_eq_attr_idx = static_cast<int>(a_idx);
			s_active_eq_popup_imgui_id = ImGui::GetID(popup_id.c_str());
			s_active_eq_popup_id = popup_id;
			s_active_eq_rule_id = r_id;
			s_active_eq_cell_id = c_id;
		}

		ImU32 frame_bg = ImGui::GetColorU32(box_hovered ? ImGuiCol_FrameBgHovered : ImGuiCol_FrameBg);
		ImU32 border_col =
			is_active_attr ? ImGui::GetColorU32(ImGuiCol_CheckMark) : ImGui::GetColorU32(ImGuiCol_Border);
		ImDrawList* popup_dl = ImGui::GetWindowDrawList();
		popup_dl->AddRectFilled(frame_min, frame_max, frame_bg, style.FrameRounding);
		popup_dl->AddRect(frame_min, frame_max, border_col, style.FrameRounding);

		popup_dl->PushClipRect(frame_min, frame_max, true);
		if (expr_ref.empty()) {
			ImVec2 hint_pos(frame_min.x + style.FramePadding.x, frame_min.y + style.FramePadding.y);
			popup_dl->AddText(hint_pos, ImGui::GetColorU32(ImGuiCol_TextDisabled), "Double-click to edit");
		} else {
			auto segs = split_expr_segments(expr_ref);
			float cur_x = frame_min.x + style.FramePadding.x;
			float text_y = frame_min.y + style.FramePadding.y;
			for (const auto& seg : segs) {
				if (!seg.is_badge) {
					ImVec2 tsz = ImGui::CalcTextSize(seg.text.c_str());
					popup_dl->AddText(ImVec2(cur_x, text_y), ImGui::GetColorU32(ImGuiCol_Text), seg.text.c_str());
					cur_x += tsz.x;
				} else {
					ImVec2 btsz = ImGui::CalcTextSize(seg.badge.label.c_str());
					float badge_pad = 3.0f;
					ImVec2 bmin(cur_x, frame_min.y + 2.0f);
					ImVec2 bmax(cur_x + btsz.x + badge_pad * 2.0f, frame_max.y - 2.0f);
					ImVec4 badge_v4 = seg.badge.is_relative
										  ? style.Colors[ImGuiCol_PlotHistogram]
										  : (seg.badge.is_dynamic ? style.Colors[ImGuiCol_CheckMark]
																  : style.Colors[ImGuiCol_ButtonActive]);
					popup_dl->AddRectFilled(bmin, bmax, ImGui::ColorConvertFloat4ToU32(badge_v4), style.FrameRounding);
					popup_dl->AddText(ImVec2(cur_x + badge_pad, text_y), contrast_color_u32(badge_v4),
									  seg.badge.label.c_str());
					cur_x += btsz.x + badge_pad * 2.0f + 2.0f;
				}
			}
		}
		popup_dl->PopClipRect();
	}

	ImGui::SameLine();
	if (UIWidgets::button_with_icon("##clr_expr", IconManager::get(IconID::Cross), ImVec2(clear_sz, clear_sz))) {
		UndoManager::push_snapshot(is_when ? "Clear Attribute Condition" : "Clear Attribute Function");
		expr_ref.clear();
		rebuild_needed = true;
		unsaved_changes = true;
	}

	ImGui::PopID();
}

static std::unordered_map<int, bool> s_inherited_group_collapsed;

static std::string format_compact_chance(float chance) {
	if (std::abs(chance - std::round(chance)) < 0.005f) {
		return fmt::format("{}%", static_cast<int>(std::round(chance)));
	}
	if (std::abs(chance) < 0.01f && chance != 0.0f) {
		return fmt::format("{:.5f}%", chance);
	}
	return fmt::format("{:.2f}%", chance);
}

static std::string format_symmetry_badge(const SymmetryFlags& sym) {
	std::string s;
	if (sym.flip_x)
		s += 'X';
	if (sym.flip_y) {
		if (!s.empty())
			s += ',';
		s += 'Y';
	}
	if (sym.rotate) {
		if (!s.empty())
			s += ',';
		s += "Rot";
	}
	return s;
}

static void remove_custom_entry(MaterialDefinition& mat, size_t entry_idx, int order_idx) {
	if (entry_idx < mat.rule_entries.size()) {
		mat.rule_entries.erase(mat.rule_entries.begin() + static_cast<int>(entry_idx));
	}
	if (order_idx >= 0 && order_idx < static_cast<int>(mat.rule_order.size())) {
		mat.rule_order.erase(mat.rule_order.begin() + order_idx);
	}
	for (auto& o_ref : mat.rule_order) {
		if (!o_ref.is_inherited && o_ref.index > entry_idx) {
			o_ref.index--;
		}
	}
}

static void draw_inline_icon(IconID icon_id) {
	SDL_Texture* tex = IconManager::get(icon_id);
	if (!tex) {
		return;
	}
	const float sz = std::round(std::clamp(ImGui::GetFontSize(), 12.0f, 20.0f));
	const float line_h = ImGui::GetFrameHeight();
	const float y_off = std::max(0.0f, (line_h - sz) * 0.5f);
	ImVec2 cur = ImGui::GetCursorPos();
	ImGui::SetCursorPos(ImVec2(cur.x, cur.y + y_off));
	ImGui::Image(reinterpret_cast<ImTextureID>(tex), ImVec2(sz, sz));
	ImGui::SameLine(0.0f, 5.0f);
	ImGui::SetCursorPosY(cur.y);
}

static bool icon_menu_item(IconID icon_id, const char* label) {
	SDL_Texture* tex = IconManager::get(icon_id);
	const float sz = std::round(std::clamp(ImGui::GetFontSize(), 12.0f, 20.0f));
	if (tex) {
		const float row_h = ImGui::GetTextLineHeight();
		const float y_off = std::max(0.0f, (row_h - sz) * 0.5f);
		ImVec2 cur = ImGui::GetCursorPos();
		ImGui::SetCursorPosY(cur.y + y_off);
		ImGui::Image(reinterpret_cast<ImTextureID>(tex), ImVec2(sz, sz));
		ImGui::SameLine(0.0f, 6.0f);
		ImGui::SetCursorPosY(cur.y);
	}
	return ImGui::MenuItem(label);
}

static bool icon_checkbox(IconID icon_id, const char* label, bool* v) {
	draw_inline_icon(icon_id);
	return ImGui::Checkbox(label, v);
}

static bool icon_radio_button(IconID icon_id, const char* label, int* v, int v_button) {
	draw_inline_icon(icon_id);
	return ImGui::RadioButton(label, v, v_button);
}

static RuleEntry* resolve_entry(MaterialDefinition& mat, const RuleNodePath& path) {
	if (path.is_inherited || path.top_entry_idx >= mat.rule_entries.size()) {
		return nullptr;
	}
	RuleEntry* cur = &mat.rule_entries[path.top_entry_idx];
	for (int d = 0; d < path.depth; ++d) {
		if (!cur->is_group) {
			return nullptr;
		}
		int idx = path.sub_indices[d];
		if (idx < 0 || idx >= static_cast<int>(cur->group.entries.size())) {
			return nullptr;
		}
		cur = &cur->group.entries[idx];
	}
	return cur;
}

static std::vector<RuleEntry>* resolve_parent_entries(MaterialDefinition& mat, const RuleNodePath& path) {
	if (path.is_inherited || path.depth <= 0 || path.top_entry_idx >= mat.rule_entries.size()) {
		return nullptr;
	}
	RuleEntry* cur = &mat.rule_entries[path.top_entry_idx];
	for (int d = 0; d < path.depth - 1; ++d) {
		if (!cur->is_group) {
			return nullptr;
		}
		int idx = path.sub_indices[d];
		if (idx < 0 || idx >= static_cast<int>(cur->group.entries.size())) {
			return nullptr;
		}
		cur = &cur->group.entries[idx];
	}
	if (!cur->is_group) {
		return nullptr;
	}
	return &cur->group.entries;
}

static bool is_same_or_descendant(const RuleNodePath& ancestor, const RuleNodePath& node) {
	if (ancestor.top_order_idx != node.top_order_idx || node.depth < ancestor.depth) {
		return false;
	}
	for (int d = 0; d < ancestor.depth; ++d) {
		if (ancestor.sub_indices[d] != node.sub_indices[d]) {
			return false;
		}
	}
	return true;
}

static int entry_subtree_depth(const RuleEntry& entry) {
	if (!entry.is_group) {
		return 0;
	}
	int max_child = 0;
	for (const auto& c : entry.group.entries) {
		max_child = std::max(max_child, entry_subtree_depth(c));
	}
	return 1 + max_child;
}

static bool can_drop_rule_node(MaterialDefinition& mat, const RuleNodePath& src, const RuleNodePath& dst,
							   bool into_group) {
	if (is_same_or_descendant(src, dst)) {
		return false;
	}
	if (src.is_inherited) {
		return !into_group && dst.depth == 0;
	}
	if (dst.is_inherited) {
		return !into_group && dst.depth == 0;
	}
	const RuleEntry* src_entry = resolve_entry(mat, src);
	if (!src_entry) {
		return false;
	}
	int target_depth = into_group ? (dst.depth + 1) : dst.depth;
	if (target_depth + entry_subtree_depth(*src_entry) > MAX_GROUP_NESTING_DEPTH) {
		return false;
	}
	return true;
}

static bool move_rule_node(MaterialDefinition& mat, RuleNodePath src, RuleNodePath dst, bool insert_before,
						   bool into_group) {
	if (!can_drop_rule_node(mat, src, dst, into_group)) {
		return false;
	}

	if (!into_group && src.depth == 0 && dst.depth == 0) {
		int s_idx = src.top_order_idx;
		int d_idx = dst.top_order_idx + (insert_before ? 0 : 1);
		if (s_idx < d_idx) {
			d_idx--;
		}
		if (s_idx == d_idx || s_idx < 0 || s_idx >= static_cast<int>(mat.rule_order.size()) || d_idx < 0 ||
			d_idx >= static_cast<int>(mat.rule_order.size())) {
			return false;
		}
		UndoManager::push_snapshot(src.is_group ? "Reorder Rule Group" : "Reorder Rule");
		RuleReference moved = mat.rule_order[s_idx];
		mat.rule_order.erase(mat.rule_order.begin() + s_idx);
		mat.rule_order.insert(mat.rule_order.begin() + d_idx, moved);
		return true;
	}

	if (src.is_inherited || (dst.is_inherited && (into_group || dst.depth > 0))) {
		return false;
	}

	UndoManager::push_snapshot(src.is_group ? "Move Rule Group" : "Move Rule");

	RuleEntry moved;
	if (src.depth == 0) {
		if (src.top_entry_idx >= mat.rule_entries.size()) {
			return false;
		}
		moved = std::move(mat.rule_entries[src.top_entry_idx]);
		size_t removed_entry = src.top_entry_idx;
		int removed_order = src.top_order_idx;
		remove_custom_entry(mat, removed_entry, removed_order);
		if (dst.top_order_idx > removed_order) {
			dst.top_order_idx--;
		}
		if (!dst.is_inherited && dst.top_entry_idx > removed_entry) {
			dst.top_entry_idx--;
		}
	} else {
		auto* src_vec = resolve_parent_entries(mat, src);
		int src_sub = src.sub_indices[src.depth - 1];
		if (!src_vec || src_sub < 0 || src_sub >= static_cast<int>(src_vec->size())) {
			return false;
		}
		moved = std::move((*src_vec)[src_sub]);
		src_vec->erase(src_vec->begin() + src_sub);

		bool same_prefix = (dst.top_order_idx == src.top_order_idx && dst.depth >= src.depth);
		for (int d = 0; same_prefix && d < src.depth - 1; ++d) {
			if (dst.sub_indices[d] != src.sub_indices[d]) {
				same_prefix = false;
			}
		}
		if (same_prefix && dst.sub_indices[src.depth - 1] > src_sub) {
			dst.sub_indices[src.depth - 1]--;
		}
	}

	if (into_group) {
		RuleEntry* dst_grp = resolve_entry(mat, dst);
		if (!dst_grp || !dst_grp->is_group) {
			mat.rule_entries.emplace_back(std::move(moved));
			mat.rule_order.emplace_back(false, mat.rule_entries.size() - 1);
			return true;
		}
		dst_grp->group.entries.emplace_back(std::move(moved));
		dst_grp->group.collapsed = false;
		return true;
	}

	if (dst.depth == 0) {
		mat.rule_entries.emplace_back(std::move(moved));
		RuleReference new_ref{false, mat.rule_entries.size() - 1};
		int ins = dst.top_order_idx + (insert_before ? 0 : 1);
		ins = std::clamp(ins, 0, static_cast<int>(mat.rule_order.size()));
		mat.rule_order.insert(mat.rule_order.begin() + ins, new_ref);
		return true;
	}

	auto* dst_vec = resolve_parent_entries(mat, dst);
	if (!dst_vec) {
		mat.rule_entries.emplace_back(std::move(moved));
		mat.rule_order.emplace_back(false, mat.rule_entries.size() - 1);
		return true;
	}
	int ins = dst.sub_indices[dst.depth - 1] + (insert_before ? 0 : 1);
	ins = std::clamp(ins, 0, static_cast<int>(dst_vec->size()));
	dst_vec->insert(dst_vec->begin() + ins, std::move(moved));
	return true;
}

static bool render_group_card(const RuleNodePath& path, int grp_uid, RuleGroupDefinition& group,
							  MaterialDefinition& mat, std::vector<MaterialDefinition>& materials, bool& rebuild_needed,
							  bool& unsaved_changes, float btn_size);

struct RuleCardContext {
	int rule_uid = 0;
	RuleNodePath path;
	int order_idx = 0;
	int sibling_count = 0;
};

static bool render_single_rule_card(const RuleCardContext& ctx, RuleDefinition& rule, MaterialDefinition& mat,
									std::vector<MaterialDefinition>& materials, bool& rebuild_needed,
									bool& unsaved_changes, float btn_size) {
	const int r_id = ctx.rule_uid;
	const bool is_inherited = ctx.path.is_inherited;
	const bool in_group = (ctx.path.depth > 0);
	const auto& style = ImGui::GetStyle();
	ImGuiIO& io = ImGui::GetIO();
	const float scale = std::clamp(ImGui::GetFontSize() / 16.0f, 0.75f, 2.0f);
	const float cell_rounding = style.FrameRounding;
	const float spacing = UITheme::get_spacing();
	const float hdr_btn = std::round(std::clamp(btn_size * 0.85f, 20.0f, 34.0f));
	const float hdr_gap = std::max(3.0f, std::round(spacing * 0.75f));

	enum class RuleCardAction { None = 0, Duplicate, Delete, WrapInGroup, MoveOutOfGroup };
	RuleCardAction deferred_card_action = RuleCardAction::None;

	ImGui::PushID(r_id);
	ImGui::PushStyleColor(ImGuiCol_ChildBg, style.Colors[ImGuiCol_ChildBg]);
	ImGui::PushStyleVar(ImGuiStyleVar_ChildRounding, style.ChildRounding);
	ImGui::BeginChild(("RuleCard_" + std::to_string(r_id)).c_str(), ImVec2(0, 0),
					  ImGuiChildFlags_Borders | ImGuiChildFlags_AutoResizeY);
	ImGui::PopStyleVar();
	ImGui::PopStyleColor();

	const bool can_delete = !in_group || !is_inherited;
	const bool can_reorder = !in_group || !is_inherited;

	auto attach_rule_drag_source = [&]() {
		if (can_reorder && ImGui::BeginDragDropSource(ImGuiDragDropFlags_SourceAllowNullID)) {
			DndRulePayload payload = ctx.path;
			payload.is_group = false;
			ImGui::SetDragDropPayload(UIRuleEditor::DND_PAYLOAD_TYPE, &payload, sizeof(DndRulePayload));
			draw_inline_icon(IconID::ArrowInOut);
			ImGui::Text("Moving Rule #%d", ctx.order_idx + 1);
			ImGui::EndDragDropSource();
		}
	};

	const float content_max_x = ImGui::GetWindowContentRegionMax().x;
	const float right_cluster_w = can_delete ? (hdr_btn * 2.0f + hdr_gap) : hdr_btn;
	const float right_cluster_x = content_max_x - right_cluster_w;

	if (is_inherited) {
		ImGui::BeginDisabled(true);
	}
	if (UIWidgets::custom_checkbox("##enable_rule", &rule.enabled, rule.enabled ? IconID::Accept : IconID::Pause,
								   "Enable or disable this rule.", ImVec2(hdr_btn, hdr_btn))) {
		UndoManager::push_snapshot("Toggle Enable Rule");
		rebuild_needed = true;
		unsaved_changes = true;
	}
	if (is_inherited) {
		ImGui::EndDisabled();
	}

	ImGui::SameLine(0.0f, hdr_gap);
	if (!can_reorder) {
		ImGui::BeginDisabled(true);
	}
	UIWidgets::button_with_icon("##DragRule", IconManager::get(IconID::ArrowInOut), ImVec2(hdr_btn, hdr_btn));
	if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
		ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeAll);
		ImGui::SetTooltip("Drag anywhere on this rule card to reorder (or drop into/out of groups)");
	}
	attach_rule_drag_source();
	if (!can_reorder) {
		ImGui::EndDisabled();
	}

	const std::string opt_popup_id = "rule_options_" + std::to_string(r_id);
	const bool has_non_default_opts = (rule.chance < 99.9999f) || rule.symmetry.flip_x || rule.symmetry.flip_y ||
									  rule.symmetry.rotate || rule.continue_to_next || rule.multi_apply;

	const float win_left_x = ImGui::GetWindowPos().x - ImGui::GetScrollX();
	const float pills_limit_x = win_left_x + right_cluster_x - hdr_gap;
	auto render_header_pill = [&](const std::string& label, const ImVec4& tint_bg, const char* tip) {
		float pill_w = ImGui::CalcTextSize(label.c_str()).x + style.FramePadding.x * 2.0f;
		float next_x = ImGui::GetItemRectMax().x + hdr_gap + pill_w;
		if (next_x >= pills_limit_x) {
			return;
		}
		ImGui::SameLine(0.0f, hdr_gap);
		ImGui::AlignTextToFramePadding();
		ImGui::PushStyleColor(ImGuiCol_Button, tint_bg);
		ImGui::PushStyleColor(ImGuiCol_ButtonHovered, style.Colors[ImGuiCol_HeaderHovered]);
		ImGui::PushStyleColor(ImGuiCol_ButtonActive, style.Colors[ImGuiCol_HeaderActive]);
		if (ImGui::SmallButton((label + "##pill_" + label).c_str())) {
			ImGui::OpenPopup(opt_popup_id.c_str());
		}
		ImGui::PopStyleColor(3);
		if (tip && ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
			ImGui::SetTooltip("%s", tip);
		}
	};

	if (is_inherited) {
		float tag_w = ImGui::CalcTextSize("Inherited").x + hdr_gap;
		if (ImGui::GetItemRectMax().x + tag_w < pills_limit_x) {
			ImGui::SameLine(0.0f, hdr_gap);
			ImGui::AlignTextToFramePadding();
			ImGui::TextDisabled("Inherited");
		}
	}
	if (rule.chance < 99.9999f) {
		render_header_pill(format_compact_chance(rule.chance), vec4_with_alpha(style.Colors[ImGuiCol_Header], 0.85f),
						   "Rule probability (click to edit options)");
	}
	if (rule.symmetry.flip_x || rule.symmetry.flip_y || rule.symmetry.rotate) {
		render_header_pill("Sym:" + format_symmetry_badge(rule.symmetry),
						   vec4_with_alpha(style.Colors[ImGuiCol_ButtonActive], 0.55f),
						   "Active symmetries (click to edit options)");
	}
	if (rule.continue_to_next) {
		render_header_pill("Keep", vec4_with_alpha(style.Colors[ImGuiCol_PlotHistogram], 0.35f),
						   "Continues to next rule after matching (click to edit)");
	}
	if (rule.multi_apply) {
		render_header_pill("Multi", vec4_with_alpha(style.Colors[ImGuiCol_CheckMark], 0.35f),
						   "Applies all matching symmetries in one step (click to edit)");
	}

	float cur_right_rel = ImGui::GetItemRectMax().x - win_left_x;
	float avail_hdr_w = right_cluster_x - cur_right_rel - hdr_gap;
	if (can_reorder && avail_hdr_w > 8.0f) {
		ImGui::SameLine(0.0f, hdr_gap);
		ImGui::InvisibleButton("##RuleHdrDrag", ImVec2(avail_hdr_w, hdr_btn));
		if (ImGui::IsItemHovered()) {
			ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeAll);
			ImGui::SetTooltip("Drag header to reorder rule (or drop into/out of groups)");
		}
		attach_rule_drag_source();
		cur_right_rel = ImGui::GetItemRectMax().x - win_left_x;
	}
	if (right_cluster_x > cur_right_rel + hdr_gap) {
		ImGui::SameLine(right_cluster_x, 0.0f);
	} else {
		ImGui::SameLine(0.0f, hdr_gap);
	}

	if (has_non_default_opts) {
		ImGui::PushStyleColor(ImGuiCol_Button, vec4_with_alpha(style.Colors[ImGuiCol_Header], 0.90f));
	}
	if (UIWidgets::button_with_icon("##RuleOpts", IconManager::get(IconID::Cog), ImVec2(hdr_btn, hdr_btn))) {
		ImGui::OpenPopup(opt_popup_id.c_str());
	}
	if (has_non_default_opts) {
		ImGui::PopStyleColor();
	}
	if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
		std::string opt_tip = fmt::format("Rule Options\nChance: {}", format_compact_chance(rule.chance));
		if (rule.symmetry.flip_x || rule.symmetry.flip_y || rule.symmetry.rotate) {
			opt_tip += "\nSymmetry: " + format_symmetry_badge(rule.symmetry);
		}
		if (rule.continue_to_next) {
			opt_tip += "\nContinue to next: On";
		}
		if (rule.multi_apply) {
			opt_tip += "\nMulti-apply: On";
		}
		ImGui::SetTooltip("%s", opt_tip.c_str());
	}

	if (can_delete) {
		ImGui::SameLine(0.0f, hdr_gap);
		const ImVec4& danger_col = style.Colors[ImGuiCol_PlotLinesHovered];
		ImGui::PushStyleColor(ImGuiCol_Button, vec4_with_alpha(danger_col, 0.45f));
		ImGui::PushStyleColor(ImGuiCol_ButtonHovered, vec4_with_alpha(danger_col, 0.78f));
		ImGui::PushStyleColor(ImGuiCol_ButtonActive, danger_col);
		if (UIWidgets::button_with_icon("##DeleteRule", IconManager::get(IconID::Cross), ImVec2(hdr_btn, hdr_btn))) {
			deferred_card_action = RuleCardAction::Delete;
		}
		ImGui::PopStyleColor(3);
		if (ImGui::IsItemHovered()) {
			ImGui::SetTooltip(is_inherited ? "Hide this inherited rule from this material." : "Delete this rule.");
		}
	}

	ImGui::SetNextWindowSizeConstraints(ImVec2(std::round(240.0f * scale), 0.0f),
										ImVec2(std::round(340.0f * scale), std::round(520.0f * scale)));
	if (ImGui::BeginPopup(opt_popup_id.c_str())) {
		ImGui::SeparatorText("Execution");
		if (is_inherited)
			ImGui::BeginDisabled(true);

		draw_inline_icon(IconID::Lightning);
		ImGui::AlignTextToFramePadding();
		ImGui::TextUnformatted("Chance");
		ImGui::SameLine();
		ImGui::SetNextItemWidth(-1.0f);
		char format_buf[32];
		if (std::abs(rule.chance) < 0.01f && rule.chance != 0.0f) {
			snprintf(format_buf, sizeof(format_buf), "%%.6f%%%%");
		} else {
			snprintf(format_buf, sizeof(format_buf), "%%.2f%%%%");
		}
		if (ImGui::InputFloat("##chance_input", &rule.chance, 1.0f, 10.0f, format_buf)) {
			UndoManager::push_snapshot("Edit Rule Chance");
			rule.chance = std::clamp(rule.chance, 0.000001f, 100.0f);
			rebuild_needed = true;
			unsaved_changes = true;
		}
		if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
			ImGui::SetTooltip("Probability (0%%..100%%) that this rule is evaluated.");
		}

		if (icon_checkbox(IconID::Step, "Continue to next rule", &rule.continue_to_next)) {
			UndoManager::push_snapshot("Toggle Continue Rule");
			rebuild_needed = true;
			unsaved_changes = true;
		}
		if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
			ImGui::SetTooltip("Keep evaluating subsequent rules even if this rule matches.");
		}

		if (icon_checkbox(IconID::MultiApply, "Multi-apply symmetries", &rule.multi_apply)) {
			UndoManager::push_snapshot("Toggle Multi-Apply Rule");
			rebuild_needed = true;
			unsaved_changes = true;
		}
		if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
			ImGui::SetTooltip("Allow all matching mirror/rotated variants of this rule to run in the same step.");
		}

		ImGui::SeparatorText("Symmetry");
		const float sym_h = std::round(std::clamp(btn_size * 0.9f, 22.0f, 34.0f));
		if (UIWidgets::custom_checkbox("Flip X##x_sym", &rule.symmetry.flip_x, IconID::FlipHorizontal,
									   "Match left-right mirror image.", ImVec2(0.0f, sym_h))) {
			UndoManager::push_snapshot("Edit Rule Symmetry");
			rebuild_needed = true;
			unsaved_changes = true;
		}
		ImGui::SameLine(0.0f, hdr_gap);
		if (UIWidgets::custom_checkbox("Flip Y##y_sym", &rule.symmetry.flip_y, IconID::FlipVertical,
									   "Match top-bottom mirror image.", ImVec2(0.0f, sym_h))) {
			UndoManager::push_snapshot("Edit Rule Symmetry");
			rebuild_needed = true;
			unsaved_changes = true;
		}
		ImGui::SameLine(0.0f, hdr_gap);
		if (UIWidgets::custom_checkbox("Rotate##rot_sym", &rule.symmetry.rotate, IconID::RotateCW,
									   "Match 90-degree rotations.", ImVec2(0.0f, sym_h))) {
			UndoManager::push_snapshot("Edit Rule Symmetry");
			rebuild_needed = true;
			unsaved_changes = true;
		}

		ImGui::SeparatorText("Transform Grid");
		if (UIWidgets::button_with_icon("##rcw", IconManager::get(IconID::RotateCW), ImVec2(sym_h, sym_h))) {
			UndoManager::push_snapshot("Rotate Rule Grid");
			rule.rotate_cw();
			rebuild_needed = true;
			unsaved_changes = true;
		}
		if (ImGui::IsItemHovered())
			ImGui::SetTooltip("Rotate grid 90 degrees clockwise");

		ImGui::SameLine(0.0f, hdr_gap);
		if (UIWidgets::button_with_icon("##rccw", IconManager::get(IconID::RotateCCW), ImVec2(sym_h, sym_h))) {
			UndoManager::push_snapshot("Rotate Rule Grid");
			rule.rotate_ccw();
			rebuild_needed = true;
			unsaved_changes = true;
		}
		if (ImGui::IsItemHovered())
			ImGui::SetTooltip("Rotate grid 90 degrees counter-clockwise");

		ImGui::SameLine(0.0f, hdr_gap);
		if (UIWidgets::button_with_icon("##fx", IconManager::get(IconID::FlipHorizontal), ImVec2(sym_h, sym_h))) {
			UndoManager::push_snapshot("Flip Rule Grid");
			rule.flip_x();
			rebuild_needed = true;
			unsaved_changes = true;
		}
		if (ImGui::IsItemHovered())
			ImGui::SetTooltip("Flip grid horizontally (left-right)");

		ImGui::SameLine(0.0f, hdr_gap);
		if (UIWidgets::button_with_icon("##fy", IconManager::get(IconID::FlipVertical), ImVec2(sym_h, sym_h))) {
			UndoManager::push_snapshot("Flip Rule Grid");
			rule.flip_y();
			rebuild_needed = true;
			unsaved_changes = true;
		}
		if (ImGui::IsItemHovered())
			ImGui::SetTooltip("Flip grid vertically (top-bottom)");

		if (is_inherited)
			ImGui::EndDisabled();

		ImGui::SeparatorText("Rule Actions");
		if (icon_menu_item(IconID::Copy, "Duplicate Rule")) {
			deferred_card_action = RuleCardAction::Duplicate;
			ImGui::CloseCurrentPopup();
		}

		if (!is_inherited) {
			if (ctx.path.depth < MAX_GROUP_NESTING_DEPTH) {
				if (icon_menu_item(IconID::FolderAdd, "Wrap in New Random Group")) {
					deferred_card_action = RuleCardAction::WrapInGroup;
					ImGui::CloseCurrentPopup();
				}
			}
			if (in_group) {
				if (icon_menu_item(IconID::FolderGo, "Move Out of Group")) {
					deferred_card_action = RuleCardAction::MoveOutOfGroup;
					ImGui::CloseCurrentPopup();
				}
			}
		}

		if (can_delete) {
			ImGui::Separator();
			ImGui::PushStyleColor(ImGuiCol_Text, style.Colors[ImGuiCol_PlotLinesHovered]);
			if (icon_menu_item(IconID::Delete, is_inherited ? "Remove Inherited Rule" : "Delete Rule")) {
				deferred_card_action = RuleCardAction::Delete;
				ImGui::CloseCurrentPopup();
			}
			ImGui::PopStyleColor();
		}

		ImGui::EndPopup();
	}

	if (is_inherited) {
		ImGui::BeginDisabled(true);
	}

	ImGui::Separator();
	ImGui::Spacing();

	int grid_cols = rule.width();
	int grid_rows = rule.height();
	float avail_w = ImGui::GetContentRegionAvail().x;
	float tiny_dim = std::round(std::clamp(18.0f * scale, 16.0f, 28.0f));
	ImVec2 tiny_sz(tiny_dim, tiny_dim);
	float ctrl_gap = std::max(2.0f, std::round(2.0f * scale));
	float cell_gap = std::max(1.0f, std::round(1.0f * scale));
	float spacing_x = UITheme::get_spacing(2.0f);
	float arrow_w = ImGui::CalcTextSize("->").x;
	float min_cell = std::round(16.0f * scale);
	float max_cell = std::round(26.0f * scale);
	float bracket_pad = rule.has_dynamic_expansion() ? std::round(6.0f * scale) : 0.0f;
	float btn_bar_3_w = tiny_sz.x * 3.0f + ctrl_gap * 2.0f;
	float side_btn_stack_h = tiny_sz.y * 3.0f + ctrl_gap * 2.0f;
	float left_col_btn_w = tiny_sz.x + ctrl_gap;

	auto calc_layout = [&](int cols, bool& out_stacked, float& out_cell_sz, bool& out_need_hscroll) {
		float fixed_sbs_w = left_col_btn_w * 2.0f + bracket_pad * 4.0f + arrow_w + spacing_x * 2.0f +
							static_cast<float>(std::max(cols, 1) - 1) * cell_gap * 2.0f + 8.0f;
		float fit_sbs = std::floor((avail_w - fixed_sbs_w) / static_cast<float>(std::max(cols, 1) * 2));
		float min_sbs_grid_w =
			static_cast<float>(std::max(cols, 1)) * min_cell + static_cast<float>(std::max(cols, 1) - 1) * cell_gap;
		float min_when_w = left_col_btn_w * 2.0f + std::max(min_sbs_grid_w + bracket_pad * 2.0f, btn_bar_3_w);
		float min_then_w = min_sbs_grid_w + bracket_pad * 2.0f;
		float min_total_sbs = min_when_w + spacing_x * 2.0f + arrow_w + min_then_w + 4.0f;

		if (min_total_sbs <= avail_w) {
			out_stacked = false;
			out_need_hscroll = false;
			out_cell_sz = std::clamp(fit_sbs, min_cell, max_cell);
			float g_w = static_cast<float>(cols) * out_cell_sz + static_cast<float>(cols - 1) * cell_gap;
			float total_w = left_col_btn_w * 2.0f + std::max(g_w + bracket_pad * 2.0f, btn_bar_3_w) + spacing_x * 2.0f +
							arrow_w + g_w + bracket_pad * 2.0f;
			if (total_w > avail_w) {
				out_cell_sz = min_cell;
			}
		} else {
			out_stacked = true;
			float fixed_stack_w = left_col_btn_w * 2.0f + bracket_pad * 2.0f +
								  static_cast<float>(std::max(cols, 1) - 1) * cell_gap + 8.0f;
			float fit_single = std::floor((avail_w - fixed_stack_w) / static_cast<float>(std::max(cols, 1)));
			if (fit_single >= min_cell) {
				out_cell_sz = std::clamp(fit_single, min_cell, max_cell);
				out_need_hscroll = false;
			} else {
				out_cell_sz = min_cell;
				out_need_hscroll = true;
			}
		}
	};

	bool stacked_layout = false;
	float cell_sz = max_cell;
	bool need_hscroll = false;
	calc_layout(grid_cols, stacked_layout, cell_sz, need_hscroll);

	enum class ExpandSide { Top, Bottom, Left, Right };
	auto remap_active_eq_before = [&](bool& had_active, VirtualSlot& active_xs, VirtualSlot& active_ys) {
		had_active = (s_active_eq_rule_id == r_id && s_active_eq_cell_id >= 0 && grid_cols > 0 && grid_rows > 0 &&
					  s_active_eq_cell_id < grid_cols * grid_rows);
		if (had_active) {
			active_xs = rule.get_col_slot(s_active_eq_cell_id % grid_cols);
			active_ys = rule.get_row_slot(s_active_eq_cell_id / grid_cols);
		}
	};
	auto remap_active_eq_after = [&](bool had_active, const VirtualSlot& active_xs, const VirtualSlot& active_ys) {
		grid_cols = rule.width();
		grid_rows = rule.height();
		bracket_pad = rule.has_dynamic_expansion() ? std::round(6.0f * scale) : 0.0f;
		calc_layout(grid_cols, stacked_layout, cell_sz, need_hscroll);
		if (had_active) {
			s_active_eq_cell_id =
				rule.get_slot_idx(active_xs.mode, active_xs.fixed_offset, active_ys.mode, active_ys.fixed_offset);
			if (s_active_eq_cell_id < 0) {
				UIRuleEditor::reset_equation_state();
			}
		}
	};

	auto try_expand = [&](ExpandSide side) {
		UndoManager::push_snapshot("Expand Rule Grid");
		bool had_active = false;
		VirtualSlot axs, ays;
		remap_active_eq_before(had_active, axs, ays);
		switch (side) {
			case ExpandSide::Top:
				rule.expand_top();
				break;
			case ExpandSide::Bottom:
				rule.expand_bottom();
				break;
			case ExpandSide::Left:
				rule.expand_left();
				break;
			case ExpandSide::Right:
				rule.expand_right();
				break;
		}
		remap_active_eq_after(had_active, axs, ays);
		rebuild_needed = true;
		unsaved_changes = true;
	};

	auto do_shrink = [&](ExpandSide side) {
		UndoManager::push_snapshot("Shrink Rule Grid");
		bool had_active = false;
		VirtualSlot axs, ays;
		remap_active_eq_before(had_active, axs, ays);
		switch (side) {
			case ExpandSide::Top:
				rule.shrink_top();
				break;
			case ExpandSide::Bottom:
				rule.shrink_bottom();
				break;
			case ExpandSide::Left:
				rule.shrink_left();
				break;
			case ExpandSide::Right:
				rule.shrink_right();
				break;
		}
		remap_active_eq_after(had_active, axs, ays);
		rebuild_needed = true;
		unsaved_changes = true;
	};

	auto toggle_dyn_side = [&](ExpandSide side, bool enable, bool open_popup_on_enable) {
		UndoManager::push_snapshot(enable ? "Enable Dynamic Expansion" : "Disable Dynamic Expansion");
		bool had_active = false;
		VirtualSlot axs, ays;
		remap_active_eq_before(had_active, axs, ays);
		switch (side) {
			case ExpandSide::Left:
				rule.set_dyn_left(enable);
				break;
			case ExpandSide::Right:
				rule.set_dyn_right(enable);
				break;
			case ExpandSide::Top:
				rule.set_dyn_top(enable);
				break;
			case ExpandSide::Bottom:
				rule.set_dyn_bottom(enable);
				break;
		}
		remap_active_eq_after(had_active, axs, ays);
		if (enable && open_popup_on_enable) {
			int target_cell = -1;
			if (side == ExpandSide::Left)
				target_cell = rule.get_slot_idx(CoordMode::NegGap, 0, CoordMode::Fixed, 0);
			else if (side == ExpandSide::Right)
				target_cell = rule.get_slot_idx(CoordMode::PosGap, 0, CoordMode::Fixed, 0);
			else if (side == ExpandSide::Top)
				target_cell = rule.get_slot_idx(CoordMode::Fixed, 0, CoordMode::NegGap, 0);
			else if (side == ExpandSide::Bottom)
				target_cell = rule.get_slot_idx(CoordMode::Fixed, 0, CoordMode::PosGap, 0);
			if (target_cell >= 0) {
				s_pending_open_rule_id = r_id;
				s_pending_open_vcell_id = target_cell;
				s_pending_open_is_then = false;
			}
		}
		rebuild_needed = true;
		unsaved_changes = true;
	};

	const float grid_px_w =
		static_cast<float>(grid_cols) * cell_sz + static_cast<float>(std::max(grid_cols - 1, 0)) * cell_gap;
	const float grid_px_h =
		static_cast<float>(grid_rows) * cell_sz + static_cast<float>(std::max(grid_rows - 1, 0)) * cell_gap;

	enum class DeferredGridOp {
		None = 0,
		ExpandTop,
		ExpandBottom,
		ExpandLeft,
		ExpandRight,
		ShrinkTop,
		ShrinkBottom,
		ShrinkLeft,
		ShrinkRight,
		ToggleDynTop,
		ToggleDynBottom,
		ToggleDynLeft,
		ToggleDynRight
	};
	DeferredGridOp deferred_grid_op = DeferredGridOp::None;

	bool eq_click_consumed = false;
	if (UI::has_attributes && s_active_eq_cell_id >= 0 && s_active_eq_target != ActiveEqTarget::None &&
		s_active_eq_attr_idx >= 0 && s_active_eq_rule_id == r_id && ImGui::IsMouseClicked(ImGuiMouseButton_Left) &&
		!s_active_popup_rect.Contains(io.MousePos)) {
		bool hit = false;
		int hit_vcol = 0, hit_vrow = 0;
		auto wit = s_rule_when_rect.find(r_id);
		auto tit = s_rule_then_rect.find(r_id);
		if (wit != s_rule_when_rect.end() && wit->second.Contains(io.MousePos)) {
			float rx = io.MousePos.x - wit->second.Min.x;
			float ry = io.MousePos.y - wit->second.Min.y;
			hit_vcol = std::clamp(static_cast<int>(rx / (cell_sz + cell_gap)), 0, grid_cols - 1);
			hit_vrow = std::clamp(static_cast<int>(ry / (cell_sz + cell_gap)), 0, grid_rows - 1);
			hit = true;
		} else if (tit != s_rule_then_rect.end() && tit->second.Contains(io.MousePos)) {
			float rx = io.MousePos.x - tit->second.Min.x;
			float ry = io.MousePos.y - tit->second.Min.y;
			hit_vcol = std::clamp(static_cast<int>(rx / (cell_sz + cell_gap)), 0, grid_cols - 1);
			hit_vrow = std::clamp(static_cast<int>(ry / (cell_sz + cell_gap)), 0, grid_rows - 1);
			hit = true;
		}
		if (hit) {
			VirtualSlot hxs = rule.get_col_slot(hit_vcol);
			VirtualSlot hys = rule.get_row_slot(hit_vrow);
			eq_click_consumed = true;
			s_keep_eq_popup_open = true;
			if (!is_gap_mode(hxs.mode) && !is_gap_mode(hys.mode)) {
				std::string coord_tok = format_slot_coord(hxs, hys);
				const auto& meta = SetManager::get_current_metadata();
				if (s_active_eq_target == ActiveEqTarget::Then &&
					s_active_eq_cell_id < static_cast<int>(rule.then_actions.size()) && s_active_eq_attr_idx >= 0 &&
					s_active_eq_attr_idx < static_cast<int>(meta.attributes.size())) {
					auto& cur_ta = rule.then_actions[s_active_eq_cell_id];
					UndoManager::push_snapshot("Add Cell to Equation");
					append_token_to_equation(cur_ta.attr_exprs[s_active_eq_attr_idx], coord_tok);
					rebuild_needed = true;
					unsaved_changes = true;
				} else if (s_active_eq_target == ActiveEqTarget::When &&
						   s_active_eq_cell_id < static_cast<int>(rule.when_actions.size()) &&
						   s_active_eq_attr_idx >= 0 &&
						   s_active_eq_attr_idx < static_cast<int>(meta.attributes.size())) {
					auto& cur_wa = rule.when_actions[s_active_eq_cell_id];
					UndoManager::push_snapshot("Add Cell to Equation");
					append_token_to_equation(cur_wa.attr_exprs[s_active_eq_attr_idx], coord_tok);
					rebuild_needed = true;
					unsaved_changes = true;
				}
			}
		}
	} else if (!UI::has_attributes && s_active_eq_cell_id >= 0) {
		UIRuleEditor::reset_equation_state();
	}

	std::string err_tmp;
	int lo_tmp = 0, hi_tmp = 0;
	int eff_l = 0, eff_r = 0, eff_t = 0, eff_b = 0;
	int st_l = eval_dyn_side_status(rule.dyn_left, err_tmp, lo_tmp, hi_tmp, eff_l);
	int st_r = eval_dyn_side_status(rule.dyn_right, err_tmp, lo_tmp, hi_tmp, eff_r);
	int st_t = eval_dyn_side_status(rule.dyn_top, err_tmp, lo_tmp, hi_tmp, eff_t);
	int st_b = eval_dyn_side_status(rule.dyn_bottom, err_tmp, lo_tmp, hi_tmp, eff_b);

	auto get_gap_border_col = [&](CoordMode xm, CoordMode ym) -> ImU32 {
		int worst = 2;
		if (xm == CoordMode::NegGap)
			worst = std::min(worst, st_l);
		if (xm == CoordMode::PosGap)
			worst = std::min(worst, st_r);
		if (ym == CoordMode::NegGap)
			worst = std::min(worst, st_t);
		if (ym == CoordMode::PosGap)
			worst = std::min(worst, st_b);
		if (worst < 0)
			return ImGui::GetColorU32(ImGuiCol_PlotLinesHovered);
		if (worst == 1)
			return ImGui::GetColorU32(ImGuiCol_PlotHistogram);
		return ImGui::GetColorU32(ImGuiCol_CheckMark);
	};

	auto get_gap_orient = [](CoordMode xm, CoordMode ym) -> int {
		bool xg = is_gap_mode(xm);
		bool yg = is_gap_mode(ym);
		if (xg && !yg)
			return 0;
		if (!xg && yg)
			return 1;
		if ((xm == CoordMode::PosGap && ym == CoordMode::PosGap) ||
			(xm == CoordMode::NegGap && ym == CoordMode::NegGap))
			return 2;
		return 3;
	};

	int deferred_remove_dyn_side = -1;

	const float row_band_h = std::max(grid_px_h, side_btn_stack_h);
	const float grid_v_pad = std::max(0.0f, (row_band_h - grid_px_h) * 0.5f);
	const float side_v_pad = std::max(0.0f, (row_band_h - side_btn_stack_h) * 0.5f);
	const float inner_box_w = std::max(grid_px_w + bracket_pad * 2.0f, btn_bar_3_w);
	const float grid_h_pad = std::max(0.0f, (inner_box_w - (grid_px_w + bracket_pad * 2.0f)) * 0.5f);
	const float top_btn_pad_x = left_col_btn_w + std::max(0.0f, (inner_box_w - btn_bar_3_w) * 0.5f);

	const bool opened_hscroll = need_hscroll;
	const bool use_stacked = stacked_layout;
	if (opened_hscroll) {
		float when_h = ImGui::GetTextLineHeightWithSpacing() + tiny_sz.y * 2.0f + row_band_h + ctrl_gap * 4.0f;
		float arrow_h = ImGui::GetTextLineHeightWithSpacing() + style.ItemSpacing.y * 2.0f;
		float then_h = ImGui::GetTextLineHeightWithSpacing() + grid_px_h + style.ItemSpacing.y * 2.0f;
		float est_h = when_h + arrow_h + then_h + style.ScrollbarSize + std::round(16.0f * scale);
		ImGui::BeginChild("##RuleGridHScroll", ImVec2(0.0f, est_h), false, ImGuiWindowFlags_HorizontalScrollbar);
	}

	ImDrawList* dl = ImGui::GetWindowDrawList();

	ImGui::BeginGroup();
	ImGui::Dummy(ImVec2(left_col_btn_w + bracket_pad + grid_h_pad, 0.0f));
	ImGui::SameLine(0.0f, 0.0f);
	ImGui::TextUnformatted("When");

	ImGui::Dummy(ImVec2(top_btn_pad_x, 0.0f));
	ImGui::SameLine(0.0f, 0.0f);
	ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(0.0f, 0.0f));
	ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(ctrl_gap, ctrl_gap));

	if (UIWidgets::button("+##top", tiny_sz)) {
		deferred_grid_op = DeferredGridOp::ExpandTop;
	}
	if (ImGui::IsItemHovered())
		ImGui::SetTooltip("Add fixed row to top");
	ImGui::SameLine(0.0f, ctrl_gap);

	bool top_shrink_disabled = (rule.min_dy >= 0 || rule.fixed_height() <= 1);
	if (top_shrink_disabled)
		ImGui::BeginDisabled();
	if (UIWidgets::button("-##top", tiny_sz)) {
		deferred_grid_op = DeferredGridOp::ShrinkTop;
	}
	if (ImGui::IsItemHovered())
		ImGui::SetTooltip("Remove fixed row from top");
	if (top_shrink_disabled)
		ImGui::EndDisabled();
	ImGui::SameLine(0.0f, ctrl_gap);

	std::string top_dyn_tip =
		rule.dyn_top.enabled
			? fmt::format("Dynamic Top expansion: {}\nClick to remove (or click any vertical '...' cell to edit)",
						  rule.dyn_top.expr.empty() ? "(no formula)" : rule.dyn_top.expr)
			: "Enable formula-driven dynamic expansion on top side";
	if (render_dyn_toggle_btn("##dyn_top_btn", rule.dyn_top.enabled, true, tiny_sz, top_dyn_tip.c_str())) {
		deferred_grid_op = DeferredGridOp::ToggleDynTop;
	}
	ImGui::PopStyleVar(2);

	ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(0.0f, 0.0f));
	ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(ctrl_gap, ctrl_gap));
	ImGui::BeginGroup();
	if (side_v_pad > 0.0f)
		ImGui::Dummy(ImVec2(0.0f, side_v_pad));
	if (UIWidgets::button("+##left", tiny_sz)) {
		deferred_grid_op = DeferredGridOp::ExpandLeft;
	}
	if (ImGui::IsItemHovered())
		ImGui::SetTooltip("Add fixed column to left");

	bool left_shrink_disabled = (rule.min_dx >= 0 || rule.fixed_width() <= 1);
	if (left_shrink_disabled)
		ImGui::BeginDisabled();
	if (UIWidgets::button("-##left", tiny_sz)) {
		deferred_grid_op = DeferredGridOp::ShrinkLeft;
	}
	if (ImGui::IsItemHovered())
		ImGui::SetTooltip("Remove fixed column from left");
	if (left_shrink_disabled)
		ImGui::EndDisabled();

	std::string left_dyn_tip =
		rule.dyn_left.enabled
			? fmt::format("Dynamic Left expansion: {}\nClick to remove (or click any '...' cell to edit)",
						  rule.dyn_left.expr.empty() ? "(no formula)" : rule.dyn_left.expr)
			: "Enable formula-driven dynamic expansion on left side";
	if (render_dyn_toggle_btn("##dyn_left_btn", rule.dyn_left.enabled, false, tiny_sz, left_dyn_tip.c_str())) {
		deferred_grid_op = DeferredGridOp::ToggleDynLeft;
	}
	ImGui::EndGroup();
	ImGui::PopStyleVar(2);

	ImGui::SameLine(0.0f, ctrl_gap + bracket_pad + grid_h_pad);

	ImGui::BeginGroup();
	if (grid_v_pad > 0.0f)
		ImGui::Dummy(ImVec2(0.0f, grid_v_pad));
	ImVec2 when_cells_start = ImGui::GetCursorScreenPos();
	ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(cell_gap, cell_gap));

	for (int vrow = 0; vrow < grid_rows; ++vrow) {
		VirtualSlot ys = rule.get_row_slot(vrow);
		for (int vcol = 0; vcol < grid_cols; ++vcol) {
			VirtualSlot xs = rule.get_col_slot(vcol);
			int c_id = rule.get_vcell_idx(vcol, vrow);
			bool is_gap = is_gap_mode(xs.mode) || is_gap_mode(ys.mode);
			bool is_far = !is_gap && (is_far_mode(xs.mode) || is_far_mode(ys.mode));
			bool is_center = (xs.mode == CoordMode::Fixed && xs.fixed_offset == 0 && ys.mode == CoordMode::Fixed &&
							  ys.fixed_offset == 0);

			ImGui::PushID(c_id);

			ImGui::InvisibleButton("##wc", ImVec2(cell_sz, cell_sz));
			bool is_hovered = ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled);
			bool btn_clicked = ImGui::IsItemClicked(ImGuiMouseButton_Left);
			bool is_right_clicked = ImGui::IsItemClicked(ImGuiMouseButton_Right);
			bool is_middle_clicked = ImGui::IsItemClicked(ImGuiMouseButton_Middle);
			ImVec2 c_min = ImGui::GetItemRectMin();
			ImVec2 c_max = ImGui::GetItemRectMax();
			bool in_cell = (io.MousePos.x >= c_min.x && io.MousePos.x < c_max.x && io.MousePos.y >= c_min.y &&
							io.MousePos.y < c_max.y);

			const auto& when_ids =
				(c_id >= 0 && c_id < static_cast<int>(rule.when.size())) ? rule.when[c_id] : std::vector<MaterialID>{};

			if (is_center) {
				ImU32 col = IM_COL32(mat.color[0], mat.color[1], mat.color[2], 255);
				dl->AddRectFilled(c_min, c_max, col, cell_rounding);
				ImU32 dot_col = contrast_color_u32(float(mat.color[0]) / 255.0f, float(mat.color[1]) / 255.0f,
												   float(mat.color[2]) / 255.0f, 0.85f);
				dl->AddCircleFilled(ImVec2((c_min.x + c_max.x) * 0.5f, (c_min.y + c_max.y) * 0.5f),
									std::max(1.5f, cell_sz * 0.14f), dot_col);
			} else if (when_ids.empty()) {
				ImU32 bg_col = is_gap ? ImGui::GetColorU32(is_hovered ? ImGuiCol_HeaderHovered : ImGuiCol_Header)
									  : ImGui::GetColorU32(ImGuiCol_FrameBg);
				dl->AddRectFilled(c_min, c_max, bg_col, cell_rounding);
				if (is_gap) {
					draw_ellipsis_dots(dl, c_min, c_max, get_gap_orient(xs.mode, ys.mode),
									   ImGui::GetColorU32(ImGuiCol_Text));
					dl->AddRect(c_min, c_max, get_gap_border_col(xs.mode, ys.mode), cell_rounding, 0, 1.0f);
				} else {
					dl->AddCircleFilled(ImVec2((c_min.x + c_max.x) * 0.5f, (c_min.y + c_max.y) * 0.5f),
										std::max(1.2f, cell_sz * 0.06f),
										color_with_alpha(style.Colors[ImGuiCol_TextDisabled], 0.7f));
					dl->AddRect(c_min, c_max,
								is_far ? color_with_alpha(style.Colors[ImGuiCol_CheckMark], 0.55f)
									   : color_with_alpha(style.Colors[ImGuiCol_Border], 0.65f),
								cell_rounding, 0, 1.0f);
				}
			} else if (when_ids.size() == 1) {
				const auto& ref_mat = MaterialManager::get_material(when_ids[0]);
				dl->AddRectFilled(c_min, c_max, IM_COL32(ref_mat.color[0], ref_mat.color[1], ref_mat.color[2], 255),
								  cell_rounding);
				if (is_gap) {
					ImU32 dot_col =
						contrast_color_u32(float(ref_mat.color[0]) / 255.0f, float(ref_mat.color[1]) / 255.0f,
										   float(ref_mat.color[2]) / 255.0f, 0.92f);
					draw_ellipsis_dots(dl, c_min, c_max, get_gap_orient(xs.mode, ys.mode), dot_col);
					dl->AddRect(c_min, c_max, get_gap_border_col(xs.mode, ys.mode), cell_rounding, 0, 1.25f);
				} else if (is_far) {
					dl->AddRect(c_min, c_max, color_with_alpha(style.Colors[ImGuiCol_CheckMark], 0.65f), cell_rounding,
								0, 1.0f);
				}
			} else {
				size_t num_mats = when_ids.size();
				float stripe_w = (c_max.x - c_min.x) / static_cast<float>(num_mats);
				float avg_r = 0.0f, avg_g = 0.0f, avg_b = 0.0f;
				for (size_t s = 0; s < num_mats; ++s) {
					const auto& ref_mat = MaterialManager::get_material(when_ids[s]);
					avg_r += float(ref_mat.color[0]) / 255.0f;
					avg_g += float(ref_mat.color[1]) / 255.0f;
					avg_b += float(ref_mat.color[2]) / 255.0f;
					ImDrawFlags flags = 0;
					if (s == 0)
						flags = ImDrawFlags_RoundCornersLeft;
					else if (s == num_mats - 1)
						flags = ImDrawFlags_RoundCornersRight;
					dl->AddRectFilled(ImVec2(c_min.x + static_cast<float>(s) * stripe_w, c_min.y),
									  ImVec2(c_min.x + (static_cast<float>(s) + 1.0f) * stripe_w, c_max.y),
									  IM_COL32(ref_mat.color[0], ref_mat.color[1], ref_mat.color[2], 255),
									  (s == 0 || s == num_mats - 1) ? cell_rounding : 0.0f, flags);
				}
				if (is_gap) {
					float inv = 1.0f / static_cast<float>(num_mats);
					draw_ellipsis_dots(dl, c_min, c_max, get_gap_orient(xs.mode, ys.mode),
									   contrast_color_u32(avg_r * inv, avg_g * inv, avg_b * inv, 0.92f));
					dl->AddRect(c_min, c_max, get_gap_border_col(xs.mode, ys.mode), cell_rounding, 0, 1.25f);
				} else if (is_far) {
					dl->AddRect(c_min, c_max, color_with_alpha(style.Colors[ImGuiCol_CheckMark], 0.65f), cell_rounding,
								0, 1.0f);
				}
			}

			std::string popup_id = "select_material_when_" + std::to_string(r_id) + "_" + std::to_string(c_id);

			bool is_eq_picking =
				(UI::has_attributes && s_active_eq_popup_imgui_id != 0 && s_active_eq_rule_id == r_id &&
				 s_active_eq_cell_id >= 0 && s_active_eq_target != ActiveEqTarget::None && s_active_eq_attr_idx >= 0 &&
				 !s_active_popup_rect.Contains(io.MousePos));

			if (is_eq_picking && in_cell) {
				if (is_gap) {
					dl->AddRect(c_min, c_max, ImGui::GetColorU32(ImGuiCol_PlotHistogram), cell_rounding, 0, 1.5f);
					ImGui::SetTooltip(
						"In-between span covers multiple cells.\nUse 'self' or ~[dx,dy] inside span equations.");
				} else {
					dl->AddRect(c_min, c_max, ImGui::GetColorU32(ImGuiCol_CheckMark), cell_rounding, 0, 2.0f);
					std::string c_lbl = format_slot_coord(xs, ys);
					ImGui::SetTooltip("Click to add %s to equation", c_lbl.c_str());
				}
			} else if (!eq_click_consumed && !is_inherited && c_id >= 0 && c_id < static_cast<int>(rule.when.size())) {
				if (is_middle_clicked) {
					s_copied_rule_cell.type = CopiedRuleCell::Type::When;
					s_copied_rule_cell.when_val = is_center ? std::vector<MaterialID>{mat.id} : rule.when[c_id];
					s_copied_rule_cell.when_action = (c_id >= 0 && c_id < static_cast<int>(rule.when_actions.size()))
														 ? rule.when_actions[c_id]
														 : WhenCellAction{};
					s_copied_rule_cell.src_dx = xs.fixed_offset;
					s_copied_rule_cell.src_dy = ys.fixed_offset;
					s_copied_rule_cell.has_copied = true;
				} else if (is_right_clicked || (in_cell && ImGui::IsMouseDown(ImGuiMouseButton_Right))) {
					bool has_wa =
						(c_id < static_cast<int>(rule.when_actions.size()) && rule.when_actions[c_id].has_any_expr());
					if (!is_center) {
						if (!rule.when[c_id].empty() || has_wa) {
							UndoManager::push_snapshot("Clear When Cell");
							rule.when[c_id].clear();
							if (c_id < static_cast<int>(rule.when_actions.size())) {
								rule.when_actions[c_id] = WhenCellAction{};
							}
							rebuild_needed = true;
							unsaved_changes = true;
						}
					} else if (has_wa) {
						UndoManager::push_snapshot("Clear Center Conditions");
						rule.when_actions[c_id] = WhenCellAction{};
						rebuild_needed = true;
						unsaved_changes = true;
					}
				} else if (btn_clicked && io.KeyShift) {
					WhenCellAction shifted_action;
					bool has_copied_wa = false;
					if (s_copied_rule_cell.type == CopiedRuleCell::Type::When) {
						shifted_action = s_copied_rule_cell.when_action;
						has_copied_wa = shifted_action.has_any_expr();
					}
					if (!is_center) {
						if (s_copied_rule_cell.can_paste_as_when()) {
							auto target_when = s_copied_rule_cell.get_as_when();
							bool has_action_change = (s_copied_rule_cell.type == CopiedRuleCell::Type::When &&
													  (c_id >= static_cast<int>(rule.when_actions.size())
														   ? has_copied_wa
														   : rule.when_actions[c_id] != shifted_action));
							if (rule.when[c_id] != target_when || has_action_change) {
								UndoManager::push_snapshot("Paste When Cell");
								rule.when[c_id] = target_when;
								if (c_id >= static_cast<int>(rule.when_actions.size())) {
									rule.when_actions.resize(rule.total_cells());
								}
								if (s_copied_rule_cell.type == CopiedRuleCell::Type::When) {
									rule.when_actions[c_id] = shifted_action;
								}
								rebuild_needed = true;
								unsaved_changes = true;
							}
						}
					} else if (s_copied_rule_cell.type == CopiedRuleCell::Type::When && has_copied_wa) {
						UndoManager::push_snapshot("Paste Center Conditions");
						if (c_id >= static_cast<int>(rule.when_actions.size())) {
							rule.when_actions.resize(rule.total_cells());
						}
						rule.when_actions[c_id] = shifted_action;
						rebuild_needed = true;
						unsaved_changes = true;
					}
				} else if (btn_clicked && !io.KeyShift) {
					if (!is_center || UI::has_attributes) {
						ImGui::OpenPopup(popup_id.c_str());
					}
				}
			}

			if (s_pending_open_rule_id == r_id && s_pending_open_vcell_id == c_id && !s_pending_open_is_then) {
				ImGui::OpenPopup(popup_id.c_str());
				s_pending_open_rule_id = -1;
				s_pending_open_vcell_id = -1;
			}

			if (s_keep_eq_popup_open && s_active_eq_target == ActiveEqTarget::When && s_active_eq_cell_id == c_id &&
				s_active_eq_rule_id == r_id) {
				ImGui::OpenPopup(popup_id.c_str());
				s_keep_eq_popup_open = false;
			}

			ImGui::SetNextWindowSizeConstraints(ImVec2(std::round(280.0f * scale), 0.0f),
												ImVec2(std::round(440.0f * scale), std::round(660.0f * scale)));
			if (ImGui::BeginPopup(popup_id.c_str())) {
				if (ImGui::IsWindowAppearing()) {
					s_cell_picker_filter[0] = '\0';
					UIRuleEditor::reset_equation_state();
				}
				ImVec2 wpos = ImGui::GetWindowPos();
				ImVec2 wsz = ImGui::GetWindowSize();
				s_active_popup_rect = ImRect(wpos, ImVec2(wpos.x + wsz.x, wpos.y + wsz.y));

				if (is_gap) {
					if (xs.mode == CoordMode::NegGap) {
						render_dyn_side_formula_section("Left", 0, rule.dyn_left, rebuild_needed, unsaved_changes,
														deferred_remove_dyn_side, scale);
					} else if (xs.mode == CoordMode::PosGap) {
						render_dyn_side_formula_section("Right", 1, rule.dyn_right, rebuild_needed, unsaved_changes,
														deferred_remove_dyn_side, scale);
					}
					if (is_gap_mode(xs.mode) && is_gap_mode(ys.mode)) {
						ImGui::Separator();
					}
					if (ys.mode == CoordMode::NegGap) {
						render_dyn_side_formula_section("Top", 2, rule.dyn_top, rebuild_needed, unsaved_changes,
														deferred_remove_dyn_side, scale);
					} else if (ys.mode == CoordMode::PosGap) {
						render_dyn_side_formula_section("Bottom", 3, rule.dyn_bottom, rebuild_needed, unsaved_changes,
														deferred_remove_dyn_side, scale);
					}
					if (deferred_remove_dyn_side >= 0) {
						ImGui::CloseCurrentPopup();
					}

					ImGui::Separator();
					ImGui::TextUnformatted("In-Between Cells (Optional)");
					bool has_any_inbetween =
						!rule.when[c_id].empty() ||
						(c_id < static_cast<int>(rule.when_actions.size()) && rule.when_actions[c_id].has_any_expr());
					if (has_any_inbetween) {
						ImGui::SameLine();
						if (ImGui::SmallButton("Reset to Wildcard")) {
							UndoManager::push_snapshot("Clear In-Between When Cell");
							rule.when[c_id].clear();
							if (c_id < static_cast<int>(rule.when_actions.size())) {
								rule.when_actions[c_id] = WhenCellAction{};
							}
							rebuild_needed = true;
							unsaved_changes = true;
						}
					} else {
						ImGui::TextDisabled("Wildcard (in-between cells are not checked)");
					}
				}

				if (!is_center) {
					ImGui::SetNextItemWidth(-1.0f);
					ImGui::InputTextWithHint("##when_mat_filter", "Search materials...", s_cell_picker_filter,
											 sizeof(s_cell_picker_filter));

					float list_h = std::clamp(static_cast<float>(materials.size() + 1) * (24.0f * scale) + 8.0f,
											  84.0f * scale, is_gap ? 160.0f * scale : 210.0f * scale);
					ImGui::BeginChild("##when_mat_scroll", ImVec2(0.0f, list_h), ImGuiChildFlags_Borders);

					int match_count = 0;
					for (const auto& m : materials) {
						if (!filter_matches(m.name, s_cell_picker_filter))
							continue;
						++match_count;

						ImGui::PushID(static_cast<int>(m.id));
						bool contains_mat =
							std::find(rule.when[c_id].begin(), rule.when[c_id].end(), m.id) != rule.when[c_id].end();
						bool cb_val = contains_mat;
						if (ImGui::Checkbox("##cb", &cb_val)) {
							UndoManager::push_snapshot("Toggle When Material");
							if (cb_val) {
								if (!contains_mat)
									rule.when[c_id].emplace_back(m.id);
							} else {
								rule.when[c_id].erase(std::remove(rule.when[c_id].begin(), rule.when[c_id].end(), m.id),
													  rule.when[c_id].end());
							}
							s_copied_rule_cell.type = CopiedRuleCell::Type::When;
							s_copied_rule_cell.when_val = rule.when[c_id];
							s_copied_rule_cell.when_action = (c_id < static_cast<int>(rule.when_actions.size()))
																 ? rule.when_actions[c_id]
																 : WhenCellAction{};
							s_copied_rule_cell.src_dx = xs.fixed_offset;
							s_copied_rule_cell.src_dy = ys.fixed_offset;
							s_copied_rule_cell.has_copied = true;
							rebuild_needed = true;
							unsaved_changes = true;
						}
						if (ImGui::IsItemHovered()) {
							ImGui::SetTooltip("Toggle '%s' for multi-material match", m.name.c_str());
						}
						ImGui::SameLine(0.0f, spacing);

						ImVec4 m_col(static_cast<float>(m.color[0]) / 255.f, static_cast<float>(m.color[1]) / 255.f,
									 static_cast<float>(m.color[2]) / 255.f, 1.0f);
						if (UIWidgets::selectable_with_color(m.name.c_str(), m_col, contains_mat)) {
							UndoManager::push_snapshot("Select When Material");
							if (io.KeyCtrl) {
								if (contains_mat) {
									rule.when[c_id].erase(
										std::remove(rule.when[c_id].begin(), rule.when[c_id].end(), m.id),
										rule.when[c_id].end());
								} else {
									rule.when[c_id].emplace_back(m.id);
								}
							} else {
								rule.when[c_id] = {m.id};
								if (!is_gap) {
									ImGui::CloseCurrentPopup();
								}
							}
							s_copied_rule_cell.type = CopiedRuleCell::Type::When;
							s_copied_rule_cell.when_val = rule.when[c_id];
							s_copied_rule_cell.when_action = (c_id < static_cast<int>(rule.when_actions.size()))
																 ? rule.when_actions[c_id]
																 : WhenCellAction{};
							s_copied_rule_cell.src_dx = xs.fixed_offset;
							s_copied_rule_cell.src_dy = ys.fixed_offset;
							s_copied_rule_cell.has_copied = true;
							rebuild_needed = true;
							unsaved_changes = true;
						}
						if (ImGui::IsItemHovered()) {
							ImGui::SetTooltip("Click: Select only '%s'\nCtrl+Click or checkbox: Multi-select",
											  m.name.c_str());
						}
						ImGui::PopID();
					}
					if (match_count == 0) {
						ImGui::TextDisabled("No matching materials");
					}
					ImGui::EndChild();
				}

				if (c_id >= static_cast<int>(rule.when_actions.size())) {
					rule.when_actions.resize(rule.total_cells());
				}
				auto& cur_wa = rule.when_actions[c_id];

				if (UI::has_attributes) {
					const auto& meta = SetManager::get_current_metadata();
					ImGui::Separator();
					ImGui::TextUnformatted("Attribute Conditions:");
					if (is_gap) {
						ImGui::TextDisabled("Tip: Use 'self' or ~[dx,dy] relative to each in-between cell.");
					}
					for (size_t a_idx = 0; a_idx < meta.attributes.size(); ++a_idx) {
						render_attr_expr_row(ActiveEqTarget::When, r_id, c_id, a_idx, popup_id,
											 meta.attributes[a_idx].name, cur_wa.attr_exprs[a_idx],
											 "e.g. > 100, <= [0,0]", "Edit Attribute Condition", rebuild_needed,
											 unsaved_changes);
					}
				}
				ImVec2 end_wsz = ImGui::GetWindowSize();
				s_active_popup_rect = ImRect(wpos, ImVec2(wpos.x + end_wsz.x, wpos.y + end_wsz.y));
				ImGui::EndPopup();
			} else {
				if (s_active_eq_popup_id == popup_id && !eq_click_consumed && !s_keep_eq_popup_open) {
					UIRuleEditor::reset_equation_state();
				}
			}

			const WhenCellAction& cell_wa = (c_id >= 0 && c_id < static_cast<int>(rule.when_actions.size()))
												? rule.when_actions[c_id]
												: WhenCellAction{};
			bool has_when_attr_badge = cell_wa.has_any_expr() && UI::has_attributes;
			float bsz = std::min(cell_sz * 0.42f, 13.0f * scale);
			if (has_when_attr_badge) {
				draw_cell_corner_badge(dl, ImVec2(c_max.x - bsz - 1.0f, c_max.y - bsz - 1.0f), bsz,
									   style.Colors[ImGuiCol_ButtonActive], "c");
			}

			if (is_hovered && !(is_eq_picking && in_cell)) {
				dl->AddRect(c_min, c_max, ImGui::GetColorU32(ImGuiCol_Text), cell_rounding, 0, 1.5f);
				std::string tip;
				if (is_inherited) {
					std::string p_name = (mat.inherits_from != MATERIAL_NONE)
											 ? MaterialManager::get_material(mat.inherits_from).name
											 : "parent";
					tip = "[Inherited from " + p_name + "]\n";
				}
				if (is_gap) {
					tip += "In-Between Span";
					if (xs.mode == CoordMode::NegGap) {
						tip += fmt::format("\n  Left formula: {} (0..{})",
										   rule.dyn_left.expr.empty() ? "(unset)" : rule.dyn_left.expr, eff_l);
					} else if (xs.mode == CoordMode::PosGap) {
						tip += fmt::format("\n  Right formula: {} (0..{})",
										   rule.dyn_right.expr.empty() ? "(unset)" : rule.dyn_right.expr, eff_r);
					}
					if (ys.mode == CoordMode::NegGap) {
						tip += fmt::format("\n  Top formula: {} (0..{})",
										   rule.dyn_top.expr.empty() ? "(unset)" : rule.dyn_top.expr, eff_t);
					} else if (ys.mode == CoordMode::PosGap) {
						tip += fmt::format("\n  Bottom formula: {} (0..{})",
										   rule.dyn_bottom.expr.empty() ? "(unset)" : rule.dyn_bottom.expr, eff_b);
					}
					tip += "\nCheck: ";
				} else if (is_far) {
					tip += fmt::format("Dynamic Edge {}: ", format_slot_coord(xs, ys));
				}

				if (is_center) {
					tip += "Center cell: " + mat.name;
				} else {
					if (when_ids.empty()) {
						tip += is_gap ? "Any material (optional wildcard)" : "Any material";
					} else {
						for (size_t wi = 0; wi < when_ids.size(); ++wi) {
							if (wi > 0)
								tip += " OR ";
							tip += MaterialManager::get_material(when_ids[wi]).name;
						}
					}
				}
				if (has_when_attr_badge) {
					const auto& meta = SetManager::get_current_metadata();
					for (size_t a = 0; a < meta.attributes.size(); ++a) {
						if (!cell_wa.attr_exprs[a].empty()) {
							tip += fmt::format("\n• {} {}", meta.attributes[a].name, cell_wa.attr_exprs[a]);
						}
					}
				}
				if (is_gap && !is_inherited) {
					tip += "\nClick to edit formula & in-between checks";
				}
				ImGui::SetTooltip("%s", tip.c_str());
			}

			if (vcol < grid_cols - 1) {
				ImGui::SameLine();
			}
			ImGui::PopID();
		}
	}
	ImGui::PopStyleVar();
	ImGui::EndGroup();

	ImVec2 when_cells_end(when_cells_start.x + grid_px_w, when_cells_start.y + grid_px_h);
	if (rule.has_dynamic_expansion()) {
		draw_matrix_brackets(dl, when_cells_start, when_cells_end, bracket_pad, scale,
							 color_with_alpha(style.Colors[ImGuiCol_TextDisabled], 0.85f));
	}
	s_rule_when_rect[r_id] = ImRect(when_cells_start, when_cells_end);

	ImGui::SameLine(0.0f, ctrl_gap + bracket_pad + grid_h_pad);

	ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(0.0f, 0.0f));
	ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(ctrl_gap, ctrl_gap));
	ImGui::BeginGroup();
	if (side_v_pad > 0.0f)
		ImGui::Dummy(ImVec2(0.0f, side_v_pad));
	if (UIWidgets::button("+##right", tiny_sz)) {
		deferred_grid_op = DeferredGridOp::ExpandRight;
	}
	if (ImGui::IsItemHovered())
		ImGui::SetTooltip("Add fixed column to right");

	bool right_shrink_disabled = (rule.max_dx <= 0 || rule.fixed_width() <= 1);
	if (right_shrink_disabled)
		ImGui::BeginDisabled();
	if (UIWidgets::button("-##right", tiny_sz)) {
		deferred_grid_op = DeferredGridOp::ShrinkRight;
	}
	if (ImGui::IsItemHovered())
		ImGui::SetTooltip("Remove fixed column from right");
	if (right_shrink_disabled)
		ImGui::EndDisabled();

	std::string right_dyn_tip =
		rule.dyn_right.enabled
			? fmt::format("Dynamic Right expansion: {}\nClick to remove (or click any '...' cell to edit)",
						  rule.dyn_right.expr.empty() ? "(no formula)" : rule.dyn_right.expr)
			: "Enable formula-driven dynamic expansion on right side";
	if (render_dyn_toggle_btn("##dyn_right_btn", rule.dyn_right.enabled, false, tiny_sz, right_dyn_tip.c_str())) {
		deferred_grid_op = DeferredGridOp::ToggleDynRight;
	}
	ImGui::EndGroup();
	ImGui::PopStyleVar(2);

	ImGui::Dummy(ImVec2(top_btn_pad_x, 0.0f));
	ImGui::SameLine(0.0f, 0.0f);
	ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(0.0f, 0.0f));
	ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(ctrl_gap, ctrl_gap));
	if (UIWidgets::button("+##bot", tiny_sz)) {
		deferred_grid_op = DeferredGridOp::ExpandBottom;
	}
	if (ImGui::IsItemHovered())
		ImGui::SetTooltip("Add fixed row to bottom");
	ImGui::SameLine(0.0f, ctrl_gap);

	bool bot_shrink_disabled = (rule.max_dy <= 0 || rule.fixed_height() <= 1);
	if (bot_shrink_disabled)
		ImGui::BeginDisabled();
	if (UIWidgets::button("-##bot", tiny_sz)) {
		deferred_grid_op = DeferredGridOp::ShrinkBottom;
	}
	if (ImGui::IsItemHovered())
		ImGui::SetTooltip("Remove fixed row from bottom");
	if (bot_shrink_disabled)
		ImGui::EndDisabled();
	ImGui::SameLine(0.0f, ctrl_gap);

	std::string bot_dyn_tip =
		rule.dyn_bottom.enabled
			? fmt::format("Dynamic Bottom expansion: {}\nClick to remove (or click any vertical '...' cell to edit)",
						  rule.dyn_bottom.expr.empty() ? "(no formula)" : rule.dyn_bottom.expr)
			: "Enable formula-driven dynamic expansion on bottom side";
	if (render_dyn_toggle_btn("##dyn_bot_btn", rule.dyn_bottom.enabled, true, tiny_sz, bot_dyn_tip.c_str())) {
		deferred_grid_op = DeferredGridOp::ToggleDynBottom;
	}

	ImGui::PopStyleVar(2);
	ImGui::EndGroup();

	if (!use_stacked) {
		ImGui::SameLine(0.0f, spacing_x);
		ImGui::BeginGroup();
		float arrow_y_offset = ImGui::GetTextLineHeightWithSpacing() + (tiny_sz.y + ctrl_gap) +
							   std::max(0.0f, (row_band_h - ImGui::GetTextLineHeight()) * 0.5f);
		ImGui::Dummy(ImVec2(0.0f, arrow_y_offset));
		ImGui::TextDisabled("->");
		ImGui::EndGroup();

		ImGui::SameLine(0.0f, spacing_x);
	} else {
		ImGui::Spacing();
		float center_arrow_x = left_col_btn_w + bracket_pad + grid_h_pad + std::max(0.0f, (grid_px_w - arrow_w) * 0.5f);
		ImGui::Dummy(ImVec2(center_arrow_x, 0.0f));
		ImGui::SameLine(0.0f, 0.0f);
		ImGui::TextDisabled("v");
		ImGui::Spacing();
	}

	ImGui::BeginGroup();
	if (use_stacked) {
		ImGui::Dummy(ImVec2(left_col_btn_w + bracket_pad + grid_h_pad, 0.0f));
		ImGui::SameLine(0.0f, 0.0f);
		ImGui::TextUnformatted("Then");
	} else {
		if (bracket_pad > 0.0f) {
			ImGui::Dummy(ImVec2(bracket_pad, 0.0f));
			ImGui::SameLine(0.0f, 0.0f);
		}
		ImGui::TextUnformatted("Then");
		ImGui::Dummy(ImVec2(0.0f, tiny_sz.y + ctrl_gap + grid_v_pad));
	}

	float then_left_pad = use_stacked ? (left_col_btn_w + bracket_pad + grid_h_pad) : bracket_pad;
	if (then_left_pad > 0.0f) {
		ImGui::Dummy(ImVec2(then_left_pad, 0.0f));
		ImGui::SameLine(0.0f, 0.0f);
	}

	ImGui::BeginGroup();
	ImVec2 then_cells_start = ImGui::GetCursorScreenPos();
	ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(cell_gap, cell_gap));

	for (int vrow = 0; vrow < grid_rows; ++vrow) {
		VirtualSlot ys = rule.get_row_slot(vrow);
		for (int vcol = 0; vcol < grid_cols; ++vcol) {
			VirtualSlot xs = rule.get_col_slot(vcol);
			int c_id = rule.get_vcell_idx(vcol, vrow);
			bool is_gap = is_gap_mode(xs.mode) || is_gap_mode(ys.mode);
			bool is_far = !is_gap && (is_far_mode(xs.mode) || is_far_mode(ys.mode));
			bool is_center = (xs.mode == CoordMode::Fixed && xs.fixed_offset == 0 && ys.mode == CoordMode::Fixed &&
							  ys.fixed_offset == 0);

			ImGui::PushID(c_id + 10000);

			ImGui::InvisibleButton("##tc", ImVec2(cell_sz, cell_sz));
			bool is_hovered = ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled);
			bool btn_clicked = ImGui::IsItemClicked(ImGuiMouseButton_Left);
			bool is_right_clicked = ImGui::IsItemClicked(ImGuiMouseButton_Right);
			bool is_middle_clicked = ImGui::IsItemClicked(ImGuiMouseButton_Middle);
			ImVec2 c_min = ImGui::GetItemRectMin();
			ImVec2 c_max = ImGui::GetItemRectMax();
			bool in_cell = (io.MousePos.x >= c_min.x && io.MousePos.x < c_max.x && io.MousePos.y >= c_min.y &&
							io.MousePos.y < c_max.y);

			MaterialID then_id =
				(c_id >= 0 && c_id < static_cast<int>(rule.then.size())) ? rule.then[c_id] : MATERIAL_NONE;
			if (then_id != MATERIAL_NONE) {
				const auto& ref_mat = MaterialManager::get_material(then_id);
				dl->AddRectFilled(c_min, c_max, IM_COL32(ref_mat.color[0], ref_mat.color[1], ref_mat.color[2], 255),
								  cell_rounding);
				if (is_gap) {
					ImU32 dot_col =
						contrast_color_u32(float(ref_mat.color[0]) / 255.0f, float(ref_mat.color[1]) / 255.0f,
										   float(ref_mat.color[2]) / 255.0f, 0.92f);
					draw_ellipsis_dots(dl, c_min, c_max, get_gap_orient(xs.mode, ys.mode), dot_col);
					dl->AddRect(c_min, c_max, get_gap_border_col(xs.mode, ys.mode), cell_rounding, 0, 1.25f);
				} else if (is_far) {
					dl->AddRect(c_min, c_max, color_with_alpha(style.Colors[ImGuiCol_CheckMark], 0.65f), cell_rounding,
								0, 1.0f);
				}
			} else {
				if (is_center) {
					dl->AddRectFilled(c_min, c_max, IM_COL32(mat.color[0], mat.color[1], mat.color[2], 120),
									  cell_rounding);
					float cx = (c_min.x + c_max.x) * 0.5f;
					float cy = (c_min.y + c_max.y) * 0.5f;
					float half_w_line = cell_sz * 0.20f;
					dl->AddLine(ImVec2(cx - half_w_line, cy), ImVec2(cx + half_w_line, cy),
								color_with_alpha(style.Colors[ImGuiCol_Text], 0.7f), 1.5f);
				} else if (is_gap) {
					ImU32 bg_col = ImGui::GetColorU32(is_hovered ? ImGuiCol_HeaderHovered : ImGuiCol_Header);
					dl->AddRectFilled(c_min, c_max, bg_col, cell_rounding);
					draw_ellipsis_dots(dl, c_min, c_max, get_gap_orient(xs.mode, ys.mode),
									   ImGui::GetColorU32(ImGuiCol_Text));
					dl->AddRect(c_min, c_max, get_gap_border_col(xs.mode, ys.mode), cell_rounding, 0, 1.0f);
				} else {
					dl->AddRectFilled(c_min, c_max, ImGui::GetColorU32(ImGuiCol_FrameBg), cell_rounding);
					float cx = (c_min.x + c_max.x) * 0.5f;
					float cy = (c_min.y + c_max.y) * 0.5f;
					float half_w_line = cell_sz * 0.20f;
					dl->AddLine(ImVec2(cx - half_w_line, cy), ImVec2(cx + half_w_line, cy),
								color_with_alpha(style.Colors[ImGuiCol_TextDisabled], 0.8f), 1.5f);
					dl->AddRect(c_min, c_max,
								is_far ? color_with_alpha(style.Colors[ImGuiCol_CheckMark], 0.55f)
									   : color_with_alpha(style.Colors[ImGuiCol_Border], 0.65f),
								cell_rounding, 0, 1.0f);
				}
			}

			if (is_center) {
				float cx = (c_min.x + c_max.x) * 0.5f;
				float cy = (c_min.y + c_max.y) * 0.5f;
				ImU32 pip_col =
					(then_id == MATERIAL_NONE)
						? ImGui::GetColorU32(ImGuiCol_PlotHistogram)
						: contrast_color_u32(float(MaterialManager::get_material(then_id).color[0]) / 255.0f,
											 float(MaterialManager::get_material(then_id).color[1]) / 255.0f,
											 float(MaterialManager::get_material(then_id).color[2]) / 255.0f, 0.85f);
				dl->AddCircleFilled(ImVec2(cx, cy), std::max(1.3f, cell_sz * 0.12f), pip_col);
			}

			const std::string popup_id = "select_material_then_" + std::to_string(r_id) + "_" + std::to_string(c_id);

			bool is_eq_picking_then =
				(UI::has_attributes && s_active_eq_popup_imgui_id != 0 && s_active_eq_rule_id == r_id &&
				 s_active_eq_cell_id >= 0 && s_active_eq_target != ActiveEqTarget::None && s_active_eq_attr_idx >= 0 &&
				 !s_active_popup_rect.Contains(io.MousePos));

			if (is_eq_picking_then && in_cell) {
				if (is_gap) {
					dl->AddRect(c_min, c_max, ImGui::GetColorU32(ImGuiCol_PlotHistogram), cell_rounding, 0, 1.5f);
					ImGui::SetTooltip(
						"In-between span covers multiple cells.\nUse 'self' or ~[dx,dy] inside span equations.");
				} else {
					dl->AddRect(c_min, c_max, ImGui::GetColorU32(ImGuiCol_CheckMark), cell_rounding, 0, 2.0f);
					std::string c_lbl = format_slot_coord(xs, ys);
					ImGui::SetTooltip("Click to add %s to equation", c_lbl.c_str());
				}
			} else if (!eq_click_consumed && !is_inherited && c_id >= 0 && c_id < static_cast<int>(rule.then.size())) {
				if (is_middle_clicked) {
					s_copied_rule_cell.type = CopiedRuleCell::Type::Then;
					s_copied_rule_cell.then_val = rule.then[c_id];
					s_copied_rule_cell.then_action = (c_id >= 0 && c_id < static_cast<int>(rule.then_actions.size()))
														 ? rule.then_actions[c_id]
														 : ThenCellAction{};
					s_copied_rule_cell.src_dx = xs.fixed_offset;
					s_copied_rule_cell.src_dy = ys.fixed_offset;
					s_copied_rule_cell.has_copied = true;
				} else if (is_right_clicked || (in_cell && ImGui::IsMouseDown(ImGuiMouseButton_Right))) {
					bool has_custom_then = (rule.then[c_id] != MATERIAL_NONE);
					if (c_id < static_cast<int>(rule.then_actions.size()) && rule.then_actions[c_id].has_any_expr()) {
						has_custom_then = true;
					}
					if (has_custom_then) {
						UndoManager::push_snapshot("Reset Then Cell");
						rule.then[c_id] = MATERIAL_NONE;
						if (c_id < static_cast<int>(rule.then_actions.size())) {
							rule.then_actions[c_id] = ThenCellAction{};
						}
						rebuild_needed = true;
						unsaved_changes = true;
					}
				} else if (btn_clicked && io.KeyShift) {
					if (s_copied_rule_cell.can_paste_as_then()) {
						MaterialID target_then = s_copied_rule_cell.get_as_then();
						ThenCellAction shifted_action;
						if (s_copied_rule_cell.type == CopiedRuleCell::Type::Then) {
							shifted_action = s_copied_rule_cell.then_action;
						}
						bool has_action_change = (s_copied_rule_cell.type == CopiedRuleCell::Type::Then &&
												  (c_id >= static_cast<int>(rule.then_actions.size())
													   ? shifted_action.has_any_expr()
													   : rule.then_actions[c_id] != shifted_action));

						if (rule.then[c_id] != target_then || has_action_change) {
							UndoManager::push_snapshot("Paste Then Cell");
							rule.then[c_id] = target_then;
							if (c_id >= static_cast<int>(rule.then_actions.size())) {
								rule.then_actions.resize(rule.total_cells());
							}
							if (s_copied_rule_cell.type == CopiedRuleCell::Type::Then) {
								rule.then_actions[c_id] = shifted_action;
							}
							rebuild_needed = true;
							unsaved_changes = true;
						}
					}
				} else if (btn_clicked && !io.KeyShift) {
					ImGui::OpenPopup(popup_id.c_str());
				}
			}

			if (s_pending_open_rule_id == r_id && s_pending_open_vcell_id == c_id && s_pending_open_is_then) {
				ImGui::OpenPopup(popup_id.c_str());
				s_pending_open_rule_id = -1;
				s_pending_open_vcell_id = -1;
			}

			if (s_keep_eq_popup_open && s_active_eq_target == ActiveEqTarget::Then && s_active_eq_cell_id == c_id &&
				s_active_eq_rule_id == r_id) {
				ImGui::OpenPopup(popup_id.c_str());
				s_keep_eq_popup_open = false;
			}

			ImGui::SetNextWindowSizeConstraints(ImVec2(std::round(280.0f * scale), 0.0f),
												ImVec2(std::round(440.0f * scale), std::round(660.0f * scale)));
			if (ImGui::BeginPopup(popup_id.c_str())) {
				if (ImGui::IsWindowAppearing()) {
					s_cell_picker_filter[0] = '\0';
					UIRuleEditor::reset_equation_state();
				}
				ImVec2 wpos = ImGui::GetWindowPos();
				ImVec2 wsz = ImGui::GetWindowSize();
				s_active_popup_rect = ImRect(wpos, ImVec2(wpos.x + wsz.x, wpos.y + wsz.y));

				if (is_gap) {
					if (xs.mode == CoordMode::NegGap) {
						render_dyn_side_formula_section("Left", 0, rule.dyn_left, rebuild_needed, unsaved_changes,
														deferred_remove_dyn_side, scale);
					} else if (xs.mode == CoordMode::PosGap) {
						render_dyn_side_formula_section("Right", 1, rule.dyn_right, rebuild_needed, unsaved_changes,
														deferred_remove_dyn_side, scale);
					}
					if (is_gap_mode(xs.mode) && is_gap_mode(ys.mode)) {
						ImGui::Separator();
					}
					if (ys.mode == CoordMode::NegGap) {
						render_dyn_side_formula_section("Top", 2, rule.dyn_top, rebuild_needed, unsaved_changes,
														deferred_remove_dyn_side, scale);
					} else if (ys.mode == CoordMode::PosGap) {
						render_dyn_side_formula_section("Bottom", 3, rule.dyn_bottom, rebuild_needed, unsaved_changes,
														deferred_remove_dyn_side, scale);
					}
					if (deferred_remove_dyn_side >= 0) {
						ImGui::CloseCurrentPopup();
					}

					ImGui::Separator();
					ImGui::TextUnformatted("In-Between Cells (Optional)");
					bool has_any_then_inbetween =
						then_id != MATERIAL_NONE ||
						(c_id < static_cast<int>(rule.then_actions.size()) && rule.then_actions[c_id].has_any_expr());
					if (has_any_then_inbetween) {
						ImGui::SameLine();
						if (ImGui::SmallButton("Reset to Unchanged")) {
							UndoManager::push_snapshot("Reset In-Between Then Cell");
							rule.then[c_id] = MATERIAL_NONE;
							if (c_id < static_cast<int>(rule.then_actions.size())) {
								rule.then_actions[c_id] = ThenCellAction{};
							}
							then_id = MATERIAL_NONE;
							rebuild_needed = true;
							unsaved_changes = true;
						}
					} else {
						ImGui::TextDisabled("Unchanged (in-between cells are not modified)");
					}
				}

				ImGui::SetNextItemWidth(-1.0f);
				ImGui::InputTextWithHint("##then_mat_filter", "Search materials...", s_cell_picker_filter,
										 sizeof(s_cell_picker_filter));

				float list_h = std::clamp(static_cast<float>(materials.size() + 1) * (24.0f * scale) + 8.0f,
										  84.0f * scale, is_gap ? 160.0f * scale : 210.0f * scale);
				ImGui::BeginChild("##then_mat_scroll", ImVec2(0.0f, list_h), ImGuiChildFlags_Borders);

				int match_count = 0;
				if (filter_matches("Unchanged", s_cell_picker_filter)) {
					++match_count;
					ImVec4 neutral_col = style.Colors[ImGuiCol_FrameBg];
					if (UIWidgets::selectable_with_color("Unchanged", neutral_col, then_id == MATERIAL_NONE)) {
						UndoManager::push_snapshot("Set Then Unchanged");
						rule.then[c_id] = MATERIAL_NONE;
						s_copied_rule_cell.type = CopiedRuleCell::Type::Then;
						s_copied_rule_cell.then_val = MATERIAL_NONE;
						s_copied_rule_cell.then_action = (c_id < static_cast<int>(rule.then_actions.size()))
															 ? rule.then_actions[c_id]
															 : ThenCellAction{};
						s_copied_rule_cell.src_dx = xs.fixed_offset;
						s_copied_rule_cell.src_dy = ys.fixed_offset;
						s_copied_rule_cell.has_copied = true;
						rebuild_needed = true;
						unsaved_changes = true;
						if (!is_gap) {
							ImGui::CloseCurrentPopup();
						}
					}
				}

				for (const auto& m : materials) {
					if (!filter_matches(m.name, s_cell_picker_filter))
						continue;
					++match_count;

					ImGui::PushID(static_cast<int>(m.id));
					ImVec4 m_col(static_cast<float>(m.color[0]) / 255.f, static_cast<float>(m.color[1]) / 255.f,
								 static_cast<float>(m.color[2]) / 255.f, 1.0f);
					if (UIWidgets::selectable_with_color(m.name.c_str(), m_col, then_id == m.id)) {
						UndoManager::push_snapshot("Select Then Material");
						rule.then[c_id] = m.id;
						s_copied_rule_cell.type = CopiedRuleCell::Type::Then;
						s_copied_rule_cell.then_val = m.id;
						s_copied_rule_cell.then_action = (c_id < static_cast<int>(rule.then_actions.size()))
															 ? rule.then_actions[c_id]
															 : ThenCellAction{};
						s_copied_rule_cell.src_dx = xs.fixed_offset;
						s_copied_rule_cell.src_dy = ys.fixed_offset;
						s_copied_rule_cell.has_copied = true;
						rebuild_needed = true;
						unsaved_changes = true;
						if (!is_gap) {
							ImGui::CloseCurrentPopup();
						}
					}
					if (ImGui::IsItemHovered()) {
						ImGui::SetTooltip("Change cell to '%s'", m.name.c_str());
					}
					ImGui::PopID();
				}

				if (match_count == 0) {
					ImGui::TextDisabled("No matching materials");
				}
				ImGui::EndChild();

				if (c_id >= static_cast<int>(rule.then_actions.size())) {
					rule.then_actions.resize(rule.total_cells());
				}
				auto& cur_ta = rule.then_actions[c_id];

				ImGui::Separator();
				if (UIWidgets::custom_checkbox(
						"Update Cell##_then_cell_upd", &cur_ta.updated, IconID::Update,
						"Controls whether this cell is marked updated when this rule applies.\nDefault is ON.")) {
					UndoManager::push_snapshot("Toggle Then Cell Updated");
					rebuild_needed = true;
					unsaved_changes = true;
				}

				if (UI::has_attributes) {
					const auto& meta = SetManager::get_current_metadata();
					ImGui::Separator();
					ImGui::TextUnformatted("Attribute Functions:");
					if (is_gap) {
						ImGui::TextDisabled("Tip: Use 'self' or ~[dx,dy] relative to each in-between cell.");
					}
					for (size_t a_idx = 0; a_idx < meta.attributes.size(); ++a_idx) {
						render_attr_expr_row(ActiveEqTarget::Then, r_id, c_id, a_idx, popup_id,
											 meta.attributes[a_idx].name, cur_ta.attr_exprs[a_idx],
											 "Click cells or enter formula", "Edit Attribute Function", rebuild_needed,
											 unsaved_changes);
					}
				}

				ImVec2 end_wsz = ImGui::GetWindowSize();
				s_active_popup_rect = ImRect(wpos, ImVec2(wpos.x + end_wsz.x, wpos.y + end_wsz.y));
				ImGui::EndPopup();
			} else {
				if (s_active_eq_popup_id == popup_id && !eq_click_consumed && !s_keep_eq_popup_open) {
					UIRuleEditor::reset_equation_state();
				}
			}

			const ThenCellAction& cell_ta = (c_id >= 0 && c_id < static_cast<int>(rule.then_actions.size()))
												? rule.then_actions[c_id]
												: ThenCellAction{};
			bool has_attr_badge = cell_ta.has_any_expr() && UI::has_attributes;

			float bsz_then = std::min(cell_sz * 0.42f, 13.0f * scale);
			if (has_attr_badge) {
				draw_cell_corner_badge(dl, ImVec2(c_max.x - bsz_then - 1.0f, c_max.y - bsz_then - 1.0f), bsz_then,
									   style.Colors[ImGuiCol_CheckMark], "f");
			}

			if (!cell_ta.updated && (is_center || then_id != MATERIAL_NONE || has_attr_badge)) {
				draw_cell_corner_badge(dl, ImVec2(c_min.x + 1.0f, c_min.y + 1.0f), bsz_then,
									   style.Colors[ImGuiCol_PlotHistogram], "~");
			}

			if (is_hovered && !(is_eq_picking_then && in_cell)) {
				dl->AddRect(c_min, c_max, ImGui::GetColorU32(ImGuiCol_Text), cell_rounding, 0, 1.5f);
				std::string tip;
				if (is_inherited) {
					std::string p_name = (mat.inherits_from != MATERIAL_NONE)
											 ? MaterialManager::get_material(mat.inherits_from).name
											 : "parent";
					tip = "[Inherited from " + p_name + "]\n";
				}
				if (is_gap) {
					tip += "In-Between Span";
					if (xs.mode == CoordMode::NegGap) {
						tip += fmt::format("\n  Left formula: {} (0..{})",
										   rule.dyn_left.expr.empty() ? "(unset)" : rule.dyn_left.expr, eff_l);
					} else if (xs.mode == CoordMode::PosGap) {
						tip += fmt::format("\n  Right formula: {} (0..{})",
										   rule.dyn_right.expr.empty() ? "(unset)" : rule.dyn_right.expr, eff_r);
					}
					if (ys.mode == CoordMode::NegGap) {
						tip += fmt::format("\n  Top formula: {} (0..{})",
										   rule.dyn_top.expr.empty() ? "(unset)" : rule.dyn_top.expr, eff_t);
					} else if (ys.mode == CoordMode::PosGap) {
						tip += fmt::format("\n  Bottom formula: {} (0..{})",
										   rule.dyn_bottom.expr.empty() ? "(unset)" : rule.dyn_bottom.expr, eff_b);
					}
					tip += "\nResult: ";
				} else if (is_far) {
					tip += fmt::format("Dynamic Edge {}: ", format_slot_coord(xs, ys));
				}

				tip += (then_id == MATERIAL_NONE) ? (is_gap ? "Unchanged (optional)" : "Unchanged")
												  : MaterialManager::get_material(then_id).name;
				if (has_attr_badge && UI::has_attributes) {
					const auto& meta = SetManager::get_current_metadata();
					for (size_t a = 0; a < meta.attributes.size(); ++a) {
						if (!cell_ta.attr_exprs[a].empty()) {
							tip += fmt::format("\n• {} = {}", meta.attributes[a].name, cell_ta.attr_exprs[a]);
						}
					}
				}
				if (is_gap && !is_inherited) {
					tip += "\nClick to edit formula & in-between actions";
				}
				ImGui::SetTooltip("%s", tip.c_str());
			}

			if (vcol < grid_cols - 1) {
				ImGui::SameLine();
			}
			ImGui::PopID();
		}
	}
	ImGui::PopStyleVar();
	ImGui::EndGroup();

	ImVec2 then_cells_end(then_cells_start.x + grid_px_w, then_cells_start.y + grid_px_h);
	if (rule.has_dynamic_expansion()) {
		draw_matrix_brackets(dl, then_cells_start, then_cells_end, bracket_pad, scale,
							 color_with_alpha(style.Colors[ImGuiCol_TextDisabled], 0.85f));
	}
	s_rule_then_rect[r_id] = ImRect(then_cells_start, then_cells_end);

	ImGui::EndGroup();

	if (opened_hscroll) {
		ImGui::EndChild();
	}

	if (!is_inherited) {
		switch (deferred_grid_op) {
			case DeferredGridOp::ExpandTop:
				try_expand(ExpandSide::Top);
				break;
			case DeferredGridOp::ExpandBottom:
				try_expand(ExpandSide::Bottom);
				break;
			case DeferredGridOp::ExpandLeft:
				try_expand(ExpandSide::Left);
				break;
			case DeferredGridOp::ExpandRight:
				try_expand(ExpandSide::Right);
				break;
			case DeferredGridOp::ShrinkTop:
				do_shrink(ExpandSide::Top);
				break;
			case DeferredGridOp::ShrinkBottom:
				do_shrink(ExpandSide::Bottom);
				break;
			case DeferredGridOp::ShrinkLeft:
				do_shrink(ExpandSide::Left);
				break;
			case DeferredGridOp::ShrinkRight:
				do_shrink(ExpandSide::Right);
				break;
			case DeferredGridOp::ToggleDynTop:
				toggle_dyn_side(ExpandSide::Top, !rule.dyn_top.enabled, true);
				break;
			case DeferredGridOp::ToggleDynBottom:
				toggle_dyn_side(ExpandSide::Bottom, !rule.dyn_bottom.enabled, true);
				break;
			case DeferredGridOp::ToggleDynLeft:
				toggle_dyn_side(ExpandSide::Left, !rule.dyn_left.enabled, true);
				break;
			case DeferredGridOp::ToggleDynRight:
				toggle_dyn_side(ExpandSide::Right, !rule.dyn_right.enabled, true);
				break;
			case DeferredGridOp::None:
				break;
		}
	}

	if (deferred_remove_dyn_side >= 0 && !is_inherited) {
		if (deferred_remove_dyn_side == 0)
			toggle_dyn_side(ExpandSide::Left, false, false);
		else if (deferred_remove_dyn_side == 1)
			toggle_dyn_side(ExpandSide::Right, false, false);
		else if (deferred_remove_dyn_side == 2)
			toggle_dyn_side(ExpandSide::Top, false, false);
		else if (deferred_remove_dyn_side == 3)
			toggle_dyn_side(ExpandSide::Bottom, false, false);
	}

	if (is_inherited) {
		ImGui::EndDisabled();
	}

	if (!is_inherited) {
		RuleEntry* dst_entry = resolve_entry(mat, ctx.path);
		if (dst_entry && !dst_entry->is_group) {
			dst_entry->rule = rule;
		}
	}

	ImGui::EndChild();

	if (!in_group || !is_inherited) {
		const ImVec2 card_min = ImGui::GetItemRectMin();
		const ImVec2 card_max = ImGui::GetItemRectMax();

		ImGuiIO& io = ImGui::GetIO();
		ImGuiContext& g = *GImGui;
		ImGuiWindow* cur_win = ImGui::GetCurrentWindow();
		if (can_reorder && !g.DragDropActive && !ImGui::IsPopupOpen(nullptr, ImGuiPopupFlags_AnyPopupId) &&
			io.MouseDown[0] && ImGui::IsMouseDragging(ImGuiMouseButton_Left, 6.0f)) {
			if (io.MouseClickedPos[0].x >= card_min.x && io.MouseClickedPos[0].x <= card_max.x &&
				io.MouseClickedPos[0].y >= card_min.y && io.MouseClickedPos[0].y <= card_max.y) {
				if (g.ActiveId == 0 || g.ActiveId == cur_win->MoveId ||
					(g.ActiveIdWindow && g.ActiveIdWindow->ParentWindow == cur_win &&
					 g.ActiveId == g.ActiveIdWindow->MoveId)) {
					if (ImGui::BeginDragDropSource(ImGuiDragDropFlags_SourceExtern)) {
						DndRulePayload payload = ctx.path;
						payload.is_group = false;
						ImGui::SetDragDropPayload(UIRuleEditor::DND_PAYLOAD_TYPE, &payload, sizeof(DndRulePayload));
						draw_inline_icon(IconID::ArrowInOut);
						ImGui::Text("Moving Rule #%d", ctx.order_idx + 1);
						ImGui::EndDragDropSource();
					}
				}
			}
		}
		if (can_reorder && !g.DragDropActive && !ImGui::IsPopupOpen(nullptr, ImGuiPopupFlags_AnyPopupId) &&
			(g.HoveredId == 0 || g.HoveredId == cur_win->MoveId ||
			 (g.HoveredWindow && g.HoveredWindow->ParentWindow == cur_win && g.HoveredId == g.HoveredWindow->MoveId))) {
			if (io.MousePos.x >= card_min.x && io.MousePos.x <= card_max.x && io.MousePos.y >= card_min.y &&
				io.MousePos.y <= card_max.y) {
				ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeAll);
			}
		}

		if (ImGui::BeginDragDropTarget()) {
			const ImGuiPayload* raw_payload =
				ImGui::AcceptDragDropPayload(UIRuleEditor::DND_PAYLOAD_TYPE, ImGuiDragDropFlags_AcceptBeforeDelivery);
			if (raw_payload && raw_payload->DataSize == sizeof(DndRulePayload)) {
				const auto* p = static_cast<const DndRulePayload*>(raw_payload->Data);
				if (can_drop_rule_node(mat, *p, ctx.path, false)) {
					const float mid_y = (card_min.y + card_max.y) * 0.5f;
					const bool insert_before = ImGui::GetIO().MousePos.y < mid_y;
					draw_dnd_insertion_line(card_min, card_max, insert_before);

					if (raw_payload->IsDelivery()) {
						if (move_rule_node(mat, *p, ctx.path, insert_before, false)) {
							rebuild_needed = true;
							unsaved_changes = true;
							ImGui::EndDragDropTarget();
							ImGui::PopID();
							return true;
						}
					}
				}
			}
			ImGui::EndDragDropTarget();
		}
	}

	ImGui::PopID();

	if (deferred_card_action != RuleCardAction::None) {
		switch (deferred_card_action) {
			case RuleCardAction::Duplicate:
				UndoManager::push_snapshot("Duplicate Rule");
				if (in_group && !is_inherited) {
					if (auto* vec = resolve_parent_entries(mat, ctx.path)) {
						int sub_idx = ctx.path.sub_indices[ctx.path.depth - 1];
						int ins_pos = std::clamp(sub_idx + 1, 0, static_cast<int>(vec->size()));
						vec->insert(vec->begin() + ins_pos, RuleEntry::make_rule(rule));
					}
				} else {
					mat.rule_entries.emplace_back(RuleEntry::make_rule(rule));
					RuleReference new_ref{false, mat.rule_entries.size() - 1};
					int ins_pos = std::clamp(ctx.path.top_order_idx + 1, 0, static_cast<int>(mat.rule_order.size()));
					mat.rule_order.insert(mat.rule_order.begin() + ins_pos, new_ref);
				}
				rebuild_needed = true;
				unsaved_changes = true;
				return true;
			case RuleCardAction::Delete:
				UndoManager::push_snapshot("Delete Rule");
				if (in_group && !is_inherited) {
					if (auto* vec = resolve_parent_entries(mat, ctx.path)) {
						int sub_idx = ctx.path.sub_indices[ctx.path.depth - 1];
						if (sub_idx >= 0 && sub_idx < static_cast<int>(vec->size())) {
							vec->erase(vec->begin() + sub_idx);
						}
					}
				} else if (!in_group) {
					if (!is_inherited) {
						remove_custom_entry(mat, ctx.path.top_entry_idx, ctx.path.top_order_idx);
					} else if (ctx.path.top_order_idx >= 0 &&
							   ctx.path.top_order_idx < static_cast<int>(mat.rule_order.size())) {
						mat.rule_order.erase(mat.rule_order.begin() + ctx.path.top_order_idx);
					}
				}
				rebuild_needed = true;
				unsaved_changes = true;
				return true;
			case RuleCardAction::WrapInGroup:
				if (!is_inherited && ctx.path.depth < MAX_GROUP_NESTING_DEPTH) {
					if (RuleEntry* target = resolve_entry(mat, ctx.path)) {
						UndoManager::push_snapshot("Wrap Rule in Random Group");
						RuleGroupDefinition g;
						g.name = "Rule Group";
						g.order = RuleGroupOrder::Random;
						g.entries.emplace_back(RuleEntry::make_rule(rule));
						*target = RuleEntry::make_group(g);
						rebuild_needed = true;
						unsaved_changes = true;
						return true;
					}
				}
				break;
			case RuleCardAction::MoveOutOfGroup:
				if (in_group && !is_inherited) {
					if (auto* vec = resolve_parent_entries(mat, ctx.path)) {
						int sub_idx = ctx.path.sub_indices[ctx.path.depth - 1];
						if (sub_idx >= 0 && sub_idx < static_cast<int>(vec->size())) {
							UndoManager::push_snapshot("Move Rule Out of Group");
							RuleEntry moved = std::move((*vec)[sub_idx]);
							vec->erase(vec->begin() + sub_idx);
							if (ctx.path.depth == 1) {
								mat.rule_entries.emplace_back(std::move(moved));
								RuleReference new_ref{false, mat.rule_entries.size() - 1};
								int ins_pos =
									std::clamp(ctx.path.top_order_idx + 1, 0, static_cast<int>(mat.rule_order.size()));
								mat.rule_order.insert(mat.rule_order.begin() + ins_pos, new_ref);
							} else {
								RuleNodePath parent_path = ctx.path;
								parent_path.depth--;
								if (auto* grand_vec = resolve_parent_entries(mat, parent_path)) {
									int p_sub = parent_path.sub_indices[parent_path.depth - 1];
									int ins_pos = std::clamp(p_sub + 1, 0, static_cast<int>(grand_vec->size()));
									grand_vec->insert(grand_vec->begin() + ins_pos, std::move(moved));
								}
							}
							rebuild_needed = true;
							unsaved_changes = true;
							return true;
						}
					}
				}
				break;
			case RuleCardAction::None:
				break;
		}
	}

	return false;
}

static int s_grp_name_active_id = -1;

static bool render_group_card(const RuleNodePath& path, int grp_uid, RuleGroupDefinition& group,
							  MaterialDefinition& mat, std::vector<MaterialDefinition>& materials, bool& rebuild_needed,
							  bool& unsaved_changes, float btn_size) {
	const auto& style = ImGui::GetStyle();
	const float scale = std::clamp(ImGui::GetFontSize() / 16.0f, 0.75f, 2.0f);
	const float spacing = UITheme::get_spacing();
	const float hdr_btn = std::round(std::clamp(btn_size * 0.85f, 20.0f, 34.0f));
	const float hdr_gap = std::max(3.0f, std::round(spacing * 0.75f));
	const bool is_inherited = path.is_inherited;
	const bool in_parent_group = (path.depth > 0);
	const bool can_reorder = !in_parent_group || !is_inherited;
	const bool can_delete = !in_parent_group || !is_inherited;
	const bool can_nest = !is_inherited && (path.depth + 1 < MAX_GROUP_NESTING_DEPTH);

	enum class GroupCardAction { None = 0, AddRule, AddSubGroup, Duplicate, Ungroup, MoveOutOfGroup, Delete };
	GroupCardAction deferred_grp_action = GroupCardAction::None;

	bool& collapsed_ref = is_inherited ? s_inherited_group_collapsed[grp_uid] : group.collapsed;

	ImGui::PushID(grp_uid);
	ImVec4 grp_bg = style.Colors[ImGuiCol_ChildBg];
	const ImVec4& hdr_col = style.Colors[ImGuiCol_Header];
	float tint = std::clamp(0.10f + 0.04f * static_cast<float>(path.depth), 0.10f, 0.28f);
	grp_bg.x = grp_bg.x * (1.0f - tint) + hdr_col.x * tint;
	grp_bg.y = grp_bg.y * (1.0f - tint) + hdr_col.y * tint;
	grp_bg.z = grp_bg.z * (1.0f - tint) + hdr_col.z * tint;

	ImGui::PushStyleColor(ImGuiCol_ChildBg, grp_bg);
	ImGui::PushStyleVar(ImGuiStyleVar_ChildRounding, style.ChildRounding);
	ImGui::BeginChild(("RuleGroupCard_" + std::to_string(grp_uid)).c_str(), ImVec2(0, 0),
					  ImGuiChildFlags_Borders | ImGuiChildFlags_AutoResizeY);
	ImGui::PopStyleVar();
	ImGui::PopStyleColor();

	auto attach_grp_drag_source = [&]() {
		if (can_reorder && ImGui::BeginDragDropSource(ImGuiDragDropFlags_SourceAllowNullID)) {
			DndRulePayload payload = path;
			payload.is_group = true;
			ImGui::SetDragDropPayload(UIRuleEditor::DND_PAYLOAD_TYPE, &payload, sizeof(DndRulePayload));
			draw_inline_icon(IconID::Branch);
			ImGui::Text("Moving Group: %s", group.name.empty() ? "Rule Group" : group.name.c_str());
			ImGui::EndDragDropSource();
		}
	};

	const float content_max_x = ImGui::GetWindowContentRegionMax().x;
	const float right_btns = (is_inherited ? 0.0f : (can_nest ? 2.0f : 1.0f)) + (can_delete ? 2.0f : 1.0f);
	const float right_cluster_w = hdr_btn * right_btns + hdr_gap * std::max(0.0f, right_btns - 1.0f);
	const float right_cluster_x = content_max_x - right_cluster_w;
	const float win_left_x = ImGui::GetWindowPos().x - ImGui::GetScrollX();

	if (ImGui::ArrowButtonEx("##GrpCollapse", collapsed_ref ? ImGuiDir_Right : ImGuiDir_Down, ImVec2(hdr_btn, hdr_btn),
							 0)) {
		collapsed_ref = !collapsed_ref;
	}
	if (ImGui::IsItemHovered()) {
		ImGui::SetTooltip(collapsed_ref ? "Expand rule group" : "Collapse rule group");
	}

	ImGui::SameLine(0.0f, hdr_gap);
	if (is_inherited)
		ImGui::BeginDisabled(true);
	if (UIWidgets::custom_checkbox("##enable_grp", &group.enabled, group.enabled ? IconID::Accept : IconID::Pause,
								   "Enable or disable this entire rule group.", ImVec2(hdr_btn, hdr_btn))) {
		UndoManager::push_snapshot("Toggle Rule Group");
		rebuild_needed = true;
		unsaved_changes = true;
	}
	if (is_inherited)
		ImGui::EndDisabled();

	ImGui::SameLine(0.0f, hdr_gap);
	if (!can_reorder)
		ImGui::BeginDisabled(true);
	UIWidgets::button_with_icon("##GrpDrag", IconManager::get(IconID::ArrowInOut), ImVec2(hdr_btn, hdr_btn));
	if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
		ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeAll);
		ImGui::SetTooltip("Drag header to reorder group (or drop inside another group)");
	}
	attach_grp_drag_source();
	if (!can_reorder)
		ImGui::EndDisabled();

	const std::string grp_opt_popup = "grp_options_" + std::to_string(grp_uid);
	const bool is_random = (group.order == RuleGroupOrder::Random);

	ImGui::SameLine(0.0f, hdr_gap);
	ImGui::AlignTextToFramePadding();
	std::string title_txt =
		fmt::format("{} ({})", group.name.empty() ? "Rule Group" : group.name, group.entries.size());
	ImGui::TextUnformatted(title_txt.c_str());

	const float pills_limit_x = win_left_x + right_cluster_x - hdr_gap;
	const char* order_lbl = is_random ? "Random" : "Sequential";
	float ord_w = ImGui::CalcTextSize(order_lbl).x + style.FramePadding.x * 2.0f;
	if (ImGui::GetItemRectMax().x + hdr_gap + ord_w < pills_limit_x) {
		ImGui::SameLine(0.0f, hdr_gap);
		ImVec4 ord_bg = is_random ? vec4_with_alpha(style.Colors[ImGuiCol_CheckMark], 0.35f)
								  : vec4_with_alpha(style.Colors[ImGuiCol_Header], 0.85f);
		if (is_inherited)
			ImGui::BeginDisabled(true);
		ImGui::PushStyleColor(ImGuiCol_Button, ord_bg);
		ImGui::PushStyleColor(ImGuiCol_ButtonHovered, style.Colors[ImGuiCol_HeaderHovered]);
		ImGui::PushStyleColor(ImGuiCol_ButtonActive, style.Colors[ImGuiCol_HeaderActive]);
		if (ImGui::SmallButton((std::string(order_lbl) + "##grp_ord_btn").c_str())) {
			UndoManager::push_snapshot("Toggle Group Execution Order");
			group.order = is_random ? RuleGroupOrder::Sequential : RuleGroupOrder::Random;
			rebuild_needed = true;
			unsaved_changes = true;
		}
		ImGui::PopStyleColor(3);
		if (is_inherited)
			ImGui::EndDisabled();
		if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
			ImGui::SetTooltip(
				is_random
					? "Random Order: shuffles rules/sub-groups uniformly every step.\nClick to switch to Sequential."
					: "Sequential Order: evaluates rules/sub-groups top-to-bottom.\nClick to switch to Random.");
		}
	}

	auto render_grp_pill = [&](const std::string& lbl, const ImVec4& bg, const char* tip) {
		float w = ImGui::CalcTextSize(lbl.c_str()).x + style.FramePadding.x * 2.0f;
		if (ImGui::GetItemRectMax().x + hdr_gap + w >= pills_limit_x)
			return;
		ImGui::SameLine(0.0f, hdr_gap);
		ImGui::PushStyleColor(ImGuiCol_Button, bg);
		ImGui::PushStyleColor(ImGuiCol_ButtonHovered, style.Colors[ImGuiCol_HeaderHovered]);
		ImGui::PushStyleColor(ImGuiCol_ButtonActive, style.Colors[ImGuiCol_HeaderActive]);
		if (ImGui::SmallButton((lbl + "##gpill_" + lbl).c_str())) {
			ImGui::OpenPopup(grp_opt_popup.c_str());
		}
		ImGui::PopStyleColor(3);
		if (tip && ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
			ImGui::SetTooltip("%s", tip);
		}
	};

	if (group.run_all) {
		render_grp_pill("All", vec4_with_alpha(style.Colors[ImGuiCol_ButtonActive], 0.55f),
						"Runs all matching rules/sub-groups in this group");
	}
	if (group.continue_to_next) {
		render_grp_pill("Keep", vec4_with_alpha(style.Colors[ImGuiCol_PlotHistogram], 0.35f),
						"Continues to rules/groups below after matching");
	}
	if (group.chance < 99.9999f) {
		render_grp_pill(format_compact_chance(group.chance), vec4_with_alpha(style.Colors[ImGuiCol_Header], 0.85f),
						"Group probability");
	}
	if (is_inherited && ImGui::GetItemRectMax().x + ImGui::CalcTextSize("Inherited").x + hdr_gap < pills_limit_x) {
		ImGui::SameLine(0.0f, hdr_gap);
		ImGui::TextDisabled("Inherited");
	}

	float cur_right_rel = ImGui::GetItemRectMax().x - win_left_x;
	float avail_hdr_w = right_cluster_x - cur_right_rel - hdr_gap;
	if (can_reorder && avail_hdr_w > 8.0f) {
		ImGui::SameLine(0.0f, hdr_gap);
		ImGui::InvisibleButton("##GrpHdrDrag", ImVec2(avail_hdr_w, hdr_btn));
		if (ImGui::IsItemHovered()) {
			ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeAll);
			ImGui::SetTooltip("Drag header to reorder group (or drop inside another group)");
		}
		attach_grp_drag_source();
		cur_right_rel = ImGui::GetItemRectMax().x - win_left_x;
	}
	if (right_cluster_x > cur_right_rel + hdr_gap) {
		ImGui::SameLine(right_cluster_x, 0.0f);
	} else {
		ImGui::SameLine(0.0f, hdr_gap);
	}

	if (!is_inherited) {
		if (UIWidgets::button_with_icon("##GrpAddRule", IconManager::get(IconID::Add), ImVec2(hdr_btn, hdr_btn))) {
			deferred_grp_action = GroupCardAction::AddRule;
		}
		if (ImGui::IsItemHovered()) {
			ImGui::SetTooltip("Add a new rule inside this group");
		}
		ImGui::SameLine(0.0f, hdr_gap);

		if (can_nest) {
			if (UIWidgets::button_with_icon("##GrpAddSubGrp", IconManager::get(IconID::FolderAdd),
											ImVec2(hdr_btn, hdr_btn))) {
				deferred_grp_action = GroupCardAction::AddSubGroup;
			}
			if (ImGui::IsItemHovered()) {
				ImGui::SetTooltip("Add a nested sub-group inside this group");
			}
			ImGui::SameLine(0.0f, hdr_gap);
		}
	}

	if (UIWidgets::button_with_icon("##GrpOpts", IconManager::get(IconID::Cog), ImVec2(hdr_btn, hdr_btn))) {
		ImGui::OpenPopup(grp_opt_popup.c_str());
	}
	if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
		ImGui::SetTooltip(
			"Group Options\nOrder: %s\nMatch: %s\nChance: %s", is_random ? "Random (shuffled)" : "Sequential",
			group.run_all ? "Run all matching" : "Stop on first match", format_compact_chance(group.chance).c_str());
	}

	if (can_delete) {
		ImGui::SameLine(0.0f, hdr_gap);
		const ImVec4& danger_col = style.Colors[ImGuiCol_PlotLinesHovered];
		ImGui::PushStyleColor(ImGuiCol_Button, vec4_with_alpha(danger_col, 0.45f));
		ImGui::PushStyleColor(ImGuiCol_ButtonHovered, vec4_with_alpha(danger_col, 0.78f));
		ImGui::PushStyleColor(ImGuiCol_ButtonActive, danger_col);
		if (UIWidgets::button_with_icon("##DeleteGrp", IconManager::get(IconID::Cross), ImVec2(hdr_btn, hdr_btn))) {
			deferred_grp_action = GroupCardAction::Delete;
		}
		ImGui::PopStyleColor(3);
		if (ImGui::IsItemHovered()) {
			ImGui::SetTooltip(is_inherited ? "Remove inherited group from this material"
										   : "Delete this group and its contents");
		}
	}

	ImGui::SetNextWindowSizeConstraints(ImVec2(std::round(260.0f * scale), 0.0f),
										ImVec2(std::round(370.0f * scale), std::round(520.0f * scale)));
	if (ImGui::BeginPopup(grp_opt_popup.c_str())) {
		ImGui::SeparatorText("Group Settings");
		if (is_inherited)
			ImGui::BeginDisabled(true);

		char name_buf[128];
		std::strncpy(name_buf, group.name.c_str(), sizeof(name_buf));
		name_buf[sizeof(name_buf) - 1] = '\0';
		draw_inline_icon(IconID::Tag);
		ImGui::AlignTextToFramePadding();
		ImGui::TextUnformatted("Name");
		ImGui::SameLine();
		ImGui::SetNextItemWidth(-1.0f);
		if (ImGui::InputText("##grp_name", name_buf, sizeof(name_buf))) {
			if (s_grp_name_active_id != grp_uid) {
				UndoManager::push_snapshot("Rename Rule Group");
				s_grp_name_active_id = grp_uid;
			}
			group.name = name_buf;
			unsaved_changes = true;
		}
		if (!ImGui::IsItemActive() && s_grp_name_active_id == grp_uid) {
			s_grp_name_active_id = -1;
		}

		ImGui::Spacing();
		ImGui::TextUnformatted("Execution Order:");
		int ord_val = (group.order == RuleGroupOrder::Random) ? 0 : 1;
		if (icon_radio_button(IconID::ArrowSwitch, "Random (shuffle each step)", &ord_val, 0)) {
			UndoManager::push_snapshot("Set Group Order Random");
			group.order = RuleGroupOrder::Random;
			rebuild_needed = true;
			unsaved_changes = true;
		}
		if (icon_radio_button(IconID::ListNumbers, "Sequential (top to bottom)", &ord_val, 1)) {
			UndoManager::push_snapshot("Set Group Order Sequential");
			group.order = RuleGroupOrder::Sequential;
			rebuild_needed = true;
			unsaved_changes = true;
		}

		ImGui::Spacing();
		ImGui::TextUnformatted("On Match:");
		int match_val = group.run_all ? 1 : 0;
		if (icon_radio_button(IconID::Stop, "Stop on first match", &match_val, 0)) {
			UndoManager::push_snapshot("Set Group Match Mode");
			group.run_all = false;
			rebuild_needed = true;
			unsaved_changes = true;
		}
		if (icon_radio_button(IconID::ArrowDivide, "Run all matching rules", &match_val, 1)) {
			UndoManager::push_snapshot("Set Group Match Mode");
			group.run_all = true;
			rebuild_needed = true;
			unsaved_changes = true;
		}

		ImGui::Spacing();
		if (icon_checkbox(IconID::Step, "Continue to next after group", &group.continue_to_next)) {
			UndoManager::push_snapshot("Toggle Group Continue");
			rebuild_needed = true;
			unsaved_changes = true;
		}
		if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
			ImGui::SetTooltip("If anything in this group matches, keep evaluating rules/groups below it.");
		}

		draw_inline_icon(IconID::Lightning);
		ImGui::AlignTextToFramePadding();
		ImGui::TextUnformatted("Chance");
		ImGui::SameLine();
		ImGui::SetNextItemWidth(-1.0f);
		char g_fmt[32];
		if (std::abs(group.chance) < 0.01f && group.chance != 0.0f) {
			snprintf(g_fmt, sizeof(g_fmt), "%%.6f%%%%");
		} else {
			snprintf(g_fmt, sizeof(g_fmt), "%%.2f%%%%");
		}
		if (ImGui::InputFloat("##grp_chance", &group.chance, 1.0f, 10.0f, g_fmt)) {
			UndoManager::push_snapshot("Edit Group Chance");
			group.chance = std::clamp(group.chance, 0.000001f, 100.0f);
			rebuild_needed = true;
			unsaved_changes = true;
		}

		if (is_inherited)
			ImGui::EndDisabled();

		ImGui::SeparatorText("Group Actions");
		if (!is_inherited) {
			if (icon_menu_item(IconID::Add, "Add Rule Inside")) {
				deferred_grp_action = GroupCardAction::AddRule;
				ImGui::CloseCurrentPopup();
			}
			if (can_nest && icon_menu_item(IconID::FolderAdd, "Add Sub-Group Inside")) {
				deferred_grp_action = GroupCardAction::AddSubGroup;
				ImGui::CloseCurrentPopup();
			}
		}
		if (icon_menu_item(IconID::Copy, "Duplicate Group")) {
			deferred_grp_action = GroupCardAction::Duplicate;
			ImGui::CloseCurrentPopup();
		}
		if (!is_inherited && icon_menu_item(IconID::FolderGo, "Ungroup (Keep Contents)")) {
			deferred_grp_action = GroupCardAction::Ungroup;
			ImGui::CloseCurrentPopup();
		}
		if (!is_inherited && in_parent_group && icon_menu_item(IconID::ArrowInOut, "Move Out of Parent Group")) {
			deferred_grp_action = GroupCardAction::MoveOutOfGroup;
			ImGui::CloseCurrentPopup();
		}
		if (can_delete) {
			ImGui::Separator();
			ImGui::PushStyleColor(ImGuiCol_Text, style.Colors[ImGuiCol_PlotLinesHovered]);
			if (icon_menu_item(IconID::Delete, is_inherited ? "Remove Inherited Group" : "Delete Group")) {
				deferred_grp_action = GroupCardAction::Delete;
				ImGui::CloseCurrentPopup();
			}
			ImGui::PopStyleColor();
		}

		ImGui::EndPopup();
	}

	bool child_struct_changed = false;
	if (!collapsed_ref) {
		ImGui::Separator();
		ImGui::Spacing();
		if (group.entries.empty()) {
			ImGui::TextDisabled("No rules in this group yet. Drag rules or groups here.");
			if (!is_inherited) {
				ImGui::SameLine();
				if (ImGui::SmallButton("+ Add Rule")) {
					deferred_grp_action = GroupCardAction::AddRule;
				}
				if (can_nest) {
					ImGui::SameLine();
					if (ImGui::SmallButton("+ Sub-Group")) {
						deferred_grp_action = GroupCardAction::AddSubGroup;
					}
				}

				ImGui::Dummy(ImVec2(ImGui::GetContentRegionAvail().x, 26.0f));
				if (ImGui::BeginDragDropTarget()) {
					const ImGuiPayload* raw_payload = ImGui::AcceptDragDropPayload(
						UIRuleEditor::DND_PAYLOAD_TYPE, ImGuiDragDropFlags_AcceptBeforeDelivery);
					if (raw_payload && raw_payload->DataSize == sizeof(DndRulePayload)) {
						const auto* p = static_cast<const DndRulePayload*>(raw_payload->Data);
						if (can_drop_rule_node(mat, *p, path, true)) {
							ImVec2 dmin = ImGui::GetItemRectMin();
							ImVec2 dmax = ImGui::GetItemRectMax();
							draw_dnd_insertion_line(dmin, dmax, true);
							if (raw_payload->IsDelivery()) {
								if (move_rule_node(mat, *p, path, false, true)) {
									rebuild_needed = true;
									unsaved_changes = true;
									child_struct_changed = true;
								}
							}
						}
					}
					ImGui::EndDragDropTarget();
				}
			}
		} else {
			float indent_px = std::round(6.0f * scale);
			ImGui::Indent(indent_px);
			const int sub_count = static_cast<int>(group.entries.size());
			for (int sub_i = 0; sub_i < sub_count; ++sub_i) {
				RuleEntry sub_entry = group.entries[sub_i];
				RuleNodePath sub_path = path.child(sub_i, sub_entry.is_group);
				int sub_uid = grp_uid * 37 + sub_i + 1;
				if (sub_entry.is_group) {
					if (render_group_card(sub_path, sub_uid, sub_entry.group, mat, materials, rebuild_needed,
										  unsaved_changes, btn_size)) {
						child_struct_changed = true;
						break;
					}
				} else {
					RuleCardContext sub_ctx;
					sub_ctx.rule_uid = sub_uid;
					sub_ctx.path = sub_path;
					sub_ctx.order_idx = sub_i;
					sub_ctx.sibling_count = sub_count;
					if (render_single_rule_card(sub_ctx, sub_entry.rule, mat, materials, rebuild_needed,
												unsaved_changes, btn_size)) {
						child_struct_changed = true;
						break;
					}
				}
			}
			ImGui::Unindent(indent_px);
		}
	}

	if (!is_inherited && !child_struct_changed) {
		if (RuleEntry* dst_entry = resolve_entry(mat, path)) {
			if (dst_entry->is_group) {
				auto& dst_g = dst_entry->group;
				dst_g.name = group.name;
				dst_g.order = group.order;
				dst_g.run_all = group.run_all;
				dst_g.continue_to_next = group.continue_to_next;
				dst_g.chance = group.chance;
				dst_g.enabled = group.enabled;
				dst_g.collapsed = group.collapsed;
			}
		}
	}

	ImGui::EndChild();

	ImVec2 card_min = ImGui::GetItemRectMin();
	ImVec2 card_max = ImGui::GetItemRectMax();
	ImU32 accent_col = is_random ? ImGui::GetColorU32(ImGuiCol_CheckMark) : ImGui::GetColorU32(ImGuiCol_HeaderActive);
	float bar_w = std::max(3.0f, std::round(3.0f * scale));
	ImGui::GetWindowDrawList()->AddRectFilled(card_min, ImVec2(card_min.x + bar_w, card_max.y), accent_col,
											  style.ChildRounding, ImDrawFlags_RoundCornersLeft);

	ImGuiIO& io = ImGui::GetIO();
	ImGuiContext& g = *GImGui;
	ImGuiWindow* cur_win = ImGui::GetCurrentWindow();
	if (can_reorder && !g.DragDropActive && !ImGui::IsPopupOpen(nullptr, ImGuiPopupFlags_AnyPopupId) &&
		io.MouseDown[0] && ImGui::IsMouseDragging(ImGuiMouseButton_Left, 6.0f)) {
		if (io.MouseClickedPos[0].x >= card_min.x && io.MouseClickedPos[0].x <= card_max.x &&
			io.MouseClickedPos[0].y >= card_min.y && io.MouseClickedPos[0].y <= card_max.y) {
			if (g.ActiveId == 0 || g.ActiveId == cur_win->MoveId ||
				(g.ActiveIdWindow && g.ActiveIdWindow->ParentWindow == cur_win &&
				 g.ActiveId == g.ActiveIdWindow->MoveId)) {
				if (ImGui::BeginDragDropSource(ImGuiDragDropFlags_SourceExtern)) {
					DndRulePayload payload = path;
					payload.is_group = true;
					ImGui::SetDragDropPayload(UIRuleEditor::DND_PAYLOAD_TYPE, &payload, sizeof(DndRulePayload));
					draw_inline_icon(IconID::Branch);
					ImGui::Text("Moving Group: %s", group.name.empty() ? "Rule Group" : group.name.c_str());
					ImGui::EndDragDropSource();
				}
			}
		}
	}
	if (can_reorder && !g.DragDropActive && !ImGui::IsPopupOpen(nullptr, ImGuiPopupFlags_AnyPopupId) &&
		(g.HoveredId == 0 || g.HoveredId == cur_win->MoveId ||
		 (g.HoveredWindow && g.HoveredWindow->ParentWindow == cur_win && g.HoveredId == g.HoveredWindow->MoveId))) {
		if (io.MousePos.x >= card_min.x && io.MousePos.x <= card_max.x && io.MousePos.y >= card_min.y &&
			io.MousePos.y <= card_max.y) {
			ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeAll);
		}
	}

	if (can_reorder) {
		if (ImGui::BeginDragDropTarget()) {
			const ImGuiPayload* raw_payload =
				ImGui::AcceptDragDropPayload(UIRuleEditor::DND_PAYLOAD_TYPE, ImGuiDragDropFlags_AcceptBeforeDelivery);
			if (raw_payload && raw_payload->DataSize == sizeof(DndRulePayload)) {
				const auto* p = static_cast<const DndRulePayload*>(raw_payload->Data);
				const float h = std::max(1.0f, card_max.y - card_min.y);
				const float rel_y = (ImGui::GetIO().MousePos.y - card_min.y) / h;
				const bool drop_into = !is_inherited && (collapsed_ref || group.entries.empty()) && rel_y > 0.25f &&
									   rel_y < 0.75f && can_drop_rule_node(mat, *p, path, true);

				if (drop_into) {
					ImGui::GetWindowDrawList()->AddRect(card_min, card_max, ImGui::GetColorU32(ImGuiCol_DragDropTarget),
														style.ChildRounding, 0, 2.5f);
					if (raw_payload->IsDelivery()) {
						if (move_rule_node(mat, *p, path, false, true)) {
							rebuild_needed = true;
							unsaved_changes = true;
							ImGui::EndDragDropTarget();
							ImGui::PopID();
							return true;
						}
					}
				} else if (can_drop_rule_node(mat, *p, path, false)) {
					const bool insert_before = (rel_y < 0.5f);
					draw_dnd_insertion_line(card_min, card_max, insert_before);
					if (raw_payload->IsDelivery()) {
						if (move_rule_node(mat, *p, path, insert_before, false)) {
							rebuild_needed = true;
							unsaved_changes = true;
							ImGui::EndDragDropTarget();
							ImGui::PopID();
							return true;
						}
					}
				}
			}
			ImGui::EndDragDropTarget();
		}
	}

	ImGui::PopID();

	if (child_struct_changed) {
		return true;
	}

	if (deferred_grp_action != GroupCardAction::None) {
		switch (deferred_grp_action) {
			case GroupCardAction::AddRule:
				if (!is_inherited) {
					if (RuleEntry* target = resolve_entry(mat, path); target && target->is_group) {
						UndoManager::push_snapshot("Add Rule to Group");
						RuleDefinition new_rule;
						new_rule.init_default(mat.id);
						target->group.entries.emplace_back(RuleEntry::make_rule(new_rule));
						target->group.collapsed = false;
						rebuild_needed = true;
						unsaved_changes = true;
						return true;
					}
				}
				break;
			case GroupCardAction::AddSubGroup:
				if (can_nest) {
					if (RuleEntry* target = resolve_entry(mat, path); target && target->is_group) {
						UndoManager::push_snapshot("Add Sub-Group");
						RuleGroupDefinition sub_g;
						sub_g.name = "Sub-Group";
						sub_g.order = RuleGroupOrder::Random;
						target->group.entries.emplace_back(RuleEntry::make_group(sub_g));
						target->group.collapsed = false;
						rebuild_needed = true;
						unsaved_changes = true;
						return true;
					}
				}
				break;
			case GroupCardAction::Duplicate: {
				UndoManager::push_snapshot("Duplicate Rule Group");
				RuleGroupDefinition dup = group;
				dup.collapsed = false;
				if (in_parent_group && !is_inherited) {
					if (auto* vec = resolve_parent_entries(mat, path)) {
						int sub_idx = path.sub_indices[path.depth - 1];
						int ins_pos = std::clamp(sub_idx + 1, 0, static_cast<int>(vec->size()));
						vec->insert(vec->begin() + ins_pos, RuleEntry::make_group(dup));
					}
				} else {
					mat.rule_entries.emplace_back(RuleEntry::make_group(dup));
					RuleReference new_ref{false, mat.rule_entries.size() - 1};
					int ins_pos = std::clamp(path.top_order_idx + 1, 0, static_cast<int>(mat.rule_order.size()));
					mat.rule_order.insert(mat.rule_order.begin() + ins_pos, new_ref);
				}
				rebuild_needed = true;
				unsaved_changes = true;
				return true;
			}
			case GroupCardAction::Ungroup:
				if (!is_inherited) {
					if (RuleEntry* target = resolve_entry(mat, path); target && target->is_group) {
						UndoManager::push_snapshot("Ungroup Rules");
						std::vector<RuleEntry> members = std::move(target->group.entries);
						if (!in_parent_group) {
							remove_custom_entry(mat, path.top_entry_idx, path.top_order_idx);
							int ins_pos = std::clamp(path.top_order_idx, 0, static_cast<int>(mat.rule_order.size()));
							for (auto& me : members) {
								mat.rule_entries.emplace_back(std::move(me));
								mat.rule_order.insert(mat.rule_order.begin() + ins_pos,
													  RuleReference{false, mat.rule_entries.size() - 1});
								ins_pos++;
							}
						} else if (auto* vec = resolve_parent_entries(mat, path)) {
							int sub_idx = path.sub_indices[path.depth - 1];
							if (sub_idx >= 0 && sub_idx < static_cast<int>(vec->size())) {
								vec->erase(vec->begin() + sub_idx);
								int ins_pos = std::clamp(sub_idx, 0, static_cast<int>(vec->size()));
								for (auto& me : members) {
									vec->insert(vec->begin() + ins_pos, std::move(me));
									ins_pos++;
								}
							}
						}
						rebuild_needed = true;
						unsaved_changes = true;
						return true;
					}
				}
				break;
			case GroupCardAction::MoveOutOfGroup:
				if (in_parent_group && !is_inherited) {
					if (auto* vec = resolve_parent_entries(mat, path)) {
						int sub_idx = path.sub_indices[path.depth - 1];
						if (sub_idx >= 0 && sub_idx < static_cast<int>(vec->size())) {
							UndoManager::push_snapshot("Move Sub-Group Out");
							RuleEntry moved = std::move((*vec)[sub_idx]);
							vec->erase(vec->begin() + sub_idx);
							if (path.depth == 1) {
								mat.rule_entries.emplace_back(std::move(moved));
								RuleReference new_ref{false, mat.rule_entries.size() - 1};
								int ins_pos =
									std::clamp(path.top_order_idx + 1, 0, static_cast<int>(mat.rule_order.size()));
								mat.rule_order.insert(mat.rule_order.begin() + ins_pos, new_ref);
							} else {
								RuleNodePath parent_path = path;
								parent_path.depth--;
								if (auto* grand_vec = resolve_parent_entries(mat, parent_path)) {
									int p_sub = parent_path.sub_indices[parent_path.depth - 1];
									int ins_pos = std::clamp(p_sub + 1, 0, static_cast<int>(grand_vec->size()));
									grand_vec->insert(grand_vec->begin() + ins_pos, std::move(moved));
								}
							}
							rebuild_needed = true;
							unsaved_changes = true;
							return true;
						}
					}
				}
				break;
			case GroupCardAction::Delete:
				UndoManager::push_snapshot("Delete Rule Group");
				if (in_parent_group && !is_inherited) {
					if (auto* vec = resolve_parent_entries(mat, path)) {
						int sub_idx = path.sub_indices[path.depth - 1];
						if (sub_idx >= 0 && sub_idx < static_cast<int>(vec->size())) {
							vec->erase(vec->begin() + sub_idx);
						}
					}
				} else if (!in_parent_group) {
					if (!is_inherited) {
						remove_custom_entry(mat, path.top_entry_idx, path.top_order_idx);
					} else if (path.top_order_idx >= 0 &&
							   path.top_order_idx < static_cast<int>(mat.rule_order.size())) {
						mat.rule_order.erase(mat.rule_order.begin() + path.top_order_idx);
					}
				}
				rebuild_needed = true;
				unsaved_changes = true;
				return true;
			case GroupCardAction::None:
				break;
		}
	}

	return false;
}

bool UIRuleEditor::render_rule_entry(int entry_order_idx, const RuleReference& reference, MaterialDefinition& mat,
									 std::vector<MaterialDefinition>& materials, bool& rebuild_needed,
									 bool& unsaved_changes, float btn_size) {
	RuleEntry entry = mat.get_effective_entry(static_cast<size_t>(entry_order_idx));
	RuleNodePath path;
	path.top_order_idx = entry_order_idx;
	path.top_entry_idx = reference.index;
	path.depth = 0;
	path.is_group = entry.is_group;
	path.is_inherited = reference.is_inherited;

	const int top_uid = (entry_order_idx + 1) * 1000;
	if (entry.is_group) {
		return render_group_card(path, top_uid, entry.group, mat, materials, rebuild_needed, unsaved_changes, btn_size);
	}
	RuleCardContext ctx;
	ctx.rule_uid = top_uid;
	ctx.path = path;
	ctx.order_idx = entry_order_idx;
	ctx.sibling_count = static_cast<int>(mat.rule_order.size());
	return render_single_rule_card(ctx, entry.rule, mat, materials, rebuild_needed, unsaved_changes, btn_size);
}

bool UIRuleEditor::handle_bottom_drop_target(MaterialDefinition& mat, bool& rebuild_needed, bool& unsaved_changes) {
	ImGui::Dummy(ImVec2(ImGui::GetContentRegionAvail().x, 30.0f));
	if (ImGui::BeginDragDropTarget()) {
		const ImGuiPayload* raw_payload =
			ImGui::AcceptDragDropPayload(UIRuleEditor::DND_PAYLOAD_TYPE, ImGuiDragDropFlags_AcceptBeforeDelivery);
		if (raw_payload && raw_payload->DataSize == sizeof(DndRulePayload)) {
			const auto* p = static_cast<const DndRulePayload*>(raw_payload->Data);
			RuleNodePath end_path;
			end_path.top_order_idx = std::max(0, static_cast<int>(mat.rule_order.size()) - 1);
			end_path.depth = 0;
			end_path.is_inherited = false;

			if (!mat.rule_order.empty()) {
				ImVec2 dmin = ImGui::GetItemRectMin();
				ImVec2 dmax = ImGui::GetItemRectMax();
				draw_dnd_insertion_line(dmin, dmax, true);
				if (raw_payload->IsDelivery()) {
					if (move_rule_node(mat, *p, end_path, false, false)) {
						rebuild_needed = true;
						unsaved_changes = true;
						ImGui::EndDragDropTarget();
						return true;
					}
				}
			}
		}
		ImGui::EndDragDropTarget();
	}
	return false;
}
