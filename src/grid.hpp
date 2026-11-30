#pragma once

#include <algorithm>
#include <array>
#include <atomic>
#include <barrier>
#include <cmath>
#include <cstring>
#include <memory>
#include <thread>
#include <vector>

#include "material_manager.hpp"

struct Cell {
	MaterialID material = 0;
	std::array<float, MAX_ATTRIBUTES> attrs = {};

	[[nodiscard]] MaterialID get_material() const noexcept { return material; }
	void set_material(MaterialID m) noexcept { material = m; }

	[[nodiscard]] float get_attr_f(size_t idx) const noexcept {
		return (idx < MAX_ATTRIBUTES) ? attrs[idx] : 0.0f;
	}
	void set_attr_f(size_t idx, float val) noexcept;

	[[nodiscard]] int32_t get_attr(size_t idx) const noexcept {
		return static_cast<int32_t>(std::round(get_attr_f(idx)));
	}
	void set_attr(size_t idx, int32_t val) noexcept {
		set_attr_f(idx, static_cast<float>(val));
	}

	bool operator==(const Cell& o) const noexcept {
		return material == o.material && attrs == o.attrs;
	}
	bool operator!=(const Cell& o) const noexcept { return !(*this == o); }
};

[[nodiscard]] inline uint32_t compute_cell_color(const RuntimeMaterial& rm, const Cell& cell) {
	if (!rm.has_color_modifiers || rm.color_modifiers.empty()) {
		return rm.packed_color;
	}
	float r = static_cast<float>(rm.base_color[0]);
	float g = static_cast<float>(rm.base_color[1]);
	float b = static_cast<float>(rm.base_color[2]);
	for (const auto& cmod : rm.color_modifiers) {
		float val = cell.get_attr_f(cmod.attr_index);
		auto col = cmod.gradient.sample(val);
		float alpha = col[3];
		r = col[0] * 255.0f * alpha + r * (1.0f - alpha);
		g = col[1] * 255.0f * alpha + g * (1.0f - alpha);
		b = col[2] * 255.0f * alpha + b * (1.0f - alpha);
	}
	uint8_t cr = static_cast<uint8_t>(std::clamp(r, 0.0f, 255.0f));
	uint8_t cg = static_cast<uint8_t>(std::clamp(g, 0.0f, 255.0f));
	uint8_t cb = static_cast<uint8_t>(std::clamp(b, 0.0f, 255.0f));
	return (255u << 24) | (cb << 16) | (cg << 8) | cr;
}

inline uint32_t compute_cell_color_raw(const RuntimeMaterial& rm, const float* cell_attrs, uint8_t attr_count) {
	if (!rm.has_color_modifiers || rm.color_modifiers.empty() || !cell_attrs || attr_count == 0) {
		return rm.packed_color;
	}
	float r = static_cast<float>(rm.base_color[0]);
	float g = static_cast<float>(rm.base_color[1]);
	float b = static_cast<float>(rm.base_color[2]);
	for (const auto& cmod : rm.color_modifiers) {
		float val = (cmod.attr_index < attr_count) ? cell_attrs[cmod.attr_index] : 0.0f;
		auto col = cmod.gradient.sample(val);
		float alpha = col[3];
		r = col[0] * 255.0f * alpha + r * (1.0f - alpha);
		g = col[1] * 255.0f * alpha + g * (1.0f - alpha);
		b = col[2] * 255.0f * alpha + b * (1.0f - alpha);
	}
	uint8_t cr = static_cast<uint8_t>(std::clamp(r, 0.0f, 255.0f));
	uint8_t cg = static_cast<uint8_t>(std::clamp(g, 0.0f, 255.0f));
	uint8_t cb = static_cast<uint8_t>(std::clamp(b, 0.0f, 255.0f));
	return (255u << 24) | (cb << 16) | (cg << 8) | cr;
}

enum class ProcessingMode : int { CPU = 0, GPU = 1 };

struct LineSpan {
	int y;
	int x0;
	int x1;
};

class Grid {
public:
	Grid() = delete;

	static void init();
	static void shutdown();
	static Cell make_empty_cell();

	[[nodiscard]] static uint32_t get_width() { return width; }
	[[nodiscard]] static uint32_t get_height() { return height; }
	[[nodiscard]] static uint32_t get_size() { return width * height; }
	[[nodiscard]] static uint32_t get_num_strips_y() { return (height + 16 - 1) / 16; }

	static bool resize(uint32_t new_width, uint32_t new_height, bool preserve_content = true);

