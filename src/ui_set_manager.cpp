#include "ui_set_manager.hpp"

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
#include "toast_manager.hpp"
#include "ui.hpp"
#include "ui_modals.hpp"
#include "ui_rule_editor.hpp"
#include "ui_theme.hpp"
#include "ui_widgets.hpp"
#include "ui_workshop.hpp"
#include "vulkan.hpp"
#include "workshop_cache.hpp"
#include "workshop_client.hpp"
#include "workshop_item_editor.hpp"

static std::vector<std::string> get_forked_sets_for(const std::string& set_name) {
	std::vector<std::string> forked_sets;
	if (set_name.empty())
		return forked_sets;

	SetMetadata orig_meta = SetManager::load_set_metadata(set_name);
	std::vector<std::string> all_sets = SetManager::get_sets();

	for (const auto& s : all_sets) {
		if (s == set_name)
			continue;
		SetMetadata s_meta = SetManager::load_set_metadata(s);
		bool is_forked = false;
		if (!s_meta.forked_from_id.empty()) {
			if (s_meta.forked_from_id == set_name ||
				(!orig_meta.workshop_id.empty() && s_meta.forked_from_id == orig_meta.workshop_id) ||
				(!orig_meta.forked_from_id.empty() && s_meta.forked_from_id == orig_meta.forked_from_id)) {
				is_forked = true;
			}
		}
		if (!is_forked && s.rfind(set_name + "_fork", 0) == 0) {
			is_forked = true;
		}
		if (is_forked) {
			forked_sets.push_back(s);
		}
	}
	return forked_sets;
}

