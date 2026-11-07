#include "ui_rule_editor.hpp"

#include <fmt/format.h>

#include <algorithm>
#include <cctype>
#include <cmath>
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
static int s_active_eq_attr_idx = 0;
static ImGuiID s_active_eq_popup_imgui_id = 0;
static std::string s_active_eq_popup_id;
static ImRect s_active_popup_rect;
static int s_active_raw_edit_attr = -1;
static bool s_keep_eq_popup_open = false;
static std::unordered_map<int, ImRect> s_rule_when_rect;
static std::unordered_map<int, ImRect> s_rule_then_rect;

CopiedRuleCell& UIRuleEditor::get_copied_rule_cell() { return s_copied_rule_cell; }

void UIRuleEditor::reset_equation_state() {
	s_active_eq_target = ActiveEqTarget::None;
	s_active_eq_rule_id = -1;
	s_active_eq_cell_id = -1;
	s_active_eq_attr_idx = 0;
	s_active_eq_popup_imgui_id = 0;
	s_active_eq_popup_id.clear();
	s_active_popup_rect = ImRect();
	s_active_raw_edit_attr = -1;
	s_keep_eq_popup_open = false;
}

bool UIRuleEditor::is_equation_picking_active() {
	return UI::has_attributes && s_active_eq_cell_id >= 0 && s_active_eq_target != ActiveEqTarget::None;
}

struct ExprBadgeRef {
	int dx;
	int dy;
	bool is_relative;
	size_t start_pos;
	size_t length;
};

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
					try {
						int dx = std::stoi(inner.substr(0, comma));
						int dy = std::stoi(inner.substr(comma + 1));
						badges.push_back({dx, dy, true, i, close - i + 1});
						i = close + 1;
						continue;
					} catch (...) {}
				}
			}
		}
		if (c == '[') {
			size_t close = expr.find(']', i);
			if (close != std::string::npos) {
				std::string inner = expr.substr(i + 1, close - i - 1);
				size_t comma = inner.find(',');
				if (comma != std::string::npos) {
					try {
						int dx = std::stoi(inner.substr(0, comma));
						int dy = std::stoi(inner.substr(comma + 1));
						badges.push_back({dx, dy, false, i, close - i + 1});
						i = close + 1;
						continue;
					} catch (...) {}
				}
			}
		}
		if (c == '(') {
			size_t close = expr.find(')', i);
			if (close != std::string::npos) {
				std::string inner = expr.substr(i + 1, close - i - 1);
				size_t comma = inner.find(',');
				if (comma != std::string::npos) {
					bool only_nums = true;
					for (char ic : inner) {
						if (!std::isdigit(static_cast<unsigned char>(ic)) && ic != '+' && ic != '-' && ic != ' ' &&
							ic != '\t' && ic != ',') {
							only_nums = false;
							break;
						}
					}
					if (only_nums) {
						try {
							int dx = std::stoi(inner.substr(0, comma));
							int dy = std::stoi(inner.substr(comma + 1));
							badges.push_back({dx, dy, false, i, close - i + 1});
							i = close + 1;
							continue;
						} catch (...) {}
					}
				}
			}
		}
		i++;
	}
	return badges;
}

