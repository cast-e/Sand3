#include "ui_save_manager.hpp"

#include <fmt/format.h>
#include <imgui.h>
#include <imgui_internal.h>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <string>
#include <vector>

#include "config_manager.hpp"
#include "grid.hpp"
#include "icon_manager.hpp"
#include "save_manager.hpp"
#include "set_manager.hpp"
#include "toast_manager.hpp"
#include "ui.hpp"
#include "ui_modals.hpp"
#include "ui_theme.hpp"
#include "ui_widgets.hpp"
#include "ui_workshop.hpp"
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

void UISaveManager::render(int forced_sidebar_tab) {
	const std::string& current_set = SetManager::get_current_set();
	Config& cfg = ConfigManager::get_config();
	ImGuiIO& io = ImGui::GetIO();

	ImGuiTabItemFlags tab_flags = 0;
	if (forced_sidebar_tab == 1) {
		tab_flags |= ImGuiTabItemFlags_SetSelected;
	}

	if (ImGui::BeginTabItem("Saves and Stamps", nullptr, tab_flags)) {
		ImGui::Spacing();

		if (ImGui::BeginTabBar("SavesSubTabBar")) {
			if (ImGui::BeginTabItem("Saves")) {
				ImGui::Spacing();
				ImGui::Text("Save Current Simulation:");
				ImGui::InputText("Save Name##save_name", UI::save_file_name_buf, sizeof(UI::save_file_name_buf));
				if (ImGui::IsItemHovered()) {
					ImGui::SetTooltip("Input a name for the save file.");
				}

				const char* comp_quality_items[] = {"Low (Fast, uncompressed attributes)", "Medium (Balanced)",
													"High (Best, compresses attributes)"};
				int comp_idx = std::clamp(static_cast<int>(cfg.compression_quality), 0, 2);
				if (ImGui::Combo("Compression##save_comp", &comp_idx, comp_quality_items,
								 IM_ARRAYSIZE(comp_quality_items))) {
					cfg.compression_quality = comp_idx;
					ConfigManager::save();
				}
				if (ImGui::IsItemHovered()) {
					ImGui::SetTooltip("Compression quality for saves. High compression compresses attribute values "
									  "too, ideal for online sharing.");
				}

				static size_t cached_save_orig_size = 0;
				static size_t cached_save_final_size = 0;
				static double last_save_est_time = -2.0;
				static int last_save_comp_quality = -1;
				static bool last_save_was_focused = false;

				bool ui_focused = ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows);
				double cur_time = ImGui::GetTime();
				if (ui_focused) {
					bool comp_changed = (comp_idx != last_save_comp_quality);
					bool just_focused = (!last_save_was_focused);
					bool timer_expired = (cur_time - last_save_est_time) > 2.0;
					if (cached_save_orig_size == 0 || comp_changed || just_focused || timer_expired) {
						SaveManager::estimate_save_size(Grid::get_width(), Grid::get_height(),
														static_cast<CompressionQuality>(comp_idx),
														cached_save_orig_size, cached_save_final_size);
						last_save_est_time = cur_time;
						last_save_comp_quality = comp_idx;
					}
				}
				last_save_was_focused = ui_focused;

				float save_reduction = cached_save_orig_size > 0
										   ? (100.0f * (1.0f - static_cast<float>(cached_save_final_size) /
																   static_cast<float>(cached_save_orig_size)))
										   : 0.0f;
				ImGui::TextDisabled("Estimated Size: %s -> %s (-%.1f%%)",
									SaveManager::format_bytes(cached_save_orig_size).c_str(),
									SaveManager::format_bytes(cached_save_final_size).c_str(), save_reduction);

				if (UIWidgets::button_with_icon("Save Simulation", IconManager::get(IconID::Save),
												ImVec2(-1, UITheme::get_button_height(0.0f)))) {
					std::string s_name = UI::save_file_name_buf;
					if (!s_name.empty()) {
						std::string fn = s_name;
						if (fn.length() < 5 || fn.substr(fn.length() - 5) != ".save") {
							fn += ".save";
						}
						std::string path = SaveManager::get_saves_directory(current_set) + fn;
						if (std::filesystem::exists(path)) {
							UIModals::open_overwrite_save(fn, current_set,
														  static_cast<CompressionQuality>(cfg.compression_quality));
						} else {
							SaveManager::save_to_file_async(s_name, current_set,
															static_cast<CompressionQuality>(cfg.compression_quality),
															[](bool success) {
																if (success) {
																	UI::save_file_name_buf[0] = '\0';
																}
															});
						}
					}
				}
				if (ImGui::IsItemHovered()) {
					ImGui::SetTooltip("Saves grid state to sets/<set>/saves/*.save");
				}

				ImGui::Separator();
				ImGui::Text("Available Saves in sets/%s/saves/:", current_set.c_str());

				auto save_files = SaveManager::get_save_files(current_set);

				float list_h = static_cast<float>(cfg.ui.save_list_height > 0 ? cfg.ui.save_list_height : 180);
				ImGui::BeginChild("SavesListScroll", ImVec2(0, list_h), true);
				float avail_w = ImGui::GetContentRegionAvail().x;
				const float btn_sz = ImGui::GetTextLineHeightWithSpacing();
				const float btn_gap = 4.0f;

				bool is_logged_in = WorkshopClient::is_logged_in();
				std::string cur_user = is_logged_in ? WorkshopClient::get_logged_in_username() : "";

				for (uint32_t i = 0; i < static_cast<uint32_t>(save_files.size()); ++i) {
					ImGui::PushID(static_cast<int>(i));
					bool is_selected = (UI::selected_save_id == static_cast<int>(i));
					const auto& sfile = save_files[i];
					std::string save_full_path = SaveManager::get_saves_directory(current_set) + sfile.filename;

					bool is_online = sfile.is_online;
					bool is_transient = WorkshopCache::is_transient(save_full_path);
					bool is_owner = is_logged_in && !sfile.author.empty() && (sfile.author == cur_user);

					std::string tag;
					if (is_online) {
						if (!sfile.workshop_id.empty()) {
							UIWorkshop::check_item_existence(sfile.workshop_id, "save", sfile.filename, current_set,
															 false);
						}
						tag = is_transient ? " [Cached]" : " [Online]";
					} else if (sfile.dimensions_differ) {
						tag = " [Diff Size]";
					}

					std::string label = fmt::format("{} ({}x{}){}", sfile.name, sfile.width, sfile.height, tag);

					std::vector<std::string> forked_sets = get_forked_sets_for(current_set);
					bool show_share = !is_online && is_logged_in;
					bool show_update = is_online && is_owner;
					bool show_download = is_online && is_transient;
					bool show_migrate = !forked_sets.empty();

					int num_buttons =
						(show_share ? 1 : 0) + (show_update ? 1 : 0) + (show_download ? 1 : 0) + (show_migrate ? 1 : 0);
					float total_btn_w =
						(num_buttons > 0)
							? (static_cast<float>(num_buttons) * btn_sz + static_cast<float>(num_buttons) * btn_gap)
							: 0.0f;
					float selectable_w = std::max(20.0f, avail_w - total_btn_w);

					if (ImGui::Selectable(label.c_str(), is_selected, 0, ImVec2(selectable_w, 0.0f))) {
						UI::selected_save_id = static_cast<int>(i);
					}
					if (is_selected && ImGui::IsMouseDoubleClicked(0)) {
						if (sfile.dimensions_differ) {
							UIModals::open_diff_size_save(sfile);
						} else {
							if (UI::has_unsaved_changes()) {
								UIModals::open_unsaved_switch("", sfile.filename);
							} else {
								SaveManager::load_from_file_async(sfile.filename, current_set, LoadPlacement::Center,
																  [](bool success, const std::string&) {
																	  if (success) {
																		  UI::set_selected_id(0);
																		  UI::set_unsaved_changes(false);
																	  }
																  });
							}
						}
					}
					if (ImGui::IsItemHovered()) {
						ImGui::SetTooltip("Double click to load.");
					}

					const ImVec2 sel_min = ImGui::GetItemRectMin();
					const float sel_h = ImGui::GetItemRectSize().y;

					if (show_share) {
						ImGui::SameLine(0, btn_gap);
						ImGui::SetCursorScreenPos(ImVec2(ImGui::GetCursorScreenPos().x, sel_min.y));
						if (UIWidgets::button_with_icon("##share_save", IconManager::get(IconID::Transmit),
														ImVec2(sel_h, sel_h))) {
							UIModals::open_workshop_share_save(sfile.filename, sfile.name, current_set,
															   static_cast<int>(sfile.width),
															   static_cast<int>(sfile.height));
						}
						if (ImGui::IsItemHovered()) {
							ImGui::SetTooltip("Share save '%s' to Community Workshop", sfile.name.c_str());
						}
					}

					if (show_update) {
						ImGui::SameLine(0, btn_gap);
						ImGui::SetCursorScreenPos(ImVec2(ImGui::GetCursorScreenPos().x, sel_min.y));
						if (UIWidgets::button_with_icon("##update_save", IconManager::get(IconID::Update),
														ImVec2(sel_h, sel_h))) {
							if (!sfile.workshop_id.empty()) {
								std::string wid = sfile.workshop_id;
								std::string wfn = sfile.filename;
								std::string wset = current_set;
								std::string wname = sfile.name;
								uint32_t wver = sfile.version;
								std::string wauth = sfile.author;
								WorkshopClient::check_item_exists(
									wid, [wset, wfn, wname, wid, wver, wauth](bool exists, int http_status) {
										if (!exists && http_status == 404) {
											SaveManager::clear_save_workshop_info(wfn, wset);
											ToastManager::warning(fmt::format(
												"Save '{}' was deleted from the workshop. Converted to local.", wname));
										} else {
											WorkshopItemClient it;
											it.id = wid;
											it.title = wname;
											it.type = "save";
											it.version = static_cast<int>(wver);
											it.author = wauth;
											WorkshopItemEditor::open_update_modal(
												it, []() { UIWorkshop::refresh_workshop_items(); });
										}
									});
							} else {
								UIModals::open_workshop_share_save(sfile.filename, sfile.name, current_set,
																   static_cast<int>(sfile.width),
																   static_cast<int>(sfile.height));
							}
						}
						if (ImGui::IsItemHovered()) {
							ImGui::SetTooltip("Update save '%s' to Community Workshop", sfile.name.c_str());
						}
					}

					if (show_download) {
						ImGui::SameLine(0, btn_gap);
						ImGui::SetCursorScreenPos(ImVec2(ImGui::GetCursorScreenPos().x, sel_min.y));
						if (UIWidgets::button_with_icon("##download_save", IconManager::get(IconID::Save),
														ImVec2(sel_h, sel_h))) {
							std::string wid = sfile.workshop_id;
							std::string wfn = sfile.filename;
							std::string wset = current_set;
							std::string wname = sfile.name;
							WorkshopClient::check_item_exists(wid, [wset, wfn, wname, wid, sfile](bool exists,
																								  int http_status) {
								if (!exists && http_status == 404) {
									SaveManager::clear_save_workshop_info(wfn, wset);
									ToastManager::warning(fmt::format(
										"Save '{}' was deleted from the workshop. Converted to local.", wname));
								} else {
									bool ok =
										WorkshopCache::promote_to_local(sfile.workshop_id, "save", sfile.name, wset);
									if (ok) {
										SaveManager::set_save_workshop_info(sfile.name, wset, sfile.workshop_id, "",
																			sfile.author, sfile.version);
										ToastManager::success("Saved to local storage!");
									}
								}
							});
						}
						if (ImGui::IsItemHovered()) {
							ImGui::SetTooltip("Download '%s' to local storage", sfile.name.c_str());
						}
					}

					if (show_migrate) {
						ImGui::SameLine(0, btn_gap);
						ImGui::SetCursorScreenPos(ImVec2(ImGui::GetCursorScreenPos().x, sel_min.y));
						if (UIWidgets::button_with_icon("##migrate_save", IconManager::get(IconID::Branch),
														ImVec2(sel_h, sel_h))) {
							UIModals::open_migrate(true, sfile.filename, sfile.name, current_set, forked_sets);
						}
						if (ImGui::IsItemHovered()) {
							ImGui::SetTooltip("Migrate save '%s' to a forked version of '%s'", sfile.name.c_str(),
											  current_set.c_str());
						}
					}

					ImGui::PopID();
				}
				ImGui::EndChild();

				float bar_h = 8.0f;
				ImVec2 cur_pos = ImGui::GetCursorScreenPos();
				ImRect h_bar_bb(cur_pos, ImVec2(cur_pos.x + avail_w, cur_pos.y + bar_h));
				ImGui::InvisibleButton("##SaveListResizeBar", ImVec2(-1, bar_h));
				bool h_hovered = ImGui::IsItemHovered();
				bool h_held = ImGui::IsItemActive();
				if (h_hovered || h_held) {
					ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeNS);
				}
				if (h_held && io.MouseDelta.y != 0.0f) {
					cfg.ui.save_list_height =
						std::clamp(cfg.ui.save_list_height + static_cast<int>(io.MouseDelta.y), 70, 600);
				}
				if (ImGui::IsItemDeactivated()) {
					ConfigManager::save();
				}
				if (h_hovered && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) {
					cfg.ui.save_list_height = 180;
					ConfigManager::save();
				}
				if (h_hovered) {
					ImGui::SetTooltip("Drag to resize save list (Double-click to reset to 180px)");
				}

				ImDrawList* w_dl = ImGui::GetWindowDrawList();
				float mid_y = std::round((h_bar_bb.Min.y + h_bar_bb.Max.y) * 0.5f);
				ImU32 line_col = h_held		 ? ImGui::GetColorU32(ImGuiCol_ButtonActive)
								 : h_hovered ? ImGui::GetColorU32(ImGuiCol_SeparatorActive)
											 : ImGui::GetColorU32(ImGuiCol_Separator);
				w_dl->AddLine(ImVec2(h_bar_bb.Min.x, mid_y), ImVec2(h_bar_bb.Max.x, mid_y), line_col,
							  h_held ? 2.0f : 1.0f);
				float mid_x = std::round((h_bar_bb.Min.x + h_bar_bb.Max.x) * 0.5f);
				ImU32 handle_col = h_held	   ? ImGui::GetColorU32(ImGuiCol_ButtonActive)
								   : h_hovered ? ImGui::GetColorU32(ImGuiCol_ButtonHovered)
											   : ImGui::GetColorU32(ImGuiCol_TextDisabled);
				w_dl->AddRectFilled(ImVec2(mid_x - 18.0f, mid_y - 2.5f), ImVec2(mid_x + 18.0f, mid_y + 2.5f),
									handle_col, 2.5f);

				ImGui::Spacing();
				float save_act_h = UITheme::get_button_height(-6.0f);
				float save_sp = UITheme::get_spacing();

				if (UI::selected_save_id >= 0 && UI::selected_save_id < static_cast<int>(save_files.size())) {
					if (UIWidgets::button_with_icon("Load", IconManager::get(IconID::Play), ImVec2(80, save_act_h))) {
						if (save_files[UI::selected_save_id].dimensions_differ) {
							UIModals::open_diff_size_save(save_files[UI::selected_save_id]);
						} else {
							if (UI::has_unsaved_changes()) {
								UIModals::open_unsaved_switch("", save_files[UI::selected_save_id].filename);
							} else {
								SaveManager::load_from_file_async(save_files[UI::selected_save_id].filename,
																  current_set, LoadPlacement::Center,
																  [](bool success, const std::string&) {
																	  if (success) {
																		  UI::set_selected_id(0);
																		  UI::set_unsaved_changes(false);
																	  }
																  });
							}
						}
					}
					if (ImGui::IsItemHovered()) {
						ImGui::SetTooltip("Load the selected save file.");
					}

					ImGui::SameLine(0.0f, save_sp);
					if (UIWidgets::button_with_icon("Copy", IconManager::get(IconID::Copy), ImVec2(80, save_act_h))) {
						std::string new_name = save_files[UI::selected_save_id].name + "_copy";
						SaveManager::duplicate_save_file(save_files[UI::selected_save_id].filename, new_name,
														 current_set);
						UI::selected_save_id = -1;
					}
					if (ImGui::IsItemHovered()) {
						ImGui::SetTooltip("Create a copy of the selected save file.");
					}

					ImGui::SameLine(0.0f, save_sp);
					ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.5f, 0.15f, 0.15f, 1.0f));
					ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.7f, 0.2f, 0.2f, 1.0f));
					ImGui::PushStyleColor(ImGuiCol_ButtonActive, ImVec4(0.5f, 0.15f, 0.15f, 1.0f));
					if (UIWidgets::button_with_icon("Delete", IconManager::get(IconID::Clear),
													ImVec2(80, save_act_h))) {
						UIModals::open_delete_save(save_files[UI::selected_save_id].filename,
												   save_files[UI::selected_save_id].name, current_set);
					}
					ImGui::PopStyleColor(3);
					if (ImGui::IsItemHovered()) {
						ImGui::SetTooltip("Delete the selected save file.");
					}
				} else {
					ImGui::TextDisabled("Select a save file to load/copy/delete");
				}

				ImGui::EndTabItem();
			}

			if (ImGui::BeginTabItem("Stamps")) {
				ImGui::Spacing();
				bool has_selection = (UI::get_selection_state() == SelectionState::Selected);
				if (has_selection) {
					ImGui::Text("Save Active Selection as Stamp Prefab:");
					static char stamp_tab_name[64] = "";
					ImGui::InputText("Stamp Name##tab_stamp", stamp_tab_name, sizeof(stamp_tab_name));

					const char* comp_quality_items[] = {"Low (Fast, uncompressed attributes)", "Medium (Balanced)",
														"High (Best, compresses attributes)"};
					int stamp_comp_idx = std::clamp(static_cast<int>(cfg.compression_quality), 0, 2);
					if (ImGui::Combo("Compression##stamp_comp", &stamp_comp_idx, comp_quality_items,
									 IM_ARRAYSIZE(comp_quality_items))) {
						cfg.compression_quality = stamp_comp_idx;
						ConfigManager::save();
					}
					if (ImGui::IsItemHovered()) {
						ImGui::SetTooltip("Compression quality for stamps. High compression compresses attribute "
										  "values too, ideal for online sharing.");
					}

					static size_t cached_stamp_orig_size = 0;
					static size_t cached_stamp_final_size = 0;
					static double last_stamp_est_time = -2.0;
					static int last_stamp_comp_quality = -1;
					static int last_sel_w = 0;
					static int last_sel_h = 0;

					const auto& selection_box = UI::get_selection_box();
					int sw = selection_box.width();
					int sh = selection_box.height();
					int sx = selection_box.min_x();
					int sy = selection_box.min_y();

					static bool last_stamp_was_focused = false;
					bool stamp_ui_focused = ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows);
					double cur_stamp_time = ImGui::GetTime();
					if (stamp_ui_focused) {
						bool stamp_comp_changed = (stamp_comp_idx != last_stamp_comp_quality);
						bool stamp_just_focused = (!last_stamp_was_focused);
						bool stamp_dim_changed = (sw != last_sel_w || sh != last_sel_h);
						bool stamp_timer_expired = (cur_stamp_time - last_stamp_est_time) > 2.0;
						if (cached_stamp_orig_size == 0 || stamp_comp_changed || stamp_just_focused ||
							stamp_dim_changed || stamp_timer_expired) {
							if (Grid::get_processing_mode() == ProcessingMode::GPU) {
								Grid::sync_from_gpu();
							}
							std::vector<Cell> est_cells(sw * sh);
							for (int y = 0; y < sh; ++y) {
								for (int x = 0; x < sw; ++x) {
									est_cells[y * sw + x] = Grid::get_cell_full_const(sx + x, sy + y);
								}
							}
							SaveManager::estimate_stamp_size(est_cells, sw, sh,
															 static_cast<CompressionQuality>(stamp_comp_idx),
															 cached_stamp_orig_size, cached_stamp_final_size);
							last_stamp_est_time = cur_stamp_time;
							last_stamp_comp_quality = stamp_comp_idx;
							last_sel_w = sw;
							last_sel_h = sh;
						}
					}
					last_stamp_was_focused = stamp_ui_focused;

					float stamp_reduction = cached_stamp_orig_size > 0
												? (100.0f * (1.0f - static_cast<float>(cached_stamp_final_size) /
																		static_cast<float>(cached_stamp_orig_size)))
												: 0.0f;
					ImGui::TextDisabled("Estimated Size: %s -> %s (-%.1f%%)",
										SaveManager::format_bytes(cached_stamp_orig_size).c_str(),
										SaveManager::format_bytes(cached_stamp_final_size).c_str(), stamp_reduction);

					if (UIWidgets::button_with_icon("Export Selection as Stamp", IconManager::get(IconID::Save),
													ImVec2(-1, UITheme::get_button_height(0.0f)))) {
						std::string st_name = stamp_tab_name;
						if (!st_name.empty()) {
							if (Grid::get_processing_mode() == ProcessingMode::GPU) {
								Grid::sync_from_gpu();
							}
							std::vector<Cell> cells_to_save(sw * sh);
							for (int y = 0; y < sh; ++y) {
								for (int x = 0; x < sw; ++x) {
									cells_to_save[y * sw + x] = Grid::get_cell_full_const(sx + x, sy + y);
								}
							}
							std::string fn = st_name;
							if (fn.length() < 6 || fn.substr(fn.length() - 6) != ".stamp") {
								fn += ".stamp";
							}
							std::string path = SaveManager::get_saves_directory(current_set) + fn;
							if (std::filesystem::exists(path)) {
								UIModals::open_overwrite_stamp(
									fn, current_set, cells_to_save, sw, sh,
									static_cast<CompressionQuality>(cfg.compression_quality));
							} else {
								SaveManager::save_stamp_to_file_async(
									st_name, current_set, cells_to_save, sw, sh,
									static_cast<CompressionQuality>(cfg.compression_quality), [](bool success) {
										if (success) {
											stamp_tab_name[0] = '\0';
										}
									});
							}
						}
					}
					if (ImGui::IsItemHovered()) {
						ImGui::SetTooltip("Saves selected grid region as a stamp prefab in sets/<set>/saves/*.stamp");
					}
				} else {
					ImGui::TextDisabled("Select an area with the Selection Tool [C] to export it as a reusable stamp.");
				}

				ImGui::Separator();
				ImGui::Text("Available Stamps in sets/%s/saves/:", current_set.c_str());

				auto stamp_files = SaveManager::get_stamp_files(current_set);

				float list_h = static_cast<float>(cfg.ui.stamp_list_height > 0 ? cfg.ui.stamp_list_height : 180);
				ImGui::BeginChild("StampsListScroll", ImVec2(0, list_h), true);
				float avail_w = ImGui::GetContentRegionAvail().x;
				const float btn_sz = ImGui::GetTextLineHeightWithSpacing();
				const float btn_gap = 4.0f;

				bool is_logged_in = WorkshopClient::is_logged_in();
				std::string cur_user = is_logged_in ? WorkshopClient::get_logged_in_username() : "";

				for (uint32_t i = 0; i < static_cast<uint32_t>(stamp_files.size()); ++i) {
					ImGui::PushID(static_cast<int>(i));
					bool is_selected = (UI::selected_stamp_id == static_cast<int>(i));
					const auto& stfile = stamp_files[i];
					std::string stamp_full_path = SaveManager::get_saves_directory(current_set) + stfile.filename;

					bool is_online = stfile.is_online;
					bool is_transient = WorkshopCache::is_transient(stamp_full_path);
					bool is_owner = is_logged_in && !stfile.author.empty() && (stfile.author == cur_user);

					std::string tag;
					if (is_online) {
						if (!stfile.workshop_id.empty()) {
							UIWorkshop::check_item_existence(stfile.workshop_id, "stamp", stfile.filename, current_set,
															 false);
						}
						tag = is_transient ? " [Cached]" : " [Online]";
					}

					std::string label = fmt::format("{} ({}x{}){}", stfile.name, stfile.width, stfile.height, tag);

					std::vector<std::string> forked_sets = get_forked_sets_for(current_set);
					bool show_share = !is_online && is_logged_in;
					bool show_update = is_online && is_owner;
					bool show_download = is_online && is_transient;
					bool show_migrate = !forked_sets.empty();

					int num_buttons =
						(show_share ? 1 : 0) + (show_update ? 1 : 0) + (show_download ? 1 : 0) + (show_migrate ? 1 : 0);
					float total_btn_w =
						(num_buttons > 0)
							? (static_cast<float>(num_buttons) * btn_sz + static_cast<float>(num_buttons) * btn_gap)
							: 0.0f;
					float selectable_w = std::max(20.0f, avail_w - total_btn_w);

					if (ImGui::Selectable(label.c_str(), is_selected, 0, ImVec2(selectable_w, 0.0f))) {
						UI::selected_stamp_id = static_cast<int>(i);
					}
					if (is_selected && ImGui::IsMouseDoubleClicked(0)) {
						SaveManager::load_stamp_from_file_async(
							stfile.filename, current_set,
							[](bool success, const std::vector<Cell>& cells, uint32_t sw, uint32_t sh) {
								if (success) {
									UI::load_stamp(cells, sw, sh);
								}
							});
					}
					if (ImGui::IsItemHovered()) {
						ImGui::SetTooltip("Double click to load.");
					}

					const ImVec2 sel_min = ImGui::GetItemRectMin();
					const float sel_h = ImGui::GetItemRectSize().y;

					if (show_share) {
						ImGui::SameLine(0, btn_gap);
						ImGui::SetCursorScreenPos(ImVec2(ImGui::GetCursorScreenPos().x, sel_min.y));
						if (UIWidgets::button_with_icon("##share_stamp", IconManager::get(IconID::Transmit),
														ImVec2(sel_h, sel_h))) {
							UIModals::open_workshop_share_stamp(stfile.filename, stfile.name, current_set,
																static_cast<int>(stfile.width),
																static_cast<int>(stfile.height));
						}
						if (ImGui::IsItemHovered()) {
							ImGui::SetTooltip("Share stamp '%s' to Community Workshop", stfile.name.c_str());
						}
					}

					if (show_update) {
						ImGui::SameLine(0, btn_gap);
						ImGui::SetCursorScreenPos(ImVec2(ImGui::GetCursorScreenPos().x, sel_min.y));
						if (UIWidgets::button_with_icon("##update_stamp", IconManager::get(IconID::Update),
														ImVec2(sel_h, sel_h))) {
							if (!stfile.workshop_id.empty()) {
								std::string wid = stfile.workshop_id;
								std::string wfn = stfile.filename;
								std::string wset = current_set;
								std::string wname = stfile.name;
								uint32_t wver = stfile.version;
								std::string wauth = stfile.author;
								WorkshopClient::check_item_exists(wid, [wset, wfn, wname, wid, wver,
																		wauth](bool exists, int http_status) {
									if (!exists && http_status == 404) {
										SaveManager::clear_stamp_workshop_info(wfn, wset);
										ToastManager::warning(fmt::format(
											"Stamp '{}' was deleted from the workshop. Converted to local.", wname));
									} else {
										WorkshopItemClient it;
										it.id = wid;
										it.title = wname;
										it.type = "stamp";
										it.version = static_cast<int>(wver);
										it.author = wauth;
										WorkshopItemEditor::open_update_modal(
											it, []() { UIWorkshop::refresh_workshop_items(); });
									}
								});
							} else {
								UIModals::open_workshop_share_stamp(stfile.filename, stfile.name, current_set,
																	static_cast<int>(stfile.width),
																	static_cast<int>(stfile.height));
							}
						}
						if (ImGui::IsItemHovered()) {
							ImGui::SetTooltip("Update stamp '%s' to Community Workshop", stfile.name.c_str());
						}
					}

					if (show_download) {
						ImGui::SameLine(0, btn_gap);
						ImGui::SetCursorScreenPos(ImVec2(ImGui::GetCursorScreenPos().x, sel_min.y));
						if (UIWidgets::button_with_icon("##download_stamp", IconManager::get(IconID::Save),
														ImVec2(sel_h, sel_h))) {
							std::string wid = stfile.workshop_id;
							std::string wfn = stfile.filename;
							std::string wset = current_set;
							std::string wname = stfile.name;
							WorkshopClient::check_item_exists(wid, [wset, wfn, wname, wid, stfile](bool exists,
																								   int http_status) {
								if (!exists && http_status == 404) {
									SaveManager::clear_stamp_workshop_info(wfn, wset);
									ToastManager::warning(fmt::format(
										"Stamp '{}' was deleted from the workshop. Converted to local.", wname));
								} else {
									bool ok =
										WorkshopCache::promote_to_local(stfile.workshop_id, "stamp", stfile.name, wset);
									if (ok) {
										SaveManager::set_stamp_workshop_info(stfile.name, wset, stfile.workshop_id, "",
																			 stfile.author, stfile.version);
										ToastManager::success("Saved stamp to local storage!");
									}
								}
							});
						}
						if (ImGui::IsItemHovered()) {
							ImGui::SetTooltip("Download '%s' to local storage", stfile.name.c_str());
						}
					}

					if (show_migrate) {
						ImGui::SameLine(0, btn_gap);
						ImGui::SetCursorScreenPos(ImVec2(ImGui::GetCursorScreenPos().x, sel_min.y));
						if (UIWidgets::button_with_icon("##migrate_stamp", IconManager::get(IconID::Branch),
														ImVec2(sel_h, sel_h))) {
							UIModals::open_migrate(false, stfile.filename, stfile.name, current_set, forked_sets);
						}
						if (ImGui::IsItemHovered()) {
							ImGui::SetTooltip("Migrate stamp '%s' to a forked version of '%s'", stfile.name.c_str(),
											  current_set.c_str());
						}
					}

					ImGui::PopID();
				}
				ImGui::EndChild();

				float bar_h = 8.0f;
				ImVec2 cur_pos = ImGui::GetCursorScreenPos();
				ImRect h_bar_bb(cur_pos, ImVec2(cur_pos.x + avail_w, cur_pos.y + bar_h));
				ImGui::InvisibleButton("##StampListResizeBar", ImVec2(-1, bar_h));
				bool h_hovered = ImGui::IsItemHovered();
				bool h_held = ImGui::IsItemActive();
				if (h_hovered || h_held) {
					ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeNS);
				}
				if (h_held && io.MouseDelta.y != 0.0f) {
					cfg.ui.stamp_list_height =
						std::clamp(cfg.ui.stamp_list_height + static_cast<int>(io.MouseDelta.y), 70, 600);
				}
				if (ImGui::IsItemDeactivated()) {
					ConfigManager::save();
				}
				if (h_hovered && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) {
					cfg.ui.stamp_list_height = 180;
					ConfigManager::save();
				}
				if (h_hovered) {
					ImGui::SetTooltip("Drag to resize stamp list (Double-click to reset to 180px)");
				}

				ImDrawList* w_dl = ImGui::GetWindowDrawList();
				float mid_y = std::round((h_bar_bb.Min.y + h_bar_bb.Max.y) * 0.5f);
				ImU32 line_col = h_held		 ? ImGui::GetColorU32(ImGuiCol_ButtonActive)
								 : h_hovered ? ImGui::GetColorU32(ImGuiCol_SeparatorActive)
											 : ImGui::GetColorU32(ImGuiCol_Separator);
				w_dl->AddLine(ImVec2(h_bar_bb.Min.x, mid_y), ImVec2(h_bar_bb.Max.x, mid_y), line_col,
							  h_held ? 2.0f : 1.0f);
				float mid_x = std::round((h_bar_bb.Min.x + h_bar_bb.Max.x) * 0.5f);
				ImU32 handle_col = h_held	   ? ImGui::GetColorU32(ImGuiCol_ButtonActive)
								   : h_hovered ? ImGui::GetColorU32(ImGuiCol_ButtonHovered)
											   : ImGui::GetColorU32(ImGuiCol_TextDisabled);
				w_dl->AddRectFilled(ImVec2(mid_x - 18.0f, mid_y - 2.5f), ImVec2(mid_x + 18.0f, mid_y + 2.5f),
									handle_col, 2.5f);

				ImGui::Spacing();
				float stamp_act_h = UITheme::get_button_height(-6.0f);
				float stamp_sp = UITheme::get_spacing();

				if (UI::selected_stamp_id >= 0 && UI::selected_stamp_id < static_cast<int>(stamp_files.size())) {
					if (UIWidgets::button_with_icon("Stamp", IconManager::get(IconID::Paste),
													ImVec2(100, stamp_act_h))) {
						SaveManager::load_stamp_from_file_async(
							stamp_files[UI::selected_stamp_id].filename, current_set,
							[](bool success, const std::vector<Cell>& cells, uint32_t sw, uint32_t sh) {
								if (success) {
									UI::load_stamp(cells, sw, sh);
								}
							});
					}
					if (ImGui::IsItemHovered()) {
						ImGui::SetTooltip("Load into clipboard and start pasting.");
					}

					ImGui::SameLine(0.0f, stamp_sp);
					ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.5f, 0.15f, 0.15f, 1.0f));
					ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.7f, 0.2f, 0.2f, 1.0f));
					ImGui::PushStyleColor(ImGuiCol_ButtonActive, ImVec4(0.5f, 0.15f, 0.15f, 1.0f));
					if (UIWidgets::button_with_icon("Delete##StampDel", IconManager::get(IconID::Clear),
													ImVec2(80, stamp_act_h))) {
						UIModals::open_delete_stamp(stamp_files[UI::selected_stamp_id].filename,
													stamp_files[UI::selected_stamp_id].name, current_set);
					}
					ImGui::PopStyleColor(3);
				} else {
					ImGui::TextDisabled("Select a stamp to paste or delete");
				}

				ImGui::EndTabItem();
			}

			ImGui::EndTabBar();
		}

		ImGui::EndTabItem();
	}
}