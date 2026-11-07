#include "grid.hpp"

#include <algorithm>
#include <bit>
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

ProcessingMode Grid::processing_mode = ProcessingMode::CPU;
std::vector<uint64_t> Grid::cells_storage;
std::vector<uint64_t> Grid::next_cells_storage;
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
AttributeLayout Grid::attr_layout = AttributeLayout::Layout_3x16;
uint32_t Grid::attr_types = 0;
CellBitLayout Grid::cell_layout{};

void Grid::resize_storage_buffers(size_t cell_count, uint8_t stride_bytes) {
	size_t total_bytes = cell_count * static_cast<size_t>(stride_bytes);
	size_t u64_words = (total_bytes + 7) / 8;
	if (u64_words == 0)
		u64_words = 1;
	cells_storage.resize(u64_words, 0);
	next_cells_storage.resize(u64_words, 0);
}

static uint8_t compute_min_int_bits(const AttributeDefinition& attr) {
	if (attr.min_val >= 0.0) {
		uint64_t max_v = static_cast<uint64_t>(std::max(0.0, std::ceil(attr.max_val)));
		if (max_v <= 1ULL)
			return 1;
		if (max_v >= 0xFFFFFFFFULL)
			return 32;
		uint8_t b = static_cast<uint8_t>(std::bit_width(max_v));
		return std::clamp<uint8_t>(b, 1, 32);
	} else {
		int64_t min_v = static_cast<int64_t>(std::floor(attr.min_val));
		int64_t max_v = static_cast<int64_t>(std::ceil(attr.max_val));
		uint64_t neg_mag = (min_v < 0) ? static_cast<uint64_t>(-(min_v + 1)) : 0ULL;
		uint64_t pos_mag = (max_v > 0) ? static_cast<uint64_t>(max_v) : 0ULL;
		uint64_t mag = std::max(neg_mag, pos_mag);
		if (mag >= 0x7FFFFFFFULL)
			return 32;
		uint8_t mag_bits = (mag == 0) ? 1 : static_cast<uint8_t>(std::bit_width(mag));
		return std::clamp<uint8_t>(static_cast<uint8_t>(mag_bits + 1), 2, 32);
	}
}

