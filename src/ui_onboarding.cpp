#include "ui_onboarding.hpp"

#include <fmt/format.h>
#include <imgui.h>

#include <filesystem>
#include <string>
#include <vector>

#include "config_manager.hpp"
#include "icon_manager.hpp"
#include "set_manager.hpp"
#include "toast_manager.hpp"
#include "ui_theme.hpp"
#include "ui_tutorial.hpp"
#include "ui_widgets.hpp"
#include "ui_workshop.hpp"
#include "workshop_cache.hpp"
#include "workshop_client.hpp"
#include "zip_util.hpp"

static bool s_onboarding_open = false;
static bool s_loading_sets = false;
static bool s_loaded_once = false;
static std::string s_fetch_error;
static std::vector<WorkshopItemClient> s_popular_sets;
static std::string s_activating_id;

static bool s_popup_needs_open = false;

void UIOnboarding::init() {
	const auto& cfg = ConfigManager::get_config();
	if (!cfg.ui.tutorial_completed) {
		s_onboarding_open = true;
		s_popup_needs_open = true;
		fetch_popular_sets();
	}
}

void UIOnboarding::open() {
	s_onboarding_open = true;
	s_popup_needs_open = true;
	if (s_popular_sets.empty() && !s_loading_sets) {
		fetch_popular_sets();
	}
}

void UIOnboarding::close() { s_onboarding_open = false; }

bool UIOnboarding::is_open() { return s_onboarding_open; }

void UIOnboarding::fetch_popular_sets() {
	s_loading_sets = true;
	s_fetch_error.clear();

	WorkshopClient::fetch_items("set", "popular", "", "", false,
								[](bool success, const std::vector<WorkshopItemClient>& items, int) {
									s_loading_sets = false;
									s_loaded_once = true;
									if (success) {
										s_popular_sets = items;
										if (s_popular_sets.size() > 3) {
											s_popular_sets.resize(3);
										}
										s_fetch_error.clear();
									} else {
										s_fetch_error = "Could not connect to online workshop.";
									}
								});
}

static void try_activate_set(const WorkshopItemClient& item) {
	s_activating_id = item.id;
	std::string target_dir = "./sets/" + item.title;

	if (std::filesystem::exists(target_dir) && std::filesystem::is_directory(target_dir)) {
		SetManager::set_current_set(item.title);
		s_activating_id.clear();
		s_onboarding_open = false;
		ToastManager::success(fmt::format("Switched to set '{}'!", item.title));
		return;
	}

	std::string target_zip = WorkshopCache::get_cache_path(item.id, "set", "set.zip");
	WorkshopClient::download_item(item.id, target_zip, [item, target_dir](bool success, const std::string& path) {
		s_activating_id.clear();
		if (success) {
			ZipUtil::extract_zip(path, target_dir);
			WorkshopCache::register_transient(target_dir);
			SetManager::set_workshop_info(item.title, item.id, item.set_hash, item.version, item.author);
			SetManager::mark_set_online(item.title, true);
			SetManager::set_current_set(item.title);
			s_onboarding_open = false;
			ToastManager::success(fmt::format("Activated workshop set '{}'!", item.title));
		} else {
			ToastManager::error(fmt::format("Failed to download set '{}' from workshop.", item.title));
		}
	});
}

