#include "undo_manager.hpp"

#include <algorithm>
#include <cstring>

#include "grid.hpp"
#include "ui.hpp"
#include "window.hpp"

std::deque<UndoSnapshot> UndoManager::history;
int UndoManager::current_index = -1;
std::shared_ptr<CompactGridSnapshot> UndoManager::pending_grid_snapshot;

static uint8_t compute_mat_pack_bits(MaterialID max_mat) {
	if (max_mat <= 1)
		return 1;
	if (max_mat <= 3)
		return 2;
	if (max_mat <= 15)
		return 4;
	if (max_mat <= 255)
		return 8;
	return 16;
}

std::shared_ptr<CompactGridSnapshot> UndoManager::capture_grid_snapshot() {
	const uint64_t cur_mut = Grid::get_mutation_id();
	const uint32_t cur_w = Grid::get_width();
	const uint32_t cur_h = Grid::get_height();
	const uint8_t cur_ac = Grid::get_attr_count();

	if (current_index >= 0 && current_index < static_cast<int>(history.size())) {
		const auto& prev = history[current_index].grid_snapshot;
		if (prev && prev->mutation_id == cur_mut && prev->width == cur_w && prev->height == cur_h &&
			prev->attr_count == cur_ac) {
			return prev;
		}
	}

	if (pending_grid_snapshot && pending_grid_snapshot->mutation_id == cur_mut &&
		pending_grid_snapshot->width == cur_w && pending_grid_snapshot->height == cur_h &&
		pending_grid_snapshot->attr_count == cur_ac) {
		return pending_grid_snapshot;
	}

	Grid::ensure_cpu_synced_from_gpu();
	const auto& mats = Grid::get_raw_materials();
	const auto& attrs = Grid::get_raw_attrs();
	const size_t N = mats.size();

	auto snap = std::make_shared<CompactGridSnapshot>();
	snap->mutation_id = cur_mut;
	snap->width = cur_w;
	snap->height = cur_h;
	snap->attr_count = cur_ac;
	snap->pack_bits_per_cell = compute_mat_pack_bits(MaterialManager::get_max_material_id());

	switch (snap->pack_bits_per_cell) {
		case 1: {
			snap->packed_data.assign((N + 7) / 8, 0);
			for (size_t i = 0; i < N; ++i) {
				snap->packed_data[i >> 3] |= static_cast<uint8_t>((mats[i] & 1u) << (i & 7));
			}
			break;
		}
		case 2: {
			snap->packed_data.assign((N + 3) / 4, 0);
			for (size_t i = 0; i < N; ++i) {
				snap->packed_data[i >> 2] |= static_cast<uint8_t>((mats[i] & 3u) << ((i & 3) * 2));
			}
			break;
		}
		case 4: {
			snap->packed_data.assign((N + 1) / 2, 0);
			for (size_t i = 0; i < N; ++i) {
				snap->packed_data[i >> 1] |= static_cast<uint8_t>((mats[i] & 15u) << ((i & 1) * 4));
			}
			break;
		}
		case 8: {
			snap->packed_data.resize(N);
			for (size_t i = 0; i < N; ++i) {
				snap->packed_data[i] = static_cast<uint8_t>(mats[i] & 0xFFu);
			}
			break;
		}
		default: {
			snap->packed_data.resize(N * 2);
			std::memcpy(snap->packed_data.data(), mats.data(), N * sizeof(MaterialID));
			break;
		}
	}

	if (cur_ac > 0) {
		snap->attr_data = attrs;
	}

	return snap;
}

void UndoManager::restore_grid_snapshot(const std::shared_ptr<CompactGridSnapshot>& snap) {
	if (!snap) {
		return;
	}

	const uint8_t cur_ac = Grid::get_attr_count();
	if (snap->mutation_id == Grid::get_mutation_id() && snap->width == Grid::get_width() &&
		snap->height == Grid::get_height() && snap->attr_count == cur_ac) {
		if (Grid::get_processing_mode() == ProcessingMode::GPU) {
			Grid::refresh_gpu_display();
		} else {
			Grid::draw();
		}
		return;
	}

	if (snap->width != Grid::get_width() || snap->height != Grid::get_height()) {
		Grid::resize(snap->width, snap->height, false);
	}

	const size_t N = static_cast<size_t>(snap->width) * snap->height;
	std::vector<Cell> cells(N);
	const uint8_t bits = snap->pack_bits_per_cell;
	const uint8_t* src_bytes = snap->packed_data.data();

	auto read_mat = [bits, src_bytes](size_t i) -> MaterialID {
		switch (bits) {
			case 1:
				return static_cast<MaterialID>((src_bytes[i >> 3] >> (i & 7)) & 1u);
			case 2:
				return static_cast<MaterialID>((src_bytes[i >> 2] >> ((i & 3) * 2)) & 3u);
			case 4:
				return static_cast<MaterialID>((src_bytes[i >> 1] >> ((i & 1) * 4)) & 15u);
			case 8:
				return static_cast<MaterialID>(src_bytes[i]);
			default:
				return reinterpret_cast<const uint16_t*>(src_bytes)[i];
		}
	};

	const size_t common_attrs = std::min<size_t>(snap->attr_count, cur_ac);
	const bool has_snap_attrs =
		(common_attrs > 0 && snap->attr_data.size() >= N * static_cast<size_t>(snap->attr_count));

	for (size_t i = 0; i < N; ++i) {
		Cell dst_c{};
		dst_c.material = read_mat(i);
		if (has_snap_attrs) {
			const float* src_a = &snap->attr_data[i * snap->attr_count];
			for (size_t a = 0; a < common_attrs; ++a) {
				dst_c.set_attr_f(a, src_a[a]);
			}
		}
		cells[i] = dst_c;
	}

	Grid::restore_state_full(cells);
}

