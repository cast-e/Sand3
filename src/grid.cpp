#include "grid.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <thread>

#include "material_manager.hpp"
#include "set_manager.hpp"
#include "vulkan.hpp"
#include "window.hpp"

thread_local uint32_t xorshift32_state = 123456789;

inline static uint32_t xorshift32() {
	xorshift32_state ^= xorshift32_state << 13;
	xorshift32_state ^= xorshift32_state >> 17;
	xorshift32_state ^= xorshift32_state << 5;
	return xorshift32_state;
}

uint32_t Grid::width = 1024;
uint32_t Grid::height = 1024;
int Grid::max_rule_radius_x = 2;
int Grid::max_rule_radius_y = 2;
Grid::RuleReachInfo Grid::rule_reach{};

ProcessingMode Grid::processing_mode = ProcessingMode::CPU;
std::vector<MaterialID> Grid::cells;
std::vector<MaterialID> Grid::next_cells;
std::vector<float> Grid::cell_attrs;
std::vector<float> Grid::next_cell_attrs;
std::vector<uint8_t> Grid::updated_cells;
uint32_t Grid::num_active_threads = 0;
std::unique_ptr<std::barrier<>> Grid::start_barrier;
std::unique_ptr<std::barrier<>> Grid::copy_barrier;
std::unique_ptr<std::barrier<>> Grid::done_barrier;
std::unique_ptr<std::barrier<>> Grid::phase_barrier;
std::vector<std::thread> Grid::workers;
std::atomic<bool> Grid::shutdown_flag{false};
std::atomic<uint32_t> Grid::frame_changed{0};
bool Grid::gpu_data_valid = true;
bool Grid::gpu_needs_upload = true;
bool Grid::cpu_synced_with_gpu = true;
uint64_t Grid::sim_step_count = 0;
uint64_t Grid::mutation_id = 1;
int Grid::hovered_cell_x = -1;
int Grid::hovered_cell_y = -1;
int Grid::heatmap_attr_index = -1;
bool Grid::heatmap_logarithmic = false;
bool Grid::heatmap_custom_range = false;
float Grid::heatmap_view_min = 0.0f;
float Grid::heatmap_view_max = 255.0f;
uint8_t Grid::attr_count = 0;
uint32_t Grid::attr_types = 0;
std::array<float, MAX_ATTRIBUTES> Grid::attr_min = {};
std::array<float, MAX_ATTRIBUTES> Grid::attr_max = {};

void Grid::resize_storage_buffers(size_t cell_count, uint8_t num_attrs) {
	cells.resize(cell_count, 0);
	next_cells.resize(cell_count, 0);
	size_t total_attrs = cell_count * static_cast<size_t>(num_attrs);
	cell_attrs.resize(total_attrs, 0.0f);
	next_cell_attrs.resize(total_attrs, 0.0f);
}

static void compute_attr_metadata(uint8_t& out_count, uint32_t& out_types, std::array<float, MAX_ATTRIBUTES>& out_min,
								  std::array<float, MAX_ATTRIBUTES>& out_max) {
	const auto& attrs = SetManager::get_current_metadata().attributes;
	out_count = static_cast<uint8_t>(std::min<size_t>(attrs.size(), MAX_ATTRIBUTES));
	out_types = 0;
	out_min.fill(0.0f);
	out_max.fill(0.0f);
	for (size_t i = 0; i < out_count; ++i) {
		out_min[i] = static_cast<float>(attrs[i].min_val);
		out_max[i] = static_cast<float>(attrs[i].max_val);
		if (attrs[i].type == AttributeType::Float) {
			out_types |= (1u << i);
		}
	}
}

void Grid::init() {
	if (!workers.empty()) {
		shutdown();
	}
	compute_attr_metadata(attr_count, attr_types, attr_min, attr_max);
	num_active_threads = std::max(1u, Grid::get_num_strips_y() / 2);
	resize_storage_buffers(Grid::get_size(), attr_count);
	updated_cells.assign(Grid::get_size(), 0);

	clear();

	if (Vulkan::init(width, height)) {
		sync_to_gpu();
	}

	shutdown_flag = false;
	frame_changed = 0;

	start_barrier = std::make_unique<std::barrier<>>(num_active_threads + 1);
	copy_barrier = std::make_unique<std::barrier<>>(num_active_threads);
	done_barrier = std::make_unique<std::barrier<>>(num_active_threads + 1);
	phase_barrier = std::make_unique<std::barrier<>>(num_active_threads);

	workers.reserve(num_active_threads);
	for (uint32_t t = 0; t < num_active_threads; ++t) {
		workers.emplace_back(&Grid::worker_thread, t);
	}
}

bool Grid::resize(uint32_t new_width, uint32_t new_height, bool preserve_content) {
	if (new_width == 0 || new_height == 0) {
		return false;
	}

	new_width = ((new_width + 15) / 16) * 16;
	new_height = ((new_height + 15) / 16) * 16;

	if (new_width == width && new_height == height) {
		return true;
	}

	if (preserve_content && processing_mode == ProcessingMode::GPU && !cpu_synced_with_gpu) {
		ensure_cpu_synced_from_gpu();
	}

	uint32_t new_num_strips = (new_height + 16 - 1) / 16;
	uint32_t max_threads = std::max(1u, new_num_strips / 2);
	bool need_thread_rebuild = workers.empty() || num_active_threads == 0 || num_active_threads > max_threads;

	if (need_thread_rebuild) {
		shutdown_flag = true;
		if (start_barrier) {
			start_barrier->arrive_and_wait();
		}
		for (auto& worker : workers) {
			if (worker.joinable()) {
				worker.join();
			}
		}
		workers.clear();
		start_barrier.reset();
		copy_barrier.reset();
		done_barrier.reset();
		phase_barrier.reset();
	}

	Cell empty_cell = make_empty_cell();
	const size_t new_total = static_cast<size_t>(new_width) * new_height;
	std::vector<MaterialID> new_cells(new_total, empty_cell.material);
	std::vector<float> new_attrs(new_total * attr_count, 0.0f);

	if (attr_count > 0) {
		for (size_t i = 0; i < new_total; ++i) {
			float* dst = &new_attrs[i * attr_count];
			for (uint8_t a = 0; a < attr_count; ++a) {
				dst[a] = empty_cell.attrs[a];
			}
		}
	}

	if (preserve_content && !cells.empty()) {
		uint32_t copy_w = std::min(width, new_width);
		uint32_t copy_h = std::min(height, new_height);
		for (uint32_t y = 0; y < copy_h; ++y) {
			std::memcpy(&new_cells[static_cast<size_t>(y) * new_width], &cells[static_cast<size_t>(y) * width],
						static_cast<size_t>(copy_w) * sizeof(MaterialID));
			if (attr_count > 0 && !cell_attrs.empty()) {
				std::memcpy(&new_attrs[static_cast<size_t>(y) * new_width * attr_count],
							&cell_attrs[static_cast<size_t>(y) * width * attr_count],
							static_cast<size_t>(copy_w) * attr_count * sizeof(float));
			}
		}
	}

	width = new_width;
	height = new_height;
	cells = std::move(new_cells);
	next_cells.assign(new_total, 0);
	cell_attrs = std::move(new_attrs);
	next_cell_attrs.assign(new_total * attr_count, 0.0f);
	updated_cells.assign(new_total, 0);
	mutation_id++;

	MaterialManager::update_rule_offsets_for_width(width);

	frame_changed = 0;
	if (need_thread_rebuild) {
		shutdown_flag = false;
		if (num_active_threads == 0 || num_active_threads > max_threads) {
			num_active_threads = max_threads;
		}

		start_barrier = std::make_unique<std::barrier<>>(num_active_threads + 1);
		copy_barrier = std::make_unique<std::barrier<>>(num_active_threads);
		done_barrier = std::make_unique<std::barrier<>>(num_active_threads + 1);
		phase_barrier = std::make_unique<std::barrier<>>(num_active_threads);

		workers.reserve(num_active_threads);
		for (uint32_t t = 0; t < num_active_threads; ++t) {
			workers.emplace_back(&Grid::worker_thread, t);
		}
	}

	if (Vulkan::is_available()) {
		Vulkan::resize(width, height);
	}

	Window::resize_texture_and_buffer(width, height);

	if (processing_mode == ProcessingMode::GPU) {
		sync_to_gpu();
		if (Vulkan::is_available()) {
			Vulkan::refresh_display();
		}
	} else {
		draw();
	}

	return true;
}

void Grid::shutdown() {
	Vulkan::shutdown();

	shutdown_flag = true;
	if (start_barrier) {
		start_barrier->arrive_and_wait();
	}
	for (auto& worker : workers) {
		if (worker.joinable()) {
			worker.join();
		}
	}
	workers.clear();
	start_barrier.reset();
	copy_barrier.reset();
	done_barrier.reset();
	phase_barrier.reset();
}

void Grid::set_processing_mode(ProcessingMode preset) {
	if (preset == processing_mode) {
		return;
	}
	if (processing_mode == ProcessingMode::GPU && preset != ProcessingMode::GPU) {
		sync_from_gpu();
		processing_mode = preset;
		draw();
	} else if (preset == ProcessingMode::GPU) {
		processing_mode = preset;
		sync_to_gpu();
		if (Vulkan::is_available()) {
			Vulkan::refresh_display();
		}
	} else {
		processing_mode = preset;
	}
}

void Grid::sync_to_gpu() {
	if (!Vulkan::is_available()) {
		return;
	}
	Vulkan::ensure_grid_buffers();
	Vulkan::upload_grid_from_cpu();
	gpu_needs_upload = false;
	gpu_data_valid = true;
	cpu_synced_with_gpu = true;
}