struct ExprSegment {
	bool is_badge;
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

static void toggle_badge_relative(std::string& expr, const ExprBadgeRef& badge, int cell_dx = 0, int cell_dy = 0) {
	if (badge.start_pos >= expr.size())
		return;
	std::string replacement;
	if (badge.is_relative) {
		int abs_x = cell_dx + badge.dx;
		int abs_y = cell_dy + badge.dy;
		replacement = fmt::format("[{},{}]", abs_x, abs_y);
	} else {
		int rel_x = badge.dx - cell_dx;
		int rel_y = badge.dy - cell_dy;
		replacement = fmt::format("~[{},{}]", rel_x, rel_y);
	}
	expr.replace(badge.start_pos, badge.length, replacement);
}

static void remove_badge(std::string& expr, const ExprBadgeRef& badge) {
	if (badge.start_pos >= expr.size())
		return;
	size_t start = badge.start_pos;
	size_t len = badge.length;

	size_t after = start + len;
	while (after < expr.size() && std::isspace(static_cast<unsigned char>(expr[after])))
		after++;
	if (after < expr.size() && (expr[after] == '+' || expr[after] == '-' || expr[after] == '*' || expr[after] == '/')) {
		after++;
		while (after < expr.size() && std::isspace(static_cast<unsigned char>(expr[after])))
			after++;
		len = after - start;
	} else {
		size_t before = start;
		while (before > 0 && std::isspace(static_cast<unsigned char>(expr[before - 1])))
			before--;
		if (before > 0 && (expr[before - 1] == '+' || expr[before - 1] == '-' || expr[before - 1] == '*' ||
						   expr[before - 1] == '/')) {
			before--;
			while (before > 0 && std::isspace(static_cast<unsigned char>(expr[before - 1])))
				before--;
			len = (start + len) - before;
			start = before;
		}
	}
	expr.erase(start, len);
}

static void append_cell_to_equation(std::string& expr, int dx, int dy) {
	if (!UI::has_attributes)
		return;
	std::string cell_str = fmt::format("[{},{}]", dx, dy);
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
	expr += cell_str;
}

bool UIRuleEditor::render_rule_card(int r_id, RuleDefinition& rule, const RuleReference& reference,
									MaterialDefinition& mat, std::vector<MaterialDefinition>& materials,
									bool& rebuild_needed, bool& unsaved_changes, float btn_size) {
	const auto& style = ImGui::GetStyle();
	ImGuiIO& io = ImGui::GetIO();
	const float cell_rounding = style.FrameRounding;

	ImGui::PushID(r_id);
	ImGui::PushStyleColor(ImGuiCol_ChildBg, style.Colors[ImGuiCol_ChildBg]);
	ImGui::PushStyleVar(ImGuiStyleVar_ChildRounding, style.ChildRounding);
	ImGui::BeginChild(("RuleCard_" + std::to_string(r_id)).c_str(), ImVec2(0, 0),
					  ImGuiChildFlags_Borders | ImGuiChildFlags_AutoResizeY);
	ImGui::PopStyleVar();
	ImGui::PopStyleColor();

	ImGui::BeginGroup();

	if (UIWidgets::custom_checkbox("##enable_rule", &rule.enabled, rule.enabled ? IconID::Accept : IconID::Pause,
								   "Toggle rule.", ImVec2(btn_size, btn_size))) {
		UndoManager::push_snapshot("Toggle Enable Rule");
		rebuild_needed = true;
		unsaved_changes = true;
	}
	ImGui::SameLine(0.0f, UITheme::get_spacing());

	if (r_id > 0) {
		if (ImGui::ArrowButtonEx("##MoveUp", ImGuiDir_Up, ImVec2(btn_size, btn_size), 0)) {
			UndoManager::push_snapshot("Reorder Rule Up");
			std::swap(mat.rule_order[r_id], mat.rule_order[r_id - 1]);
			rebuild_needed = true;
			unsaved_changes = true;
			ImGui::EndGroup();
			ImGui::EndChild();
			ImGui::PopID();
			return true;
		}
		if (ImGui::IsItemHovered()) {
			ImGui::SetTooltip("Reorder up. Higher priority rules execute earlier.");
		}
	} else {
		ImGui::Dummy(ImVec2(btn_size, btn_size));
	}
	ImGui::SameLine(0.0f, UITheme::get_spacing());

	if (r_id < static_cast<int>(mat.rule_order.size()) - 1) {
		if (ImGui::ArrowButtonEx("##MoveDown", ImGuiDir_Down, ImVec2(btn_size, btn_size), 0)) {
			UndoManager::push_snapshot("Reorder Rule Down");
			std::swap(mat.rule_order[r_id], mat.rule_order[r_id + 1]);
			rebuild_needed = true;
			unsaved_changes = true;
			ImGui::EndGroup();
			ImGui::EndChild();
			ImGui::PopID();
			return true;
		}
		if (ImGui::IsItemHovered()) {
			ImGui::SetTooltip("Reorder down. Lower priority rules execute later.");
		}
	} else {
		ImGui::Dummy(ImVec2(btn_size, btn_size));
	}
	ImGui::SameLine(0.0f, UITheme::get_spacing());

	if (UIWidgets::button_with_icon("##CopyRule", IconManager::get(IconID::Copy), ImVec2(btn_size, btn_size))) {
		UndoManager::push_snapshot("Copy Rule");
		const RuleDefinition& duplicated_rule = rule;
		mat.rules.push_back(duplicated_rule);
		RuleReference new_ref{false, mat.rules.size() - 1};
		mat.rule_order.insert(mat.rule_order.begin() + r_id + 1, new_ref);
		rebuild_needed = true;
		unsaved_changes = true;
		ImGui::EndGroup();
		ImGui::EndChild();
		ImGui::PopID();
		return true;
	}
	if (ImGui::IsItemHovered()) {
		ImGui::SetTooltip("Duplicate this rule.");
	}
	ImGui::SameLine();

	ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.5f, 0.15f, 0.15f, 1.0f));
	ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.7f, 0.2f, 0.2f, 1.0f));
	ImGui::PushStyleColor(ImGuiCol_ButtonActive, ImVec4(0.5f, 0.15f, 0.15f, 1.0f));
	bool delete_rule_clicked =
		UIWidgets::button_with_icon("##DeleteRule", IconManager::get(IconID::Cross), ImVec2(btn_size, btn_size));
	ImGui::PopStyleColor(3);
	if (ImGui::IsItemHovered()) {
		ImGui::SetTooltip("Delete this rule.");
	}
	if (delete_rule_clicked) {
		UndoManager::push_snapshot("Delete Rule");
		if (!reference.is_inherited) {
			size_t target_idx = reference.index;
			if (target_idx < mat.rules.size()) {
				mat.rules.erase(mat.rules.begin() + static_cast<int>(target_idx));
				mat.rule_order.erase(mat.rule_order.begin() + r_id);
				for (auto& o_ref : mat.rule_order) {
					if (!o_ref.is_inherited && o_ref.index > target_idx) {
						o_ref.index--;
					}
				}
			}
		} else {
			mat.rule_order.erase(mat.rule_order.begin() + r_id);
		}
		rebuild_needed = true;
		unsaved_changes = true;
		ImGui::EndGroup();
		ImGui::EndChild();
		ImGui::PopID();
		return true;
	}

	if (reference.is_inherited) {
		ImGui::BeginDisabled(true);
	}

	ImGui::SameLine(0.0f, UITheme::get_spacing());
	ImGui::SetNextItemWidth(140.0f);
	if (ImGui::InputFloat("##chance_input", &rule.chance, 1.0f, 10.0f, "%.03f%%")) {
		UndoManager::push_snapshot("Edit Rule Chance");
		if (rule.chance < 0.001f) {
			rule.chance = 0.001f;
		} else if (rule.chance > 100.0f) {
			rule.chance = 100.0f;
		}
		rebuild_needed = true;
		unsaved_changes = true;
	}
	if (ImGui::IsItemHovered()) {
		ImGui::SetTooltip("Controls rule probability.");
	}

	ImGui::SameLine(0.0f, UITheme::get_spacing());

	if (UIWidgets::custom_checkbox("Keep##continue_next", &rule.continue_to_next, IconID::Branch,
								   "Continue evaluating next rules on match.", ImVec2(0.0f, btn_size))) {
		UndoManager::push_snapshot("Toggle Continue Rule");
		rebuild_needed = true;
		unsaved_changes = true;
	}

	ImGui::SameLine(0.0f, UITheme::get_spacing());

	if (UIWidgets::custom_checkbox("Multi##multi_apply", &rule.multi_apply, IconID::MultiApply,
								   "Allows matching all symmetrical variants of this rule to run in the same step.\n"
								   "Useful for spreading in multiple directions at the same time.",
								   ImVec2(0.0f, btn_size))) {
		UndoManager::push_snapshot("Toggle Multi-Apply Rule");
		rebuild_needed = true;
		unsaved_changes = true;
	}

	ImGui::Spacing();

	if (UIWidgets::custom_checkbox("X Symmetry##x_sym", &rule.symmetry.flip_x, IconID::FlipHorizontal,
								   "Allows the rule to match its left-right mirror image.", ImVec2(0.0f, btn_size))) {
		UndoManager::push_snapshot("Edit Rule Symmetry");
		rebuild_needed = true;
		unsaved_changes = true;
	}
	ImGui::SameLine(0.0f, UITheme::get_spacing());
	if (UIWidgets::custom_checkbox("Y Symmetry##y_sym", &rule.symmetry.flip_y, IconID::FlipVertical,
								   "Allows the rule to match its up-down mirror image.", ImVec2(0.0f, btn_size))) {
		UndoManager::push_snapshot("Edit Rule Symmetry");
		rebuild_needed = true;
		unsaved_changes = true;
	}
	ImGui::SameLine(0.0f, UITheme::get_spacing());
	if (UIWidgets::custom_checkbox("Rotational Symmetry##rot_sym", &rule.symmetry.rotate, IconID::RotateCW,
								   "Allows the rule to match with 90 degree rotations of itself.",
								   ImVec2(0.0f, btn_size))) {
		UndoManager::push_snapshot("Edit Rule Symmetry");
		rebuild_needed = true;
		unsaved_changes = true;
	}

	ImGui::EndGroup();

	float left_group_right = ImGui::GetItemRectMax().x - ImGui::GetWindowPos().x + ImGui::GetScrollX();
	float manip_grid_w = btn_size * 2.0f + 4.0f;
	float content_max_x = ImGui::GetWindowContentRegionMax().x;
	float target_x = content_max_x - manip_grid_w;
	if (target_x > left_group_right + 8.0f) {
		ImGui::SameLine(target_x, 0.0f);
	} else {
		ImGui::SameLine(0.0f, 8.0f);
	}

	ImGui::BeginGroup();

	if (UIWidgets::button_with_icon("##rcw", IconManager::get(IconID::RotateCW), ImVec2(btn_size, btn_size))) {
		UndoManager::push_snapshot("Rotate Rule Grid");
		rule.rotate_cw();
		rebuild_needed = true;
		unsaved_changes = true;
	}
	if (ImGui::IsItemHovered()) {
		ImGui::SetTooltip("Rotate grid 90 degrees clockwise");
	}

	ImGui::SameLine(0.0f, 4.0f);
	if (UIWidgets::button_with_icon("##rccw", IconManager::get(IconID::RotateCCW), ImVec2(btn_size, btn_size))) {
		UndoManager::push_snapshot("Rotate Rule Grid");
		rule.rotate_ccw();
		rebuild_needed = true;
		unsaved_changes = true;
	}
	if (ImGui::IsItemHovered()) {
		ImGui::SetTooltip("Rotate grid 90 degrees counter-clockwise");
	}

	ImGui::Spacing();
	if (UIWidgets::button_with_icon("##fx", IconManager::get(IconID::FlipHorizontal), ImVec2(btn_size, btn_size))) {
		UndoManager::push_snapshot("Flip Rule Grid");
		rule.flip_x();
		rebuild_needed = true;
		unsaved_changes = true;
	}
	if (ImGui::IsItemHovered()) {
		ImGui::SetTooltip("Flip grid horizontally (left-right)");
	}

	ImGui::SameLine(0.0f, 4.0f);
	if (UIWidgets::button_with_icon("##fy", IconManager::get(IconID::FlipVertical), ImVec2(btn_size, btn_size))) {
		UndoManager::push_snapshot("Flip Rule Grid");
		rule.flip_y();
		rebuild_needed = true;
		unsaved_changes = true;
	}
	if (ImGui::IsItemHovered()) {
		ImGui::SetTooltip("Flip grid vertically (top-bottom)");
	}
	ImGui::EndGroup();

	ImGui::Spacing();
	ImGui::Separator();
	ImGui::Spacing();

	ImDrawList* dl = ImGui::GetWindowDrawList();

	int grid_w = rule.width();
	int grid_h = rule.height();
	float avail_w = ImGui::GetContentRegionAvail().x;
	float half_w = (avail_w - 20.0f) * 0.5f;
	float cell_sz = std::clamp(std::floor((half_w - 40.0f) / static_cast<float>(std::max(grid_w, 3))), 16.0f, 32.0f);

	auto shift_cell_id = [&](int dx, int dy) -> int {
		if (dx < rule.min_dx || dx > rule.max_dx || dy < rule.min_dy || dy > rule.max_dy) {
			return -1;
		}
		return rule.get_cell_idx(dx, dy);
	};

	enum class ExpandSide { Top, Bottom, Left, Right };
	auto try_expand = [&](ExpandSide side) {
		UndoManager::push_snapshot("Expand Rule Grid");
		int active_dx = 0, active_dy = 0;
		bool had_active = (s_active_eq_rule_id == r_id && s_active_eq_cell_id >= 0 && grid_w > 0);
		if (had_active) {
			active_dx = rule.min_dx + (s_active_eq_cell_id % grid_w);
			active_dy = rule.min_dy + (s_active_eq_cell_id / grid_w);
		}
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
		grid_w = rule.width();
		grid_h = rule.height();
		cell_sz = std::clamp(std::floor((half_w - 40.0f) / static_cast<float>(std::max(grid_w, 3))), 16.0f, 32.0f);
		if (had_active) {
			s_active_eq_cell_id = shift_cell_id(active_dx, active_dy);
		}
		rebuild_needed = true;
		unsaved_changes = true;
	};

	auto do_shrink = [&](ExpandSide side) {
		UndoManager::push_snapshot("Shrink Rule Grid");
		int active_dx = 0, active_dy = 0;
		bool had_active = (s_active_eq_rule_id == r_id && s_active_eq_cell_id >= 0 && grid_w > 0);
		if (had_active) {
			active_dx = rule.min_dx + (s_active_eq_cell_id % grid_w);
			active_dy = rule.min_dy + (s_active_eq_cell_id / grid_w);
		}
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
		grid_w = rule.width();
		grid_h = rule.height();
		cell_sz = std::clamp(std::floor((half_w - 40.0f) / static_cast<float>(std::max(grid_w, 3))), 16.0f, 32.0f);
		if (had_active) {
			s_active_eq_cell_id = shift_cell_id(active_dx, active_dy);
			if (s_active_eq_cell_id < 0) {
				reset_equation_state();
			}
		}
		rebuild_needed = true;
		unsaved_changes = true;
	};

	ImVec2 tiny_sz(20.0f, 20.0f);
	float when_grid_px_w = static_cast<float>(grid_w) * cell_sz + (static_cast<float>(grid_w) - 1.0f) * 1.0f;
	float when_grid_px_h = static_cast<float>(grid_h) * cell_sz + (static_cast<float>(grid_h) - 1.0f) * 1.0f;

	bool eq_click_consumed = false;
	if (UI::has_attributes && s_active_eq_cell_id >= 0 && s_active_eq_target != ActiveEqTarget::None &&
		s_active_eq_rule_id == r_id && ImGui::IsMouseClicked(ImGuiMouseButton_Left) &&
		!s_active_popup_rect.Contains(io.MousePos)) {
		bool hit = false;
		int hit_dx = 0, hit_dy = 0;
		int cols = rule.max_dx - rule.min_dx + 1;
		int rows = rule.max_dy - rule.min_dy + 1;
		auto wit = s_rule_when_rect.find(r_id);
		auto tit = s_rule_then_rect.find(r_id);
		if (wit != s_rule_when_rect.end() && wit->second.Contains(io.MousePos)) {
			float rx = io.MousePos.x - wit->second.Min.x;
			float ry = io.MousePos.y - wit->second.Min.y;
			int col = std::clamp(static_cast<int>(rx / (cell_sz + 1.0f)), 0, cols - 1);
			int row = std::clamp(static_cast<int>(ry / (cell_sz + 1.0f)), 0, rows - 1);
			hit_dx = rule.min_dx + col;
			hit_dy = rule.min_dy + row;
			hit = true;
		} else if (tit != s_rule_then_rect.end() && tit->second.Contains(io.MousePos)) {
			float rx = io.MousePos.x - tit->second.Min.x;
			float ry = io.MousePos.y - tit->second.Min.y;
			int col = std::clamp(static_cast<int>(rx / (cell_sz + 1.0f)), 0, cols - 1);
			int row = std::clamp(static_cast<int>(ry / (cell_sz + 1.0f)), 0, rows - 1);
			hit_dx = rule.min_dx + col;
			hit_dy = rule.min_dy + row;
			hit = true;
		}
		if (hit) {
			eq_click_consumed = true;
			s_keep_eq_popup_open = true;
			const auto& meta = SetManager::get_current_metadata();
			if (s_active_eq_target == ActiveEqTarget::Then &&
				s_active_eq_cell_id < static_cast<int>(rule.then_actions.size()) && s_active_eq_attr_idx >= 0 &&
				s_active_eq_attr_idx < static_cast<int>(meta.attributes.size())) {
				auto& cur_ta = rule.then_actions[s_active_eq_cell_id];
				UndoManager::push_snapshot("Add Cell to Equation");
				append_cell_to_equation(cur_ta.attr_exprs[s_active_eq_attr_idx], hit_dx, hit_dy);
				rebuild_needed = true;
				unsaved_changes = true;
			} else if (s_active_eq_target == ActiveEqTarget::When &&
					   s_active_eq_cell_id < static_cast<int>(rule.when_actions.size()) && s_active_eq_attr_idx >= 0 &&
					   s_active_eq_attr_idx < static_cast<int>(meta.attributes.size())) {
				auto& cur_wa = rule.when_actions[s_active_eq_cell_id];
				UndoManager::push_snapshot("Add Cell to Equation");
				append_cell_to_equation(cur_wa.attr_exprs[s_active_eq_attr_idx], hit_dx, hit_dy);
				rebuild_needed = true;
				unsaved_changes = true;
			}
		}
	} else if (!UI::has_attributes && s_active_eq_cell_id >= 0) {
		reset_equation_state();
	}

	float btn_pair_w = tiny_sz.x * 2.0f + 2.0f;
	float left_col_btn_w = tiny_sz.x + 2.0f;
	float top_pad_x = left_col_btn_w + std::max(0.0f, (when_grid_px_w - btn_pair_w) * 0.5f);

	ImGui::BeginGroup();
	ImGui::Dummy(ImVec2(left_col_btn_w, 0.0f));
	ImGui::SameLine(0.0f, 0.0f);
	ImGui::Text("When");

	ImGui::Dummy(ImVec2(top_pad_x, 0.0f));
	ImGui::SameLine(0.0f, 0.0f);
	ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(0.0f, 0.0f));
	ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(2.0f, 2.0f));
	if (UIWidgets::button("+##top", tiny_sz)) {
		try_expand(ExpandSide::Top);
	}
	if (ImGui::IsItemHovered())
		ImGui::SetTooltip("Add row to top");
	ImGui::SameLine(0.0f, 2.0f);
	bool top_shrink_disabled = (rule.min_dy >= 0 || grid_h <= 1);
	if (top_shrink_disabled)
		ImGui::BeginDisabled();
	if (UIWidgets::button("-##top", tiny_sz)) {
		do_shrink(ExpandSide::Top);
	}
	if (ImGui::IsItemHovered())
		ImGui::SetTooltip("Remove row from top");
	if (top_shrink_disabled)
		ImGui::EndDisabled();

	ImGui::BeginGroup();
	float left_v_pad = std::max(0.0f, (when_grid_px_h - (tiny_sz.y * 2.0f + 2.0f)) * 0.5f);
	if (left_v_pad > 0.0f)
		ImGui::Dummy(ImVec2(0.0f, left_v_pad));
	if (UIWidgets::button("+##left", tiny_sz)) {
		try_expand(ExpandSide::Left);
	}
	if (ImGui::IsItemHovered())
		ImGui::SetTooltip("Add column to left");
	bool left_shrink_disabled = (rule.min_dx >= 0 || grid_w <= 1);
	if (left_shrink_disabled)
		ImGui::BeginDisabled();
	if (UIWidgets::button("-##left", tiny_sz)) {
		do_shrink(ExpandSide::Left);
	}
	if (ImGui::IsItemHovered())
		ImGui::SetTooltip("Remove column from left");
	if (left_shrink_disabled)
		ImGui::EndDisabled();
	ImGui::EndGroup();

	ImGui::SameLine(0.0f, 2.0f);

	ImGui::BeginGroup();
	ImVec2 when_cells_start = ImGui::GetCursorScreenPos();
	ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(1.0f, 1.0f));
	for (int dy = static_cast<int>(rule.min_dy); dy <= rule.max_dy; ++dy) {
		for (int dx = static_cast<int>(rule.min_dx); dx <= rule.max_dx; ++dx) {
			int c_id = rule.get_cell_idx(dx, dy);
			ImGui::PushID(c_id);

			ImGui::InvisibleButton("##wc", ImVec2(cell_sz, cell_sz));
			bool is_hovered = ImGui::IsItemHovered();
			bool btn_clicked = ImGui::IsItemClicked(ImGuiMouseButton_Left);
			bool is_right_clicked = ImGui::IsItemClicked(ImGuiMouseButton_Right);
			bool is_middle_clicked = ImGui::IsItemClicked(ImGuiMouseButton_Middle);
			ImVec2 c_min = ImGui::GetItemRectMin();
			ImVec2 c_max = ImGui::GetItemRectMax();
			bool in_cell = (io.MousePos.x >= c_min.x && io.MousePos.x < c_max.x && io.MousePos.y >= c_min.y &&
							io.MousePos.y < c_max.y);

			if (dx == 0 && dy == 0) {
				ImU32 col = IM_COL32(mat.color[0], mat.color[1], mat.color[2], 255);
				dl->AddRectFilled(c_min, c_max, col, cell_rounding);
				float lum = 0.299f * static_cast<float>(mat.color[0]) + 0.587f * static_cast<float>(mat.color[1]) +
							0.114f * static_cast<float>(mat.color[2]);
				ImU32 dot_col = (lum > 130.0f) ? IM_COL32(0, 0, 0, 180) : IM_COL32(255, 255, 255, 220);
				dl->AddCircleFilled(ImVec2((c_min.x + c_max.x) * 0.5f, (c_min.y + c_max.y) * 0.5f),
									std::max(1.5f, cell_sz * 0.14f), dot_col);
			} else {
				const auto& when_ids =
					(c_id >= 0 && c_id < static_cast<int>(rule.when.size())) ? rule.when[c_id] : std::vector<MaterialID>{};
				if (when_ids.empty()) {
					dl->AddRectFilled(c_min, c_max, IM_COL32(26, 28, 33, 255), cell_rounding);
					dl->AddCircleFilled(ImVec2((c_min.x + c_max.x) * 0.5f, (c_min.y + c_max.y) * 0.5f), 1.3f,
										IM_COL32(85, 92, 105, 160));
				} else if (when_ids.size() == 1) {
					const auto& ref_mat = MaterialManager::get_material(when_ids[0]);
					dl->AddRectFilled(c_min, c_max, IM_COL32(ref_mat.color[0], ref_mat.color[1], ref_mat.color[2], 255),
									  cell_rounding);
				} else {
					size_t num_mats = when_ids.size();
					float stripe_w = (c_max.x - c_min.x) / static_cast<float>(num_mats);
					for (size_t s = 0; s < num_mats; ++s) {
						const auto& ref_mat = MaterialManager::get_material(when_ids[s]);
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
				}
			}

			std::string popup_id = "select_material_when_" + std::to_string(r_id) + "_" + std::to_string(c_id);

			bool is_eq_picking =
				(UI::has_attributes && s_active_eq_popup_imgui_id != 0 && s_active_eq_rule_id == r_id &&
				 s_active_eq_cell_id >= 0 && s_active_eq_target != ActiveEqTarget::None &&
				 !s_active_popup_rect.Contains(io.MousePos));

			if (is_eq_picking && in_cell) {
				dl->AddRect(c_min, c_max, IM_COL32(56, 189, 248, 240), cell_rounding, 0, 2.0f);
				ImGui::SetTooltip("Click to add [%d, %d] to equation", dx, dy);
			} else if (!eq_click_consumed && !reference.is_inherited && c_id >= 0 &&
					   c_id < static_cast<int>(rule.when.size())) {
				if (is_middle_clicked) {
					s_copied_rule_cell.type = CopiedRuleCell::Type::When;
					s_copied_rule_cell.when_val = (dx == 0 && dy == 0) ? std::vector<MaterialID>{mat.id} : rule.when[c_id];
					s_copied_rule_cell.when_action = (c_id >= 0 && c_id < static_cast<int>(rule.when_actions.size()))
														 ? rule.when_actions[c_id]
														 : WhenCellAction{};
					s_copied_rule_cell.src_dx = dx;
					s_copied_rule_cell.src_dy = dy;
					s_copied_rule_cell.has_copied = true;
				} else if (is_right_clicked || (in_cell && ImGui::IsMouseDown(ImGuiMouseButton_Right))) {
					bool has_wa = (c_id < static_cast<int>(rule.when_actions.size()) &&
								   (!rule.when_actions[c_id].attr_exprs[0].empty() ||
									!rule.when_actions[c_id].attr_exprs[1].empty() ||
									!rule.when_actions[c_id].attr_exprs[2].empty()));
					if (dx != 0 || dy != 0) {
						if (!rule.when[c_id].empty() || has_wa) {
							UndoManager::push_snapshot("Clear When Cell");
							rule.when[c_id].clear();
							if (c_id < static_cast<int>(rule.when_actions.size())) {
								rule.when_actions[c_id] = WhenCellAction{};
							}
							rebuild_needed = true;
							unsaved_changes = true;
						}
					} else {
						if (has_wa) {
							UndoManager::push_snapshot("Clear Center Conditions");
							rule.when_actions[c_id] = WhenCellAction{};
							rebuild_needed = true;
							unsaved_changes = true;
						}
					}
				} else if (btn_clicked && io.KeyShift) {
					WhenCellAction shifted_action;
					bool has_copied_wa = false;
					if (s_copied_rule_cell.type == CopiedRuleCell::Type::When) {
						shifted_action = s_copied_rule_cell.when_action;
						int shift_x = dx - s_copied_rule_cell.src_dx;
						int shift_y = dy - s_copied_rule_cell.src_dy;
						if (shift_x != 0 || shift_y != 0) {
							for (auto& expr : shifted_action.attr_exprs) {
								expr = shift_expr_coords(expr, shift_x, shift_y);
							}
						}
						has_copied_wa =
							(!shifted_action.attr_exprs[0].empty() || !shifted_action.attr_exprs[1].empty() ||
							 !shifted_action.attr_exprs[2].empty());
					}

					if (dx != 0 || dy != 0) {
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
					} else {
						if (s_copied_rule_cell.type == CopiedRuleCell::Type::When && has_copied_wa) {
							UndoManager::push_snapshot("Paste Center Conditions");
							if (c_id >= static_cast<int>(rule.when_actions.size())) {
								rule.when_actions.resize(rule.total_cells());
							}
							rule.when_actions[c_id] = shifted_action;
							rebuild_needed = true;
							unsaved_changes = true;
						}
					}
				} else if (btn_clicked && !io.KeyShift) {
					ImGui::OpenPopup(popup_id.c_str());
				}
			}

			if (s_keep_eq_popup_open && s_active_eq_target == ActiveEqTarget::When && s_active_eq_cell_id == c_id &&
				s_active_eq_rule_id == r_id) {
				ImGui::OpenPopup(popup_id.c_str());
				s_keep_eq_popup_open = false;
			}

			if (ImGui::BeginPopup(popup_id.c_str())) {
				s_active_eq_target = ActiveEqTarget::When;
				s_active_eq_popup_imgui_id = ImGui::GetID(popup_id.c_str());
				s_active_eq_popup_id = popup_id;
				s_active_eq_rule_id = r_id;
				s_active_eq_cell_id = c_id;
				ImVec2 wpos = ImGui::GetWindowPos();
				ImVec2 wsz = ImGui::GetWindowSize();
				s_active_popup_rect = ImRect(wpos, ImVec2(wpos.x + wsz.x, wpos.y + wsz.y));

				if (dx == 0 && dy == 0) {
					ImGui::TextDisabled("Center Material: %s", mat.name.c_str());
				} else {
					ImVec4 neutral_col = style.Colors[ImGuiCol_FrameBg];
					if (UIWidgets::selectable_with_color("Empty / Any", neutral_col, rule.when[c_id].empty())) {
						UndoManager::push_snapshot("Select When Material");
						rule.when[c_id].clear();
						s_copied_rule_cell.type = CopiedRuleCell::Type::When;
						s_copied_rule_cell.when_val = {};
						s_copied_rule_cell.when_action = (c_id < static_cast<int>(rule.when_actions.size()))
															 ? rule.when_actions[c_id]
															 : WhenCellAction{};
						s_copied_rule_cell.src_dx = dx;
						s_copied_rule_cell.src_dy = dy;
						s_copied_rule_cell.has_copied = true;
						rebuild_needed = true;
						unsaved_changes = true;
					}
					for (const auto& m : materials) {
						bool contains_mat =
							std::find(rule.when[c_id].begin(), rule.when[c_id].end(), m.id) != rule.when[c_id].end();
						ImVec4 m_col =
							ImVec4(static_cast<float>(m.color[0]) / 255.f, static_cast<float>(m.color[1]) / 255.f,
								   static_cast<float>(m.color[2]) / 255.f, 1.0f);
						if (UIWidgets::selectable_with_color((m.name + "##wcb_" + std::to_string(r_id) + "_" +
															  std::to_string(c_id) + "_" + std::to_string(m.id))
																 .c_str(),
															 m_col, contains_mat)) {
							UndoManager::push_snapshot("Select When Material");
							if (io.KeyCtrl) {
								if (contains_mat) {
									rule.when[c_id].erase(
										std::remove(rule.when[c_id].begin(), rule.when[c_id].end(), m.id),
										rule.when[c_id].end());
								} else {
									rule.when[c_id].push_back(m.id);
								}
							} else {
								rule.when[c_id] = {m.id};
							}
							s_copied_rule_cell.type = CopiedRuleCell::Type::When;
							s_copied_rule_cell.when_val = rule.when[c_id];
							s_copied_rule_cell.when_action = (c_id < static_cast<int>(rule.when_actions.size()))
																 ? rule.when_actions[c_id]
																 : WhenCellAction{};
							s_copied_rule_cell.src_dx = dx;
							s_copied_rule_cell.src_dy = dy;
							s_copied_rule_cell.has_copied = true;
							rebuild_needed = true;
							unsaved_changes = true;
						}
					}
				}

				if (c_id >= static_cast<int>(rule.when_actions.size())) {
					rule.when_actions.resize(rule.total_cells());
				}
				auto& cur_wa = rule.when_actions[c_id];

				if (UI::has_attributes) {
					const auto& meta = SetManager::get_current_metadata();
					ImGui::Separator();
					ImGui::Text("Attribute Conditions:");
					for (size_t a_idx = 0; a_idx < meta.attributes.size(); ++a_idx) {
						const auto& attr = meta.attributes[a_idx];
						ImGui::PushID(static_cast<int>(a_idx + 3000));

						bool is_active_attr = (s_active_eq_target == ActiveEqTarget::When &&
											   s_active_eq_attr_idx == static_cast<int>(a_idx));
						if (is_active_attr) {
							ImGui::TextColored(ImVec4(0.40f, 0.85f, 1.0f, 1.0f), "%s", attr.name.c_str());
						} else {
							ImGui::Text("%s", attr.name.c_str());
						}
						if (ImGui::IsItemClicked()) {
							s_active_eq_target = ActiveEqTarget::When;
							s_active_eq_attr_idx = static_cast<int>(a_idx);
						}
						ImGui::SameLine();

						bool is_raw_editing = (s_active_eq_target == ActiveEqTarget::When &&
											   s_active_raw_edit_attr == static_cast<int>(a_idx));
						char buf[256];
						std::strncpy(buf, cur_wa.attr_exprs[a_idx].c_str(), sizeof(buf));
						buf[sizeof(buf) - 1] = '\0';

						if (is_raw_editing) {
							ImGui::SetNextItemWidth(180.0f);
							if (ImGui::InputTextWithHint("##expr_raw", "e.g. > 100, <= [0,0]", buf, sizeof(buf),
														 ImGuiInputTextFlags_EnterReturnsTrue)) {
								UndoManager::push_snapshot("Edit Attribute Condition");
								cur_wa.attr_exprs[a_idx] = buf;
								s_active_raw_edit_attr = -1;
								rebuild_needed = true;
								unsaved_changes = true;
							}
							if (cur_wa.attr_exprs[a_idx] != buf) {
								UndoManager::push_snapshot("Edit Attribute Condition");
								cur_wa.attr_exprs[a_idx] = buf;
								rebuild_needed = true;
								unsaved_changes = true;
							}
							ImGui::SameLine();
							if (ImGui::SmallButton("Done")) {
								s_active_raw_edit_attr = -1;
							}
						} else {
							float frame_w = 180.0f;
							float frame_h = ImGui::GetFrameHeight();
							ImVec2 frame_min = ImGui::GetCursorScreenPos();
							ImVec2 frame_max = ImVec2(frame_min.x + frame_w, frame_min.y + frame_h);

							ImGui::InvisibleButton("##expr_box", ImVec2(frame_w, frame_h));
							bool box_hovered = ImGui::IsItemHovered();
							bool box_double_clicked = box_hovered && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left);

							if (box_double_clicked) {
								s_active_eq_target = ActiveEqTarget::When;
								s_active_eq_attr_idx = static_cast<int>(a_idx);
								s_active_raw_edit_attr = static_cast<int>(a_idx);
							} else if (box_hovered && ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
								s_active_eq_target = ActiveEqTarget::When;
								s_active_eq_attr_idx = static_cast<int>(a_idx);
							}

							ImU32 frame_bg =
								ImGui::GetColorU32(box_hovered ? ImGuiCol_FrameBgHovered : ImGuiCol_FrameBg);
							ImU32 border_col =
								is_active_attr ? IM_COL32(56, 189, 248, 180) : ImGui::GetColorU32(ImGuiCol_Border);
							ImDrawList* popup_dl = ImGui::GetWindowDrawList();
							popup_dl->AddRectFilled(frame_min, frame_max, frame_bg, style.FrameRounding);
							popup_dl->AddRect(frame_min, frame_max, border_col, style.FrameRounding);

							const std::string& expr_str = cur_wa.attr_exprs[a_idx];
							if (expr_str.empty()) {
								ImVec2 hint_pos(frame_min.x + style.FramePadding.x, frame_min.y + style.FramePadding.y);
								popup_dl->AddText(hint_pos, ImGui::GetColorU32(ImGuiCol_TextDisabled),
												  "Double-click to edit");
							} else {
								auto segs = split_expr_segments(expr_str);
								float cur_x = frame_min.x + style.FramePadding.x;
								float text_y = frame_min.y + style.FramePadding.y;
								for (size_t seg_i = 0; seg_i < segs.size(); ++seg_i) {
									const auto& seg = segs[seg_i];
									if (!seg.is_badge) {
										ImVec2 tsz = ImGui::CalcTextSize(seg.text.c_str());
										popup_dl->AddText(ImVec2(cur_x, text_y), ImGui::GetColorU32(ImGuiCol_Text),
														  seg.text.c_str());
										cur_x += tsz.x;
									} else {
										std::string lbl = seg.badge.is_relative
															  ? fmt::format("~[{},{}]", seg.badge.dx, seg.badge.dy)
															  : fmt::format("[{},{}]", seg.badge.dx, seg.badge.dy);
										ImVec2 btsz = ImGui::CalcTextSize(lbl.c_str());
										float badge_pad = 2.0f;
										ImVec2 bmin(cur_x, frame_min.y + 2.0f);
										ImVec2 bmax(cur_x + btsz.x + badge_pad * 2.0f, frame_max.y - 2.0f);
										ImU32 badge_col = seg.badge.is_relative ? IM_COL32(230, 126, 34, 220)
																				: IM_COL32(56, 189, 248, 200);
										popup_dl->AddRectFilled(bmin, bmax, badge_col, 3.0f);
										popup_dl->AddText(ImVec2(cur_x + badge_pad, text_y),
														  IM_COL32(255, 255, 255, 255), lbl.c_str());
										cur_x += btsz.x + badge_pad * 2.0f + 2.0f;
									}
								}
							}
						}

						ImGui::SameLine();
						if (UIWidgets::button_with_icon("x##clr_when_expr", IconManager::get(IconID::Cross),
														ImVec2(18.0f, 18.0f))) {
							UndoManager::push_snapshot("Clear Attribute Condition");
							cur_wa.attr_exprs[a_idx].clear();
							rebuild_needed = true;
							unsaved_changes = true;
						}

						ImGui::PopID();
					}
				}
				ImGui::EndPopup();
			} else {
				if (s_active_eq_popup_id == popup_id && !eq_click_consumed && !s_keep_eq_popup_open) {
					reset_equation_state();
				}
			}

			const WhenCellAction& cell_wa = (c_id >= 0 && c_id < static_cast<int>(rule.when_actions.size()))
												? rule.when_actions[c_id]
												: WhenCellAction{};
			bool has_when_attr_badge =
				(!cell_wa.attr_exprs[0].empty() || !cell_wa.attr_exprs[1].empty() || !cell_wa.attr_exprs[2].empty()) &&
				UI::has_attributes;
			float bsz = std::min(cell_sz * 0.42f, 13.0f);
			if (has_when_attr_badge) {
				ImVec2 dmin(c_max.x - bsz - 1.0f, c_max.y - bsz - 1.0f);
				ImVec2 dmax(c_max.x - 1.0f, c_max.y - 1.0f);
				ImU32 badge_bg = IM_COL32(41, 128, 185, 245);
				const char* badge_glyph = "c";
				dl->AddRectFilled(dmin, dmax, badge_bg, 2.5f);
				ImVec2 txt_sz = ImGui::CalcTextSize(badge_glyph);
				ImVec2 txt_pos(dmin.x + (bsz - txt_sz.x) * 0.5f, dmin.y + (bsz - txt_sz.y) * 0.5f);
				dl->AddText(txt_pos, IM_COL32(255, 255, 255, 255), badge_glyph);
			}

			if (is_hovered) {
				dl->AddRect(c_min, c_max, IM_COL32(255, 255, 255, 240), cell_rounding, 0, 1.5f);
				std::string tip;
				if (dx == 0 && dy == 0) {
					tip = "Center cell: " + mat.name;
				} else {
					const auto& w_list = (c_id >= 0 && c_id < static_cast<int>(rule.when.size()))
											 ? rule.when[c_id]
											 : std::vector<MaterialID>{};
					if (w_list.empty()) {
						tip = "Any material";
					} else {
						for (size_t wi = 0; wi < w_list.size(); ++wi) {
							if (wi > 0)
								tip += " OR ";
							tip += MaterialManager::get_material(w_list[wi]).name;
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
				ImGui::SetTooltip("%s", tip.c_str());
			}

			if (dx < rule.max_dx) {
				ImGui::SameLine();
			}
			ImGui::PopID();
		}
	}
	ImGui::PopStyleVar();
	ImGui::EndGroup();

	ImGui::SameLine(0.0f, 2.0f);

	ImGui::BeginGroup();
	float right_v_pad = std::max(0.0f, (when_grid_px_h - (tiny_sz.y * 2.0f + 2.0f)) * 0.5f);
	if (right_v_pad > 0.0f)
		ImGui::Dummy(ImVec2(0.0f, right_v_pad));
	if (UIWidgets::button("+##right", tiny_sz)) {
		try_expand(ExpandSide::Right);
	}
	if (ImGui::IsItemHovered())
		ImGui::SetTooltip("Add column to right");
	bool right_shrink_disabled = (rule.max_dx <= 0 || grid_w <= 1);
	if (right_shrink_disabled)
		ImGui::BeginDisabled();
	if (UIWidgets::button("-##right", tiny_sz)) {
		do_shrink(ExpandSide::Right);
	}
	if (ImGui::IsItemHovered())
		ImGui::SetTooltip("Remove column from right");
	if (right_shrink_disabled)
		ImGui::EndDisabled();
	ImGui::EndGroup();

	s_rule_when_rect[r_id] =
		ImRect(when_cells_start, ImVec2(when_cells_start.x + when_grid_px_w, when_cells_start.y + when_grid_px_h));

	float bottom_pad_x = left_col_btn_w + std::max(0.0f, (when_grid_px_w - btn_pair_w) * 0.5f);
	ImGui::Dummy(ImVec2(bottom_pad_x, 0.0f));
	ImGui::SameLine(0.0f, 0.0f);
	if (UIWidgets::button("+##bot", tiny_sz)) {
		try_expand(ExpandSide::Bottom);
	}
	if (ImGui::IsItemHovered())
		ImGui::SetTooltip("Add row to bottom");
	ImGui::SameLine(0.0f, 2.0f);
	bool bot_shrink_disabled = (rule.max_dy <= 0 || grid_h <= 1);
	if (bot_shrink_disabled)
		ImGui::BeginDisabled();
	if (UIWidgets::button("-##bot", tiny_sz)) {
		do_shrink(ExpandSide::Bottom);
	}
	if (ImGui::IsItemHovered())
		ImGui::SetTooltip("Remove row from bottom");
	if (bot_shrink_disabled)
		ImGui::EndDisabled();

	ImGui::PopStyleVar(2);
	ImGui::EndGroup();

	ImGui::SameLine(0.0f, UITheme::get_spacing(0.0f));
	ImGui::BeginGroup();
	float arrow_y_offset = (tiny_sz.y + 2.0f) + std::max(0.0f, (when_grid_px_h - 14.0f) * 0.5f);
	ImGui::Dummy(ImVec2(0.0f, arrow_y_offset));
	ImGui::TextDisabled("->");
	ImGui::EndGroup();

	ImGui::SameLine(0.0f, UITheme::get_spacing(0.0f));

	ImGui::BeginGroup();
	ImGui::Text("Then");
	ImGui::Dummy(ImVec2(0.0f, tiny_sz.y + 2.0f));

	int grid_cols = rule.width();
	int grid_rows = rule.height();
	ImVec2 then_cells_start = ImGui::GetCursorScreenPos();
	ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(1.0f, 1.0f));

	for (int dy = static_cast<int>(rule.min_dy); dy <= rule.max_dy; ++dy) {
		for (int dx = static_cast<int>(rule.min_dx); dx <= rule.max_dx; ++dx) {
			int c_id = rule.get_cell_idx(dx, dy);
			ImGui::PushID(c_id + 1000);

			ImGui::InvisibleButton("##tc", ImVec2(cell_sz, cell_sz));
			bool is_hovered = ImGui::IsItemHovered();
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
			} else {
				if (dx == 0 && dy == 0) {
					dl->AddRectFilled(c_min, c_max, IM_COL32(mat.color[0], mat.color[1], mat.color[2], 120),
									  cell_rounding);
				} else {
					dl->AddRectFilled(c_min, c_max, IM_COL32(24, 26, 30, 255), cell_rounding);
				}
				float cx = (c_min.x + c_max.x) * 0.5f;
				float cy = (c_min.y + c_max.y) * 0.5f;
				float half_w_line = cell_sz * 0.20f;
				dl->AddLine(ImVec2(cx - half_w_line, cy), ImVec2(cx + half_w_line, cy), IM_COL32(215, 220, 230, 160),
							1.5f);
			}

			if (dx == 0 && dy == 0) {
				float cx = (c_min.x + c_max.x) * 0.5f;
				float cy = (c_min.y + c_max.y) * 0.5f;
				ImU32 pip_col = (then_id == MATERIAL_NONE) ? IM_COL32(245, 185, 45, 220) : IM_COL32(255, 255, 255, 200);
				dl->AddCircleFilled(ImVec2(cx, cy), std::max(1.3f, cell_sz * 0.12f), pip_col);
			}

			const std::string popup_id = "select_material_then_" + std::to_string(r_id) + "_" + std::to_string(c_id);

			bool is_eq_picking_then =
				(UI::has_attributes && s_active_eq_popup_imgui_id != 0 && s_active_eq_rule_id == r_id &&
				 s_active_eq_cell_id >= 0 && s_active_eq_target != ActiveEqTarget::None &&
				 !s_active_popup_rect.Contains(io.MousePos));

			if (is_eq_picking_then && in_cell) {
				dl->AddRect(c_min, c_max, IM_COL32(56, 189, 248, 240), cell_rounding, 0, 2.0f);
				ImGui::SetTooltip("Click to add [%d, %d] to equation", dx, dy);
			} else if (!eq_click_consumed && !reference.is_inherited && c_id >= 0 &&
					   c_id < static_cast<int>(rule.then.size())) {
				if (is_middle_clicked) {
					s_copied_rule_cell.type = CopiedRuleCell::Type::Then;
					s_copied_rule_cell.then_val = rule.then[c_id];
					s_copied_rule_cell.then_action = (c_id >= 0 && c_id < static_cast<int>(rule.then_actions.size()))
														 ? rule.then_actions[c_id]
														 : ThenCellAction{};
					s_copied_rule_cell.src_dx = dx;
					s_copied_rule_cell.src_dy = dy;
					s_copied_rule_cell.has_copied = true;
				} else if (is_right_clicked || (in_cell && ImGui::IsMouseDown(ImGuiMouseButton_Right))) {
					bool has_custom_then = (rule.then[c_id] != MATERIAL_NONE);
					if (c_id < static_cast<int>(rule.then_actions.size())) {
						const auto& ta = rule.then_actions[c_id];
						if (!ta.attr_exprs[0].empty() || !ta.attr_exprs[1].empty() || !ta.attr_exprs[2].empty()) {
							has_custom_then = true;
						}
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
							int shift_x = dx - s_copied_rule_cell.src_dx;
							int shift_y = dy - s_copied_rule_cell.src_dy;
							if (shift_x != 0 || shift_y != 0) {
								for (auto& expr : shifted_action.attr_exprs) {
									expr = shift_expr_coords(expr, shift_x, shift_y);
								}
							}
						}
						bool has_action_change =
							(s_copied_rule_cell.type == CopiedRuleCell::Type::Then &&
							 (s_copied_rule_cell.src_dx != dx || s_copied_rule_cell.src_dy != dy
								  ? (!shifted_action.attr_exprs[0].empty() || !shifted_action.attr_exprs[1].empty() ||
									 !shifted_action.attr_exprs[2].empty())
								  : (c_id < static_cast<int>(rule.then_actions.size()) &&
									 rule.then_actions[c_id] != shifted_action)));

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

			if (s_keep_eq_popup_open && s_active_eq_target == ActiveEqTarget::Then && s_active_eq_cell_id == c_id &&
				s_active_eq_rule_id == r_id) {
				ImGui::OpenPopup(popup_id.c_str());
				s_keep_eq_popup_open = false;
			}

			if (ImGui::BeginPopup(popup_id.c_str())) {
				s_active_eq_target = ActiveEqTarget::Then;
				s_active_eq_popup_imgui_id = ImGui::GetID(popup_id.c_str());
				s_active_eq_popup_id = popup_id;
				s_active_eq_rule_id = r_id;
				s_active_eq_cell_id = c_id;
				ImVec2 wpos = ImGui::GetWindowPos();
				ImVec2 wsz = ImGui::GetWindowSize();
				s_active_popup_rect = ImRect(wpos, ImVec2(wpos.x + wsz.x, wpos.y + wsz.y));

				ImVec4 neutral_col = style.Colors[ImGuiCol_FrameBg];
				if (UIWidgets::selectable_with_color("Unchanged", neutral_col, then_id == MATERIAL_NONE)) {
					UndoManager::push_snapshot("Set Then Unchanged");
					rule.then[c_id] = MATERIAL_NONE;
					s_copied_rule_cell.type = CopiedRuleCell::Type::Then;
					s_copied_rule_cell.then_val = MATERIAL_NONE;
					s_copied_rule_cell.then_action = (c_id < static_cast<int>(rule.then_actions.size()))
														 ? rule.then_actions[c_id]
														 : ThenCellAction{};
					s_copied_rule_cell.src_dx = dx;
					s_copied_rule_cell.src_dy = dy;
					s_copied_rule_cell.has_copied = true;
					rebuild_needed = true;
					unsaved_changes = true;
				}
				for (const auto& m : materials) {
					ImVec4 m_col =
						ImVec4(static_cast<float>(m.color[0]) / 255.f, static_cast<float>(m.color[1]) / 255.f,
							   static_cast<float>(m.color[2]) / 255.f, 1.0f);
					if (UIWidgets::selectable_with_color((m.name + "##tcb_" + std::to_string(r_id) + "_" +
														  std::to_string(c_id) + "_" + std::to_string(m.id))
															 .c_str(),
														 m_col, then_id == m.id)) {
						UndoManager::push_snapshot("Select Then Material");
						rule.then[c_id] = m.id;
						s_copied_rule_cell.type = CopiedRuleCell::Type::Then;
						s_copied_rule_cell.then_val = m.id;
						s_copied_rule_cell.then_action = (c_id < static_cast<int>(rule.then_actions.size()))
															 ? rule.then_actions[c_id]
															 : ThenCellAction{};
						s_copied_rule_cell.src_dx = dx;
						s_copied_rule_cell.src_dy = dy;
						s_copied_rule_cell.has_copied = true;
						rebuild_needed = true;
						unsaved_changes = true;
					}
				}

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
					ImGui::Text("Attribute Functions:");
					for (size_t a_idx = 0; a_idx < meta.attributes.size(); ++a_idx) {
						const auto& attr = meta.attributes[a_idx];
						ImGui::PushID(static_cast<int>(a_idx + 4000));

						bool is_active_attr = (s_active_eq_target == ActiveEqTarget::Then &&
											   s_active_eq_attr_idx == static_cast<int>(a_idx));
						if (is_active_attr) {
							ImGui::TextColored(ImVec4(0.40f, 0.85f, 1.0f, 1.0f), "%s =", attr.name.c_str());
						} else {
							ImGui::Text("%s =", attr.name.c_str());
						}
						if (ImGui::IsItemClicked()) {
							s_active_eq_target = ActiveEqTarget::Then;
							s_active_eq_attr_idx = static_cast<int>(a_idx);
						}
						ImGui::SameLine();

						bool is_raw_editing = (s_active_eq_target == ActiveEqTarget::Then &&
											   s_active_raw_edit_attr == static_cast<int>(a_idx));
						char buf[256];
						std::strncpy(buf, cur_ta.attr_exprs[a_idx].c_str(), sizeof(buf));
						buf[sizeof(buf) - 1] = '\0';

						if (is_raw_editing) {
							ImGui::SetNextItemWidth(180.0f);
							if (ImGui::InputTextWithHint("##expr_raw", "Click cells or enter formula", buf, sizeof(buf),
														 ImGuiInputTextFlags_EnterReturnsTrue)) {
								UndoManager::push_snapshot("Edit Attribute Function");
								cur_ta.attr_exprs[a_idx] = buf;
								s_active_raw_edit_attr = -1;
								rebuild_needed = true;
								unsaved_changes = true;
							}
							if (cur_ta.attr_exprs[a_idx] != buf) {
								UndoManager::push_snapshot("Edit Attribute Function");
								cur_ta.attr_exprs[a_idx] = buf;
								rebuild_needed = true;
								unsaved_changes = true;
							}
							ImGui::SameLine();
							if (ImGui::SmallButton("Done")) {
								s_active_raw_edit_attr = -1;
							}
						} else {
							float frame_w = 180.0f;
							float frame_h = ImGui::GetFrameHeight();
							ImVec2 frame_min = ImGui::GetCursorScreenPos();
							ImVec2 frame_max = ImVec2(frame_min.x + frame_w, frame_min.y + frame_h);

							ImGui::InvisibleButton("##expr_box", ImVec2(frame_w, frame_h));
							bool box_hovered = ImGui::IsItemHovered();
							bool box_double_clicked = box_hovered && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left);

							if (box_double_clicked) {
								s_active_eq_target = ActiveEqTarget::Then;
								s_active_eq_attr_idx = static_cast<int>(a_idx);
								s_active_raw_edit_attr = static_cast<int>(a_idx);
							} else if (box_hovered && ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
								s_active_eq_target = ActiveEqTarget::Then;
								s_active_eq_attr_idx = static_cast<int>(a_idx);
							}

							ImU32 frame_bg =
								ImGui::GetColorU32(box_hovered ? ImGuiCol_FrameBgHovered : ImGuiCol_FrameBg);
							ImU32 border_col =
								is_active_attr ? IM_COL32(56, 189, 248, 180) : ImGui::GetColorU32(ImGuiCol_Border);
							ImDrawList* popup_dl = ImGui::GetWindowDrawList();
							popup_dl->AddRectFilled(frame_min, frame_max, frame_bg, style.FrameRounding);
							popup_dl->AddRect(frame_min, frame_max, border_col, style.FrameRounding);

							const std::string& expr_str = cur_ta.attr_exprs[a_idx];
							if (expr_str.empty()) {
								ImVec2 hint_pos(frame_min.x + style.FramePadding.x, frame_min.y + style.FramePadding.y);
								popup_dl->AddText(hint_pos, ImGui::GetColorU32(ImGuiCol_TextDisabled),
												  "Double-click to edit");
							} else {
								auto segs = split_expr_segments(expr_str);
								float cur_x = frame_min.x + style.FramePadding.x;
								float text_y = frame_min.y + style.FramePadding.y;
								for (size_t seg_i = 0; seg_i < segs.size(); ++seg_i) {
									const auto& seg = segs[seg_i];
									if (!seg.is_badge) {
										ImVec2 tsz = ImGui::CalcTextSize(seg.text.c_str());
										popup_dl->AddText(ImVec2(cur_x, text_y), ImGui::GetColorU32(ImGuiCol_Text),
														  seg.text.c_str());
										cur_x += tsz.x;
									} else {
										std::string lbl = seg.badge.is_relative
															  ? fmt::format("~[{},{}]", seg.badge.dx, seg.badge.dy)
															  : fmt::format("[{},{}]", seg.badge.dx, seg.badge.dy);
										ImVec2 btsz = ImGui::CalcTextSize(lbl.c_str());
										float badge_pad = 2.0f;
										ImVec2 bmin(cur_x, frame_min.y + 2.0f);
										ImVec2 bmax(cur_x + btsz.x + badge_pad * 2.0f, frame_max.y - 2.0f);
										ImU32 badge_col = seg.badge.is_relative ? IM_COL32(230, 126, 34, 220)
																				: IM_COL32(56, 189, 248, 200);
										popup_dl->AddRectFilled(bmin, bmax, badge_col, 3.0f);
										popup_dl->AddText(ImVec2(cur_x + badge_pad, text_y),
														  IM_COL32(255, 255, 255, 255), lbl.c_str());
										cur_x += btsz.x + badge_pad * 2.0f + 2.0f;
									}
								}
							}
						}

						ImGui::SameLine();
						if (UIWidgets::button_with_icon("x##clr_expr", IconManager::get(IconID::Cross),
														ImVec2(18.0f, 18.0f))) {
							UndoManager::push_snapshot("Clear Attribute Function");
							cur_ta.attr_exprs[a_idx].clear();
							rebuild_needed = true;
							unsaved_changes = true;
						}

						ImGui::PopID();
					}
				}

				ImGui::EndPopup();
			} else {
				if (s_active_eq_popup_id == popup_id && !eq_click_consumed && !s_keep_eq_popup_open) {
					reset_equation_state();
				}
			}

			const ThenCellAction& cell_ta = (c_id >= 0 && c_id < static_cast<int>(rule.then_actions.size()))
												? rule.then_actions[c_id]
												: ThenCellAction{};
			bool has_attr_badge =
				(!cell_ta.attr_exprs[0].empty() || !cell_ta.attr_exprs[1].empty() || !cell_ta.attr_exprs[2].empty()) &&
				UI::has_attributes;

			float bsz_then = std::min(cell_sz * 0.42f, 13.0f);
			if (has_attr_badge) {
				ImVec2 dmin(c_max.x - bsz_then - 1.0f, c_max.y - bsz_then - 1.0f);
				ImVec2 dmax(c_max.x - 1.0f, c_max.y - 1.0f);
				ImU32 badge_bg = IM_COL32(142, 68, 173, 245);
				const char* badge_glyph = "f";
				dl->AddRectFilled(dmin, dmax, badge_bg, 2.5f);
				ImVec2 txt_sz = ImGui::CalcTextSize(badge_glyph);
				ImVec2 txt_pos(dmin.x + (bsz_then - txt_sz.x) * 0.5f, dmin.y + (bsz_then - txt_sz.y) * 0.5f);
				dl->AddText(txt_pos, IM_COL32(255, 255, 255, 255), badge_glyph);
			}

			if (!cell_ta.updated) {
				ImVec2 dmin(c_min.x + 1.0f, c_min.y + 1.0f);
				ImVec2 dmax(c_min.x + bsz_then + 1.0f, c_min.y + bsz_then + 1.0f);
				ImU32 badge_bg = IM_COL32(230, 126, 34, 245);
				const char* badge_glyph = "~";
				dl->AddRectFilled(dmin, dmax, badge_bg, 2.5f);
				ImVec2 txt_sz = ImGui::CalcTextSize(badge_glyph);
				ImVec2 txt_pos(dmin.x + (bsz_then - txt_sz.x) * 0.5f, dmin.y + (bsz_then - txt_sz.y) * 0.5f);
				dl->AddText(txt_pos, IM_COL32(255, 255, 255, 255), badge_glyph);
			}

			if (is_hovered) {
				dl->AddRect(c_min, c_max, IM_COL32(255, 255, 255, 240), cell_rounding, 0, 1.5f);
				std::string tip =
					(then_id == MATERIAL_NONE) ? "Unchanged" : MaterialManager::get_material(then_id).name;
				if (has_attr_badge && UI::has_attributes) {
					const auto& meta = SetManager::get_current_metadata();
					for (size_t a = 0; a < meta.attributes.size(); ++a) {
						if (!cell_ta.attr_exprs[a].empty()) {
							tip += fmt::format("\n• {} = {}", meta.attributes[a].name, cell_ta.attr_exprs[a]);
						}
					}
				}
				ImGui::SetTooltip("%s", tip.c_str());
			}

			if (dx < rule.max_dx) {
				ImGui::SameLine();
			}
			ImGui::PopID();
		}
	}
	ImGui::PopStyleVar();
	ImGui::EndGroup();

	s_rule_then_rect[r_id] =
		ImRect(then_cells_start, ImVec2(then_cells_start.x + static_cast<float>(grid_cols) * cell_sz +
											static_cast<float>(grid_cols - 1) * 1.0f,
										then_cells_start.y + static_cast<float>(grid_rows) * cell_sz +
											static_cast<float>(grid_rows - 1) * 1.0f));

	if (reference.is_inherited) {
		ImGui::EndDisabled();
	}

	if (!reference.is_inherited) {
		mat.rules[reference.index] = rule;
	}

	ImGui::EndChild();
	ImGui::PopID();
	return false;
}