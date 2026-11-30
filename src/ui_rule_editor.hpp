#pragma once

#include <imgui.h>
#include <imgui_internal.h>

#include <vector>

#include "material_manager.hpp"

struct CopiedRuleCell {
	enum class Type { When, Then };
	Type type = Type::When;
	std::vector<MaterialID> when_val;
	WhenCellAction when_action;
	MaterialID then_val = MATERIAL_NONE;
	ThenCellAction then_action;
	int src_dx = 0;
	int src_dy = 0;
	bool has_copied = false;

	[[nodiscard]] bool can_paste_as_then() const {
		if (!has_copied)
			return false;
		if (type == Type::Then)
			return true;
		return when_val.size() <= 1;
	}

	[[nodiscard]] bool can_paste_as_when() const {
		if (!has_copied)
			return false;
		return true;
	}

	[[nodiscard]] std::vector<MaterialID> get_as_when() const {
		if (type == Type::When) {
			return when_val;
		} else {
			if (then_val == MATERIAL_NONE)
				return {};
			return {then_val};
		}
	}

	[[nodiscard]] MaterialID get_as_then() const {
		if (type == Type::Then) {
			return then_val;
		} else {
			if (when_val.empty())
				return MATERIAL_NONE;
			return when_val[0];
		}
	}
};

struct RuleNodePath {
	int top_order_idx = -1;
	size_t top_entry_idx = 0;
	int depth = 0;
	int sub_indices[MAX_GROUP_NESTING_DEPTH] = {};
	bool is_group = false;
	bool is_inherited = false;

	RuleNodePath child(int sub_idx, bool child_is_group) const {
		RuleNodePath p = *this;
		if (p.depth < MAX_GROUP_NESTING_DEPTH) {
			p.sub_indices[p.depth] = sub_idx;
			p.depth++;
		}
		p.is_group = child_is_group;
		return p;
	}
};

using DndRulePayload = RuleNodePath;

class UIRuleEditor {
public:
	static constexpr const char* DND_PAYLOAD_TYPE = "DND_SAND3_RULE";
	UIRuleEditor() = delete;

	static void reset_equation_state();
	static bool is_equation_picking_active();

	static bool render_rule_entry(int entry_order_idx, const RuleReference& reference, MaterialDefinition& mat,
								  std::vector<MaterialDefinition>& materials, bool& rebuild_needed,
								  bool& unsaved_changes, float btn_size);
	static bool handle_bottom_drop_target(MaterialDefinition& mat, bool& rebuild_needed, bool& unsaved_changes);

	static CopiedRuleCell& get_copied_rule_cell();
};