void Grid::ensure_cpu_synced_from_gpu() {
	if (processing_mode != ProcessingMode::GPU || !Vulkan::is_available() || cpu_synced_with_gpu) {
		return;
	}
	if (gpu_needs_upload) {
		Vulkan::copy_staging_to_grid();
		gpu_needs_upload = false;
	}
	Vulkan::download_grid_to_cpu();
	cpu_synced_with_gpu = true;
	gpu_data_valid = true;
}

void Grid::sync_from_gpu() {
	if (!Vulkan::is_available()) {
		return;
	}
	ensure_cpu_synced_from_gpu();
	Grid::draw();
}

void Grid::keep_awake_gpu() {
	if (processing_mode == ProcessingMode::GPU && Vulkan::is_available() && Vulkan::is_prevent_downclock_enabled()) {
		Vulkan::keep_awake();
	}
}

void Grid::refresh_gpu_display() {
	if (processing_mode == ProcessingMode::GPU && Vulkan::is_available()) {
		Vulkan::refresh_display(gpu_needs_upload);
		gpu_needs_upload = false;
	}
}

void Grid::configure_threads(uint32_t thread_count) {
	uint32_t max_threads = std::max(1u, get_num_strips_y() / 2);
	if (thread_count == 0) {
		thread_count = max_threads;
	}
	uint32_t target_threads = std::clamp(thread_count, 1u, max_threads);
	if (!workers.empty() && target_threads == num_active_threads) {
		return;
	}

	shutdown_flag = true;
	if (start_barrier) {
		start_barrier->arrive_and_wait();
	}
	for (auto& worker : workers) {
		if (worker.joinable()) {
			worker.join();
		}
	}
	workers.clear();

	shutdown_flag = false;
	num_active_threads = target_threads;

	start_barrier = std::make_unique<std::barrier<>>(num_active_threads + 1);
	copy_barrier = std::make_unique<std::barrier<>>(num_active_threads);
	done_barrier = std::make_unique<std::barrier<>>(num_active_threads + 1);
	phase_barrier = std::make_unique<std::barrier<>>(num_active_threads);

	workers.reserve(num_active_threads);
	for (uint32_t t = 0; t < num_active_threads; ++t) {
		workers.emplace_back(&Grid::worker_thread, t);
	}
}

void Grid::worker_thread(const uint32_t thread_id) {
	while (true) {
		start_barrier->arrive_and_wait();
		if (shutdown_flag) {
			break;
		}

		const uint32_t total_strips = Grid::get_num_strips_y();
		const uint32_t gw = Grid::get_width();
		const uint32_t gh = Grid::get_height();
		const uint8_t ac = Grid::attr_count;

		for (uint32_t sy = thread_id; sy < total_strips; sy += num_active_threads) {
			const uint32_t y_start = sy * 16;
			const uint32_t y_end = std::min(gh, y_start + 16);
			const size_t cell_offset = static_cast<size_t>(y_start) * gw;
			const size_t cell_count = static_cast<size_t>(y_end - y_start) * gw;
			std::memcpy(next_cells.data() + cell_offset, cells.data() + cell_offset, cell_count * sizeof(MaterialID));
			if (ac > 0) {
				std::memcpy(next_cell_attrs.data() + cell_offset * ac, cell_attrs.data() + cell_offset * ac,
							cell_count * ac * sizeof(float));
			}
			std::memset(updated_cells.data() + cell_offset, 0, cell_count);
		}
		copy_barrier->arrive_and_wait();

		uint32_t local_changed = 0;
		const bool reverse_x = (sim_step_count % 2 == 0);
		const bool reverse_y = (sim_step_count % 2 == 1);
		const bool swap_phases = (sim_step_count % 2 == 1);

		const uint32_t span_y = static_cast<uint32_t>(std::max(1, rule_reach.static_neg_y + rule_reach.static_pos_y));
		const uint32_t num_phases = std::min(total_strips, std::max(2u, (span_y + 15u) / 16u + 1u));

		for (uint32_t p_id = 0; p_id < num_phases; ++p_id) {
			const uint32_t target_sy_mod = swap_phases ? (num_phases - 1u - p_id) : p_id;

			uint32_t strip_idx_in_phase = 0;
			for (uint32_t sy_id = 0; sy_id < total_strips; ++sy_id) {
				const uint32_t sy = reverse_y ? (total_strips - 1 - sy_id) : sy_id;
				if (sy % num_phases != target_sy_mod) {
					continue;
				}

				if (strip_idx_in_phase % num_active_threads == thread_id) {
					update_strip_1d(sy, reverse_x, reverse_y, local_changed);
				}
				strip_idx_in_phase++;
			}
			phase_barrier->arrive_and_wait();
		}

		frame_changed += local_changed;
		done_barrier->arrive_and_wait();
	}
}

bool Grid::apply_compiled_rules(const std::vector<CompiledRuleGroup>& rule_groups, const uint32_t cx, const uint32_t cy,
								const bool is_fast_path, uint32_t& local_changed) {
	bool any_match_found = false;
	const uint32_t center_id = cy * Grid::get_width() + cx;

	static const uint8_t perms3[6][3] = {{0, 1, 2}, {0, 2, 1}, {1, 0, 2}, {1, 2, 0}, {2, 0, 1}, {2, 1, 0}};
	static const uint8_t perms4[24][4] = {
		{0, 1, 2, 3}, {0, 1, 3, 2}, {0, 2, 1, 3}, {0, 2, 3, 1}, {0, 3, 1, 2}, {0, 3, 2, 1}, {1, 0, 2, 3}, {1, 0, 3, 2},
		{1, 2, 0, 3}, {1, 2, 3, 0}, {1, 3, 0, 2}, {1, 3, 2, 0}, {2, 0, 1, 3}, {2, 0, 3, 1}, {2, 1, 0, 3}, {2, 1, 3, 0},
		{2, 3, 0, 1}, {2, 3, 1, 0}, {3, 0, 1, 2}, {3, 0, 2, 1}, {3, 1, 0, 2}, {3, 1, 2, 0}, {3, 2, 0, 1}, {3, 2, 1, 0}};

	auto try_variant = [&](const CompiledRuleVariant& rule) -> bool {
		if (rule.has_dynamic_expansion) {
			return Grid::try_apply_rule_dynamic(rule, cx, cy, local_changed);
		}
		if (is_fast_path) {
			return Grid::try_apply_rule_fast(rule, center_id, local_changed);
		}
		return Grid::try_apply_rule_safe(rule, cx, cy, local_changed);
	};

	auto eval_single_rule = [&](const CompiledRule& cur) -> bool {
		if (cur.chance < 100.0f && (xorshift32() % (100 * 100000) >= static_cast<uint32_t>(cur.chance * 100000))) {
			return false;
		}

		const size_t num_variants = cur.variants.size();
		bool match_found = false;

		if (num_variants == 1) {
			match_found = try_variant(cur.variants[0]);
		} else if (num_variants == 2) {
			const uint32_t start_id = xorshift32() & 1;
			for (uint32_t step = 0; step < 2; ++step) {
				if (try_variant(cur.variants[(start_id + step) & 1])) {
					match_found = true;
					if (!cur.multi_apply) {
						break;
					}
				}
			}
		} else if (num_variants == 4) {
			uint32_t perm_id = xorshift32() % 24;
			for (uint32_t step = 0; step < 4; ++step) {
				if (try_variant(cur.variants[perms4[perm_id][step]])) {
					match_found = true;
					if (!cur.multi_apply) {
						break;
					}
				}
			}
		} else if (num_variants > 0) {
			const uint32_t start_id = xorshift32() % num_variants;
			for (uint32_t step = 0; step < num_variants; ++step) {
				if (try_variant(cur.variants[(start_id + step) % num_variants])) {
					match_found = true;
					if (!cur.multi_apply) {
						break;
					}
				}
			}
		}
		return match_found;
	};

	auto eval_group = [&](auto&& self_eval_group, const CompiledRuleGroup& grp) -> bool {
		if (grp.chance < 100.0f && (xorshift32() % (100 * 100000) >= static_cast<uint32_t>(grp.chance * 100000))) {
			return false;
		}

		const size_t n = grp.children.size();
		if (n == 0) {
			return false;
		}

		auto eval_child = [&](size_t idx, bool& out_continue) -> bool {
			const auto& child = grp.children[idx];
			if (child.is_group) {
				out_continue = child.group.continue_to_next;
				return self_eval_group(self_eval_group, child.group);
			}
			out_continue = child.rule.continue_to_next;
			return eval_single_rule(child.rule);
		};

		bool group_matched = false;
		bool child_cont = false;
		if (n == 1) {
			group_matched = eval_child(0, child_cont);
		} else if (!grp.random_order) {
			for (size_t i = 0; i < n; ++i) {
				if (eval_child(i, child_cont)) {
					group_matched = true;
					if (!grp.run_all && !child_cont) {
						break;
					}
				}
			}
		} else if (n == 2) {
			const size_t start_i = xorshift32() & 1;
			for (size_t step = 0; step < 2; ++step) {
				const size_t idx = (start_i + step) & 1;
				if (eval_child(idx, child_cont)) {
					group_matched = true;
					if (!grp.run_all && !child_cont) {
						break;
					}
				}
			}
		} else if (n == 3) {
			const uint32_t perm_id = xorshift32() % 6;
			for (size_t step = 0; step < 3; ++step) {
				const size_t idx = perms3[perm_id][step];
				if (eval_child(idx, child_cont)) {
					group_matched = true;
					if (!grp.run_all && !child_cont) {
						break;
					}
				}
			}
		} else if (n == 4) {
			const uint32_t perm_id = xorshift32() % 24;
			for (size_t step = 0; step < 4; ++step) {
				const size_t idx = perms4[perm_id][step];
				if (eval_child(idx, child_cont)) {
					group_matched = true;
					if (!grp.run_all && !child_cont) {
						break;
					}
				}
			}
		} else if (n <= 32) {
			uint8_t order[32];
			for (size_t i = 0; i < n; ++i) {
				order[i] = static_cast<uint8_t>(i);
			}
			for (size_t i = n - 1; i > 0; --i) {
				size_t j = xorshift32() % (i + 1);
				std::swap(order[i], order[j]);
			}
			for (size_t step = 0; step < n; ++step) {
				const size_t idx = order[step];
				if (eval_child(idx, child_cont)) {
					group_matched = true;
					if (!grp.run_all && !child_cont) {
						break;
					}
				}
			}
		} else {
			std::vector<size_t> order_vec(n);
			for (size_t i = 0; i < n; ++i) {
				order_vec[i] = i;
			}
			for (size_t i = n - 1; i > 0; --i) {
				size_t j = xorshift32() % (i + 1);
				std::swap(order_vec[i], order_vec[j]);
			}
			for (size_t step = 0; step < n; ++step) {
				const size_t idx = order_vec[step];
				if (eval_child(idx, child_cont)) {
					group_matched = true;
					if (!grp.run_all && !child_cont) {
						break;
					}
				}
			}
		}
		return group_matched;
	};

	for (const CompiledRuleGroup& grp : rule_groups) {
		if (eval_group(eval_group, grp)) {
			any_match_found = true;
			if (!grp.continue_to_next) {
				break;
			}
		}
	}

	return any_match_found;
}