CellBitLayout Grid::compute_cell_layout() {
	CellBitLayout layout{};
	const auto& meta = SetManager::get_current_metadata();
	const auto& attrs = meta.attributes;

	MaterialID max_mat = MaterialManager::get_max_material_id();
	uint8_t min_needed_mat_bits = (max_mat <= 1) ? 1 : static_cast<uint8_t>(std::bit_width(static_cast<uint32_t>(max_mat)));
	min_needed_mat_bits = std::clamp<uint8_t>(min_needed_mat_bits, 1, 16);

	if (min_needed_mat_bits <= 1)
		layout.save_mat_bits = 1;
	else if (min_needed_mat_bits <= 2)
		layout.save_mat_bits = 2;
	else if (min_needed_mat_bits <= 4)
		layout.save_mat_bits = 4;
	else if (min_needed_mat_bits <= 8)
		layout.save_mat_bits = 8;
	else
		layout.save_mat_bits = 16;

	layout.attr_count = static_cast<uint8_t>(std::min<size_t>(attrs.size(), 3));
	layout.attr_types = 0;

	for (size_t i = 0; i < layout.attr_count; ++i) {
		layout.attr_min[i] = static_cast<float>(attrs[i].min_val);
		layout.attr_max[i] = static_cast<float>(attrs[i].max_val);
		if (attrs[i].type == AttributeType::Float) {
			layout.attr_types |= (1u << i);
		}
		if (attrs[i].min_val >= 0.0) {
			layout.attr_types |= (1u << (i + 4));
		}
	}

	uint8_t mat_bits = 8;
	if (meta.material_bit_override >= 1 && meta.material_bit_override <= 16) {
		mat_bits = std::max<uint8_t>(min_needed_mat_bits, meta.material_bit_override);
	} else if (layout.attr_count == 0) {
		if (meta.bandwidth_mode == CellBandwidthMode::Compact) {
			mat_bits = min_needed_mat_bits;
		} else {
			mat_bits = (max_mat >= 256) ? 16 : 8;
		}
	} else {
		if (meta.bandwidth_mode == CellBandwidthMode::Compact ||
			meta.bandwidth_mode == CellBandwidthMode::MaxPrecision) {
			mat_bits = min_needed_mat_bits;
		} else {
			mat_bits = (max_mat >= 256) ? 16 : 8;
		}
	}

	std::array<uint8_t, 3> abits = {0, 0, 0};
	if (layout.attr_count > 0) {
		if (meta.bandwidth_mode == CellBandwidthMode::Compact) {
			for (size_t i = 0; i < layout.attr_count; ++i) {
				if (attrs[i].bit_width >= 1 && attrs[i].bit_width <= 32) {
					abits[i] = attrs[i].bit_width;
				} else if (attrs[i].type == AttributeType::Int) {
					abits[i] = compute_min_int_bits(attrs[i]);
				} else {
					abits[i] = 16;
				}
			}
		} else if (meta.bandwidth_mode == CellBandwidthMode::MaxPrecision) {
			uint8_t avail = static_cast<uint8_t>(63 - mat_bits);
			uint8_t manual_sum = 0;
			uint8_t auto_count = 0;
			for (size_t i = 0; i < layout.attr_count; ++i) {
				if (attrs[i].bit_width >= 1 && attrs[i].bit_width <= 32) {
					abits[i] = attrs[i].bit_width;
					manual_sum += abits[i];
				} else if (attrs[i].type == AttributeType::Int) {
					uint8_t needed = compute_min_int_bits(attrs[i]);
					abits[i] = needed;
					manual_sum += needed;
				} else {
					auto_count++;
				}
			}
			if (auto_count > 0) {
				int rem = static_cast<int>(avail) - static_cast<int>(manual_sum);
				if (rem < auto_count)
					rem = auto_count;
				for (size_t i = 0; i < layout.attr_count; ++i) {
					if (abits[i] == 0) {
						uint8_t share = static_cast<uint8_t>(std::min<int>(32, rem / auto_count));
						abits[i] = std::max<uint8_t>(1, share);
						rem -= abits[i];
						auto_count--;
					}
				}
			} else {
				// All attributes are Int or manual: if no manual override, give extra bits up to 32
				int rem = static_cast<int>(avail) - static_cast<int>(manual_sum);
				for (size_t i = 0; i < layout.attr_count && rem > 0; ++i) {
					if (attrs[i].bit_width == 0 && abits[i] < 32) {
						uint8_t add = static_cast<uint8_t>(std::min<int>(32 - abits[i], rem));
						abits[i] += add;
						rem -= add;
					}
				}
			}
		} else {
			// Auto mode: balance precision and bandwidth automatically
			for (size_t i = 0; i < layout.attr_count; ++i) {
				if (attrs[i].bit_width >= 1 && attrs[i].bit_width <= 32) {
					abits[i] = attrs[i].bit_width;
				} else if (attrs[i].type == AttributeType::Int) {
					uint8_t min_b = compute_min_int_bits(attrs[i]);
					if (min_b <= 8)
						abits[i] = 8;
					else if (min_b <= 16)
						abits[i] = 16;
					else
						abits[i] = 32;
				} else {
					if (layout.attr_count == 1)
						abits[i] = 32;
					else if (layout.attr_count == 2)
						abits[i] = (i == 0) ? 32 : 16;
					else
						abits[i] = 16;
				}
			}

			// In Auto mode, if shrinking mat_bits to min_needed_mat_bits allows fitting into a smaller
			// GPU or CPU stride tier (e.g. <= 31 bits for 32-bit GPU cell or <= 63 bits when manual bits are large),
			// automatically shrink mat_bits!
			if (meta.material_bit_override == 0) {
				uint16_t attr_sum = abits[0] + abits[1] + abits[2];
				if ((mat_bits + attr_sum > 63 && min_needed_mat_bits + attr_sum <= 63) ||
					(mat_bits + attr_sum > 31 && min_needed_mat_bits + attr_sum <= 31) ||
					(mat_bits + attr_sum > 16 && min_needed_mat_bits + attr_sum <= 16) ||
					(mat_bits + attr_sum > 8 && min_needed_mat_bits + attr_sum <= 8)) {
					mat_bits = min_needed_mat_bits;
				}
			}
		}
	}

	// Enforce total_data_bits <= 63 (leaving bit 63 for GPU updated flag)
	uint16_t sum_attr = abits[0] + abits[1] + abits[2];
	if (mat_bits + sum_attr > 63 && meta.material_bit_override == 0 && mat_bits > min_needed_mat_bits) {
		uint16_t excess = (mat_bits + sum_attr) - 63;
		uint8_t can_shrink = mat_bits - min_needed_mat_bits;
		mat_bits -= static_cast<uint8_t>(std::min<uint16_t>(excess, can_shrink));
	}
	while (mat_bits + abits[0] + abits[1] + abits[2] > 63) {
		size_t max_i = 0;
		for (size_t i = 1; i < layout.attr_count; ++i) {
			if (abits[i] > abits[max_i])
				max_i = i;
		}
		if (abits[max_i] <= 1)
			break;
		abits[max_i]--;
	}

	layout.mat_bits = mat_bits;
	layout.attr_bits = abits;
	uint8_t cur_offset = mat_bits;
	for (size_t i = 0; i < 3; ++i) {
		layout.attr_offsets[i] = cur_offset;
		cur_offset += abits[i];
	}
	layout.total_data_bits = cur_offset;

	if (layout.total_data_bits <= 8)
		layout.cpu_stride_bytes = 1;
	else if (layout.total_data_bits <= 16)
		layout.cpu_stride_bytes = 2;
	else if (layout.total_data_bits <= 32)
		layout.cpu_stride_bytes = 4;
	else
		layout.cpu_stride_bytes = 8;

	layout.gpu_stride_u32 = (layout.total_data_bits <= 31) ? 1 : 2;
	return layout;
}