void UndoManager::init() {
	clear();
	push_snapshot("Initial State");
}

void UndoManager::push_snapshot(const std::string& action_name) {
	if (action_name != "Step Simulation") {
		UI::reset_stepping_sequence();
	}

	if (current_index >= 0 && current_index < static_cast<int>(history.size()) - 1) {
		history.erase(history.begin() + current_index + 1, history.end());
	}

	UndoSnapshot snap;
	snap.grid_snapshot = capture_grid_snapshot();
	snap.materials = MaterialManager::get_materials();
	snap.selected_id = UI::get_selected_id();
	snap.action_name = action_name;
	snap.tool_mode = UI::get_tool_mode();
	snap.selection_state = UI::get_selection_state();
	snap.selection_box = UI::get_selection_box();

	history.push_back(std::move(snap));
	if (history.size() > MAX_HISTORY) {
		history.pop_front();
	}
	current_index = static_cast<int>(history.size()) - 1;
}

bool UndoManager::can_undo() { return current_index > 0; }

bool UndoManager::can_redo() { return current_index >= 0 && current_index < static_cast<int>(history.size()) - 1; }

void UndoManager::undo() {
	if (!can_undo())
		return;
	UI::reset_stepping_sequence();
	UI::pause_simulation();
	Window::set_window_title("Sand3 (Paused)");
	current_index--;
	const auto& snap = history[current_index];
	MaterialManager::get_materials() = snap.materials;
	MaterialManager::rebuild_compiled_rules();
	restore_grid_snapshot(snap.grid_snapshot);

	MaterialID current_id = UI::get_selected_id();
	bool exists = false;
	for (const auto& m : snap.materials) {
		if (m.id == current_id) {
			exists = true;
			break;
		}
	}
	if (!exists) {
		UI::set_selected_id(static_cast<MaterialID>(snap.selected_id));
	}
	UI::restore_selection_state(snap.tool_mode, snap.selection_state, snap.selection_box);
}

void UndoManager::redo() {
	if (!can_redo())
		return;
	UI::reset_stepping_sequence();
	UI::pause_simulation();
	Window::set_window_title("Sand3 (Paused)");
	current_index++;
	const auto& snap = history[current_index];
	MaterialManager::get_materials() = snap.materials;
	MaterialManager::rebuild_compiled_rules();
	restore_grid_snapshot(snap.grid_snapshot);

	MaterialID current_id = UI::get_selected_id();
	bool exists = false;
	for (const auto& m : snap.materials) {
		if (m.id == current_id) {
			exists = true;
			break;
		}
	}
	if (!exists) {
		UI::set_selected_id(static_cast<MaterialID>(snap.selected_id));
	}
	UI::restore_selection_state(snap.tool_mode, snap.selection_state, snap.selection_box);
}

void UndoManager::clear() {
	UI::reset_stepping_sequence();
	history.clear();
	current_index = -1;
	pending_grid_snapshot.reset();
}

void UndoManager::set_pending_grid_snapshot() {
	UI::reset_stepping_sequence();
	pending_grid_snapshot = capture_grid_snapshot();
}

void UndoManager::commit_grid_snapshot_if_changed(const std::string& action_name) {
	if (!pending_grid_snapshot)
		return;
	auto current_snap = capture_grid_snapshot();
	bool changed = false;
	if (!current_snap || current_snap != pending_grid_snapshot) {
		if (!current_snap || current_snap->width != pending_grid_snapshot->width ||
			current_snap->height != pending_grid_snapshot->height ||
			current_snap->attr_count != pending_grid_snapshot->attr_count ||
			current_snap->pack_bits_per_cell != pending_grid_snapshot->pack_bits_per_cell ||
			current_snap->packed_data != pending_grid_snapshot->packed_data ||
			current_snap->attr_data != pending_grid_snapshot->attr_data) {
			changed = true;
		}
	}
	if (changed) {
		pending_grid_snapshot = current_snap;
		push_snapshot(action_name);
	}
	pending_grid_snapshot.reset();
}
