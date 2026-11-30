#include "ui_material_editor.hpp"

#include <fmt/format.h>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <string>
#include <vector>

#include "config_manager.hpp"
#include "gradient.hpp"
#include "grid.hpp"
#include "icon_manager.hpp"
#include "material_manager.hpp"
#include "sanitize.hpp"
#include "set_manager.hpp"
#include "ui.hpp"
#include "ui_modals.hpp"
#include "ui_rule_editor.hpp"
#include "ui_theme.hpp"
#include "ui_widgets.hpp"
#include "undo_manager.hpp"

void UIMaterialEditor::render(int forced_sidebar_tab) {
	std::vector<MaterialDefinition>& materials = MaterialManager::get_materials();
	auto& cfg = ConfigManager::get_config();
	ImGuiIO& io = ImGui::GetIO();

	ImGuiTabItemFlags tab_flags = 0;
	if (forced_sidebar_tab == 0) {
		tab_flags |= ImGuiTabItemFlags_SetSelected;
	}

	if (ImGui::BeginTabItem("Materials", nullptr, tab_flags)) {
		ImGui::Spacing();
		bool rebuild_needed = false;
		bool unsaved_changes = false;

		MaterialID selected_id = UI::get_selected_id();

		if (ImGui::CollapsingHeader("Materials List", ImGuiTreeNodeFlags_DefaultOpen)) {
			auto list_h = static_cast<float>(cfg.ui.material_list_height > 0 ? cfg.ui.material_list_height : 150);
			ImVec2 m_list_min = ImGui::GetCursorScreenPos();
			ImVec2 m_list_max = ImVec2(m_list_min.x + ImGui::GetContentRegionAvail().x, m_list_min.y + list_h);
			UI::set_material_list_bounds(m_list_min, m_list_max);

			ImGui::BeginChild("MaterialsListScroll", ImVec2(0, list_h), true);

			auto render_mat_row = [&](size_t i) {
				const auto& m_item = materials[i];
				ImVec4 color =
					ImVec4(static_cast<float>(m_item.color[0]) / 255.f, static_cast<float>(m_item.color[1]) / 255.f,
						   static_cast<float>(m_item.color[2]) / 255.f, 1.f);
				if (UIWidgets::selectable_with_color((m_item.name + "##" + std::to_string(i)).c_str(), color,
													 selected_id == m_item.id)) {
					selected_id = m_item.id;
					UI::set_selected_id(selected_id);
				}
				if (ImGui::IsItemHovered()) {
					size_t total_rules = m_item.count_total_rules();
					std::string sc = UI::get_effective_material_shortcut(m_item.id);
					if (!sc.empty()) {
						ImGui::SetTooltip("Has %zu rule%s\nShortcut: %s", total_rules, (total_rules == 1 ? "" : "s"),
										  sc.c_str());
					} else {
						ImGui::SetTooltip("Has %zu rule%s", total_rules, (total_rules == 1 ? "" : "s"));
					}
				}
			};

			if (materials.size() > 64) {
				ImGuiListClipper clipper;
				clipper.Begin(static_cast<int>(materials.size()));
				while (clipper.Step()) {
					for (int row = clipper.DisplayStart; row < clipper.DisplayEnd; ++row) {
						size_t idx =
							(static_cast<size_t>(row) + 1 < materials.size()) ? static_cast<size_t>(row) + 1 : 0;
						render_mat_row(idx);
					}
				}
			} else {
				for (size_t i = 1; i < materials.size(); ++i) {
					render_mat_row(i);
				}
				if (!materials.empty()) {
					render_mat_row(0);
				}
			}

			ImGui::EndChild();

			float bar_h = 8.0f;
			ImVec2 cur_pos = ImGui::GetCursorScreenPos();
			float avail_w = ImGui::GetContentRegionAvail().x;
			ImRect h_bar_bb(cur_pos, ImVec2(cur_pos.x + avail_w, cur_pos.y + bar_h));
			ImGui::InvisibleButton("##MatListResizeBar", ImVec2(-1, bar_h));
			bool h_hovered = ImGui::IsItemHovered();
			bool h_held = ImGui::IsItemActive();
			if (h_hovered || h_held) {
				ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeNS);
			}
			if (h_held && io.MouseDelta.y != 0.0f) {
				cfg.ui.material_list_height =
					std::clamp(cfg.ui.material_list_height + static_cast<int>(io.MouseDelta.y), 70, 600);
			}
			if (ImGui::IsItemDeactivated()) {
				ConfigManager::save();
			}
			if (h_hovered && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) {
				cfg.ui.material_list_height = 150;
				ConfigManager::save();
			}
			if (h_hovered) {
				ImGui::SetTooltip("Drag to resize material list (Double-click to reset to 150px)");
			}

			ImDrawList* w_dl = ImGui::GetWindowDrawList();
			float mid_y = std::round((h_bar_bb.Min.y + h_bar_bb.Max.y) * 0.5f);
			ImU32 line_col = h_held		 ? ImGui::GetColorU32(ImGuiCol_ButtonActive)
							 : h_hovered ? ImGui::GetColorU32(ImGuiCol_SeparatorActive)
										 : ImGui::GetColorU32(ImGuiCol_Separator);
			w_dl->AddLine(ImVec2(h_bar_bb.Min.x, mid_y), ImVec2(h_bar_bb.Max.x, mid_y), line_col, h_held ? 2.0f : 1.0f);
			float mid_x = std::round((h_bar_bb.Min.x + h_bar_bb.Max.x) * 0.5f);
			ImU32 handle_col = h_held	   ? ImGui::GetColorU32(ImGuiCol_ButtonActive)
							   : h_hovered ? ImGui::GetColorU32(ImGuiCol_ButtonHovered)
										   : ImGui::GetColorU32(ImGuiCol_TextDisabled);
			w_dl->AddRectFilled(ImVec2(mid_x - 18.0f, mid_y - 2.5f), ImVec2(mid_x + 18.0f, mid_y + 2.5f), handle_col,
								2.5f);

			ImGui::Spacing();
			const bool at_max = materials.size() >= MAX_MATERIALS;
			float mat_action_h = UITheme::get_button_height(-6.0f);
			float mat_spacing = UITheme::get_spacing();

			if (at_max) {
				ImGui::BeginDisabled();
			}
			if (UIWidgets::button_with_icon("New", IconManager::get(IconID::Add), ImVec2(80, mat_action_h))) {
				UndoManager::push_snapshot("New Material");
				MaterialDefinition new_mat;
				std::string base_name = "material_" + std::to_string(materials.size());
				std::string unique_name = base_name;
				int name_counter = 1;
				while (!MaterialManager::is_valid_name(unique_name)) {
					unique_name = "material_" + std::to_string(materials.size() + (name_counter++));
				}
				new_mat.name = unique_name;
				new_mat.color = {255, 255, 255};
				const auto& cur_set_meta = SetManager::get_current_metadata();
				for (size_t a = 0; a < MAX_ATTRIBUTES && a < cur_set_meta.attributes.size(); ++a) {
					new_mat.default_attributes[a] = cur_set_meta.attributes[a].default_val;
					float a_min = static_cast<float>(cur_set_meta.attributes[a].min_val);
					float a_max = static_cast<float>(cur_set_meta.attributes[a].max_val);
					new_mat.attr_color_modifiers[a].gradient = ColorGradient::create_default(a_min, a_max);
				}
				const MaterialID id = MaterialManager::add_material(new_mat);
				selected_id = id;
				UI::set_selected_id(selected_id);
				unsaved_changes = true;
			}
			if (at_max) {
				if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
					ImGui::SetTooltip("Already at maximum material capacity.");
				}
				ImGui::EndDisabled();
			} else {
				if (ImGui::IsItemHovered()) {
					ImGui::SetTooltip("Create a new material.");
				}
			}

			ImGui::SameLine(0.0f, mat_spacing);

			if (at_max) {
				ImGui::BeginDisabled();
			}
			if (UIWidgets::button_with_icon("Copy", IconManager::get(IconID::Copy), ImVec2(80, mat_action_h))) {
				UndoManager::push_snapshot("Copy Material");
				MaterialDefinition duplicated_mat = MaterialManager::get_material(selected_id);
				std::string base_name = duplicated_mat.name + "_copy";
				std::string unique_name = base_name;
				int copy_counter = 1;
				while (!MaterialManager::is_valid_name(unique_name)) {
					unique_name = base_name + "_" + std::to_string(copy_counter++);
				}
				duplicated_mat.name = unique_name;
				const MaterialID id = MaterialManager::add_material(duplicated_mat);
				selected_id = id;
				UI::set_selected_id(selected_id);
				unsaved_changes = true;
			}
			if (at_max) {
				if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
					ImGui::SetTooltip("Already at maximum material capacity.");
				}
				ImGui::EndDisabled();
			} else {
				if (ImGui::IsItemHovered()) {
					ImGui::SetTooltip("Duplicate the selected material.");
				}
			}

			ImGui::SameLine(0.0f, mat_spacing);
			bool disabled = selected_id == 0;
			if (disabled) {
				ImGui::BeginDisabled();
			}
			ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.5f, 0.15f, 0.15f, 1.0f));
			ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.7f, 0.2f, 0.2f, 1.0f));
			ImGui::PushStyleColor(ImGuiCol_ButtonActive, ImVec4(0.5f, 0.15f, 0.15f, 1.0f));
			if (UIWidgets::button_with_icon("Delete", IconManager::get(IconID::Clear), ImVec2(80, mat_action_h))) {
				UIModals::open_delete_material(selected_id, MaterialManager::get_material(selected_id).name);
			}
			ImGui::PopStyleColor(3);
			if (disabled) {
				ImGui::EndDisabled();
				if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
					ImGui::SetTooltip("The default material cannot be deleted.");
				}
			} else if (ImGui::IsItemHovered()) {
				ImGui::SetTooltip("Remove the selected material.");
			}
		}

		ImGui::Separator();

		if (MaterialManager::get_material(selected_id).id != selected_id) {
			selected_id = 0;
			UI::set_selected_id(selected_id);
		}
		auto& mat = const_cast<MaterialDefinition&>(MaterialManager::get_material(selected_id));

		if (ImGui::CollapsingHeader("Basic Properties", ImGuiTreeNodeFlags_DefaultOpen)) {
			char name_buf[128];
			std::strncpy(name_buf, mat.name.c_str(), sizeof(name_buf));
			name_buf[sizeof(name_buf) - 1] = '\0';
			if (ImGui::InputText("Name", name_buf, sizeof(name_buf))) {
				std::string new_name = name_buf;
				new_name = sanitize_name(new_name);
				if (MaterialManager::is_valid_name(new_name) && new_name != mat.name) {
					UndoManager::push_snapshot("Rename Material");
					MaterialManager::update_material_name(selected_id, new_name);
					unsaved_changes = true;
				}
			}
			if (ImGui::IsItemHovered()) {
				ImGui::SetTooltip("Rename the material configuration.");
			}

			static bool s_color_edit_snapshot_pushed = false;
			float col[3] = {static_cast<float>(mat.color[0]) / 255.f, static_cast<float>(mat.color[1]) / 255.f,
							static_cast<float>(mat.color[2]) / 255.f};
			if (ImGui::ColorEdit3("Color", col)) {
				if (!s_color_edit_snapshot_pushed) {
					UndoManager::push_snapshot("Edit Material Color");
					s_color_edit_snapshot_pushed = true;
				}
				mat.color[0] = static_cast<uint8_t>(col[0] * 255.f);
				mat.color[1] = static_cast<uint8_t>(col[1] * 255.f);
				mat.color[2] = static_cast<uint8_t>(col[2] * 255.f);
				unsaved_changes = true;
				MaterialManager::update_material_color(selected_id, mat);
			}
			if (!ImGui::IsItemActive()) {
				s_color_edit_snapshot_pushed = false;
			}
			if (ImGui::IsItemHovered()) {
				ImGui::SetTooltip("Pick color for this material in the simulator.");
			}

			std::string current_parent =
				(mat.inherits_from == MATERIAL_NONE) ? "None" : MaterialManager::get_material(mat.inherits_from).name;
			if (ImGui::BeginCombo("Inherit From", current_parent.c_str())) {
				if (ImGui::Selectable("None", mat.inherits_from == MATERIAL_NONE)) {
					UndoManager::push_snapshot("Set Inheritance");
					MaterialManager::set_material_inheritance(selected_id, MATERIAL_NONE);
					rebuild_needed = true;
					unsaved_changes = true;
				}
				for (const auto& other_mat : materials) {
					if (other_mat.id != selected_id && other_mat.name != mat.name) {
						bool is_selected = (mat.inherits_from == other_mat.id);
						ImVec4 o_col(static_cast<float>(other_mat.color[0]) / 255.f,
									 static_cast<float>(other_mat.color[1]) / 255.f,
									 static_cast<float>(other_mat.color[2]) / 255.f, 1.0f);
						if (UIWidgets::selectable_with_color(other_mat.name.c_str(), o_col, is_selected)) {
							if (mat.inherits_from != other_mat.id) {
								bool target_has_rules = false;
								MaterialID curr = other_mat.id;
								while (curr != MATERIAL_NONE) {
									const auto& p = MaterialManager::get_material(curr);
									if (p.id != curr)
										break;
																	if (p.has_any_rules()) {
									target_has_rules = true;
									break;
								}
									curr = p.inherits_from;
								}
								if (selected_id == 0 && target_has_rules) {
									UIModals::open_empty_rule_warning(other_mat.id);
								} else {
									UndoManager::push_snapshot("Set Inheritance");
									MaterialManager::set_material_inheritance(selected_id, other_mat.id);
									rebuild_needed = true;
									unsaved_changes = true;
								}
							}
						}
					}
				}
				ImGui::EndCombo();
			}
			if (ImGui::IsItemHovered()) {
				ImGui::SetTooltip("Dynamically inherits rules from the selected parent material.");
			}

			if (UI::has_attributes) {
				const auto& cur_set_meta = SetManager::get_current_metadata();
				ImGui::Spacing();
				ImGui::Text("Default Attributes:");
				for (size_t a_idx = 0; a_idx < cur_set_meta.attributes.size(); ++a_idx) {
					const auto& attr = cur_set_meta.attributes[a_idx];
					std::string label = attr.name + "##def_attr_" + std::to_string(a_idx);
					if (attr.type == AttributeType::Float) {
						float val = static_cast<float>(mat.default_attributes[a_idx]);
						if (ImGui::InputFloat(label.c_str(), &val, 1.0f, 10.0f, "%.2f")) {
							UndoManager::push_snapshot("Edit Default Attribute");
							val = std::clamp(val, static_cast<float>(attr.min_val), static_cast<float>(attr.max_val));
							mat.default_attributes[a_idx] = val;
							unsaved_changes = true;
						}
					} else {
						int val = static_cast<int>(mat.default_attributes[a_idx]);
						if (ImGui::InputInt(label.c_str(), &val, 1, 10)) {
							UndoManager::push_snapshot("Edit Default Attribute");
							val = std::clamp(val, static_cast<int>(attr.min_val), static_cast<int>(attr.max_val));
							mat.default_attributes[a_idx] = val;
							unsaved_changes = true;
						}
					}
					if (ImGui::IsItemHovered()) {
						std::string tt = fmt::format("Default {} for newly placed {} cells ({}..{})", attr.name,
													 mat.name, attr.min_val, attr.max_val);
						ImGui::SetTooltip("%s", tt.c_str());
					}
				}
			}
		}

		if (UI::has_attributes) {
			const auto& cur_set_meta = SetManager::get_current_metadata();
			ImGui::Separator();

			if (ImGui::CollapsingHeader("Attribute Color Modifiers", ImGuiTreeNodeFlags_DefaultOpen)) {
				for (size_t a_idx = 0; a_idx < cur_set_meta.attributes.size(); ++a_idx) {
					const auto& attr = cur_set_meta.attributes[a_idx];
					auto& cmod = mat.attr_color_modifiers[a_idx];
					ImGui::PushID(static_cast<int>(a_idx + 8800));
					bool enabled = cmod.enabled;
					ImGui::Text("%s", attr.name.c_str());
					ImGui::SameLine(0.0f, UITheme::get_spacing());
					if (UIWidgets::custom_checkbox(("##cmod_en_" + attr.name).c_str(), &enabled, IconID::ColorWheel,
												   "Enable continuous color modification based on this attribute")) {
						UndoManager::push_snapshot("Toggle Color Modifier");
						cmod.enabled = enabled;
						rebuild_needed = true;
						unsaved_changes = true;
					}
					if (enabled) {
						ImGui::Indent(18.0f);
						float a_min = static_cast<float>(attr.min_val);
						float a_max = static_cast<float>(attr.max_val);
						if (UIWidgets::gradient_editor(("##cmod_grad_" + attr.name).c_str(), cmod.gradient, a_min,
													   a_max)) {
							UndoManager::push_snapshot("Edit Color Modifier Gradient");
							rebuild_needed = true;
							unsaved_changes = true;
						}
						ImGui::Unindent(18.0f);
					}
					ImGui::PopID();
				}
			}
		}

		ImGui::Spacing();
		ImGui::SeparatorText("Rules");

		mat.sync_rule_order();

		size_t effective_rule_count = 0;
		for (size_t e_i = 0; e_i < mat.rule_order.size(); ++e_i) {
			RuleEntry eff = mat.get_effective_entry(e_i);
			effective_rule_count += eff.count_rules();
		}
		ImGui::Text("Rules (%zu)", effective_rule_count);
		ImGui::SameLine(0.0f, UITheme::get_spacing());

		if (UIWidgets::button_with_icon("Add Rule", IconManager::get(IconID::Add))) {
			if (selected_id == 0 && !mat.has_any_rules()) {
				UIModals::open_empty_rule_warning(MATERIAL_NONE);
			} else {
				UndoManager::push_snapshot("Add Rule");
				RuleDefinition new_rule;
				new_rule.init_default(selected_id);
				mat.rule_entries.emplace_back(RuleEntry::make_rule(new_rule));
				mat.rule_order.emplace_back(false, mat.rule_entries.size() - 1);
				rebuild_needed = true;
				unsaved_changes = true;
			}
		}
		if (ImGui::IsItemHovered()) {
			ImGui::SetTooltip("Create a new standalone rule.");
		}

		ImGui::SameLine(0.0f, UITheme::get_spacing());
		if (UIWidgets::button_with_icon("Add Group", IconManager::get(IconID::Branch))) {
			if (selected_id == 0 && !mat.has_any_rules()) {
				UIModals::open_empty_rule_warning(MATERIAL_NONE);
			} else {
				UndoManager::push_snapshot("Add Rule Group");
				RuleGroupDefinition new_grp;
				new_grp.name = "Rule Group";
				new_grp.order = RuleGroupOrder::Random;
				mat.rule_entries.emplace_back(RuleEntry::make_group(new_grp));
				mat.rule_order.emplace_back(false, mat.rule_entries.size() - 1);
				rebuild_needed = true;
				unsaved_changes = true;
			}
		}
		if (ImGui::IsItemHovered()) {
			ImGui::SetTooltip("Create a Rule Group to run multiple rules in random order (or organize them together).");
		}

		ImGui::BeginChild("RulesScroll", ImVec2(0, 0), true);
		for (int e_id = 0; e_id < static_cast<int>(mat.rule_order.size()); ++e_id) {
			RuleReference reference = mat.rule_order[e_id];
			float btn_size = UITheme::get_button_height();
			if (UIRuleEditor::render_rule_entry(e_id, reference, mat, materials, rebuild_needed, unsaved_changes,
												btn_size)) {
				break;
			}
		}

		UIRuleEditor::handle_bottom_drop_target(mat, rebuild_needed, unsaved_changes);
		ImGui::EndChild();

		if (rebuild_needed) {
			MaterialManager::update_material_rules(selected_id, mat);
			Grid::draw_material(selected_id);
		}
		if (unsaved_changes) {
			UI::set_unsaved_changes(true);
		}

		ImGui::EndTabItem();
	}
}