void Grid::init() {
	if (!workers.empty()) {
		shutdown();
	}
	cell_layout = compute_cell_layout();
	attr_types = cell_layout.attr_types;
	num_active_threads = std::max(1u, Grid::get_num_strips_y() / 2);
	resize_storage_buffers(Grid::get_size(), cell_layout.cpu_stride_bytes);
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
	const uint8_t stride = cell_layout.cpu_stride_bytes;
	const size_t new_total = static_cast<size_t>(new_width) * new_height;
	const size_t new_u64_words = std::max<size_t>(1, (new_total * stride + 7) / 8);
	std::vector<uint64_t> new_storage(new_u64_words, 0);

	auto write_to_buf = [stride](void* buf, size_t idx, uint64_t raw) {
		switch (stride) {
			case 1:
				static_cast<uint8_t*>(buf)[idx] = static_cast<uint8_t>(raw);
				break;
			case 2:
				static_cast<uint16_t*>(buf)[idx] = static_cast<uint16_t>(raw);
				break;
			case 4:
				static_cast<uint32_t*>(buf)[idx] = static_cast<uint32_t>(raw);
				break;
			default:
				static_cast<uint64_t*>(buf)[idx] = raw;
				break;
		}
	};

	if (empty_cell.raw != 0) {
		for (size_t i = 0; i < new_total; ++i) {
			write_to_buf(new_storage.data(), i, empty_cell.raw);
		}
	}

	if (preserve_content && !cells_storage.empty()) {
		uint32_t copy_w = std::min(width, new_width);
		uint32_t copy_h = std::min(height, new_height);
		uint8_t* dst_bytes = reinterpret_cast<uint8_t*>(new_storage.data());
		const uint8_t* src_bytes = reinterpret_cast<const uint8_t*>(cells_storage.data());
		for (uint32_t y = 0; y < copy_h; ++y) {
			std::memcpy(dst_bytes + (static_cast<size_t>(y) * new_width) * stride,
						src_bytes + (static_cast<size_t>(y) * width) * stride,
						static_cast<size_t>(copy_w) * stride);
		}
	}

	width = new_width;
	height = new_height;
	cells_storage = std::move(new_storage);
	next_cells_storage.assign(new_u64_words, 0);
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
		const size_t stride = Grid::cell_layout.cpu_stride_bytes;
		uint8_t* dst_bytes = reinterpret_cast<uint8_t*>(next_cells_storage.data());
		const uint8_t* src_bytes = reinterpret_cast<const uint8_t*>(cells_storage.data());

		for (uint32_t sy = thread_id; sy < total_strips; sy += num_active_threads) {
			const uint32_t y_start = sy * 16;
			const uint32_t y_end = std::min(gh, y_start + 16);
			const size_t cell_offset = static_cast<size_t>(y_start) * gw;
			const size_t cell_count = static_cast<size_t>(y_end - y_start) * gw;
			std::memcpy(dst_bytes + cell_offset * stride, src_bytes + cell_offset * stride, cell_count * stride);
			std::memset(updated_cells.data() + cell_offset, 0, cell_count);
		}
		copy_barrier->arrive_and_wait();

		uint32_t local_changed = 0;
		const bool reverse_x = (sim_step_count % 2 == 0);
		const bool reverse_y = (sim_step_count % 2 == 1);
		const bool swap_phases = (sim_step_count % 2 == 1);

		for (uint32_t p_id = 0; p_id < 2; ++p_id) {
			const uint32_t target_sy_mod = swap_phases ? (1 - p_id) : p_id;

			uint32_t strip_idx_in_phase = 0;
			for (uint32_t sy_id = 0; sy_id < total_strips; ++sy_id) {
				const uint32_t sy = reverse_y ? (total_strips - 1 - sy_id) : sy_id;
				if (sy % 2 != target_sy_mod) {
					continue;
				}

				if (strip_idx_in_phase % num_active_threads == thread_id) {
					switch (stride) {
						case 1:
							update_strip_1d_t<uint8_t>(sy, reverse_x, reverse_y, local_changed);
							break;
						case 2:
							update_strip_1d_t<uint16_t>(sy, reverse_x, reverse_y, local_changed);
							break;
						case 4:
							update_strip_1d_t<uint32_t>(sy, reverse_x, reverse_y, local_changed);
							break;
						default:
							update_strip_1d_t<uint64_t>(sy, reverse_x, reverse_y, local_changed);
							break;
					}
				}
				strip_idx_in_phase++;
			}
			phase_barrier->arrive_and_wait();
		}

		frame_changed += local_changed;
		done_barrier->arrive_and_wait();
	}
}