void Grid::update_strip_1d(const uint32_t sy, const bool reverse_x, const bool reverse_y, uint32_t& local_changed) {
	const uint32_t gw = Grid::get_width();
	const uint32_t gh = Grid::get_height();
	const uint32_t y_start = sy * 16;
	const uint32_t y_end = std::min(gh, y_start + 16);
	const MaterialID* cur_cells = cells.data();

	for (uint32_t y = 0; y < (y_end - y_start); ++y) {
		for (uint32_t x = 0; x < gw; ++x) {
			const uint32_t cx = reverse_x ? (gw - 1 - x) : x;
			const uint32_t cy = reverse_y ? (y_end - 1 - y) : (y_start + y);
			const uint32_t center_id = cy * gw + cx;

			if (updated_cells[center_id])
				continue;

			const MaterialID mat = cur_cells[center_id];
			const auto& rule_groups = MaterialManager::get_runtime_material(mat).rule_groups;
			if (rule_groups.empty())
				continue;

			const bool is_fast_path =
				(cx >= static_cast<uint32_t>(max_rule_radius_x) && cx < gw - static_cast<uint32_t>(max_rule_radius_x) &&
				 cy >= static_cast<uint32_t>(max_rule_radius_y) && cy < gh - static_cast<uint32_t>(max_rule_radius_y));

			apply_compiled_rules(rule_groups, cx, cy, is_fast_path, local_changed);
		}
	}
}

template <typename F>
inline static bool eval_compiled_condition(const CompiledCondition& cc, const float* target_attrs,
										   const float* center_attrs, F&& get_attr,
										   const ExprEvalContext& ctx = ExprEvalContext{}) {
	if (cc.op == CompareOp::None)
		return true;
	float val = target_attrs[cc.attr_index];
	float center_val = center_attrs[cc.attr_index];
	float min_v = Grid::attr_min[cc.attr_index];
	float max_v = Grid::attr_max[cc.attr_index];
	float target_val =
		ExpressionManager::evaluate_fast(cc.expr_ops, val, center_val, min_v, max_v, cc.attr_index, get_attr, ctx);
	switch (cc.op) {
		case CompareOp::Equal:
			return std::abs(val - target_val) < 1e-4f;
		case CompareOp::NotEqual:
			return std::abs(val - target_val) >= 1e-4f;
		case CompareOp::Less:
			return val < target_val;
		case CompareOp::LessOrEqual:
			return val <= target_val;
		case CompareOp::Greater:
			return val > target_val;
		case CompareOp::GreaterOrEqual:
			return val >= target_val;
		default:
			break;
	}
	return true;
}

bool Grid::try_apply_rule_fast(const CompiledRuleVariant& rule, const uint32_t center_id, uint32_t& local_changed) {
	const MaterialID* cur_cells = cells.data();
	MaterialID* nxt_cells = next_cells.data();
	const uint8_t ac = attr_count;

	if (!rule.has_attribute_logic && ac == 0) [[likely]] {
		for (const auto& cond : rule.conditions) {
			if (!cond.is_allowed(cur_cells[center_id + cond.offset])) {
				return false;
			}
		}
		for (const auto& act : rule.actions) {
			if (updated_cells[center_id + act.offset]) {
				return false;
			}
		}
		for (const auto& act : rule.actions) {
			uint32_t target_id = center_id + act.offset;
			if (act.target_material != MATERIAL_NONE) {
				nxt_cells[target_id] = act.target_material;
			}
			if (act.updated) {
				updated_cells[target_id] = 1;
			}
			if (target_id != center_id) {
				local_changed++;
			}
		}
		return true;
	}

	const uint32_t gw = Grid::get_width();
	const uint32_t gh = Grid::get_height();
	float* nxt_attrs = next_cell_attrs.data();

	std::array<float, MAX_ATTRIBUTES> saved_center_attrs = {};
	if (ac > 0) {
		const float* src = &nxt_attrs[static_cast<size_t>(center_id) * ac];
		for (uint8_t a = 0; a < ac; ++a) {
			saved_center_attrs[a] = src[a];
		}
	}

	const auto& set_attrs = SetManager::get_current_metadata().attributes;
	uint32_t cx = center_id % gw;
	uint32_t cy = center_id / gw;
	auto get_attr = [&](int dx, int dy, uint8_t attr_i) -> float {
		if (attr_i >= ac) {
			return 0.0f;
		}
		if (dx == 0 && dy == 0) {
			return saved_center_attrs[attr_i];
		}
		int64_t sx = static_cast<int64_t>(cx) + dx;
		int64_t sy = static_cast<int64_t>(cy) + dy;
		if (sx >= 0 && sx < static_cast<int64_t>(gw) && sy >= 0 && sy < static_cast<int64_t>(gh)) {
			uint32_t s_id = static_cast<uint32_t>(sy) * gw + static_cast<uint32_t>(sx);
			return nxt_attrs[static_cast<size_t>(s_id) * ac + attr_i];
		}
		return (attr_i < set_attrs.size()) ? static_cast<float>(set_attrs[attr_i].default_val) : 0.0f;
	};

	ExprEvalContext ctx;
	ctx.world_x = static_cast<int>(cx);
	ctx.world_y = static_cast<int>(cy);
	ctx.rng_state = &xorshift32_state;

	for (const auto& cond : rule.conditions) {
		uint32_t cond_id = center_id + cond.offset;
		if (!cond.is_allowed(cur_cells[cond_id])) {
			return false;
		}
		if (cond.has_attr_cond && ac > 0) {
			ctx.cur_dx = static_cast<int>(cond.dx);
			ctx.cur_dy = static_cast<int>(cond.dy);
			const float* target_attrs = &nxt_attrs[static_cast<size_t>(cond_id) * ac];
			for (size_t a = 0; a < ac; ++a) {
				if (!eval_compiled_condition(cond.attr_conds[a], target_attrs, saved_center_attrs.data(), get_attr,
											 ctx)) {
					return false;
				}
			}
		}
	}

	for (const auto& act : rule.actions) {
		if (updated_cells[center_id + act.offset]) {
			return false;
		}
	}

	struct StagedAction {
		uint32_t target_id;
		MaterialID target_material;
		float attr_vals[MAX_ATTRIBUTES];
		bool has_attr[MAX_ATTRIBUTES];
		bool updated;
	};
	std::array<StagedAction, 100> staged{};
	size_t num_staged = 0;

	for (const auto& act : rule.actions) {
		if (num_staged >= staged.size())
			break;
		uint32_t target_id = center_id + act.offset;
		StagedAction& sa = staged[num_staged++];
		sa.target_id = target_id;
		sa.target_material = act.target_material;
		sa.updated = act.updated;

		if (ac > 0) {
			ctx.cur_dx = static_cast<int>(act.dx);
			ctx.cur_dy = static_cast<int>(act.dy);
			const float* target_attrs = &nxt_attrs[static_cast<size_t>(target_id) * ac];
			for (size_t a = 0; a < ac; ++a) {
				if (act.attr_expr_ops[a].empty()) {
					sa.has_attr[a] = false;
					continue;
				}
				float min_v = attr_min[a];
				float max_v = attr_max[a];
				float s_val = target_attrs[a];
				float c_val = saved_center_attrs[a];
				sa.attr_vals[a] = ExpressionManager::evaluate_fast(act.attr_expr_ops[a], s_val, c_val, min_v, max_v,
																   static_cast<uint8_t>(a), get_attr, ctx);
				sa.has_attr[a] = true;
			}
		}
	}

	for (size_t i = 0; i < num_staged; ++i) {
		const auto& sa = staged[i];
		float* dst_attrs = (ac > 0) ? &nxt_attrs[static_cast<size_t>(sa.target_id) * ac] : nullptr;
		if (sa.target_material != MATERIAL_NONE) {
			if (sa.target_material != nxt_cells[sa.target_id]) {
				nxt_cells[sa.target_id] = sa.target_material;
				if (ac > 0) {
					const auto& def = MaterialManager::get_material(sa.target_material);
					for (size_t a = 0; a < ac; ++a) {
						float val = static_cast<float>(def.default_attributes[a]);
						bool is_float = ((attr_types >> a) & 1u) != 0u;
						dst_attrs[a] = is_float ? val : std::round(val);
					}
				}
			}
		}
		for (size_t a = 0; a < ac; ++a) {
			if (sa.has_attr[a]) {
				bool is_float = ((attr_types >> a) & 1u) != 0u;
				dst_attrs[a] = is_float ? sa.attr_vals[a] : std::round(sa.attr_vals[a]);
			}
		}
		if (sa.updated) {
			updated_cells[sa.target_id] = 1;
		}
		if (sa.target_id != center_id) {
			local_changed++;
		}
	}
	return true;
}

