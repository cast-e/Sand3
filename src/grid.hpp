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

enum class AttributeLayout : uint8_t { Layout_3x16 = 0, Layout_1x32 = 1, Layout_1x32_1x16 = 2 };

struct CellBitLayout {
	uint8_t mat_bits = 8;
	uint8_t save_mat_bits = 8;
	uint8_t attr_count = 0;
	std::array<uint8_t, 3> attr_bits = {0, 0, 0};
	std::array<uint8_t, 3> attr_offsets = {8, 8, 8};
	std::array<float, 3> attr_min = {0.0f, 0.0f, 0.0f};
	std::array<float, 3> attr_max = {255.0f, 255.0f, 255.0f};
	uint8_t total_data_bits = 8;
	uint8_t cpu_stride_bytes = 1;
	uint8_t gpu_stride_u32 = 1;
	uint32_t attr_types = 0;

	bool operator==(const CellBitLayout& o) const noexcept {
		return mat_bits == o.mat_bits && save_mat_bits == o.save_mat_bits && attr_count == o.attr_count &&
			   attr_bits == o.attr_bits && attr_offsets == o.attr_offsets && attr_min == o.attr_min &&
			   attr_max == o.attr_max && total_data_bits == o.total_data_bits &&
			   cpu_stride_bytes == o.cpu_stride_bytes && gpu_stride_u32 == o.gpu_stride_u32 &&
			   attr_types == o.attr_types;
	}
	bool operator!=(const CellBitLayout& o) const noexcept { return !(*this == o); }

	[[nodiscard]] uint32_t pack_attr_offsets() const noexcept {
		return static_cast<uint32_t>(attr_offsets[0]) | (static_cast<uint32_t>(attr_offsets[1]) << 8u) |
			   (static_cast<uint32_t>(attr_offsets[2]) << 16u);
	}
	[[nodiscard]] uint32_t pack_attr_bits() const noexcept {
		return static_cast<uint32_t>(attr_bits[0]) | (static_cast<uint32_t>(attr_bits[1]) << 8u) |
			   (static_cast<uint32_t>(attr_bits[2]) << 16u);
	}
};

inline uint16_t float_to_half(float f) {
	uint32_t x;
	std::memcpy(&x, &f, sizeof(x));
	uint32_t sign = (x >> 16) & 0x8000;
	int32_t exp = static_cast<int32_t>((x >> 23) & 0xFF) - 127 + 15;
	uint32_t mant = x & 0x7FFFFF;
	if (exp <= 0) {
		if (exp < -10)
			return static_cast<uint16_t>(sign);
		mant = (mant | 0x800000) >> (1 - exp);
		return static_cast<uint16_t>(sign | ((mant + 0x1000) >> 13));
	} else if (exp >= 31) {
		return static_cast<uint16_t>(sign | 0x7C00);
	}
	return static_cast<uint16_t>(sign | (exp << 10) | ((mant + 0x1000) >> 13));
}

inline float half_to_float(uint16_t h) {
	uint32_t sign = (h & 0x8000) << 16;
	int32_t exp = (h >> 10) & 0x1F;
	uint32_t mant = h & 0x3FF;
	uint32_t x;
	if (exp == 0) {
		if (mant == 0) {
			x = sign;
		} else {
			exp = 1;
			while ((mant & 0x400) == 0) {
				mant <<= 1;
				exp--;
			}
			mant &= 0x3FF;
			x = sign | ((exp - 15 + 127) << 23) | (mant << 13);
		}
	} else if (exp == 31) {
		x = sign | 0x7F800000 | (mant << 13);
	} else {
		x = sign | ((exp - 15 + 127) << 23) | (mant << 13);
	}
	float f;
	std::memcpy(&f, &x, sizeof(f));
	return f;
}

struct alignas(8) Cell {
	uint64_t raw = 0;

	[[nodiscard]] MaterialID get_material() const noexcept;
	[[nodiscard]] MaterialID get_material(const CellBitLayout& layout) const noexcept;
	void set_material(MaterialID m) noexcept;
	void set_material(MaterialID m, const CellBitLayout& layout) noexcept;