template <typename CellWord>
bool Grid::apply_compiled_rules_t(const std::vector<CompiledRule>& rules, const uint32_t cx, const uint32_t cy,
								  const bool is_fast_path, uint32_t& local_changed) {
	bool any_match_found = false;
	const uint32_t center_id = cy * Grid::get_width() + cx;

	for (const CompiledRule& cur : rules) {
		if (xorshift32() % (100 * 1000) >= static_cast<uint32_t>(cur.chance * 1000))
			continue;

		const size_t num_variants = cur.variants.size();
		bool match_found = false;

		if (num_variants == 1) {
			const CompiledRuleVariant& rule = cur.variants[0];
			if (is_fast_path) {
				match_found = Grid::try_apply_rule_fast_t<CellWord>(rule, center_id, local_changed);
			} else {
				match_found = Grid::try_apply_rule_safe_t<CellWord>(rule, cx, cy, local_changed);
			}
		} else if (num_variants == 2) {
			const uint32_t start_id = xorshift32() & 1;
			for (uint32_t step = 0; step < 2; ++step) {
				const CompiledRuleVariant& rule = cur.variants[(start_id + step) & 1];
				if (is_fast_path) {
					if (Grid::try_apply_rule_fast_t<CellWord>(rule, center_id, local_changed)) {
						match_found = true;
						if (!cur.multi_apply) {
							break;
						}
					}
				} else {
					if (Grid::try_apply_rule_safe_t<CellWord>(rule, cx, cy, local_changed)) {
						match_found = true;
						if (!cur.multi_apply) {
							break;
						}
					}
				}
			}
		} else if (num_variants == 4) {
			static const uint8_t perms[24][4] = {{0, 1, 2, 3}, {0, 1, 3, 2}, {0, 2, 1, 3}, {0, 2, 3, 1}, {0, 3, 1, 2},
												 {0, 3, 2, 1}, {1, 0, 2, 3}, {1, 0, 3, 2}, {1, 2, 0, 3}, {1, 2, 3, 0},
												 {1, 3, 0, 2}, {1, 3, 2, 0}, {2, 0, 1, 3}, {2, 0, 3, 1}, {2, 1, 0, 3},
												 {2, 1, 3, 0}, {2, 3, 0, 1}, {2, 3, 1, 0}, {3, 0, 1, 2}, {3, 0, 2, 1},
												 {3, 1, 0, 2}, {3, 1, 2, 0}, {3, 2, 0, 1}, {3, 2, 1, 0}};
			uint32_t perm_id = xorshift32() % 24;
			for (uint32_t step = 0; step < 4; ++step) {
				const CompiledRuleVariant& rule = cur.variants[perms[perm_id][step]];
				if (is_fast_path) {
					if (Grid::try_apply_rule_fast_t<CellWord>(rule, center_id, local_changed)) {
						match_found = true;
						if (!cur.multi_apply) {
							break;
						}
					}
				} else {
					if (Grid::try_apply_rule_safe_t<CellWord>(rule, cx, cy, local_changed)) {
						match_found = true;
						if (!cur.multi_apply) {
							break;
						}
					}
				}
			}
		} else if (num_variants > 0) {
			const uint32_t start_id = xorshift32() % num_variants;
			for (uint32_t step = 0; step < num_variants; ++step) {
				const CompiledRuleVariant& rule = cur.variants[(start_id + step) % num_variants];
				if (is_fast_path) {
					if (Grid::try_apply_rule_fast_t<CellWord>(rule, center_id, local_changed)) {
						match_found = true;
						if (!cur.multi_apply) {
							break;
						}
					}
				} else {
					if (Grid::try_apply_rule_safe_t<CellWord>(rule, cx, cy, local_changed)) {
						match_found = true;
						if (!cur.multi_apply) {
							break;
						}
					}
				}
			}
		}

		if (match_found) {
			any_match_found = true;
			if (!cur.continue_to_next) {
				break;
			}
		}
	}

	return any_match_found;
}

template <typename CellWord>
void Grid::update_strip_1d_t(const uint32_t sy, const bool reverse_x, const bool reverse_y, uint32_t& local_changed) {
	const uint32_t gw = Grid::get_width();
	const uint32_t gh = Grid::get_height();
	const uint32_t y_start = sy * 16;
	const uint32_t y_end = std::min(gh, y_start + 16);
	const CellWord* cur_cells = reinterpret_cast<const CellWord*>(cells_storage.data());
	const uint64_t mat_mask = (1ULL << cell_layout.mat_bits) - 1ULL;

	for (uint32_t y = 0; y < (y_end - y_start); ++y) {
		for (uint32_t x = 0; x < gw; ++x) {
			const uint32_t cx = reverse_x ? (gw - 1 - x) : x;
			const uint32_t cy = reverse_y ? (y_end - 1 - y) : (y_start + y);
			const uint32_t center_id = cy * gw + cx;

			if (updated_cells[center_id])
				continue;

			const MaterialID mat = static_cast<MaterialID>(static_cast<uint64_t>(cur_cells[center_id]) & mat_mask);
			const auto& rules = MaterialManager::get_runtime_material(mat).rules;
			if (rules.empty())
				continue;

			const bool is_fast_path = (cx >= static_cast<uint32_t>(max_rule_radius_x) &&
									   cx < gw - static_cast<uint32_t>(max_rule_radius_x) &&
									   cy >= static_cast<uint32_t>(max_rule_radius_y) &&
									   cy < gh - static_cast<uint32_t>(max_rule_radius_y));

			apply_compiled_rules_t<CellWord>(rules, cx, cy, is_fast_path, local_changed);
		}
	}
}

