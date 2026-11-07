#include "undo_manager.hpp"

#include <algorithm>
#include <cstring>

#include "grid.hpp"
#include "ui.hpp"
#include "window.hpp"

std::deque<UndoSnapshot> UndoManager::history;
int UndoManager::current_index = -1;
std::shared_ptr<CompactGridSnapshot> UndoManager::pending_grid_snapshot;

std::shared_ptr<CompactGridSnapshot> UndoManager::capture_grid_snapshot() {
	const uint64_t cur_mut = Grid::get_mutation_id();
	const uint32_t cur_w = Grid::get_width();
	const uint32_t cur_h = Grid::get_height();
	const CellBitLayout& cur_layout = Grid::get_cell_layout();

	if (current_index >= 0 && current_index < static_cast<int>(history.size())) {
		const auto& prev = history[current_index].grid_snapshot;
		if (prev && prev->mutation_id == cur_mut && prev->width == cur_w && prev->height == cur_h &&
			prev->layout == cur_layout) {
			return prev;
		}
	}

	if (pending_grid_snapshot && pending_grid_snapshot->mutation_id == cur_mut &&
		pending_grid_snapshot->width == cur_w && pending_grid_snapshot->height == cur_h &&
		pending_grid_snapshot->layout == cur_layout) {
		return pending_grid_snapshot;
	}

	auto snap = std::make_shared<CompactGridSnapshot>();
	snap->mutation_id = cur_mut;
	snap->width = cur_w;
	snap->height = cur_h;
	snap->layout = cur_layout;

	std::vector<Cell> cells = Grid::get_all_cells_full();
	const size_t N = cells.size();
	if (cur_layout.attr_count == 0) {
		snap->pack_bits_per_cell = cur_layout.save_mat_bits;
	} else {
		snap->pack_bits_per_cell = static_cast<uint8_t>(cur_layout.cpu_stride_bytes * 8);
	}

	switch (snap->pack_bits_per_cell) {
		case 1: {
			snap->packed_data.assign((N + 7) / 8, 0);
			for (size_t i = 0; i < N; ++i) {
				snap->packed_data[i >> 3] |= static_cast<uint8_t>((cells[i].raw & 1ULL) << (i & 7));
			}
			break;
		}
		case 2: {
			snap->packed_data.assign((N + 3) / 4, 0);
			for (size_t i = 0; i < N; ++i) {
				snap->packed_data[i >> 2] |= static_cast<uint8_t>((cells[i].raw & 3ULL) << ((i & 3) * 2));
			}
			break;
		}
		case 4: {
			snap->packed_data.assign((N + 1) / 2, 0);
			for (size_t i = 0; i < N; ++i) {
				snap->packed_data[i >> 1] |= static_cast<uint8_t>((cells[i].raw & 15ULL) << ((i & 1) * 4));
			}
			break;
		}
		case 8: {
			snap->packed_data.resize(N);
			for (size_t i = 0; i < N; ++i) {
				snap->packed_data[i] = static_cast<uint8_t>(cells[i].raw);
			}
			break;
		}
		case 16: {
			snap->packed_data.resize(N * 2);
			uint16_t* dst = reinterpret_cast<uint16_t*>(snap->packed_data.data());
			for (size_t i = 0; i < N; ++i) {
				dst[i] = static_cast<uint16_t>(cells[i].raw);
			}
			break;
		}
		case 32: {
			snap->packed_data.resize(N * 4);
			uint32_t* dst = reinterpret_cast<uint32_t*>(snap->packed_data.data());
			for (size_t i = 0; i < N; ++i) {
				dst[i] = static_cast<uint32_t>(cells[i].raw);
			}
			break;
		}
		default: {
			snap->packed_data.resize(N * 8);
			uint64_t* dst = reinterpret_cast<uint64_t*>(snap->packed_data.data());
			for (size_t i = 0; i < N; ++i) {
				dst[i] = cells[i].raw;
			}
			break;
		}
	}

	return snap;
}

void UndoManager::restore_grid_snapshot(const std::shared_ptr<CompactGridSnapshot>& snap) {
	if (!snap) {
		return;
	}

	const CellBitLayout& cur_layout = Grid::get_cell_layout();
	if (snap->mutation_id == Grid::get_mutation_id() && snap->width == Grid::get_width() &&
		snap->height == Grid::get_height() && snap->layout == cur_layout) {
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
	const bool same_layout = (snap->layout == cur_layout);
	const uint8_t bits = snap->pack_bits_per_cell;
	const uint8_t* src_bytes = snap->packed_data.data();

	auto read_raw = [bits, src_bytes](size_t i) -> uint64_t {
		switch (bits) {
			case 1:
				return (src_bytes[i >> 3] >> (i & 7)) & 1u;
			case 2:
				return (src_bytes[i >> 2] >> ((i & 3) * 2)) & 3u;
			case 4:
				return (src_bytes[i >> 1] >> ((i & 1) * 4)) & 15u;
			case 8:
				return src_bytes[i];
			case 16:
				return reinterpret_cast<const uint16_t*>(src_bytes)[i];
			case 32:
				return reinterpret_cast<const uint32_t*>(src_bytes)[i];
			default:
				return reinterpret_cast<const uint64_t*>(src_bytes)[i];
		}
	};

	if (same_layout) {
		for (size_t i = 0; i < N; ++i) {
			cells[i].raw = read_raw(i);
		}
	} else {
		const size_t common_attrs = std::min<size_t>(snap->layout.attr_count, cur_layout.attr_count);
		for (size_t i = 0; i < N; ++i) {
			Cell src_c{read_raw(i)};
			Cell dst_c{};
			dst_c.set_material(src_c.get_material(snap->layout), cur_layout);
			for (size_t a = 0; a < common_attrs; ++a) {
				dst_c.set_attr_f(a, src_c.get_attr_f(a, snap->layout), cur_layout);
			}
			cells[i] = dst_c;
		}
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
			current_snap->pack_bits_per_cell != pending_grid_snapshot->pack_bits_per_cell ||
			current_snap->packed_data != pending_grid_snapshot->packed_data) {
			changed = true;
		}
	}
	if (changed) {
		pending_grid_snapshot = current_snap;
		push_snapshot(action_name);
	}
	pending_grid_snapshot.reset();
}