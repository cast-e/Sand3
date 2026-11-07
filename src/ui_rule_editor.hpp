#pragma once

#include <imgui.h>
#include <imgui_internal.h>

#include <cstdint>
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

	bool can_paste_as_then() const {
		if (!has_copied)
			return false;
		if (type == Type::Then)
			return true;
		return when_val.size() <= 1;
	}

	bool can_paste_as_when() const {
		if (!has_copied)
			return false;
		return true;
	}

	std::vector<MaterialID> get_as_when() const {
		if (type == Type::When) {
			return when_val;
		} else {
			if (then_val == MATERIAL_NONE)
				return {};
			return {then_val};
		}
	}

	MaterialID get_as_then() const {
		if (type == Type::Then) {
			return then_val;
		} else {
			if (when_val.empty())
				return MATERIAL_NONE;
			return when_val[0];
		}
	}
};

class UIRuleEditor {
public:
	UIRuleEditor() = delete;

	static void reset_equation_state();
	static bool is_equation_picking_active();

	static bool render_rule_card(int r_id, RuleDefinition& rule, const RuleReference& reference,
								 MaterialDefinition& mat, std::vector<MaterialDefinition>& materials,
								 bool& rebuild_needed, bool& unsaved_changes, float btn_size);

	static CopiedRuleCell& get_copied_rule_cell();
};