	[[nodiscard]] float get_attr_f(size_t idx) const noexcept;
	[[nodiscard]] float get_attr_f(size_t idx, const CellBitLayout& layout) const noexcept;
	void set_attr_f(size_t idx, float val) noexcept;
	void set_attr_f(size_t idx, float val, const CellBitLayout& layout) noexcept;

	[[nodiscard]] int32_t get_attr(size_t idx) const noexcept { return static_cast<int32_t>(std::round(get_attr_f(idx))); }
	void set_attr(size_t idx, int32_t val) noexcept { set_attr_f(idx, static_cast<float>(val)); }

	[[nodiscard]] uint64_t as_u64() const noexcept { return raw; }
	void set_u64(uint64_t v) noexcept { raw = v; }
};

static_assert(sizeof(Cell) == 8, "Cell must be exactly 8 bytes (zero padding)");
static_assert(alignof(Cell) == 8, "Cell must have 8-byte alignment");

inline uint32_t compute_cell_color(const RuntimeMaterial& rm, const Cell& cell) {
	if (!rm.has_color_modifiers || rm.color_modifiers.empty()) {
		return rm.packed_color;
	}
	float base_r = static_cast<float>(rm.base_color[0]);
	float base_g = static_cast<float>(rm.base_color[1]);
	float base_b = static_cast<float>(rm.base_color[2]);
	float r = base_r;
	float g = base_g;
	float b = base_b;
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

enum class ProcessingMode : int { CPU = 0, GPU = 1 };

class Grid {
public:
	Grid() = delete;

	static void init();
	static void shutdown();
	static Cell make_empty_cell();

	static uint32_t get_width() { return width; }
	static uint32_t get_height() { return height; }
	static uint32_t get_size() { return width * height; }
	static uint32_t get_num_strips_y() { return (height + 16 - 1) / 16; }

	static bool resize(uint32_t new_width, uint32_t new_height, bool preserve_content = true);

	static void configure_threads(uint32_t thread_count);

private:
	static void worker_thread(uint32_t thread_id);
	template <typename CellWord>
	static void update_strip_1d_t(uint32_t sy, bool reverse_x, bool reverse_y, uint32_t& local_changed);
	template <typename CellWord>
	static bool apply_compiled_rules_t(const std::vector<CompiledRule>& rules, uint32_t cx, uint32_t cy,
									   bool is_fast_path, uint32_t& local_changed);
	template <typename CellWord>
	static bool try_apply_rule_fast_t(const CompiledRuleVariant& rule, uint32_t center_id, uint32_t& local_changed);
	template <typename CellWord>
	static bool try_apply_rule_safe_t(const CompiledRuleVariant& rule, uint32_t x, uint32_t y, uint32_t& local_changed);

public:
	static void update();
	static void draw();

	static void draw_material(uint32_t id);

	static MaterialID get_cell(uint32_t x, uint32_t y);
	static Cell get_cell_full(uint32_t x, uint32_t y);
	static Cell get_cell_full_const(uint32_t x, uint32_t y);
	static Cell inspect_cell(uint32_t x, uint32_t y);
	static void set_hovered_cell(int x, int y) {
		hovered_cell_x = x;
		hovered_cell_y = y;
	}
	static int get_hovered_cell_x() { return hovered_cell_x; }
	static int get_hovered_cell_y() { return hovered_cell_y; }

	static void set_cell(uint32_t x, uint32_t y, MaterialID material);
	static void set_cell_full(uint32_t x, uint32_t y, const Cell& cell);
	static void clear();
	static void restore_state(const std::vector<MaterialID>& state);
	static void restore_state_full(const std::vector<Cell>& state);
	static std::vector<MaterialID> get_all_cells();
	static std::vector<Cell> get_all_cells_full();

	static ProcessingMode get_processing_mode() { return processing_mode; }
	static void set_processing_mode(ProcessingMode preset);

	static uint32_t get_thread_count() { return num_active_threads; }

	static uint32_t get_changed_cells();
	static uint64_t get_sim_step_count() { return sim_step_count; }
	static uint64_t get_mutation_id() { return mutation_id; }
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
	static bool is_cell_updated(uint32_t idx) { return idx < updated_cells.size() && updated_cells[idx] != 0; }
	static void set_cell_updated(uint32_t idx, bool val) {
		if (idx < updated_cells.size()) {
			updated_cells[idx] = val ? 1 : 0;
		}
	}

	static AttributeLayout get_attr_layout() { return attr_layout; }
	static uint32_t get_attr_types() { return attr_types; }
	static const CellBitLayout& get_cell_layout() { return cell_layout; }
	static CellBitLayout compute_cell_layout();
	static void update_attr_layout();
	static AttributeLayout attr_layout;
	static uint32_t attr_types;
	static CellBitLayout cell_layout;

	static inline Cell read_cell_at(uint32_t idx) noexcept {
		const void* base = cells_storage.data();
		switch (cell_layout.cpu_stride_bytes) {
			case 1:
				return Cell{static_cast<const uint8_t*>(base)[idx]};
			case 2:
				return Cell{static_cast<const uint16_t*>(base)[idx]};
			case 4:
				return Cell{static_cast<const uint32_t*>(base)[idx]};
			default:
				return Cell{static_cast<const uint64_t*>(base)[idx]};
		}
	}

	static inline void write_cell_at(uint32_t idx, const Cell& c) noexcept {
		void* base = cells_storage.data();
		switch (cell_layout.cpu_stride_bytes) {
			case 1:
				static_cast<uint8_t*>(base)[idx] = static_cast<uint8_t>(c.raw);
				break;
			case 2:
				static_cast<uint16_t*>(base)[idx] = static_cast<uint16_t>(c.raw);
				break;
			case 4:
				static_cast<uint32_t*>(base)[idx] = static_cast<uint32_t>(c.raw);
				break;
			default:
				static_cast<uint64_t*>(base)[idx] = c.raw;
				break;
		}
	}

	static const void* get_raw_cells_data() noexcept { return cells_storage.data(); }
	static void* get_raw_cells_data_mut() noexcept { return cells_storage.data(); }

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

	static void set_max_rule_radius(int rx, int ry) {
		max_rule_radius_x = std::max(1, rx);
		max_rule_radius_y = std::max(1, ry);
	}
	static int get_max_rule_radius_x() { return max_rule_radius_x; }
	static int get_max_rule_radius_y() { return max_rule_radius_y; }

private:
	static void resize_storage_buffers(size_t cell_count, uint8_t stride_bytes);

	static uint32_t width;
	static uint32_t height;
	static int max_rule_radius_x;
	static int max_rule_radius_y;

	static ProcessingMode processing_mode;
	static std::vector<uint64_t> cells_storage;
	static std::vector<uint64_t> next_cells_storage;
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

inline MaterialID Cell::get_material(const CellBitLayout& layout) const noexcept {
	uint64_t mask = (1ULL << layout.mat_bits) - 1ULL;
	return static_cast<MaterialID>(raw & mask);
}

inline MaterialID Cell::get_material() const noexcept { return get_material(Grid::cell_layout); }

inline void Cell::set_material(MaterialID m, const CellBitLayout& layout) noexcept {
	uint64_t mask = (1ULL << layout.mat_bits) - 1ULL;
	raw = (raw & ~mask) | (static_cast<uint64_t>(m) & mask);
}

inline void Cell::set_material(MaterialID m) noexcept { set_material(m, Grid::cell_layout); }

inline float Cell::get_attr_f(size_t idx, const CellBitLayout& layout) const noexcept {
	if (idx >= layout.attr_count)
		return 0.0f;
	uint8_t bits = layout.attr_bits[idx];
	if (bits == 0)
		return 0.0f;
	uint8_t offset = layout.attr_offsets[idx];
	uint64_t mask = (bits >= 64) ? ~0ULL : ((1ULL << bits) - 1ULL);
	uint32_t u = static_cast<uint32_t>((raw >> offset) & mask);

	bool is_float = ((layout.attr_types >> idx) & 1u) != 0u;
	bool is_unsigned = ((layout.attr_types >> (idx + 4u)) & 1u) != 0u;

	if (!is_float) {
		if (is_unsigned) {
			return static_cast<float>(u);
		} else {
			if (bits >= 32) {
				return static_cast<float>(static_cast<int32_t>(u));
			}
			uint32_t sign_bit = 1u << (bits - 1u);
			int32_t s = static_cast<int32_t>((u ^ sign_bit) - sign_bit);
			return static_cast<float>(s);
		}
	} else {
		if (bits == 32) {
			float f;
			std::memcpy(&f, &u, sizeof(f));
			return f;
		} else if (bits == 16) {
			return half_to_float(static_cast<uint16_t>(u));
		} else if (bits > 16) {
			uint32_t fbits = u << (32u - bits);
			float f;
			std::memcpy(&f, &fbits, sizeof(f));
			return f;
		} else {
			uint32_t max_q = (1u << bits) - 1u;
			float min_v = layout.attr_min[idx];
			float max_v = layout.attr_max[idx];
			return min_v + (static_cast<float>(u) / static_cast<float>(max_q)) * (max_v - min_v);
		}
	}
}

inline float Cell::get_attr_f(size_t idx) const noexcept { return get_attr_f(idx, Grid::cell_layout); }

inline void Cell::set_attr_f(size_t idx, float val, const CellBitLayout& layout) noexcept {
	if (idx >= layout.attr_count)
		return;
	uint8_t bits = layout.attr_bits[idx];
	if (bits == 0)
		return;
	uint8_t offset = layout.attr_offsets[idx];
	uint64_t mask = (bits >= 64) ? ~0ULL : ((1ULL << bits) - 1ULL);

	bool is_float = ((layout.attr_types >> idx) & 1u) != 0u;
	bool is_unsigned = ((layout.attr_types >> (idx + 4u)) & 1u) != 0u;

	uint32_t u = 0;
	if (!is_float) {
		if (is_unsigned) {
			float max_u = (bits >= 32) ? 4294967295.0f : static_cast<float>((1ULL << bits) - 1ULL);
			u = static_cast<uint32_t>(std::clamp(std::nearbyint(val), 0.0f, max_u));
		} else {
			if (bits >= 32) {
				int32_t s = static_cast<int32_t>(std::clamp(std::nearbyint(val), -2147483648.0f, 2147483647.0f));
				u = static_cast<uint32_t>(s);
			} else {
				float min_s = -static_cast<float>(1ULL << (bits - 1u));
				float max_s = static_cast<float>((1ULL << (bits - 1u)) - 1ULL);
				int32_t s = static_cast<int32_t>(std::clamp(std::nearbyint(val), min_s, max_s));
				u = static_cast<uint32_t>(s) & static_cast<uint32_t>(mask);
			}
		}
	} else {
		if (bits == 32) {
			std::memcpy(&u, &val, sizeof(u));
		} else if (bits == 16) {
			u = float_to_half(val);
		} else if (bits > 16) {
			uint32_t fbits;
			std::memcpy(&fbits, &val, sizeof(fbits));
			u = (fbits >> (32u - bits)) & static_cast<uint32_t>(mask);
		} else {
			uint32_t max_q = (1u << bits) - 1u;
			float min_v = layout.attr_min[idx];
			float max_v = layout.attr_max[idx];
			float range = (max_v > min_v) ? (max_v - min_v) : 1.0f;
			float t = std::clamp((val - min_v) / range, 0.0f, 1.0f);
			u = static_cast<uint32_t>(std::nearbyint(t * static_cast<float>(max_q)));
		}
	}

	raw = (raw & ~(mask << offset)) | ((static_cast<uint64_t>(u) & mask) << offset);
}

inline void Cell::set_attr_f(size_t idx, float val) noexcept { set_attr_f(idx, val, Grid::cell_layout); }