bool Grid::try_apply_rule_safe(const CompiledRuleVariant& rule, const uint32_t x, const uint32_t y,
							   uint32_t& local_changed) {
	const MaterialID* cur_cells = cells.data();
	MaterialID* nxt_cells = next_cells.data();
	float* nxt_attrs = next_cell_attrs.data();
	const uint8_t ac = attr_count;
	const uint32_t gw = Grid::get_width();
	const uint32_t gh = Grid::get_height();
	const uint32_t center_id = y * gw + x;

	std::array<float, MAX_ATTRIBUTES> saved_center_attrs = {};
	if (ac > 0) {
		const float* src = &nxt_attrs[static_cast<size_t>(center_id) * ac];
		for (uint8_t a = 0; a < ac; ++a) {
			saved_center_attrs[a] = src[a];
		}
	}

	const auto& set_attrs = SetManager::get_current_metadata().attributes;
	auto get_attr = [&](int dx, int dy, uint8_t attr_i) -> float {
		if (attr_i >= ac) {
			return 0.0f;
		}
		if (dx == 0 && dy == 0) {
			return saved_center_attrs[attr_i];
		}
		int64_t sx = static_cast<int64_t>(x) + dx;
		int64_t sy = static_cast<int64_t>(y) + dy;
		if (sx >= 0 && sx < static_cast<int64_t>(gw) && sy >= 0 && sy < static_cast<int64_t>(gh)) {
			uint32_t s_id = static_cast<uint32_t>(sy) * gw + static_cast<uint32_t>(sx);
			return nxt_attrs[static_cast<size_t>(s_id) * ac + attr_i];
		}
		return (attr_i < set_attrs.size()) ? static_cast<float>(set_attrs[attr_i].default_val) : 0.0f;
	};

	ExprEvalContext ctx;
	ctx.world_x = static_cast<int>(x);
	ctx.world_y = static_cast<int>(y);
	ctx.rng_state = &xorshift32_state;

	for (const auto& cond : rule.conditions) {
		const uint32_t tx = x + cond.dx;
		const uint32_t ty = y + cond.dy;

		if (tx >= gw || ty >= gh) {
			return false;
		}

		const uint32_t cond_id = ty * gw + tx;
		if (!cond.is_allowed(cur_cells[cond_id])) {
			return false;
		}
		if (cond.has_attr_cond && ac > 0) {
			ctx.cur_dx = static_cast<int>(cond.dx);
			ctx.cur_dy = static_cast<int>(cond.dy);
			const float* target_attrs = &nxt_attrs[static_cast<size_t>(cond_id) * ac];
			for (size_t a = 0; a < ac; ++a) {
				if (!eval_compiled_condition(cond.attr_conds[a], target_attrs, saved_center_attrs.data(), get_attr,
											 ctx)) {
					return false;
				}
			}
		}
	}

	for (const auto& act : rule.actions) {
		const uint32_t tx = x + act.dx;
		const uint32_t ty = y + act.dy;

		if (tx >= gw || ty >= gh) {
			continue;
		}

		const uint32_t target_id = ty * gw + tx;
		if (updated_cells[target_id]) {
			return false;
		}
	}

	struct StagedAction {
		uint32_t target_id;
		uint32_t tx;
		uint32_t ty;
		MaterialID target_material;
		float attr_vals[MAX_ATTRIBUTES];
		bool has_attr[MAX_ATTRIBUTES];
		bool updated;
	};
	std::array<StagedAction, 100> staged{};
	size_t num_staged = 0;

	for (const auto& act : rule.actions) {
		const uint32_t tx = x + act.dx;
		const uint32_t ty = y + act.dy;

		if (tx >= gw || ty >= gh || num_staged >= staged.size()) {
			continue;
		}

		const uint32_t target_id = ty * gw + tx;
		StagedAction& sa = staged[num_staged++];
		sa.target_id = target_id;
		sa.tx = tx;
		sa.ty = ty;
		sa.target_material = act.target_material;
		sa.updated = act.updated;

		if (ac > 0) {
			ctx.cur_dx = static_cast<int>(act.dx);
			ctx.cur_dy = static_cast<int>(act.dy);
			const float* target_attrs = &nxt_attrs[static_cast<size_t>(target_id) * ac];
			for (size_t a = 0; a < ac; ++a) {
				if (act.attr_expr_ops[a].empty()) {
					sa.has_attr[a] = false;
					continue;
				}
				float min_v = attr_min[a];
				float max_v = attr_max[a];
				float s_val = target_attrs[a];
				float c_val = saved_center_attrs[a];
				sa.attr_vals[a] = ExpressionManager::evaluate_fast(act.attr_expr_ops[a], s_val, c_val, min_v, max_v,
																   static_cast<uint8_t>(a), get_attr, ctx);
				sa.has_attr[a] = true;
			}
		}
	}

	for (size_t i = 0; i < num_staged; ++i) {
		const auto& sa = staged[i];
		float* dst_attrs = (ac > 0) ? &nxt_attrs[static_cast<size_t>(sa.target_id) * ac] : nullptr;
		if (sa.target_material != MATERIAL_NONE) {
			if (sa.target_material != nxt_cells[sa.target_id]) {
				nxt_cells[sa.target_id] = sa.target_material;
				if (ac > 0) {
					const auto& def = MaterialManager::get_material(sa.target_material);
					for (size_t a = 0; a < ac; ++a) {
						float val = static_cast<float>(def.default_attributes[a]);
						bool is_float = ((attr_types >> a) & 1u) != 0u;
						dst_attrs[a] = is_float ? val : std::round(val);
					}
				}
			}
		}
		for (size_t a = 0; a < ac; ++a) {
			if (sa.has_attr[a]) {
				bool is_float = ((attr_types >> a) & 1u) != 0u;
				dst_attrs[a] = is_float ? sa.attr_vals[a] : std::round(sa.attr_vals[a]);
			}
		}
		if (sa.updated) {
			updated_cells[sa.target_id] = 1;
		}
		if (sa.tx != x || sa.ty != y) {
			local_changed++;
		}
	}
	return true;
}

