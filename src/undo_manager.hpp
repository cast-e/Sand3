#pragma once

#include <cstdint>
#include <deque>
#include <memory>
#include <string>
#include <vector>

#include "material_manager.hpp"
#include "ui.hpp"

struct CompactGridSnapshot {
	uint64_t mutation_id = 0;
	uint32_t width = 0;
	uint32_t height = 0;
	uint8_t attr_count = 0;
	uint8_t pack_bits_per_cell = 8;
	std::vector<uint8_t> packed_data;
	std::vector<float> attr_data;
};

struct UndoSnapshot {
	std::shared_ptr<CompactGridSnapshot> grid_snapshot;
	std::vector<MaterialDefinition> materials;
	int selected_id = -1;
	std::string action_name;
	ToolMode tool_mode = ToolMode::Brush;
	SelectionState selection_state = SelectionState::None;
	SelectionBox selection_box = {};
};

class UndoManager {
public:
	UndoManager() = delete;

	static void init();
	static void push_snapshot(const std::string& action_name = "");
	[[nodiscard]] static bool can_undo();
	[[nodiscard]] static bool can_redo();
	static void undo();
	static void redo();
	static void clear();

	static void set_pending_grid_snapshot();
	static void commit_grid_snapshot_if_changed(const std::string& action_name);

private:
	static std::shared_ptr<CompactGridSnapshot> capture_grid_snapshot();
	static void restore_grid_snapshot(const std::shared_ptr<CompactGridSnapshot>& snap);

	static constexpr size_t MAX_HISTORY = 50;
	static std::deque<UndoSnapshot> history;
	static int current_index;
	static std::shared_ptr<CompactGridSnapshot> pending_grid_snapshot;
};