void UISetManager::render(int forced_sidebar_tab) {
	const std::string& current_set = SetManager::get_current_set();
	Config& cfg = ConfigManager::get_config();
	ImGuiIO& io = ImGui::GetIO();

	ImGuiTabItemFlags tab_flags = 0;
	if (forced_sidebar_tab == 2) {
		tab_flags |= ImGuiTabItemFlags_SetSelected;
	}

	if (ImGui::BeginTabItem("Sets", nullptr, tab_flags)) {
		ImGui::Spacing();
		bool unsaved_changes = UI::has_unsaved_changes();

		ImGui::Text("Available Sets:");
		float list_h = static_cast<float>(cfg.ui.set_list_height > 0 ? cfg.ui.set_list_height : 200);
		ImGui::BeginChild("SetsListScroll", ImVec2(0, list_h), true);
		float avail_w = ImGui::GetContentRegionAvail().x;
		const float btn_sz = ImGui::GetTextLineHeightWithSpacing();
		const float btn_gap = 4.0f;

		bool is_logged_in = WorkshopClient::is_logged_in();
		std::string cur_user = is_logged_in ? WorkshopClient::get_logged_in_username() : "";

		for (const auto& s : SetManager::get_sets()) {
			ImGui::PushID(("set_row_" + s).c_str());
			SetMetadata s_meta = SetManager::load_set_metadata(s);
			std::string display_name = s;
			bool is_online = s_meta.is_online || SetManager::is_set_online(s);
			bool is_transient = WorkshopCache::is_transient("./sets/" + s);
			bool is_owner = is_logged_in && !s_meta.author.empty() && (s_meta.author == cur_user);

			if (is_online) {
				if (!s_meta.workshop_id.empty()) {
					UIWorkshop::check_item_existence(s_meta.workshop_id, "set", s, current_set, false);
				}
				if (is_transient) {
					display_name += " [Cached]";
				} else {
					display_name += " [Online]";
				}
			}

			bool show_share = !is_online && is_logged_in;
			bool show_update = is_online && is_owner;
			bool show_download = is_online && is_transient;

			int num_buttons = (show_share ? 1 : 0) + (show_update ? 1 : 0) + (show_download ? 1 : 0);
			float total_btn_w =
				(num_buttons > 0)
					? (static_cast<float>(num_buttons) * btn_sz + static_cast<float>(num_buttons) * btn_gap)
					: 0.0f;
			float selectable_w = std::max(20.0f, avail_w - total_btn_w);

			if (ImGui::Selectable(fmt::format("{}##selectable_set_{}", display_name, s).c_str(), s == current_set, 0,
								  ImVec2(selectable_w, 0.0f))) {
				if (s != current_set) {
					if (unsaved_changes) {
						UIModals::open_unsaved_switch(s, "");
					} else {
						SetManager::set_current_set(s);
						UI::set_selected_id(0);
					}
				}
			}
			if (ImGui::IsItemHovered()) {
				ImGui::SetTooltip("Author: %s\nDescription: %s", s_meta.author.empty() ? "None" : s_meta.author.c_str(),
								  s_meta.description.empty() ? "No description" : s_meta.description.c_str());
			}

			const ImVec2 sel_min = ImGui::GetItemRectMin();
			const float sel_h = ImGui::GetItemRectSize().y;

			if (show_share) {
				ImGui::SameLine(0, btn_gap);
				ImGui::SetCursorScreenPos(ImVec2(ImGui::GetCursorScreenPos().x, sel_min.y));
				if (UIWidgets::button_with_icon("##share_set", IconManager::get(IconID::Transmit),
												ImVec2(sel_h, sel_h))) {
					UIModals::open_workshop_share_set(s);
				}
				if (ImGui::IsItemHovered()) {
					ImGui::SetTooltip("Share set '%s' to Community Workshop", s.c_str());
				}
			}

			if (show_update) {
				ImGui::SameLine(0, btn_gap);
				ImGui::SetCursorScreenPos(ImVec2(ImGui::GetCursorScreenPos().x, sel_min.y));
				if (UIWidgets::button_with_icon("##update_set", IconManager::get(IconID::Update),
												ImVec2(sel_h, sel_h))) {
					if (!s_meta.workshop_id.empty()) {
						std::string wid = s_meta.workshop_id;
						std::string wset = s;
						WorkshopClient::check_item_exists(wid, [wset, wid, s_meta](bool exists, int http_status) {
							if (!exists && http_status == 404) {
								SetManager::clear_workshop_info(wset);
								ToastManager::warning(fmt::format("Set '{}' was deleted from the workshop.", wset));
							} else {
								WorkshopItemClient it;
								it.id = wid;
								it.title = s_meta.name.empty() ? wset : s_meta.name;
								it.description = s_meta.description;
								it.type = "set";
								it.version = static_cast<int>(s_meta.version);
								it.author = s_meta.author;
								WorkshopItemEditor::open_update_modal(it,
																	  []() { UIWorkshop::refresh_workshop_items(); });
							}
						});
					} else {
						UIModals::open_workshop_share_set(s);
					}
				}
				if (ImGui::IsItemHovered()) {
					ImGui::SetTooltip("Publish an updated version to the Community Workshop");
				}
			}

			if (show_download) {
				ImGui::SameLine(0, btn_gap);
				ImGui::SetCursorScreenPos(ImVec2(ImGui::GetCursorScreenPos().x, sel_min.y));
				if (UIWidgets::button_with_icon("##download_set", IconManager::get(IconID::Save),
												ImVec2(sel_h, sel_h))) {
					std::string wid = s_meta.workshop_id;
					std::string wset = s;
					WorkshopClient::check_item_exists(wid, [wset, wid, s_meta](bool exists, int http_status) {
						if (!exists && http_status == 404) {
							SetManager::clear_workshop_info(wset);
							ToastManager::warning(
								fmt::format("Set '{}' was deleted from the workshop. Converted to local.", wset));
						} else {
							bool ok = WorkshopCache::promote_to_local(
								s_meta.workshop_id, "set", s_meta.name.empty() ? wset : s_meta.name,
								SetManager::get_current_set(), s_meta.workshop_hash);
							if (ok) {
								SetManager::set_workshop_info(s_meta.name.empty() ? wset : s_meta.name,
															  s_meta.workshop_id, s_meta.workshop_hash, s_meta.version,
															  s_meta.author);
								ToastManager::success("Saved to local storage!");
							}
						}
					});
				}
				if (ImGui::IsItemHovered()) {
					ImGui::SetTooltip("Download '%s' to your computer", s.c_str());
				}
			}

			ImGui::PopID();
		}

		ImGui::EndChild();

		float bar_h = 8.0f;
		ImVec2 cur_pos = ImGui::GetCursorScreenPos();
		float b_avail_w = ImGui::GetContentRegionAvail().x;
		ImRect h_bar_bb(cur_pos, ImVec2(cur_pos.x + b_avail_w, cur_pos.y + bar_h));
		ImGui::InvisibleButton("##SetListResizeBar", ImVec2(-1, bar_h));
		bool h_hovered = ImGui::IsItemHovered();
		bool h_held = ImGui::IsItemActive();
		if (h_hovered || h_held) {
			ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeNS);
		}
		if (h_held && io.MouseDelta.y != 0.0f) {
			cfg.ui.set_list_height = std::clamp(cfg.ui.set_list_height + static_cast<int>(io.MouseDelta.y), 100, 600);
		}
		if (ImGui::IsItemDeactivated()) {
			ConfigManager::save();
		}
		if (h_hovered && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) {
			cfg.ui.set_list_height = 200;
			ConfigManager::save();
		}
		if (h_hovered) {
			ImGui::SetTooltip("Drag to resize set list (Double-click to reset to 200px)");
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
		w_dl->AddRectFilled(ImVec2(mid_x - 18.0f, mid_y - 2.5f), ImVec2(mid_x + 18.0f, mid_y + 2.5f), handle_col, 2.5f);

		ImGui::Spacing();
		float set_btn_h = UITheme::get_button_height(-6.0f);
		float set_spacing = UITheme::get_spacing();

		if (UIWidgets::button_with_icon("New", IconManager::get(IconID::Add), ImVec2(80, set_btn_h))) {
			UIModals::open_create_set(false);
		}
		if (ImGui::IsItemHovered()) {
			ImGui::SetTooltip("Create a new empty material set.");
		}

		ImGui::SameLine(0.0f, set_spacing);
		if (UIWidgets::button_with_icon("Copy", IconManager::get(IconID::Copy), ImVec2(80, set_btn_h))) {
			UIModals::open_create_set(true);
		}
		if (ImGui::IsItemHovered()) {
			ImGui::SetTooltip("Create a duplicate copy of the current set.");
		}

		if (is_logged_in) {
			ImGui::SameLine(0.0f, set_spacing);
			if (UIWidgets::button_with_icon("Fork", IconManager::get(IconID::Branch), ImVec2(80, set_btn_h))) {
				UIModals::open_fork_set();
				std::string def_name = current_set + "_fork";
				std::strncpy(UI::save_as_buf, def_name.c_str(), sizeof(UI::save_as_buf));
				UI::save_as_buf[sizeof(UI::save_as_buf) - 1] = '\0';
			}
			if (ImGui::IsItemHovered()) {
				ImGui::SetTooltip("Fork this set into a new set that you can modify and publish separately.");
			}
		}

		ImGui::SameLine(0.0f, set_spacing);
		if (SetManager::get_sets().size() > 1) {
			ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.5f, 0.15f, 0.15f, 1.0f));
			ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.7f, 0.2f, 0.2f, 1.0f));
			ImGui::PushStyleColor(ImGuiCol_ButtonActive, ImVec4(0.5f, 0.15f, 0.15f, 1.0f));
			if (UIWidgets::button_with_icon("Delete", IconManager::get(IconID::Clear), ImVec2(80, set_btn_h))) {
				UIModals::open_delete_set();
			}
			ImGui::PopStyleColor(3);
			if (ImGui::IsItemHovered()) {
				ImGui::SetTooltip("Delete the current set.");
			}
		} else {
			ImGui::BeginDisabled();
			UIWidgets::button_with_icon("Delete", IconManager::get(IconID::Clear), ImVec2(80, set_btn_h));
			if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
				ImGui::SetTooltip("Cannot delete the only set.");
			}
			ImGui::EndDisabled();
		}

		ImGui::Spacing();
		ImGui::Separator();
		ImGui::Spacing();

		ImGui::Text("Set Settings:");
		SetMetadata meta = SetManager::get_current_metadata();

		static char s_set_rename_buf[64] = "";
		static std::string s_last_current_set;
		if (s_last_current_set != current_set) {
			s_last_current_set = current_set;
			std::strncpy(s_set_rename_buf, current_set.c_str(), sizeof(s_set_rename_buf));
			s_set_rename_buf[sizeof(s_set_rename_buf) - 1] = '\0';
		}

		float rename_btn_w = 75.0f;
		float rename_btn_h = UITheme::get_button_height(-6.0f);
		float rename_input_w = ImGui::GetContentRegionAvail().x - rename_btn_w - UITheme::get_spacing();
		ImGui::SetNextItemWidth(std::max(100.0f, rename_input_w));
		bool enter_pressed = ImGui::InputText("##set_rename_input", s_set_rename_buf, sizeof(s_set_rename_buf),
											  ImGuiInputTextFlags_EnterReturnsTrue);
		if (ImGui::IsItemHovered()) {
			ImGui::SetTooltip("Name of this set. Click Rename or press Enter to apply.");
		}
		ImGui::SameLine(0.0f, UITheme::get_spacing());
		bool rename_clicked =
			UIWidgets::button_with_icon("Rename", IconManager::get(IconID::Save), ImVec2(rename_btn_w, rename_btn_h));
		if (enter_pressed || rename_clicked) {
			std::string new_name = sanitize_name(s_set_rename_buf);
			if (!new_name.empty() && new_name != current_set) {
				if (std::filesystem::exists("./sets/" + new_name)) {
					ToastManager::error("A set named '" + new_name + "' already exists.");
				} else if (SetManager::rename_set(current_set, new_name)) {
					ToastManager::success("Set renamed to '" + new_name + "'.");
					s_last_current_set = new_name;
					UI::set_unsaved_changes(false);
				} else {
					ToastManager::error("Failed to rename set.");
				}
			}
		}

		char s_author[128];
		std::strncpy(s_author, meta.author.c_str(), sizeof(s_author));
		s_author[sizeof(s_author) - 1] = '\0';
		if (ImGui::InputText("Author", s_author, sizeof(s_author))) {
			meta.author = s_author;
			SetManager::update_current_metadata(meta);
			UI::set_unsaved_changes(true);
		}
		if (ImGui::IsItemHovered()) {
			ImGui::SetTooltip("Name of the author of this set.");
		}

		auto filterNewline = [](ImGuiInputTextCallbackData* data) -> int {
			if (data->EventChar == '\r' || data->EventChar == '\n') {
				return true;
			}
			return false;
		};

		char s_desc[512];
		std::strncpy(s_desc, meta.description.c_str(), sizeof(s_desc));
		s_desc[sizeof(s_desc) - 1] = '\0';
		ImGui::Text("Description");
		if (ImGui::InputTextMultiline("##set_desc", s_desc, sizeof(s_desc), ImVec2(-1.0f, 150.0f),
									  ImGuiInputTextFlags_WordWrap | ImGuiInputTextFlags_CallbackCharFilter,
									  filterNewline)) {
			meta.description = s_desc;
			SetManager::update_current_metadata(meta);
			UI::set_unsaved_changes(true);
		}
		if (ImGui::IsItemHovered()) {
			ImGui::SetTooltip("Description of this set.");
		}

		ImGui::Spacing();
		ImGui::Separator();
		ImGui::Spacing();
		const auto& layout = Grid::get_cell_layout();
		ImGui::Text("Cell Bandwidth & Bit Budget:");
		ImGui::SameLine();
		ImGui::TextDisabled("(CPU: %u B/cell | GPU: %u B/cell | Save: %u b/mat, %u/%u bits)",
							layout.cpu_stride_bytes, layout.gpu_stride_u32 * 4u, layout.save_mat_bits,
							layout.total_data_bits, layout.gpu_stride_u32 * 32u - 1u);

		ImGui::Text("Bandwidth:");
		ImGui::SameLine();
		const char* bw_modes[] = {"Auto (Balanced)", "Compact (Low Memory)", "Max Precision"};
		int bw_idx = static_cast<int>(meta.bandwidth_mode);
		ImGui::SetNextItemWidth(165.0f);
		if (ImGui::Combo("##bw_mode", &bw_idx, bw_modes, IM_ARRAYSIZE(bw_modes))) {
			meta.bandwidth_mode = static_cast<CellBandwidthMode>(bw_idx);
			SetManager::update_current_metadata(meta);
			UI::set_unsaved_changes(true);
		}
		if (ImGui::IsItemHovered()) {
			ImGui::SetTooltip(
				"Controls how cell bits are allocated across materials and attributes:\n"
				"- Auto (Balanced): Fits within 32-bit GPU/CPU cells when possible, scaling up to 64-bit if needed.\n"
				"- Compact (Low Memory): Minimizes cell stride (1-8 B CPU, 4-8 B GPU) and save/stamp bit-packing.\n"
				"- Max Precision: Allocates maximum precision bits for floating-point attributes.");
		}

		ImGui::SameLine();
		ImGui::Text("Material Bits:");
		ImGui::SameLine();
		std::string mat_bits_preview =
			(meta.material_bit_override == 0)
				? fmt::format("Auto ({}b, max {})", layout.mat_bits, (1u << layout.mat_bits) - 1u)
				: fmt::format("{} bits (max {})", meta.material_bit_override,
							  (meta.material_bit_override >= 16) ? MAX_MATERIALS
																 : ((1u << meta.material_bit_override) - 1u));
		ImGui::SetNextItemWidth(155.0f);
		if (ImGui::BeginCombo("##mat_bits_override", mat_bits_preview.c_str())) {
			if (ImGui::Selectable("Auto (Fit Active Materials)", meta.material_bit_override == 0)) {
				meta.material_bit_override = 0;
				SetManager::update_current_metadata(meta);
				UI::set_unsaved_changes(true);
			}
			for (uint8_t b = 1; b <= 16; ++b) {
				uint32_t max_m = (b >= 16) ? static_cast<uint32_t>(MAX_MATERIALS) : ((1u << b) - 1u);
				std::string lbl = fmt::format("{} bits (up to {} materials)", b, max_m);
				if (ImGui::Selectable(lbl.c_str(), meta.material_bit_override == b)) {
					meta.material_bit_override = b;
					SetManager::update_current_metadata(meta);
					UI::set_unsaved_changes(true);
				}
			}
			ImGui::EndCombo();
		}
		if (ImGui::IsItemHovered()) {
			ImGui::SetTooltip(
				"Override material ID bit width (1 to 16 bits, up to 65,535 materials).\n"
				"Fewer material bits free up space in the cell word for high-precision attributes\n"
				"and reduce memory & save/stamp disk usage.");
		}

		{
			ImDrawList* dl = ImGui::GetWindowDrawList();
			const auto& style = ImGui::GetStyle();
			float bar_w = ImGui::GetContentRegionAvail().x;
			float bar_h = 18.0f;
			ImVec2 p_min = ImGui::GetCursorScreenPos();
			ImVec2 p_max(p_min.x + bar_w, p_min.y + bar_h);
			uint32_t capacity_bits = static_cast<uint32_t>(layout.cpu_stride_bytes) * 8u;
			if (UI::has_attributes) {
				capacity_bits = std::max(capacity_bits, layout.gpu_stride_u32 * 32u);
			}
			dl->AddRectFilled(p_min, p_max, ImGui::GetColorU32(ImGuiCol_FrameBg), style.FrameRounding);

			float cur_x = p_min.x;
			auto draw_segment = [&](uint8_t bits, ImGuiCol col_idx, const std::string& label) {
				if (bits == 0 || capacity_bits == 0)
					return;
				float seg_w = (static_cast<float>(bits) / static_cast<float>(capacity_bits)) * bar_w;
				ImVec2 s_min(cur_x, p_min.y);
				ImVec2 s_max(cur_x + seg_w, p_max.y);
				dl->AddRectFilled(s_min, s_max, ImGui::GetColorU32(col_idx), style.FrameRounding);
				dl->AddRect(s_min, s_max, ImGui::GetColorU32(ImGuiCol_Border), style.FrameRounding);
				ImVec2 tsz = ImGui::CalcTextSize(label.c_str());
				if (tsz.x + 6.0f <= seg_w) {
					dl->AddText(ImVec2(cur_x + (seg_w - tsz.x) * 0.5f, p_min.y + (bar_h - tsz.y) * 0.5f),
								ImGui::GetColorU32(ImGuiCol_Text), label.c_str());
				}
				cur_x += seg_w;
			};

			draw_segment(layout.mat_bits, ImGuiCol_ButtonActive, fmt::format("Mat {}b", layout.mat_bits));
			const ImGuiCol attr_cols[3] = {ImGuiCol_PlotHistogram, ImGuiCol_HeaderActive, ImGuiCol_SliderGrabActive};
			for (size_t a = 0; a < meta.attributes.size() && a < 3; ++a) {
				draw_segment(layout.attr_bits[a], attr_cols[a],
							 fmt::format("{} {}b", meta.attributes[a].name, layout.attr_bits[a]));
			}
			dl->AddRect(p_min, p_max, ImGui::GetColorU32(ImGuiCol_Border), style.FrameRounding);
			ImGui::InvisibleButton("##bit_budget_bar", ImVec2(bar_w, bar_h));
			if (ImGui::IsItemHovered()) {
				ImGui::SetTooltip(
					"Active Cell Bit Layout (%u / %u bits used):\n"
					"- Material ID: %u bits (Save packing: %u bits/cell)\n"
					"- CPU Cell Stride: %u bytes/cell\n"
					"- GPU Cell Stride: %u bytes/cell (1 bit reserved for update flag)",
					layout.total_data_bits, capacity_bits, layout.mat_bits, layout.save_mat_bits,
					layout.cpu_stride_bytes, layout.gpu_stride_u32 * 4u);
			}
		}

		ImGui::Spacing();
		ImGui::Text("Cell Attributes (%zu / 3):", meta.attributes.size());
		if (meta.attributes.empty()) {
			ImGui::TextDisabled(
				"No attributes defined. Attributes enable continuous physics (density, temperature, life).");
		} else {
			for (size_t a_idx = 0; a_idx < meta.attributes.size(); ++a_idx) {
				ImGui::PushID(static_cast<int>(a_idx + 5000));
				auto& attr = meta.attributes[a_idx];
				ImGui::Text("Slot %zu:", a_idx);
				ImGui::SameLine();

				char a_name[32];
				std::strncpy(a_name, attr.name.c_str(), sizeof(a_name));
				a_name[sizeof(a_name) - 1] = '\0';
				ImGui::SetNextItemWidth(90.0f);
				if (ImGui::InputText("##attr_name", a_name, sizeof(a_name))) {
					attr.name = a_name;
					SetManager::update_current_metadata(meta);
					UI::set_unsaved_changes(true);
				}
				if (ImGui::IsItemHovered())
					ImGui::SetTooltip("Attribute name (e.g. density, temperature, life)");

				ImGui::SameLine();
				const char* type_names[] = {"Int", "Float"};
				int type_idx = (attr.type == AttributeType::Float) ? 1 : 0;
				ImGui::SetNextItemWidth(65.0f);
				if (ImGui::Combo("##attr_type", &type_idx, type_names, IM_ARRAYSIZE(type_names))) {
					attr.type = (type_idx == 1) ? AttributeType::Float : AttributeType::Int;
					SetManager::update_current_metadata(meta);
					UI::set_unsaved_changes(true);
				}
				if (ImGui::IsItemHovered())
					ImGui::SetTooltip("Attribute data type: Integer or Floating-point");

				ImGui::SameLine();
				ImGui::Text("Min:");
				ImGui::SameLine();
				ImGui::SetNextItemWidth(65.0f);
				if (attr.type == AttributeType::Float) {
					auto f_min = static_cast<float>(attr.min_val);
					if (ImGui::InputFloat("##attr_min", &f_min, 0.0f, 0.0f, "%.1f")) {
						attr.min_val = f_min;
						SetManager::update_current_metadata(meta);
						UI::set_unsaved_changes(true);
					}
				} else {
					double d_min = attr.min_val;
					if (ImGui::InputDouble("##attr_min", &d_min, 0.0, 0.0, "%.0f")) {
						attr.min_val = d_min;
						SetManager::update_current_metadata(meta);
						UI::set_unsaved_changes(true);
					}
				}

				ImGui::SameLine();
				ImGui::Text("Max:");
				ImGui::SameLine();
				ImGui::SetNextItemWidth(65.0f);
				if (attr.type == AttributeType::Float) {
					auto f_max = static_cast<float>(attr.max_val);
					if (ImGui::InputFloat("##attr_max", &f_max, 0.0f, 0.0f, "%.1f")) {
						attr.max_val = f_max;
						SetManager::update_current_metadata(meta);
						UI::set_unsaved_changes(true);
					}
				} else {
					double d_max = attr.max_val;
					if (ImGui::InputDouble("##attr_max", &d_max, 0.0, 0.0, "%.0f")) {
						attr.max_val = d_max;
						SetManager::update_current_metadata(meta);
						UI::set_unsaved_changes(true);
					}
				}

				ImGui::SameLine();
				ImGui::Text("Def:");
				ImGui::SameLine();
				ImGui::SetNextItemWidth(65.0f);
				if (attr.type == AttributeType::Float) {
					auto f_def = static_cast<float>(attr.default_val);
					if (ImGui::InputFloat("##attr_def", &f_def, 0.0f, 0.0f, "%.1f")) {
						attr.default_val = f_def;
						SetManager::update_current_metadata(meta);
						UI::set_unsaved_changes(true);
					}
				} else {
					double d_def = attr.default_val;
					if (ImGui::InputDouble("##attr_def", &d_def, 0.0, 0.0, "%.0f")) {
						attr.default_val = d_def;
						SetManager::update_current_metadata(meta);
						UI::set_unsaved_changes(true);
					}
				}

				ImGui::SameLine();
				std::string attr_bits_lbl = (attr.bit_width == 0)
												? fmt::format("Auto ({}b)", layout.attr_bits[a_idx])
												: fmt::format("{}b", attr.bit_width);
				ImGui::SetNextItemWidth(78.0f);
				if (ImGui::BeginCombo("##attr_bits", attr_bits_lbl.c_str())) {
					if (ImGui::Selectable("Auto", attr.bit_width == 0)) {
						attr.bit_width = 0;
						SetManager::update_current_metadata(meta);
						UI::set_unsaved_changes(true);
					}
					for (uint8_t b = 1; b <= 32; ++b) {
						std::string bl = fmt::format("{} bits", b);
						if (ImGui::Selectable(bl.c_str(), attr.bit_width == b)) {
							attr.bit_width = b;
							SetManager::update_current_metadata(meta);
							UI::set_unsaved_changes(true);
						}
					}
					ImGui::EndCombo();
				}
				if (ImGui::IsItemHovered()) {
					ImGui::SetTooltip("Bit width for '%s' (Auto or 1..32 bits; active: %u bits)", attr.name.c_str(),
									  layout.attr_bits[a_idx]);
				}

				ImGui::SameLine();
				ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.5f, 0.15f, 0.15f, 1.0f));
				if (UIWidgets::button_with_icon("##DelAttr", IconManager::get(IconID::Cross), ImVec2(22.0f, 22.0f))) {
					meta.attributes.erase(meta.attributes.begin() + static_cast<int>(a_idx));
					SetManager::update_current_metadata(meta);
					MaterialManager::on_attribute_removed(a_idx);
					UI::update_attribute_status();
					UIRuleEditor::reset_equation_state();
					UI::set_unsaved_changes(true);
					ImGui::PopStyleColor();
					ImGui::PopID();
					break;
				}
				ImGui::PopStyleColor();
				if (ImGui::IsItemHovered())
					ImGui::SetTooltip("Delete this attribute");

				ImGui::PopID();
			}
		}

		if (meta.attributes.size() < 3) {
			if (UIWidgets::button_with_icon("Add Attribute", IconManager::get(IconID::Add),
											ImVec2(120.0f, UITheme::get_button_height(-6.0f)))) {
				AttributeDefinition new_attr;
				new_attr.name = "attr" + std::to_string(meta.attributes.size());
				new_attr.min_val = 0;
				new_attr.max_val = 255;
				new_attr.default_val = 0;
				meta.attributes.push_back(new_attr);
				SetManager::update_current_metadata(meta);
				UI::update_attribute_status();
				UI::set_unsaved_changes(true);
			}
			if (ImGui::IsItemHovered())
				ImGui::SetTooltip("Add a new cell attribute to this set (max 3)");
		}

		if (UI::has_attributes) {
			const auto& cur_meta = SetManager::get_current_metadata();
			ImGui::Spacing();
			ImGui::Separator();
			ImGui::Spacing();
			ImGui::Text("Heatmap Gradient Palettes:");

			static int s_selected_heatmap_attr = 0;
			if (s_selected_heatmap_attr >= static_cast<int>(meta.attributes.size())) {
				s_selected_heatmap_attr = 0;
			}

			if (meta.attributes.size() > 1) {
				ImGui::Text("Select Attribute Heatmap:");
				ImGui::SameLine();
				std::string preview = meta.attributes[s_selected_heatmap_attr].name;
				ImGui::SetNextItemWidth(140.0f);
				if (ImGui::BeginCombo("##hm_attr_select", preview.c_str())) {
					for (size_t a = 0; a < meta.attributes.size(); ++a) {
						if (ImGui::Selectable(meta.attributes[a].name.c_str(), s_selected_heatmap_attr == static_cast<int>(a))) {
							s_selected_heatmap_attr = static_cast<int>(a);
						}
					}
					ImGui::EndCombo();
				}
				ImGui::SameLine();
			}

			float reset_btn_sz = ImGui::GetFrameHeight();
			float g_avail_w = ImGui::GetContentRegionAvail().x;
			if (g_avail_w > reset_btn_sz) {
				ImGui::SetCursorPosX(ImGui::GetCursorPosX() + g_avail_w - reset_btn_sz);
			}

			auto& selected_attr = meta.attributes[s_selected_heatmap_attr];
			auto hm_min = static_cast<float>(selected_attr.min_val);
			auto hm_max = static_cast<float>(selected_attr.max_val);
			if (UIWidgets::button_with_icon("##reset_heatmap_grad", IconManager::get(IconID::ColorWheel),
											ImVec2(reset_btn_sz, reset_btn_sz))) {
				selected_attr.heatmap_gradient = ColorGradient::default_heatmap(hm_min, hm_max);
				SetManager::update_current_metadata(meta);
				Vulkan::update_rules();
				Grid::draw();
				Grid::refresh_gpu_display();
				UI::set_unsaved_changes(true);
			}
			if (ImGui::IsItemHovered()) {
				ImGui::SetTooltip("Reset %s to default heatmap colors", selected_attr.name.c_str());
			}

			std::string grad_widget_id = "##cfg_heatmap_grad_" + std::to_string(s_selected_heatmap_attr);
			if (UIWidgets::gradient_editor(grad_widget_id.c_str(), selected_attr.heatmap_gradient, hm_min, hm_max)) {
				SetManager::update_current_metadata(meta);
				Vulkan::update_rules();
				Grid::draw();
				Grid::refresh_gpu_display();
				UI::set_unsaved_changes(true);
			}
		}

		ImGui::Spacing();
		if (UIWidgets::button_with_icon("Save Current Set", IconManager::get(IconID::Save),
										ImVec2(-1, UITheme::get_button_height(0.0f)))) {
			std::string new_name = sanitize_name(s_set_rename_buf);
			if (!new_name.empty() && new_name != current_set) {
				if (std::filesystem::exists("./sets/" + new_name)) {
					ToastManager::error("A set named '" + new_name + "' already exists. Could not rename.");
				} else {
					SetManager::rename_set(current_set, new_name);
					s_last_current_set = new_name;
				}
			}
			SetManager::update_current_metadata(meta);
			SetManager::save_current_set();
			ToastManager::success("Set '" + SetManager::get_current_set() + "' saved successfully!");
		}
		if (ImGui::IsItemHovered()) {
			ImGui::SetTooltip("Saves all materials and set configuration.");
		}

		ImGui::EndTabItem();
	}
}