bool Grid::try_apply_rule_dynamic(const CompiledRuleVariant& rule, const uint32_t x, const uint32_t y,
								  uint32_t& local_changed) {
	const MaterialID* cur_cells = cells.data();
	MaterialID* nxt_cells = next_cells.data();
	float* nxt_attrs = next_cell_attrs.data();
	const uint8_t ac = attr_count;
	const uint32_t gw = Grid::get_width();
	const uint32_t gh = Grid::get_height();
	const uint32_t center_id = y * gw + x;

	std::array<float, MAX_ATTRIBUTES> saved_center_attrs = {};
	if (ac > 0) {
		const float* src = &nxt_attrs[static_cast<size_t>(center_id) * ac];
		for (uint8_t a = 0; a < ac; ++a) {
			saved_center_attrs[a] = src[a];
		}
	}

	const auto& set_attrs = SetManager::get_current_metadata().attributes;
	auto get_attr = [&](int dx, int dy, uint8_t attr_i) -> float {
		if (attr_i >= ac) {
			return 0.0f;
		}
		if (dx == 0 && dy == 0) {
			return saved_center_attrs[attr_i];
		}
		int64_t sx = static_cast<int64_t>(x) + dx;
		int64_t sy = static_cast<int64_t>(y) + dy;
		if (sx >= 0 && sx < static_cast<int64_t>(gw) && sy >= 0 && sy < static_cast<int64_t>(gh)) {
			uint32_t s_id = static_cast<uint32_t>(sy) * gw + static_cast<uint32_t>(sx);
			return nxt_attrs[static_cast<size_t>(s_id) * ac + attr_i];
		}
		return (attr_i < set_attrs.size()) ? static_cast<float>(set_attrs[attr_i].default_val) : 0.0f;
	};

	ExprEvalContext side_ctx;
	side_ctx.world_x = static_cast<int>(x);
	side_ctx.world_y = static_cast<int>(y);
	side_ctx.rng_state = &xorshift32_state;

	auto eval_dyn_side = [&](const CompiledDynamicSide& side, int& out_dist) -> bool {
		if (!side.enabled) {
			out_dist = 0;
			return true;
		}
		if (side.expr_ops.empty() || side.max_dist <= 0) {
			out_dist = 0;
			return true;
		}
		float raw = ExpressionManager::evaluate_fast(side.expr_ops, 0.0f, 0.0f, 0.0f, 0.0f, ATTR_TARGET_NONE, get_attr,
													 side_ctx);
		if (!std::isfinite(raw) || raw < 0.0f) {
			return false;
		}
		out_dist = std::clamp(static_cast<int>(std::round(raw)), 0, side.max_dist);
		return true;
	};

	int dyn_l = 0, dyn_r = 0, dyn_t = 0, dyn_b = 0;
	if (!eval_dyn_side(rule.dyn_left, dyn_l) || !eval_dyn_side(rule.dyn_right, dyn_r) ||
		!eval_dyn_side(rule.dyn_top, dyn_t) || !eval_dyn_side(rule.dyn_bottom, dyn_b)) {
		return false;
	}

	const bool any_zero_dist = (rule.dyn_left.enabled && dyn_l == 0) || (rule.dyn_right.enabled && dyn_r == 0) ||
							   (rule.dyn_top.enabled && dyn_t == 0) || (rule.dyn_bottom.enabled && dyn_b == 0);

	const int min_dx = static_cast<int>(rule.min_dx);
	const int max_dx = static_cast<int>(rule.max_dx);
	const int min_dy = static_cast<int>(rule.min_dy);
	const int max_dy = static_cast<int>(rule.max_dy);

	ExprEvalContext ctx;
	ctx.min_dx = min_dx;
	ctx.max_dx = max_dx;
	ctx.min_dy = min_dy;
	ctx.max_dy = max_dy;
	ctx.dyn_l = dyn_l;
	ctx.dyn_r = dyn_r;
	ctx.dyn_t = dyn_t;
	ctx.dyn_b = dyn_b;
	ctx.world_x = static_cast<int>(x);
	ctx.world_y = static_cast<int>(y);
	ctx.rng_state = &xorshift32_state;

	for (const auto& cond : rule.conditions) {
		int x_lo = 0, x_hi = 0, y_lo = 0, y_hi = 0;
		resolve_coord_range(cond.x_mode, static_cast<int>(cond.dx), min_dx, max_dx, dyn_l, dyn_r, x_lo, x_hi);
		resolve_coord_range(cond.y_mode, static_cast<int>(cond.dy), min_dy, max_dy, dyn_t, dyn_b, y_lo, y_hi);
		if (x_lo > x_hi || y_lo > y_hi) {
			continue;
		}
		const bool is_dyn = (cond.x_mode != CoordMode::Fixed || cond.y_mode != CoordMode::Fixed);
		for (int dy = y_lo; dy <= y_hi; ++dy) {
			const int64_t ty = static_cast<int64_t>(y) + dy;
			if (ty < 0 || ty >= static_cast<int64_t>(gh)) {
				return false;
			}
			const uint32_t row_base = static_cast<uint32_t>(ty) * gw;
			for (int dx = x_lo; dx <= x_hi; ++dx) {
				if (is_dyn && dx >= min_dx && dx <= max_dx && dy >= min_dy && dy <= max_dy) {
					return false;
				}
				const int64_t tx = static_cast<int64_t>(x) + dx;
				if (tx < 0 || tx >= static_cast<int64_t>(gw)) {
					return false;
				}
				const uint32_t cond_id = row_base + static_cast<uint32_t>(tx);
				if (!cond.is_allowed(cur_cells[cond_id])) {
					return false;
				}
				if (cond.has_attr_cond && ac > 0) {
					ctx.cur_dx = dx;
					ctx.cur_dy = dy;
					const float* target_attrs = &nxt_attrs[static_cast<size_t>(cond_id) * ac];
					for (size_t a = 0; a < ac; ++a) {
						if (!eval_compiled_condition(cond.attr_conds[a], target_attrs, saved_center_attrs.data(),
													 get_attr, ctx)) {
							return false;
						}
					}
				}
			}
		}
	}

	for (const auto& act : rule.actions) {
		int x_lo = 0, x_hi = 0, y_lo = 0, y_hi = 0;
		resolve_coord_range(act.x_mode, static_cast<int>(act.dx), min_dx, max_dx, dyn_l, dyn_r, x_lo, x_hi);
		resolve_coord_range(act.y_mode, static_cast<int>(act.dy), min_dy, max_dy, dyn_t, dyn_b, y_lo, y_hi);
		if (x_lo > x_hi || y_lo > y_hi) {
			continue;
		}
		const bool is_dyn = (act.x_mode != CoordMode::Fixed || act.y_mode != CoordMode::Fixed);
		for (int dy = y_lo; dy <= y_hi; ++dy) {
			const int64_t ty = static_cast<int64_t>(y) + dy;
			for (int dx = x_lo; dx <= x_hi; ++dx) {
				if (is_dyn && dx >= min_dx && dx <= max_dx && dy >= min_dy && dy <= max_dy) {
					return false;
				}
				const int64_t tx = static_cast<int64_t>(x) + dx;
				if (tx < 0 || tx >= static_cast<int64_t>(gw) || ty < 0 || ty >= static_cast<int64_t>(gh)) {
					continue;
				}
				const uint32_t target_id = static_cast<uint32_t>(ty) * gw + static_cast<uint32_t>(tx);
				if (updated_cells[target_id]) {
					return false;
				}
			}
		}
	}

	struct DynStagedAction {
		uint32_t target_id;
		uint32_t tx;
		uint32_t ty;
		MaterialID target_material;
		float attr_vals[MAX_ATTRIBUTES];
		bool has_attr[MAX_ATTRIBUTES];
		bool updated;
	};
	thread_local std::vector<DynStagedAction> staged;
	staged.clear();

	for (const auto& act : rule.actions) {
		int x_lo = 0, x_hi = 0, y_lo = 0, y_hi = 0;
		resolve_coord_range(act.x_mode, static_cast<int>(act.dx), min_dx, max_dx, dyn_l, dyn_r, x_lo, x_hi);
		resolve_coord_range(act.y_mode, static_cast<int>(act.dy), min_dy, max_dy, dyn_t, dyn_b, y_lo, y_hi);
		if (x_lo > x_hi || y_lo > y_hi) {
			continue;
		}
		for (int dy = y_lo; dy <= y_hi; ++dy) {
			const int64_t ty = static_cast<int64_t>(y) + dy;
			if (ty < 0 || ty >= static_cast<int64_t>(gh)) {
				continue;
			}
			for (int dx = x_lo; dx <= x_hi; ++dx) {
				const int64_t tx = static_cast<int64_t>(x) + dx;
				if (tx < 0 || tx >= static_cast<int64_t>(gw)) {
					continue;
				}
				const uint32_t target_id = static_cast<uint32_t>(ty) * gw + static_cast<uint32_t>(tx);
				if (any_zero_dist) {
					for (const auto& existing : staged) {
						if (existing.target_id == target_id) {
							return false;
						}
					}
				}

				DynStagedAction sa{};
				sa.target_id = target_id;
				sa.tx = static_cast<uint32_t>(tx);
				sa.ty = static_cast<uint32_t>(ty);
				sa.target_material = act.target_material;
				sa.updated = act.updated;

				if (ac > 0) {
					ctx.cur_dx = dx;
					ctx.cur_dy = dy;
					const float* target_attrs = &nxt_attrs[static_cast<size_t>(target_id) * ac];
					const bool mat_changing =
						(act.target_material != MATERIAL_NONE && act.target_material != nxt_cells[target_id]);
					const MaterialDefinition* new_def =
						mat_changing ? &MaterialManager::get_material(act.target_material) : nullptr;
					for (size_t a = 0; a < ac; ++a) {
						if (act.attr_expr_ops[a].empty()) {
							sa.has_attr[a] = false;
							continue;
						}
						float min_v = attr_min[a];
						float max_v = attr_max[a];
						float s_val = new_def
										  ? std::clamp(static_cast<float>(new_def->default_attributes[a]), min_v, max_v)
										  : ((target_id == center_id) ? saved_center_attrs[a] : target_attrs[a]);
						float c_val = saved_center_attrs[a];
						float res_v = ExpressionManager::evaluate_fast(act.attr_expr_ops[a], s_val, c_val, min_v, max_v,
																	   static_cast<uint8_t>(a), get_attr, ctx);
						sa.attr_vals[a] = std::clamp(res_v, min_v, max_v);
						sa.has_attr[a] = true;
					}
				}
				staged.emplace_back(sa);
			}
		}
	}

	for (const auto& sa : staged) {
		float* dst_attrs = (ac > 0) ? &nxt_attrs[static_cast<size_t>(sa.target_id) * ac] : nullptr;
		if (sa.target_material != MATERIAL_NONE) {
			if (sa.target_material != nxt_cells[sa.target_id]) {
				nxt_cells[sa.target_id] = sa.target_material;
				if (ac > 0) {
					const auto& def = MaterialManager::get_material(sa.target_material);
					for (size_t a = 0; a < ac; ++a) {
						float val = std::clamp(static_cast<float>(def.default_attributes[a]), attr_min[a], attr_max[a]);
						bool is_float = ((attr_types >> a) & 1u) != 0u;
						dst_attrs[a] = is_float ? val : std::round(val);
					}
				}
			}
		}
		for (size_t a = 0; a < ac; ++a) {
			if (sa.has_attr[a]) {
				bool is_float = ((attr_types >> a) & 1u) != 0u;
				dst_attrs[a] = is_float ? sa.attr_vals[a] : std::round(sa.attr_vals[a]);
			}
		}
		if (sa.updated) {
			updated_cells[sa.target_id] = 1;
		}
		if (sa.tx != x || sa.ty != y) {
			local_changed++;
		}
	}
	return true;
}

void Grid::update() {
	frame_changed = 0;

	if (processing_mode == ProcessingMode::GPU && Vulkan::is_available()) {
		Vulkan::step(static_cast<uint32_t>(sim_step_count), gpu_needs_upload);
		gpu_data_valid = true;
		gpu_needs_upload = false;
		cpu_synced_with_gpu = false;
		frame_changed = Vulkan::get_changed_cells();
		sim_step_count++;
		mutation_id++;
		return;
	}

	if (updated_cells.size() != Grid::get_size()) {
		updated_cells.assign(Grid::get_size(), 0);
	}

	if (num_active_threads > 0) {
		start_barrier->arrive_and_wait();
		done_barrier->arrive_and_wait();
	}

	std::swap(cells, next_cells);
	if (attr_count > 0) {
		std::swap(cell_attrs, next_cell_attrs);
	}
	sim_step_count++;
	mutation_id++;
}