template <typename F>
inline static bool eval_compiled_condition(const CompiledCondition& cc, const Cell& target_cell,
										   const Cell& center_cell, const std::vector<AttributeDefinition>& set_attrs,
										   F&& get_attr) {
	if (cc.op == CompareOp::None)
		return true;
	float val = target_cell.get_attr_f(cc.attr_index);
	float center_val = center_cell.get_attr_f(cc.attr_index);
	float min_v = (cc.attr_index < set_attrs.size()) ? static_cast<float>(set_attrs[cc.attr_index].min_val) : -1e9f;
	float max_v = (cc.attr_index < set_attrs.size()) ? static_cast<float>(set_attrs[cc.attr_index].max_val) : 1e9f;
	float target_val = eval_expr_fast(cc.expr_ops, val, center_val, min_v, max_v, cc.attr_index, get_attr);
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

template <typename CellWord>
bool Grid::try_apply_rule_fast_t(const CompiledRuleVariant& rule, const uint32_t center_id, uint32_t& local_changed) {
	const CellWord* cur_cells = reinterpret_cast<const CellWord*>(cells_storage.data());
	CellWord* nxt_cells = reinterpret_cast<CellWord*>(next_cells_storage.data());
	const CellBitLayout& layout = cell_layout;
	const uint64_t mat_mask = (1ULL << layout.mat_bits) - 1ULL;

	// Ultra-fast path when rule and set have no attribute logic
	if (!rule.has_attribute_logic && layout.attr_count == 0) [[likely]] {
		for (const auto& cond : rule.conditions) {
			MaterialID m = static_cast<MaterialID>(static_cast<uint64_t>(cur_cells[center_id + cond.offset]) & mat_mask);
			if (!cond.is_allowed(m)) {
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
				nxt_cells[target_id] = static_cast<CellWord>(act.target_material & mat_mask);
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
	const Cell saved_center{static_cast<uint64_t>(nxt_cells[center_id])};
	const auto& set_attrs = SetManager::get_current_metadata().attributes;
	uint32_t cx = center_id % gw;
	uint32_t cy = center_id / gw;
	auto get_attr = [&](int8_t dx, int8_t dy, uint8_t attr_i) -> float {
		if (dx == 0 && dy == 0) {
			return saved_center.get_attr_f(attr_i, layout);
		}
		int64_t sx = static_cast<int64_t>(cx) + dx;
		int64_t sy = static_cast<int64_t>(cy) + dy;
		if (sx >= 0 && sx < static_cast<int64_t>(gw) && sy >= 0 && sy < static_cast<int64_t>(gh)) {
			uint32_t s_id = static_cast<uint32_t>(sy) * gw + static_cast<uint32_t>(sx);
			return Cell{static_cast<uint64_t>(nxt_cells[s_id])}.get_attr_f(attr_i, layout);
		}
		return (attr_i < set_attrs.size()) ? static_cast<float>(set_attrs[attr_i].default_val) : 0.0f;
	};

	for (const auto& cond : rule.conditions) {
		const Cell c{static_cast<uint64_t>(cur_cells[center_id + cond.offset])};
		if (!cond.is_allowed(c.get_material(layout))) {
			return false;
		}
		if (cond.has_attr_cond) {
			const Cell target_c{static_cast<uint64_t>(nxt_cells[center_id + cond.offset])};
			for (size_t a = 0; a < layout.attr_count; ++a) {
				if (!eval_compiled_condition(cond.attr_conds[a], target_c, saved_center, set_attrs, get_attr)) {
					return false;
				}
			}
		}
	}

	for (const auto& act : rule.actions) {
		uint32_t target_id = center_id + act.offset;
		if (updated_cells[target_id]) {
			return false;
		}
	}

	struct StagedAction {
		uint32_t target_id;
		MaterialID target_material;
		float attr_vals[3];
		bool has_attr[3];
		bool updated;
	};
	std::array<StagedAction, 100> staged;
	size_t num_staged = 0;

	for (const auto& act : rule.actions) {
		if (num_staged >= staged.size())
			break;
		uint32_t target_id = center_id + act.offset;
		StagedAction& sa = staged[num_staged++];
		sa.target_id = target_id;
		sa.target_material = act.target_material;
		sa.updated = act.updated;

		const Cell target_c{static_cast<uint64_t>(nxt_cells[target_id])};
		for (size_t a = 0; a < 3; ++a) {
			sa.has_attr[a] = false;
			if (a >= layout.attr_count || act.attr_expr_ops[a].empty())
				continue;
			float min_v = layout.attr_min[a];
			float max_v = layout.attr_max[a];
			float s_val = target_c.get_attr_f(a, layout);
			float c_val = saved_center.get_attr_f(a, layout);
			sa.attr_vals[a] =
				eval_expr_fast(act.attr_expr_ops[a], s_val, c_val, min_v, max_v, static_cast<uint8_t>(a), get_attr);
			sa.has_attr[a] = true;
		}
	}

	for (size_t i = 0; i < num_staged; ++i) {
		const auto& sa = staged[i];
		Cell dst_c{static_cast<uint64_t>(nxt_cells[sa.target_id])};
		if (sa.target_material != MATERIAL_NONE) {
			if (sa.target_material != dst_c.get_material(layout)) {
				dst_c.set_material(sa.target_material, layout);
				if (layout.attr_count > 0) {
					const auto& def = MaterialManager::get_material(sa.target_material);
					for (size_t a = 0; a < layout.attr_count; ++a) {
						dst_c.set_attr_f(a, static_cast<float>(def.default_attributes[a]), layout);
					}
				}
			}
		}
		for (size_t a = 0; a < layout.attr_count; ++a) {
			if (sa.has_attr[a]) {
				dst_c.set_attr_f(a, sa.attr_vals[a], layout);
			}
		}
		nxt_cells[sa.target_id] = static_cast<CellWord>(dst_c.raw);
		if (sa.updated) {
			updated_cells[sa.target_id] = 1;
		}
		if (sa.target_id != center_id) {
			local_changed++;
		}
	}
	return true;
}

template <typename CellWord>
bool Grid::try_apply_rule_safe_t(const CompiledRuleVariant& rule, const uint32_t x, const uint32_t y,
								 uint32_t& local_changed) {
	const CellWord* cur_cells = reinterpret_cast<const CellWord*>(cells_storage.data());
	CellWord* nxt_cells = reinterpret_cast<CellWord*>(next_cells_storage.data());
	const CellBitLayout& layout = cell_layout;
	const uint32_t gw = Grid::get_width();
	const uint32_t gh = Grid::get_height();
	const uint32_t center_id = y * gw + x;

	const Cell saved_center{static_cast<uint64_t>(nxt_cells[center_id])};
	const auto& set_attrs = SetManager::get_current_metadata().attributes;
	auto get_attr = [&](int8_t dx, int8_t dy, uint8_t attr_i) -> float {
		if (dx == 0 && dy == 0) {
			return saved_center.get_attr_f(attr_i, layout);
		}
		int64_t sx = static_cast<int64_t>(x) + dx;
		int64_t sy = static_cast<int64_t>(y) + dy;
		if (sx >= 0 && sx < static_cast<int64_t>(gw) && sy >= 0 && sy < static_cast<int64_t>(gh)) {
			return Cell{static_cast<uint64_t>(nxt_cells[static_cast<uint32_t>(sy) * gw + static_cast<uint32_t>(sx)])}
				.get_attr_f(attr_i, layout);
		}
		return (attr_i < set_attrs.size()) ? static_cast<float>(set_attrs[attr_i].default_val) : 0.0f;
	};

	for (const auto& cond : rule.conditions) {
		const uint32_t tx = x + cond.dx;
		const uint32_t ty = y + cond.dy;

		if (tx >= gw || ty >= gh) {
			return false;
		}

		const Cell c{static_cast<uint64_t>(cur_cells[ty * gw + tx])};
		if (!cond.is_allowed(c.get_material(layout))) {
			return false;
		}
		if (cond.has_attr_cond) {
			const Cell target_c{static_cast<uint64_t>(nxt_cells[ty * gw + tx])};
			for (size_t a = 0; a < layout.attr_count; ++a) {
				if (!eval_compiled_condition(cond.attr_conds[a], target_c, saved_center, set_attrs, get_attr)) {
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
		float attr_vals[3];
		bool has_attr[3];
		bool updated;
	};
	std::array<StagedAction, 100> staged;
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

		const Cell target_c{static_cast<uint64_t>(nxt_cells[target_id])};
		for (size_t a = 0; a < 3; ++a) {
			sa.has_attr[a] = false;
			if (a >= layout.attr_count || act.attr_expr_ops[a].empty())
				continue;
			float min_v = layout.attr_min[a];
			float max_v = layout.attr_max[a];
			float s_val = target_c.get_attr_f(a, layout);
			float c_val = saved_center.get_attr_f(a, layout);
			sa.attr_vals[a] =
				eval_expr_fast(act.attr_expr_ops[a], s_val, c_val, min_v, max_v, static_cast<uint8_t>(a), get_attr);
			sa.has_attr[a] = true;
		}
	}

	for (size_t i = 0; i < num_staged; ++i) {
		const auto& sa = staged[i];
		Cell dst_c{static_cast<uint64_t>(nxt_cells[sa.target_id])};
		if (sa.target_material != MATERIAL_NONE) {
			if (sa.target_material != dst_c.get_material(layout)) {
				dst_c.set_material(sa.target_material, layout);
				if (layout.attr_count > 0) {
					const auto& def = MaterialManager::get_material(sa.target_material);
					for (size_t a = 0; a < layout.attr_count; ++a) {
						dst_c.set_attr_f(a, static_cast<float>(def.default_attributes[a]), layout);
					}
				}
			}
		}
		for (size_t a = 0; a < layout.attr_count; ++a) {
			if (sa.has_attr[a]) {
				dst_c.set_attr_f(a, sa.attr_vals[a], layout);
			}
		}
		nxt_cells[sa.target_id] = static_cast<CellWord>(dst_c.raw);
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

	std::swap(cells_storage, next_cells_storage);
	sim_step_count++;
	mutation_id++;
}

void Grid::update_attr_layout() {
	CellBitLayout new_layout = compute_cell_layout();
	if (new_layout.attr_count <= 1) {
		attr_layout = AttributeLayout::Layout_1x32;
	} else if (new_layout.attr_count == 2) {
		attr_layout = AttributeLayout::Layout_1x32_1x16;
	} else {
		attr_layout = AttributeLayout::Layout_3x16;
	}

	if (new_layout == cell_layout) {
		return;
	}

	if (cells_storage.empty()) {
		cell_layout = new_layout;
		attr_types = new_layout.attr_types;
		return;
	}

	if (processing_mode == ProcessingMode::GPU && !cpu_synced_with_gpu) {
		ensure_cpu_synced_from_gpu();
	}

	const CellBitLayout old_layout = cell_layout;
	const size_t total = Grid::get_size();
	const uint8_t new_stride = new_layout.cpu_stride_bytes;
	const size_t new_u64_words = std::max<size_t>(1, (total * new_stride + 7) / 8);
	std::vector<uint64_t> new_storage(new_u64_words, 0);

	const auto& meta = SetManager::get_current_metadata();
	void* dst_base = new_storage.data();

	for (size_t i = 0; i < total; ++i) {
		Cell old_c = read_cell_at(static_cast<uint32_t>(i));
		MaterialID mat = old_c.get_material(old_layout);
		Cell new_c{};
		new_c.set_material(mat, new_layout);
		for (size_t a = 0; a < new_layout.attr_count; ++a) {
			float val = 0.0f;
			if (a < old_layout.attr_count && old_layout.attr_bits[a] > 0) {
				val = old_c.get_attr_f(a, old_layout);
			} else {
				const auto& def = MaterialManager::get_material(mat);
				val = static_cast<float>(def.default_attributes[a]);
			}
			float min_v = (a < meta.attributes.size()) ? static_cast<float>(meta.attributes[a].min_val) : -1e9f;
			float max_v = (a < meta.attributes.size()) ? static_cast<float>(meta.attributes[a].max_val) : 1e9f;
			new_c.set_attr_f(a, std::clamp(val, min_v, max_v), new_layout);
		}
		switch (new_stride) {
			case 1:
				static_cast<uint8_t*>(dst_base)[i] = static_cast<uint8_t>(new_c.raw);
				break;
			case 2:
				static_cast<uint16_t*>(dst_base)[i] = static_cast<uint16_t>(new_c.raw);
				break;
			case 4:
				static_cast<uint32_t*>(dst_base)[i] = static_cast<uint32_t>(new_c.raw);
				break;
			default:
				static_cast<uint64_t*>(dst_base)[i] = new_c.raw;
				break;
		}
	}

	cell_layout = new_layout;
	attr_types = new_layout.attr_types;
	cells_storage = std::move(new_storage);
	next_cells_storage.assign(new_u64_words, 0);
	mutation_id++;

	if (processing_mode == ProcessingMode::GPU && Vulkan::is_available()) {
		sync_to_gpu();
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

template <typename CellWord>
static void draw_cpu_cells(const CellWord* raw_cells, uint32_t* buffer, uint32_t total, const CellBitLayout& layout,
						   int heatmap_attr_index) {
	if (heatmap_attr_index >= 0) {
		const auto& meta = SetManager::get_current_metadata();
		if (heatmap_attr_index < static_cast<int>(meta.attributes.size())) {
			const auto& attr_def = meta.attributes[heatmap_attr_index];
			for (uint32_t id = 0; id < total; ++id) {
				Cell c{static_cast<uint64_t>(raw_cells[id])};
				float val = c.get_attr_f(heatmap_attr_index, layout);
				auto col = attr_def.heatmap_gradient.sample(val);
				uint8_t r = static_cast<uint8_t>(std::clamp(col[0] * 255.0f, 0.0f, 255.0f));
				uint8_t g = static_cast<uint8_t>(std::clamp(col[1] * 255.0f, 0.0f, 255.0f));
				uint8_t b = static_cast<uint8_t>(std::clamp(col[2] * 255.0f, 0.0f, 255.0f));
				buffer[id] = (255u << 24) | (b << 16) | (g << 8) | r;
			}
			return;
		}
	}

	const uint64_t mat_mask = (1ULL << layout.mat_bits) - 1ULL;
	for (uint32_t id = 0; id < total; ++id) {
		uint64_t w = static_cast<uint64_t>(raw_cells[id]);
		MaterialID mat = static_cast<MaterialID>(w & mat_mask);
		const auto& rm = MaterialManager::get_runtime_material(mat);
		buffer[id] = rm.has_color_modifiers ? compute_cell_color(rm, Cell{w}) : rm.packed_color;
	}
}

void Grid::draw() {
	if (processing_mode == ProcessingMode::GPU && Vulkan::is_available()) {
		return;
	}

	uint32_t* buffer = Window::get_buffer();
	if (!buffer || cells_storage.empty()) {
		return;
	}

	const uint32_t total = Grid::get_size();
	const void* base = cells_storage.data();
	switch (cell_layout.cpu_stride_bytes) {
		case 1:
			draw_cpu_cells(static_cast<const uint8_t*>(base), buffer, total, cell_layout, heatmap_attr_index);
			break;
		case 2:
			draw_cpu_cells(static_cast<const uint16_t*>(base), buffer, total, cell_layout, heatmap_attr_index);
			break;
		case 4:
			draw_cpu_cells(static_cast<const uint32_t*>(base), buffer, total, cell_layout, heatmap_attr_index);
			break;
		default:
			draw_cpu_cells(static_cast<const uint64_t*>(base), buffer, total, cell_layout, heatmap_attr_index);
			break;
	}
}

void Grid::draw_material(uint32_t id) {
	if (processing_mode == ProcessingMode::GPU && Vulkan::is_available()) {
		refresh_gpu_display();
		return;
	}

	uint32_t* buffer = Window::get_buffer();
	if (!buffer || cells_storage.empty()) {
		return;
	}

	const uint32_t total = Grid::get_size();
	for (uint32_t i = 0; i < total; ++i) {
		Cell c = read_cell_at(i);
		if (c.get_material() == id) {
			const auto& rm = MaterialManager::get_runtime_material(static_cast<MaterialID>(id));
			buffer[i] = compute_cell_color(rm, c);
		}
	}
}

MaterialID Grid::get_cell(const uint32_t x, const uint32_t y) {
	if (x >= width || y >= height) {
		return 0;
	}
	ensure_cpu_synced_from_gpu();
	return read_cell_at(y * width + x).get_material();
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

void Grid::set_cell(const uint32_t x, const uint32_t y, MaterialID material) {
	if (x >= width || y >= height) {
		return;
	}
	ensure_cpu_synced_from_gpu();
	const uint32_t idx = y * width + x;
	Cell c{};
	c.set_material(material);
	if (cell_layout.attr_count > 0) {
		const auto& def = MaterialManager::get_material(material);
		for (size_t a = 0; a < cell_layout.attr_count; ++a) {
			c.set_attr_f(a, static_cast<float>(def.default_attributes[a]));
		}
	}
	write_cell_at(idx, c);
	gpu_needs_upload = true;
	mutation_id++;

	const auto& rm = MaterialManager::get_runtime_material(material);
	uint32_t cell_col = compute_cell_color(rm, c);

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
	Cell c = read_cell_at(idx);
	c.set_material(material);
	write_cell_at(idx, c);
	gpu_needs_upload = true;
	mutation_id++;

	const auto& rm = MaterialManager::get_runtime_material(material);
	uint32_t cell_col = compute_cell_color(rm, c);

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

void Grid::adjust_cell_attr(const uint32_t x, const uint32_t y, const uint8_t attr_idx, const float delta_or_val,
							const bool set_exact) {
	if (x >= width || y >= height) {
		return;
	}
	const auto& meta = SetManager::get_current_metadata();
	if (attr_idx >= meta.attributes.size()) {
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

	uint32_t cell_col;
	if (heatmap_attr_index == static_cast<int>(attr_idx)) {
		auto col = meta.attributes[attr_idx].heatmap_gradient.sample(new_val);
		uint8_t r = static_cast<uint8_t>(std::clamp(col[0] * 255.0f, 0.0f, 255.0f));
		uint8_t g = static_cast<uint8_t>(std::clamp(col[1] * 255.0f, 0.0f, 255.0f));
		uint8_t b = static_cast<uint8_t>(std::clamp(col[2] * 255.0f, 0.0f, 255.0f));
		cell_col = (255u << 24) | (b << 16) | (g << 8) | r;
	} else {
		const auto& rm = MaterialManager::get_runtime_material(c.get_material());
		cell_col = compute_cell_color(rm, c);
	}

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

	const auto& rm = MaterialManager::get_runtime_material(cell.get_material());
	uint32_t cell_col = compute_cell_color(rm, cell);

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
		Cell c = read_cell_at(i);
		MaterialID m = c.get_material();
		if (m < old_to_new.size()) {
			c.set_material(old_to_new[m]);
		} else {
			c.set_material(0);
		}
		write_cell_at(i, c);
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
	if (cell_layout.attr_count > 0) {
		const auto& def = MaterialManager::get_material(0);
		for (size_t a = 0; a < cell_layout.attr_count; ++a) {
			cell.set_attr_f(a, static_cast<float>(def.default_attributes[a]));
		}
	}
	return cell;
}

void Grid::clear() {
	const uint32_t total = Grid::get_size();
	resize_storage_buffers(total, cell_layout.cpu_stride_bytes);
	Cell empty_cell = make_empty_cell();
	if (empty_cell.raw == 0) {
		std::fill(cells_storage.begin(), cells_storage.end(), 0ULL);
		std::fill(next_cells_storage.begin(), next_cells_storage.end(), 0ULL);
	} else {
		for (uint32_t i = 0; i < total; ++i) {
			write_cell_at(i, empty_cell);
		}
		next_cells_storage = cells_storage;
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

	resize_storage_buffers(total, cell_layout.cpu_stride_bytes);
	const auto& meta = SetManager::get_current_metadata();
	for (uint32_t i = 0; i < total; ++i) {
		Cell c{};
		c.set_material(state[i]);
		if (cell_layout.attr_count > 0) {
			const auto& def = MaterialManager::get_material(state[i]);
			for (size_t a = 0; a < cell_layout.attr_count; ++a) {
				float min_v = (a < meta.attributes.size()) ? static_cast<float>(meta.attributes[a].min_val) : -1e9f;
				float max_v = (a < meta.attributes.size()) ? static_cast<float>(meta.attributes[a].max_val) : 1e9f;
				float val = std::clamp(static_cast<float>(def.default_attributes[a]), min_v, max_v);
				c.set_attr_f(a, val);
			}
		}
		write_cell_at(i, c);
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

	resize_storage_buffers(total, cell_layout.cpu_stride_bytes);
	const auto& meta = SetManager::get_current_metadata();
	for (uint32_t i = 0; i < total; ++i) {
		Cell cell = state[i];
		for (size_t a = 0; a < cell_layout.attr_count; ++a) {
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
	const uint32_t total = Grid::get_size();
	std::vector<MaterialID> state(total);
	for (uint32_t i = 0; i < total; ++i) {
		state[i] = read_cell_at(i).get_material();
	}
	return state;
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