	static void configure_threads(uint32_t thread_count);

private:
	static void worker_thread(uint32_t thread_id);
	static void update_strip_1d(uint32_t sy, bool reverse_x, bool reverse_y, uint32_t& local_changed);
	static bool apply_compiled_rules(const std::vector<CompiledRuleGroup>& rule_groups, uint32_t cx, uint32_t cy,
									 bool is_fast_path, uint32_t& local_changed);
	static bool try_apply_rule_fast(const CompiledRuleVariant& rule, uint32_t center_id, uint32_t& local_changed);
	static bool try_apply_rule_safe(const CompiledRuleVariant& rule, uint32_t x, uint32_t y, uint32_t& local_changed);
	static bool try_apply_rule_dynamic(const CompiledRuleVariant& rule, uint32_t x, uint32_t y,
									   uint32_t& local_changed);

public:
	static void update();
	static void draw();

	static void draw_material(uint32_t id);

	[[nodiscard]] static MaterialID get_cell(uint32_t x, uint32_t y);
	[[nodiscard]] static Cell get_cell_full(uint32_t x, uint32_t y);
	[[nodiscard]] static Cell get_cell_full_const(uint32_t x, uint32_t y);
	[[nodiscard]] static Cell inspect_cell(uint32_t x, uint32_t y);
	static void set_hovered_cell(int x, int y) {
		hovered_cell_x = x;
		hovered_cell_y = y;
	}
	[[nodiscard]] static int get_hovered_cell_x() { return hovered_cell_x; }
	[[nodiscard]] static int get_hovered_cell_y() { return hovered_cell_y; }

	static void set_cell(uint32_t x, uint32_t y, MaterialID material);
	static void set_cell_full(uint32_t x, uint32_t y, const Cell& cell);
	static void clear();
	static void restore_state(const std::vector<MaterialID>& state);
	static void restore_state_full(const std::vector<Cell>& state);
	[[nodiscard]] static std::vector<MaterialID> get_all_cells();
	[[nodiscard]] static std::vector<Cell> get_all_cells_full();

	[[nodiscard]] static ProcessingMode get_processing_mode() { return processing_mode; }
	static void set_processing_mode(ProcessingMode preset);

	[[nodiscard]] static uint32_t get_thread_count() { return num_active_threads; }

	[[nodiscard]] static uint32_t get_changed_cells();
	[[nodiscard]] static uint64_t get_sim_step_count() { return sim_step_count; }
	[[nodiscard]] static uint64_t get_mutation_id() { return mutation_id; }
	static void remap_materials(const std::vector<MaterialID>& old_to_new);

	static void sync_to_gpu();
	static void sync_from_gpu();
	static void ensure_cpu_synced_from_gpu();
	static bool is_cpu_synced_with_gpu() { return cpu_synced_with_gpu; }
	static void keep_awake_gpu();
	static void refresh_gpu_display();
	static bool get_gpu_needs_upload() { return gpu_needs_upload; }
	static void set_gpu_needs_upload(bool val) { gpu_needs_upload = val; }

	static void set_cell_material_only(uint32_t x, uint32_t y, MaterialID material);
	static void adjust_cell_attr(uint32_t x, uint32_t y, uint8_t attr_idx, float delta_or_val, bool set_exact = false);
	static void paint_material_spans(const std::vector<LineSpan>& spans, MaterialID material, bool air_mask,
									 bool overwrite_attributes);
	static void paint_attribute_spans(const std::vector<LineSpan>& spans, uint8_t attr_idx, float delta_or_val,
									  bool set_exact, bool continuous, uint32_t stroke_id,
									  std::vector<uint32_t>& stroke_tracker);
	static bool is_cell_updated(uint32_t idx) { return idx < updated_cells.size() && updated_cells[idx] != 0; }
	static void set_cell_updated(uint32_t idx, bool val) {
		if (idx < updated_cells.size()) {
			updated_cells[idx] = val ? 1 : 0;
		}
	}

	static uint8_t get_attr_count() noexcept { return attr_count; }
	static uint32_t get_attr_types() noexcept { return attr_types; }
	static uint32_t get_gpu_stride_u32() noexcept { return 1u + static_cast<uint32_t>(attr_count); }
	static void update_attr_layout();

	static uint8_t attr_count;
	static uint32_t attr_types;
	static std::array<float, MAX_ATTRIBUTES> attr_min;
	static std::array<float, MAX_ATTRIBUTES> attr_max;