void Grid::update_attr_layout() {
	uint8_t new_count = 0;
	uint32_t new_types = 0;
	std::array<float, MAX_ATTRIBUTES> new_min = {};
	std::array<float, MAX_ATTRIBUTES> new_max = {};
	compute_attr_metadata(new_count, new_types, new_min, new_max);

	if (cells.empty()) {
		attr_count = new_count;
		attr_types = new_types;
		attr_min = new_min;
		attr_max = new_max;
		return;
	}

	if (new_count == attr_count && new_types == attr_types && new_min == attr_min && new_max == attr_max &&
		cell_attrs.size() == cells.size() * new_count) {
		return;
	}

	if (processing_mode == ProcessingMode::GPU && !cpu_synced_with_gpu) {
		ensure_cpu_synced_from_gpu();
	}

	const uint8_t old_count = attr_count;
	const size_t total = Grid::get_size();
	std::vector<float> new_attrs(total * new_count, 0.0f);

	if (new_count > 0) {
		for (size_t i = 0; i < total; ++i) {
			MaterialID mat = cells[i];
			float* dst = &new_attrs[i * new_count];
			for (uint8_t a = 0; a < new_count; ++a) {
				float val = 0.0f;
				if (a < old_count && !cell_attrs.empty()) {
					val = cell_attrs[i * old_count + a];
				} else {
					const auto& def = MaterialManager::get_material(mat);
					val = static_cast<float>(def.default_attributes[a]);
				}
				val = std::clamp(val, new_min[a], new_max[a]);
				bool is_float = ((new_types >> a) & 1u) != 0u;
				dst[a] = is_float ? val : std::round(val);
			}
		}
	}

	attr_count = new_count;
	attr_types = new_types;
	attr_min = new_min;
	attr_max = new_max;
	cell_attrs = std::move(new_attrs);
	next_cell_attrs.assign(total * new_count, 0.0f);
	mutation_id++;

	if (Vulkan::is_available()) {
		Vulkan::ensure_grid_buffers();
		if (processing_mode == ProcessingMode::GPU) {
			sync_to_gpu();
		}
	}
}

void Grid::set_heatmap_mode(int attr_idx) {
	heatmap_attr_index = attr_idx;
	if (processing_mode == ProcessingMode::GPU && Vulkan::is_available()) {
		Vulkan::set_heatmap_mode(attr_idx);
		Vulkan::refresh_display(gpu_needs_upload);
		gpu_needs_upload = false;
		return;
	}
	draw();
}

void Grid::set_heatmap_logarithmic(bool log_mode) {
	heatmap_logarithmic = log_mode;
	if (processing_mode == ProcessingMode::GPU && Vulkan::is_available()) {
		Vulkan::refresh_display(gpu_needs_upload);
		gpu_needs_upload = false;
		return;
	}
	draw();
}

void Grid::set_heatmap_custom_range(bool custom_range) {
	heatmap_custom_range = custom_range;
	if (processing_mode == ProcessingMode::GPU && Vulkan::is_available()) {
		Vulkan::refresh_display(gpu_needs_upload);
		gpu_needs_upload = false;
		return;
	}
	draw();
}

void Grid::set_heatmap_view_min(float v_min) {
	heatmap_view_min = v_min;
	if (processing_mode == ProcessingMode::GPU && Vulkan::is_available()) {
		Vulkan::refresh_display(gpu_needs_upload);
		gpu_needs_upload = false;
		return;
	}
	draw();
}

void Grid::set_heatmap_view_max(float v_max) {
	heatmap_view_max = v_max;
	if (processing_mode == ProcessingMode::GPU && Vulkan::is_available()) {
		Vulkan::refresh_display(gpu_needs_upload);
		gpu_needs_upload = false;
		return;
	}
	draw();
}

void Grid::draw() {
	if (processing_mode == ProcessingMode::GPU && Vulkan::is_available()) {
		return;
	}

	uint32_t* buffer = Window::get_buffer();
	if (!buffer || cells.empty()) {
		return;
	}

	const uint32_t total = Grid::get_size();
	const uint8_t ac = attr_count;

	if (heatmap_attr_index >= 0 && heatmap_attr_index < static_cast<int>(ac)) {
		const auto& meta = SetManager::get_current_metadata();
		if (heatmap_attr_index < static_cast<int>(meta.attributes.size())) {
			const auto& attr_def = meta.attributes[heatmap_attr_index];
			const size_t hm_idx = static_cast<size_t>(heatmap_attr_index);
			for (uint32_t id = 0; id < total; ++id) {
				float val = cell_attrs[static_cast<size_t>(id) * ac + hm_idx];
				auto col = attr_def.heatmap_gradient.sample(val);
				uint8_t r = static_cast<uint8_t>(std::clamp(col[0] * 255.0f, 0.0f, 255.0f));
				uint8_t g = static_cast<uint8_t>(std::clamp(col[1] * 255.0f, 0.0f, 255.0f));
				uint8_t b = static_cast<uint8_t>(std::clamp(col[2] * 255.0f, 0.0f, 255.0f));
				buffer[id] = (255u << 24) | (b << 16) | (g << 8) | r;
			}
			return;
		}
	}

	const MaterialID* raw_mats = cells.data();
	if (ac == 0) {
		for (uint32_t id = 0; id < total; ++id) {
			buffer[id] = MaterialManager::get_runtime_material(raw_mats[id]).packed_color;
		}
	} else {
		const float* raw_attrs = cell_attrs.data();
		for (uint32_t id = 0; id < total; ++id) {
			const auto& rm = MaterialManager::get_runtime_material(raw_mats[id]);
			buffer[id] = rm.has_color_modifiers
							 ? compute_cell_color_raw(rm, &raw_attrs[static_cast<size_t>(id) * ac], ac)
							 : rm.packed_color;
		}
	}
}

void Grid::draw_material(uint32_t id) {
	if (processing_mode == ProcessingMode::GPU && Vulkan::is_available()) {
		refresh_gpu_display();
		return;
	}

	uint32_t* buffer = Window::get_buffer();
	if (!buffer || cells.empty()) {
		return;
	}

	const uint32_t total = Grid::get_size();
	const auto& rm = MaterialManager::get_runtime_material(static_cast<MaterialID>(id));
	for (uint32_t i = 0; i < total; ++i) {
		if (cells[i] == id) {
			const float* c_attrs = (attr_count > 0) ? &cell_attrs[static_cast<size_t>(i) * attr_count] : nullptr;
			buffer[i] = compute_cell_color_raw(rm, c_attrs, attr_count);
		}
	}
}

MaterialID Grid::get_cell(const uint32_t x, const uint32_t y) {
	if (x >= width || y >= height) {
		return 0;
	}
	ensure_cpu_synced_from_gpu();
	return cells[y * width + x];
}

Cell Grid::get_cell_full(const uint32_t x, const uint32_t y) {
	if (x >= width || y >= height) {
		return Cell{};
	}
	ensure_cpu_synced_from_gpu();
	return read_cell_at(y * width + x);
}

Cell Grid::get_cell_full_const(const uint32_t x, const uint32_t y) {
	if (x >= width || y >= height) {
		return Cell{};
	}
	ensure_cpu_synced_from_gpu();
	return read_cell_at(y * width + x);
}

Cell Grid::inspect_cell(const uint32_t x, const uint32_t y) {
	if (x >= width || y >= height) {
		return Cell{};
	}
	if (processing_mode == ProcessingMode::GPU && Vulkan::is_available() && !cpu_synced_with_gpu) {
		return Vulkan::get_hovered_cell(x, y);
	}
	return read_cell_at(y * width + x);
}

uint32_t Grid::get_cell_display_color(const Cell& c) {
	if (heatmap_attr_index >= 0 && heatmap_attr_index < static_cast<int>(attr_count)) {
		const auto& meta = SetManager::get_current_metadata();
		if (heatmap_attr_index < static_cast<int>(meta.attributes.size())) {
			float val = c.get_attr_f(static_cast<size_t>(heatmap_attr_index));
			auto col = meta.attributes[heatmap_attr_index].heatmap_gradient.sample(val);
			uint8_t r = static_cast<uint8_t>(std::clamp(col[0] * 255.0f, 0.0f, 255.0f));
			uint8_t g = static_cast<uint8_t>(std::clamp(col[1] * 255.0f, 0.0f, 255.0f));
			uint8_t b = static_cast<uint8_t>(std::clamp(col[2] * 255.0f, 0.0f, 255.0f));
			return (255u << 24) | (b << 16) | (g << 8) | r;
		}
	}
	const auto& rm = MaterialManager::get_runtime_material(c.get_material());
	return compute_cell_color(rm, c);
}

void Grid::set_cell(const uint32_t x, const uint32_t y, MaterialID material) {
	if (x >= width || y >= height) {
		return;
	}
	ensure_cpu_synced_from_gpu();
	const uint32_t idx = y * width + x;
	Cell c{};
	c.set_material(material);
	if (attr_count > 0) {
		const auto& def = MaterialManager::get_material(material);
		for (size_t a = 0; a < attr_count; ++a) {
			c.set_attr_f(a, static_cast<float>(def.default_attributes[a]));
		}
	}
	write_cell_at(idx, c);
	gpu_needs_upload = true;
	mutation_id++;

	uint32_t cell_col = get_cell_display_color(c);

	if (processing_mode == ProcessingMode::GPU && Vulkan::is_available()) {
		uint32_t* disp = Vulkan::get_display_buffer();
		if (disp) {
			disp[idx] = cell_col;
		}
		Vulkan::write_staging_cell(idx, c);
	} else {
		uint32_t* buffer = Window::get_buffer();
		if (buffer) {
			buffer[idx] = cell_col;
		}
	}
}

