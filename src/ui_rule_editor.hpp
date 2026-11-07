#pragma once

#include <imgui.h>
#include <imgui_internal.h>
#include <cstdint>
#include <string>
#include <vector>
#include "material_manager.hpp"

struct CopiedRuleCell {
	enum class Type { When, Then };
	Type type = Type::When;
	std::vector<uint8_t> when_val;
	std::vector<AttributeCondition> when_attrs;
	uint8_t then_val = 255;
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

	std::vector<uint8_t> get_as_when() const {
		if (type == Type::When) {
			return when_val;
		} else {
			if (then_val == 255)
				return {};
			return {then_val};
		}
	}

	uint8_t get_as_then() const {
		if (type == Type::Then) {
			return then_val;
		} else {
			if (when_val.empty())
				return 255;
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