	static inline Cell read_cell_at(uint32_t idx) noexcept {
		Cell c{};
		c.material = cells[idx];
		if (attr_count > 0) {
			const float* src = &cell_attrs[static_cast<size_t>(idx) * attr_count];
			for (uint8_t a = 0; a < attr_count; ++a) {
				c.attrs[a] = src[a];
			}
		}
		return c;
	}

	static inline void write_cell_at(uint32_t idx, const Cell& c) noexcept {
		cells[idx] = c.material;
		if (attr_count > 0) {
			float* dst = &cell_attrs[static_cast<size_t>(idx) * attr_count];
			for (uint8_t a = 0; a < attr_count; ++a) {
				dst[a] = c.attrs[a];
			}
		}
	}

	static const std::vector<MaterialID>& get_raw_materials() noexcept { return cells; }
	static std::vector<MaterialID>& get_raw_materials_mut() noexcept { return cells; }
	static const std::vector<float>& get_raw_attrs() noexcept { return cell_attrs; }
	static std::vector<float>& get_raw_attrs_mut() noexcept { return cell_attrs; }

	static int get_heatmap_mode() { return heatmap_attr_index; }
	static void set_heatmap_mode(int attr_idx);
	static bool get_heatmap_logarithmic() { return heatmap_logarithmic; }
	static bool is_heatmap_logarithmic() { return heatmap_logarithmic; }
	static void set_heatmap_logarithmic(bool log_mode);
	static bool get_heatmap_custom_range() { return heatmap_custom_range; }
	static bool is_heatmap_custom_range() { return heatmap_custom_range; }
	static void set_heatmap_custom_range(bool custom_range);
	static float get_heatmap_view_min() { return heatmap_view_min; }
	static void set_heatmap_view_min(float v_min);
	static float get_heatmap_view_max() { return heatmap_view_max; }
	static void set_heatmap_view_max(float v_max);

	static uint32_t get_cell_display_color(const Cell& c);

	struct RuleReachInfo {
		int static_neg_x = 0;
		int static_pos_x = 0;
		int static_neg_y = 0;
		int static_pos_y = 0;
		int fixed_neg_x = 0;
		int fixed_pos_x = 0;
		int fixed_neg_y = 0;
		int fixed_pos_y = 0;
		bool has_dynamic_rules = false;
		bool has_non_local_dyn = false;
	};

	static void set_rule_reach(const RuleReachInfo& info) {
		rule_reach = info;
		max_rule_radius_x = std::max({1, info.static_neg_x, info.static_pos_x});
		max_rule_radius_y = std::max({1, info.static_neg_y, info.static_pos_y});
	}
	static const RuleReachInfo& get_rule_reach() { return rule_reach; }

	static void set_max_rule_radius(int rx, int ry) {
		max_rule_radius_x = std::max(1, rx);
		max_rule_radius_y = std::max(1, ry);
	}
	static int get_max_rule_radius_x() { return max_rule_radius_x; }
	static int get_max_rule_radius_y() { return max_rule_radius_y; }

private:
	static void resize_storage_buffers(size_t cell_count, uint8_t num_attrs);

	static uint32_t width;
	static uint32_t height;
	static int max_rule_radius_x;
	static int max_rule_radius_y;
	static RuleReachInfo rule_reach;

	static ProcessingMode processing_mode;
	static std::vector<MaterialID> cells;
	static std::vector<MaterialID> next_cells;
	static std::vector<float> cell_attrs;
	static std::vector<float> next_cell_attrs;
	static std::vector<uint8_t> updated_cells;

	static uint32_t num_active_threads;
	static std::unique_ptr<std::barrier<>> start_barrier;
	static std::unique_ptr<std::barrier<>> copy_barrier;
	static std::unique_ptr<std::barrier<>> done_barrier;
	static std::unique_ptr<std::barrier<>> phase_barrier;
	static std::vector<std::thread> workers;
	static std::atomic<bool> shutdown_flag;
	static std::atomic<uint32_t> frame_changed;

	static bool gpu_data_valid;
	static bool gpu_needs_upload;
	static bool cpu_synced_with_gpu;
	static uint64_t sim_step_count;
	static uint64_t mutation_id;
	static int hovered_cell_x;
	static int hovered_cell_y;
	static int heatmap_attr_index;
	static bool heatmap_logarithmic;
	static bool heatmap_custom_range;
	static float heatmap_view_min;
	static float heatmap_view_max;
};

inline void Cell::set_attr_f(size_t idx, float val) noexcept {
	if (idx >= MAX_ATTRIBUTES)
		return;
	bool is_float = ((Grid::attr_types >> idx) & 1u) != 0u;
	attrs[idx] = is_float ? val : std::round(val);
}