void Grid::set_cell_material_only(const uint32_t x, const uint32_t y, const MaterialID material) {
	if (x >= width || y >= height) {
		return;
	}
	ensure_cpu_synced_from_gpu();
	const uint32_t idx = y * width + x;
	cells[idx] = material;
	gpu_needs_upload = true;
	mutation_id++;

	uint32_t cell_col = 0;
	if (heatmap_attr_index >= 0) {
		cell_col = get_cell_display_color(read_cell_at(idx));
	} else {
		const auto& rm = MaterialManager::get_runtime_material(material);
		if (rm.has_color_modifiers && !rm.color_modifiers.empty() && attr_count > 0) {
			cell_col = compute_cell_color_raw(rm, &cell_attrs[static_cast<size_t>(idx) * attr_count], attr_count);
		} else {
			cell_col = rm.packed_color;
		}
	}

	if (processing_mode == ProcessingMode::GPU && Vulkan::is_available()) {
		uint32_t* disp = Vulkan::get_display_buffer();
		if (disp) {
			disp[idx] = cell_col;
		}
		Vulkan::write_staging_material_only(idx, material);
	} else {
		uint32_t* buffer = Window::get_buffer();
		if (buffer) {
			buffer[idx] = cell_col;
		}
	}
}

void Grid::paint_material_spans(const std::vector<LineSpan>& spans, MaterialID material, bool air_mask,
								bool overwrite_attributes) {
	if (spans.empty() || width == 0 || height == 0) {
		return;
	}

	ensure_cpu_synced_from_gpu();

	const uint32_t w = width;
	const uint32_t h = height;
	MaterialID* raw_mats = cells.data();
	float* raw_attrs = cell_attrs.data();
	const uint8_t ac = attr_count;

	Cell def_cell{};
	def_cell.set_material(material);
	if (ac > 0) {
		const auto& def = MaterialManager::get_material(material);
		for (size_t a = 0; a < ac; ++a) {
			def_cell.set_attr_f(a, static_cast<float>(def.default_attributes[a]));
		}
	}

	const auto& rm = MaterialManager::get_runtime_material(material);
	uint32_t default_color = 0;
	bool constant_color = false;

	if (heatmap_attr_index >= 0) {
		if (overwrite_attributes && heatmap_attr_index < static_cast<int>(ac)) {
			default_color = get_cell_display_color(def_cell);
			constant_color = true;
		} else {
			constant_color = false;
		}
	} else {
		if (!rm.has_color_modifiers || rm.color_modifiers.empty() || overwrite_attributes) {
			default_color = compute_cell_color(rm, def_cell);
			constant_color = true;
		} else {
			constant_color = false;
		}
	}

	const bool is_gpu = (processing_mode == ProcessingMode::GPU && Vulkan::is_available());
	uint32_t* disp = is_gpu ? Vulkan::get_display_buffer() : Window::get_buffer();
	uint32_t* staging = is_gpu ? static_cast<uint32_t*>(Vulkan::get_staging_mapped()) : nullptr;
	const uint32_t stride = is_gpu ? Vulkan::get_allocated_stride_u32() : 0;
	const uint8_t staging_ac = std::min<uint8_t>(ac, stride > 0 ? static_cast<uint8_t>(stride - 1) : 0);

	std::array<uint32_t, MAX_ATTRIBUTES> staging_def_attrs = {};
	for (uint8_t a = 0; a < staging_ac; ++a) {
		staging_def_attrs[a] = std::bit_cast<uint32_t>(def_cell.attrs[a]);
	}

	const auto& meta = SetManager::get_current_metadata();
	const bool in_heatmap = (heatmap_attr_index >= 0 && heatmap_attr_index < static_cast<int>(ac) &&
							 heatmap_attr_index < static_cast<int>(meta.attributes.size()));
	const size_t hm_idx = static_cast<size_t>(heatmap_attr_index);

	for (const auto& span : spans) {
		int y = span.y;
		if (y < 0 || y >= static_cast<int>(h) || span.x0 >= span.x1) {
			continue;
		}
		int x0 = std::clamp(span.x0, 0, static_cast<int>(w));
		int x1 = std::clamp(span.x1, 0, static_cast<int>(w));
		if (x0 >= x1) {
			continue;
		}

		uint32_t row_start = static_cast<uint32_t>(y) * w;

		for (int x = x0; x < x1; ++x) {
			uint32_t idx = row_start + static_cast<uint32_t>(x);
			if (air_mask && material != 0 && raw_mats[idx] != 0) {
				continue;
			}

			raw_mats[idx] = material;

			if (overwrite_attributes) {
				if (ac > 0) {
					float* dst_a = raw_attrs + static_cast<size_t>(idx) * ac;
					for (uint8_t a = 0; a < ac; ++a) {
						dst_a[a] = def_cell.attrs[a];
					}
				}
				if (disp) {
					disp[idx] = default_color;
				}
				if (staging) {
					uint32_t* cell_staging = staging + static_cast<size_t>(idx) * stride;
					cell_staging[0] = static_cast<uint32_t>(material);
					for (uint8_t a = 0; a < staging_ac; ++a) {
						cell_staging[1 + a] = staging_def_attrs[a];
					}
				}
			} else {
				uint32_t cell_col = default_color;
				if (!constant_color) {
					if (in_heatmap) {
						float val = raw_attrs[static_cast<size_t>(idx) * ac + hm_idx];
						auto col = meta.attributes[heatmap_attr_index].heatmap_gradient.sample(val);
						uint8_t r = static_cast<uint8_t>(std::clamp(col[0] * 255.0f, 0.0f, 255.0f));
						uint8_t g = static_cast<uint8_t>(std::clamp(col[1] * 255.0f, 0.0f, 255.0f));
						uint8_t b = static_cast<uint8_t>(std::clamp(col[2] * 255.0f, 0.0f, 255.0f));
						cell_col = (255u << 24) | (b << 16) | (g << 8) | r;
					} else {
						cell_col = compute_cell_color_raw(rm, raw_attrs + static_cast<size_t>(idx) * ac, ac);
					}
				}
				if (disp) {
					disp[idx] = cell_col;
				}
				if (staging) {
					staging[static_cast<size_t>(idx) * stride] = static_cast<uint32_t>(material);
				}
			}
		}
	}

	gpu_needs_upload = true;
	mutation_id++;
}

void Grid::paint_attribute_spans(const std::vector<LineSpan>& spans, uint8_t attr_idx, float delta_or_val,
								 bool set_exact, bool continuous, uint32_t stroke_id,
								 std::vector<uint32_t>& stroke_tracker) {
	if (spans.empty() || width == 0 || height == 0) {
		return;
	}

	const auto& meta = SetManager::get_current_metadata();
	if (attr_idx >= meta.attributes.size() || attr_idx >= attr_count) {
		return;
	}

	ensure_cpu_synced_from_gpu();

	const uint32_t w = width;
	const uint32_t h = height;
	const uint32_t total = w * h;
	if (stroke_tracker.size() != total) {
		stroke_tracker.assign(total, 0);
	}

	MaterialID* raw_mats = cells.data();
	float* raw_attrs = cell_attrs.data();
	const uint8_t ac = attr_count;

	float min_v = static_cast<float>(meta.attributes[attr_idx].min_val);
	float max_v = static_cast<float>(meta.attributes[attr_idx].max_val);
	bool is_float = ((attr_types >> attr_idx) & 1u) != 0u;

	const bool is_gpu = (processing_mode == ProcessingMode::GPU && Vulkan::is_available());
	uint32_t* disp = is_gpu ? Vulkan::get_display_buffer() : Window::get_buffer();
	uint32_t* staging = is_gpu ? static_cast<uint32_t*>(Vulkan::get_staging_mapped()) : nullptr;
	const uint32_t stride = is_gpu ? Vulkan::get_allocated_stride_u32() : 0;
	const uint8_t staging_ac = std::min<uint8_t>(ac, stride > 0 ? static_cast<uint8_t>(stride - 1) : 0);

	const bool in_heatmap = (heatmap_attr_index == static_cast<int>(attr_idx));
	const bool any_heatmap = (heatmap_attr_index >= 0 && heatmap_attr_index < static_cast<int>(ac) &&
							  heatmap_attr_index < static_cast<int>(meta.attributes.size()));
	const size_t hm_idx = static_cast<size_t>(heatmap_attr_index);

	for (const auto& span : spans) {
		int y = span.y;
		if (y < 0 || y >= static_cast<int>(h) || span.x0 >= span.x1) {
			continue;
		}
		int x0 = std::clamp(span.x0, 0, static_cast<int>(w));
		int x1 = std::clamp(span.x1, 0, static_cast<int>(w));
		if (x0 >= x1) {
			continue;
		}

		uint32_t row_start = static_cast<uint32_t>(y) * w;

		for (int x = x0; x < x1; ++x) {
			uint32_t idx = row_start + static_cast<uint32_t>(x);

			if (!continuous && stroke_id != 0 && stroke_tracker[idx] == stroke_id) {
				continue;
			}
			if (stroke_id != 0) {
				stroke_tracker[idx] = stroke_id;
			}

			float* attr_base = raw_attrs + static_cast<size_t>(idx) * ac;
			float cur_val = attr_base[attr_idx];
			float new_val = set_exact ? delta_or_val : (cur_val + delta_or_val);
			new_val = std::clamp(new_val, min_v, max_v);
			if (!is_float) {
				new_val = std::round(new_val);
			}
			attr_base[attr_idx] = new_val;

			uint32_t cell_col = 0;
			if (in_heatmap) {
				auto col = meta.attributes[attr_idx].heatmap_gradient.sample(new_val);
				uint8_t r = static_cast<uint8_t>(std::clamp(col[0] * 255.0f, 0.0f, 255.0f));
				uint8_t g = static_cast<uint8_t>(std::clamp(col[1] * 255.0f, 0.0f, 255.0f));
				uint8_t b = static_cast<uint8_t>(std::clamp(col[2] * 255.0f, 0.0f, 255.0f));
				cell_col = (255u << 24) | (b << 16) | (g << 8) | r;
			} else if (any_heatmap) {
				float val = attr_base[hm_idx];
				auto col = meta.attributes[heatmap_attr_index].heatmap_gradient.sample(val);
				uint8_t r = static_cast<uint8_t>(std::clamp(col[0] * 255.0f, 0.0f, 255.0f));
				uint8_t g = static_cast<uint8_t>(std::clamp(col[1] * 255.0f, 0.0f, 255.0f));
				uint8_t b = static_cast<uint8_t>(std::clamp(col[2] * 255.0f, 0.0f, 255.0f));
				cell_col = (255u << 24) | (b << 16) | (g << 8) | r;
			} else {
				const auto& rm = MaterialManager::get_runtime_material(raw_mats[idx]);
				cell_col = compute_cell_color_raw(rm, attr_base, ac);
			}

			if (disp) {
				disp[idx] = cell_col;
			}
			if (staging && attr_idx < staging_ac) {
				staging[static_cast<size_t>(idx) * stride + 1 + attr_idx] = std::bit_cast<uint32_t>(new_val);
			}
		}
	}

	gpu_needs_upload = true;
	mutation_id++;
}