void UIOnboarding::render() {
	if (!s_onboarding_open)
		return;

	const auto& style = ImGui::GetStyle();
	auto& cfg = ConfigManager::get_config();

	if (s_popup_needs_open) {
		ImGui::OpenPopup("Welcome to Sand3##OnboardingModal");
		s_popup_needs_open = false;
	}
	ImVec2 center = ImGui::GetMainViewport()->GetCenter();
	ImGui::SetNextWindowPos(center, ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
	ImGui::SetNextWindowSize(ImVec2(820, 640), ImGuiCond_FirstUseEver);
	ImGui::SetNextWindowSizeConstraints(ImVec2(680, 520), ImVec2(1200, 900));

	if (ImGui::BeginPopupModal("Welcome to Sand3##OnboardingModal", &s_onboarding_open, ImGuiWindowFlags_NoCollapse)) {
		ImGui::TextColored(style.Colors[ImGuiCol_HeaderActive], "SAND3 SIMULATION ENGINE");
		ImGui::SameLine(0.0f, UITheme::get_spacing());
		ImGui::TextDisabled("- Onboarding & Quickstart");

		ImGui::Spacing();
		ImGui::TextWrapped(
			"Welcome to Sand3! Sand3 is a high-performance cellular automaton sandbox with continuous physical "
			"attributes, custom reaction rules, and GPU Vulkan acceleration. Select a popular community set to try "
			"immediately, or launch the interactive walkthrough tutorial.");

		ImGui::Spacing();
		ImGui::Separator();
		ImGui::Spacing();

		float avail_w = ImGui::GetContentRegionAvail().x;
		float half_btn_w = (avail_w - style.ItemSpacing.x) * 0.5f;
		float quick_btn_h = UITheme::get_button_height(2.0f);

		if (UIWidgets::button_with_icon("Start Interactive Walkthrough", IconManager::get(IconID::Information),
										ImVec2(half_btn_w, quick_btn_h))) {
			s_onboarding_open = false;
			UITutorial::start();
		}
		if (ImGui::IsItemHovered()) {
			ImGui::SetTooltip("Launch the step-by-step interactive tutorial that highlights every interface area.");
		}

		ImGui::SameLine(0.0f, UITheme::get_spacing());
		if (UIWidgets::button_with_icon("Explore with Default Set", IconManager::get(IconID::Play),
										ImVec2(half_btn_w, quick_btn_h))) {
			s_onboarding_open = false;
		}
		if (ImGui::IsItemHovered()) {
			ImGui::SetTooltip("Jump straight into the simulation with the default material set.");
		}

		ImGui::Spacing();
		ImGui::Separator();
		ImGui::Spacing();

		ImGui::TextColored(style.Colors[ImGuiCol_Text], "Popular Sets from Community Workshop");
		ImGui::TextDisabled("Test out top-rated creations with complete materials, reaction rules, and attributes:");

		ImGui::Spacing();

		float list_h = ImGui::GetContentRegionAvail().y - 48.0f;
		ImGui::BeginChild("PopularSetsContainer", ImVec2(0.0f, list_h), false);

		if (s_loading_sets) {
			ImGui::Spacing();
			ImGui::TextDisabled("Connecting to Community Workshop and fetching popular sets...");
		} else if (!s_popular_sets.empty()) {
			float card_w = (ImGui::GetContentRegionAvail().x - style.ItemSpacing.x * 2.0f) / 3.0f;
			float card_h = ImGui::GetContentRegionAvail().y - 6.0f;

			for (size_t i = 0; i < s_popular_sets.size(); ++i) {
				if (i > 0)
					ImGui::SameLine();

				const auto& item = s_popular_sets[i];
				bool is_activating = (s_activating_id == item.id);

				ImGui::PushStyleColor(ImGuiCol_ChildBg, style.Colors[ImGuiCol_ChildBg]);
				ImGui::PushStyleColor(ImGuiCol_Border, style.Colors[ImGuiCol_Border]);
				ImGui::PushStyleVar(ImGuiStyleVar_ChildRounding, style.ChildRounding);
				ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(10.0f, 10.0f));

				ImGui::BeginChild(fmt::format("SetCard_{}", i).c_str(), ImVec2(card_w, card_h),
								  ImGuiChildFlags_Borders);

				// Thumbnail and metadata header
				ImVec2 thumb_sz(64.0f, 64.0f);
				SDL_Texture* tex = UIWorkshop::get_or_load_thumbnail(item);
				if (tex) {
					ImGui::Image((ImTextureID)tex, thumb_sz);
				} else {
					ImDrawList* dl = ImGui::GetWindowDrawList();
					ImVec2 p_min = ImGui::GetCursorScreenPos();
					ImVec2 p_max(p_min.x + thumb_sz.x, p_min.y + thumb_sz.y);
					dl->AddRectFilled(p_min, p_max, IM_COL32(16, 22, 30, 255), 4.0f);
					dl->AddRect(p_min, p_max, IM_COL32(48, 54, 61, 255), 4.0f);

					SDL_Texture* ph_tex = IconManager::get(IconID::Package);
					if (ph_tex) {
						dl->AddImage((ImTextureID)ph_tex,
									 ImVec2(p_min.x + thumb_sz.x * 0.5f - 14, p_min.y + thumb_sz.y * 0.5f - 14),
									 ImVec2(p_min.x + thumb_sz.x * 0.5f + 14, p_min.y + thumb_sz.y * 0.5f + 14));
					}
					ImGui::Dummy(thumb_sz);
				}

				ImGui::SameLine(0.0f, UITheme::get_spacing(2.0f));
				ImGui::BeginGroup();
				ImGui::TextColored(style.Colors[ImGuiCol_HeaderActive], "%s", item.title.c_str());
				ImGui::TextDisabled("by %s (v%d)", item.author.empty() ? "Anonymous" : item.author.c_str(),
									item.version);
				ImGui::TextColored(style.Colors[ImGuiCol_TextDisabled], "★ %d likes   ⬇ %d dl", item.likes_count,
								   item.downloads_count);
				ImGui::EndGroup();

				ImGui::Spacing();
				ImGui::Separator();
				ImGui::Spacing();

				float desc_h = ImGui::GetContentRegionAvail().y - 36.0f;
				ImGui::BeginChild(fmt::format("Desc_{}", i).c_str(), ImVec2(0.0f, desc_h), false);
				if (!item.description.empty()) {
					ImGui::TextWrapped("%s", item.description.c_str());
				} else {
					ImGui::TextDisabled("No description provided.");
				}
				ImGui::EndChild();

				ImGui::Spacing();

				float card_btn_h = UITheme::get_button_height(-4.0f);
				if (is_activating) {
					ImGui::BeginDisabled();
					ImGui::Button("Activating...", ImVec2(-1.0f, card_btn_h));
					ImGui::EndDisabled();
				} else {
					std::string btn_label = fmt::format("Try Set##{}", i);
					if (UIWidgets::button_with_icon(btn_label.c_str(), IconManager::get(IconID::Play),
													ImVec2(-1.0f, card_btn_h))) {
						try_activate_set(item);
					}
				}

				ImGui::EndChild();
				ImGui::PopStyleVar(2);
				ImGui::PopStyleColor(2);
			}
		} else {
			ImGui::TextDisabled("%s", s_fetch_error.empty() ? "No sets available." : s_fetch_error.c_str());
			ImGui::Spacing();
			if (ImGui::Button("Retry Connecting to Workshop", ImVec2(-1.0f, UITheme::get_button_height(-4.0f)))) {
				fetch_popular_sets();
			}
			ImGui::Spacing();
			ImGui::Separator();
			ImGui::Spacing();
			ImGui::Text("Local Material Sets:");
			const auto& all_sets = SetManager::get_sets();
			for (const auto& s : all_sets) {
				bool is_cur = (s == SetManager::get_current_set());
				if (ImGui::Selectable(fmt::format("{} {}", s, is_cur ? "(Current)" : "").c_str(), is_cur)) {
					SetManager::set_current_set(s);
					s_onboarding_open = false;
				}
			}
		}

		ImGui::EndChild();
		ImGui::Separator();

		bool comp = cfg.ui.tutorial_completed;
		if (ImGui::Checkbox("Do not show this onboarding menu on startup", &comp)) {
			cfg.ui.tutorial_completed = comp;
			ConfigManager::save();
		}

		float footer_btn_h = UITheme::get_button_height(-4.0f);
		float footer_btn_w = 120.0f;
		ImGui::SameLine(ImGui::GetWindowWidth() - footer_btn_w - style.WindowPadding.x);
		if (ImGui::Button("Start Playing", ImVec2(footer_btn_w, footer_btn_h))) {
			s_onboarding_open = false;
		}

		ImGui::EndPopup();
	}
}