void Grid::adjust_cell_attr(const uint32_t x, const uint32_t y, const uint8_t attr_idx, const float delta_or_val,
							const bool set_exact) {
	if (x >= width || y >= height) {
		return;
	}
	const auto& meta = SetManager::get_current_metadata();
	if (attr_idx >= meta.attributes.size() || attr_idx >= attr_count) {
		return;
	}
	ensure_cpu_synced_from_gpu();
	const uint32_t idx = y * width + x;

	float min_v = static_cast<float>(meta.attributes[attr_idx].min_val);
	float max_v = static_cast<float>(meta.attributes[attr_idx].max_val);

	Cell c = read_cell_at(idx);
	float cur_val = c.get_attr_f(attr_idx);
	float new_val = set_exact ? delta_or_val : (cur_val + delta_or_val);
	new_val = std::clamp(new_val, min_v, max_v);
	c.set_attr_f(attr_idx, new_val);
	write_cell_at(idx, c);
	gpu_needs_upload = true;
	mutation_id++;

	uint32_t cell_col = get_cell_display_color(c);

	if (processing_mode == ProcessingMode::GPU && Vulkan::is_available()) {
		uint32_t* disp = Vulkan::get_display_buffer();
		if (disp) {
			disp[idx] = cell_col;
		}
		Vulkan::write_staging_cell(idx, c);
	} else {
		uint32_t* buffer = Window::get_buffer();
		if (buffer) {
			buffer[idx] = cell_col;
		}
	}
}

void Grid::set_cell_full(const uint32_t x, const uint32_t y, const Cell& cell) {
	if (x >= width || y >= height) {
		return;
	}
	ensure_cpu_synced_from_gpu();
	const uint32_t idx = y * width + x;
	write_cell_at(idx, cell);
	gpu_needs_upload = true;
	mutation_id++;

	uint32_t cell_col = get_cell_display_color(cell);

	if (processing_mode == ProcessingMode::GPU && Vulkan::is_available()) {
		uint32_t* disp = Vulkan::get_display_buffer();
		if (disp) {
			disp[idx] = cell_col;
		}
		Vulkan::write_staging_cell(idx, cell);
	} else {
		uint32_t* buffer = Window::get_buffer();
		if (buffer) {
			buffer[idx] = cell_col;
		}
	}
}

uint32_t Grid::get_changed_cells() { return frame_changed.load(); }

void Grid::remap_materials(const std::vector<MaterialID>& old_to_new) {
	ensure_cpu_synced_from_gpu();
	const uint32_t total = Grid::get_size();
	for (uint32_t i = 0; i < total; ++i) {
		MaterialID m = cells[i];
		cells[i] = (m < old_to_new.size()) ? old_to_new[m] : 0;
	}
	mutation_id++;
	if (processing_mode == ProcessingMode::GPU && Vulkan::is_available()) {
		sync_to_gpu();
	} else {
		draw();
	}
}

Cell Grid::make_empty_cell() {
	Cell cell{};
	cell.set_material(0);
	if (attr_count > 0) {
		const auto& def = MaterialManager::get_material(0);
		for (size_t a = 0; a < attr_count; ++a) {
			cell.set_attr_f(a, static_cast<float>(def.default_attributes[a]));
		}
	}
	return cell;
}

void Grid::clear() {
	const uint32_t total = Grid::get_size();
	resize_storage_buffers(total, attr_count);
	Cell empty_cell = make_empty_cell();
	std::fill(cells.begin(), cells.end(), empty_cell.material);
	std::fill(next_cells.begin(), next_cells.end(), empty_cell.material);
	if (attr_count > 0) {
		for (uint32_t i = 0; i < total; ++i) {
			float* dst = &cell_attrs[static_cast<size_t>(i) * attr_count];
			for (uint8_t a = 0; a < attr_count; ++a) {
				dst[a] = empty_cell.attrs[a];
			}
		}
		next_cell_attrs = cell_attrs;
	}
	updated_cells.assign(total, 0);
	mutation_id++;
	if (Vulkan::is_available()) {
		Vulkan::clear();
	}
	gpu_needs_upload = false;
	gpu_data_valid = true;
	cpu_synced_with_gpu = true;
	draw();
	uint32_t* buf = Window::get_buffer();
	if (buf && heatmap_attr_index >= 0) {
		const auto& meta = SetManager::get_current_metadata();
		if (heatmap_attr_index < static_cast<int>(meta.attributes.size())) {
			float val = empty_cell.get_attr_f(heatmap_attr_index);
			auto col = meta.attributes[heatmap_attr_index].heatmap_gradient.sample(val);
			uint8_t r = static_cast<uint8_t>(std::clamp(col[0] * 255.0f, 0.0f, 255.0f));
			uint8_t g = static_cast<uint8_t>(std::clamp(col[1] * 255.0f, 0.0f, 255.0f));
			uint8_t b = static_cast<uint8_t>(std::clamp(col[2] * 255.0f, 0.0f, 255.0f));
			uint32_t hm_col = (255u << 24) | (b << 16) | (g << 8) | r;
			std::fill_n(buf, total, hm_col);
		}
	}
	frame_changed = 0;
}

void Grid::restore_state(const std::vector<MaterialID>& state) {
	const uint32_t total = Grid::get_size();
	if (state.size() != total) {
		return;
	}

	resize_storage_buffers(total, attr_count);
	cells = state;
	if (attr_count > 0) {
		const auto& meta = SetManager::get_current_metadata();
		for (uint32_t i = 0; i < total; ++i) {
			const auto& def = MaterialManager::get_material(state[i]);
			float* dst = &cell_attrs[static_cast<size_t>(i) * attr_count];
			for (size_t a = 0; a < attr_count; ++a) {
				float min_v = (a < meta.attributes.size()) ? static_cast<float>(meta.attributes[a].min_val) : -1e9f;
				float max_v = (a < meta.attributes.size()) ? static_cast<float>(meta.attributes[a].max_val) : 1e9f;
				float val = std::clamp(static_cast<float>(def.default_attributes[a]), min_v, max_v);
				bool is_float = ((attr_types >> a) & 1u) != 0u;
				dst[a] = is_float ? val : std::round(val);
			}
		}
	}
	mutation_id++;

	if (processing_mode == ProcessingMode::GPU && Vulkan::is_available()) {
		sync_to_gpu();
		Vulkan::refresh_display();
	} else {
		draw();
	}
}

void Grid::restore_state_full(const std::vector<Cell>& state) {
	const uint32_t total = Grid::get_size();
	if (state.size() != total) {
		return;
	}

	resize_storage_buffers(total, attr_count);
	const auto& meta = SetManager::get_current_metadata();
	for (uint32_t i = 0; i < total; ++i) {
		Cell cell = state[i];
		for (size_t a = 0; a < attr_count; ++a) {
			float min_v = (a < meta.attributes.size()) ? static_cast<float>(meta.attributes[a].min_val) : -1e9f;
			float max_v = (a < meta.attributes.size()) ? static_cast<float>(meta.attributes[a].max_val) : 1e9f;
			cell.set_attr_f(a, std::clamp(cell.get_attr_f(a), min_v, max_v));
		}
		write_cell_at(i, cell);
	}
	mutation_id++;

	if (processing_mode == ProcessingMode::GPU && Vulkan::is_available()) {
		sync_to_gpu();
		Vulkan::refresh_display();
	} else {
		draw();
	}
}

std::vector<MaterialID> Grid::get_all_cells() {
	ensure_cpu_synced_from_gpu();
	return cells;
}

std::vector<Cell> Grid::get_all_cells_full() {
	ensure_cpu_synced_from_gpu();
	const uint32_t total = Grid::get_size();
	std::vector<Cell> state(total);
	for (uint32_t i = 0; i < total; ++i) {
		state[i] = read_cell_at(i);
	}
	return state;
}
