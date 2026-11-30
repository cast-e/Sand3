#pragma once

#include <algorithm>
#include <array>
#include <bitset>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

#include "expression_manager.hpp"

using MaterialID = uint16_t;
inline constexpr MaterialID MATERIAL_NONE = 0xFFFF;
inline constexpr size_t MAX_MATERIALS = 65535;
inline constexpr int DEFAULT_DYNAMIC_MAX_DIST = 32;

struct VirtualSlot {
	CoordMode mode = CoordMode::Fixed;
	int fixed_offset = 0;

	bool operator==(const VirtualSlot& o) const noexcept { return mode == o.mode && fixed_offset == o.fixed_offset; }
	bool operator!=(const VirtualSlot& o) const noexcept { return !(*this == o); }
};

struct DynamicSideExpansion {
	bool enabled = false;
	std::string expr;
	int max_dist = DEFAULT_DYNAMIC_MAX_DIST;

	bool operator==(const DynamicSideExpansion& other) const {
		return enabled == other.enabled && expr == other.expr && max_dist == other.max_dist;
	}
	bool operator!=(const DynamicSideExpansion& other) const { return !(*this == other); }
};

struct WhenCellAction {
	std::array<std::string, MAX_ATTRIBUTES> attr_exprs = {};

	bool has_any_expr() const noexcept {
		return std::ranges::any_of(attr_exprs, [](const std::string& s) { return !s.empty(); });
	}

	bool operator==(const WhenCellAction& other) const { return attr_exprs == other.attr_exprs; }
	bool operator!=(const WhenCellAction& other) const { return !(*this == other); }
};

struct ThenCellAction {
	std::array<std::string, MAX_ATTRIBUTES> attr_exprs = {};
	bool updated = true;

	bool has_any_expr() const noexcept {
		return std::ranges::any_of(attr_exprs, [](const std::string& s) { return !s.empty(); });
	}

	bool operator==(const ThenCellAction& other) const {
		return attr_exprs == other.attr_exprs && updated == other.updated;
	}
	bool operator!=(const ThenCellAction& other) const { return !(*this == other); }
};

struct SymmetryFlags {
	bool flip_x = false;
	bool flip_y = false;
	bool rotate = false;
};

struct RuleDefinition {
	int8_t min_dx = -1;
	int8_t max_dx = 1;
	int8_t min_dy = -1;
	int8_t max_dy = 1;
	DynamicSideExpansion dyn_left;
	DynamicSideExpansion dyn_right;
	DynamicSideExpansion dyn_top;
	DynamicSideExpansion dyn_bottom;
	std::vector<std::vector<MaterialID>> when;
	std::vector<WhenCellAction> when_actions;
	std::vector<MaterialID> then;
	std::vector<ThenCellAction> then_actions;
	SymmetryFlags symmetry;
	float chance = 100.0f;
	bool enabled = true;
	bool multi_apply = false;
	bool continue_to_next = false;

	RuleDefinition() { init_default(0); }

	void init_default(MaterialID center_id = 0) {
		min_dx = -1;
		max_dx = 1;
		min_dy = -1;
		max_dy = 1;
		dyn_left = DynamicSideExpansion{};
		dyn_right = DynamicSideExpansion{};
		dyn_top = DynamicSideExpansion{};
		dyn_bottom = DynamicSideExpansion{};
		when.assign(9, std::vector<MaterialID>{});
		when_actions.assign(9, WhenCellAction{});
		then.assign(9, MATERIAL_NONE);
		then_actions.assign(9, ThenCellAction{});
		when[4] = {center_id};
		chance = 100.0f;
		symmetry = SymmetryFlags{};
		enabled = true;
		multi_apply = false;
		continue_to_next = false;
	}

	int fixed_width() const { return max_dx - min_dx + 1; }
	int fixed_height() const { return max_dy - min_dy + 1; }
	int left_extra() const { return dyn_left.enabled ? 2 : 0; }
	int right_extra() const { return dyn_right.enabled ? 2 : 0; }
	int top_extra() const { return dyn_top.enabled ? 2 : 0; }
	int bottom_extra() const { return dyn_bottom.enabled ? 2 : 0; }
	int width() const { return left_extra() + fixed_width() + right_extra(); }
	int height() const { return top_extra() + fixed_height() + bottom_extra(); }
	int total_cells() const { return width() * height(); }
	bool has_dynamic_expansion() const {
		return dyn_left.enabled || dyn_right.enabled || dyn_top.enabled || dyn_bottom.enabled;
	}

	VirtualSlot get_col_slot(int vcol) const {
		int le = left_extra();
		if (dyn_left.enabled) {
			if (vcol == 0)
				return {CoordMode::NegFar, 0};
			if (vcol == 1)
				return {CoordMode::NegGap, 0};
		}
		int fw = fixed_width();
		if (vcol >= le && vcol < le + fw) {
			return {CoordMode::Fixed, min_dx + (vcol - le)};
		}
		if (dyn_right.enabled) {
			if (vcol == le + fw)
				return {CoordMode::PosGap, 0};
			if (vcol == le + fw + 1)
				return {CoordMode::PosFar, 0};
		}
		return {CoordMode::Fixed, 0};
	}

	VirtualSlot get_row_slot(int vrow) const {
		int te = top_extra();
		if (dyn_top.enabled) {
			if (vrow == 0)
				return {CoordMode::NegFar, 0};
			if (vrow == 1)
				return {CoordMode::NegGap, 0};
		}
		int fh = fixed_height();
		if (vrow >= te && vrow < te + fh) {
			return {CoordMode::Fixed, min_dy + (vrow - te)};
		}
		if (dyn_bottom.enabled) {
			if (vrow == te + fh)
				return {CoordMode::PosGap, 0};
			if (vrow == te + fh + 1)
				return {CoordMode::PosFar, 0};
		}
		return {CoordMode::Fixed, 0};
	}

	int get_col_for_slot(CoordMode mode, int fixed_dx = 0) const {
		int le = left_extra();
		int fw = fixed_width();
		switch (mode) {
			case CoordMode::NegFar:
				return dyn_left.enabled ? 0 : -1;
			case CoordMode::NegGap:
				return dyn_left.enabled ? 1 : -1;
			case CoordMode::Fixed:
				if (fixed_dx < min_dx || fixed_dx > max_dx)
					return -1;
				return le + (fixed_dx - min_dx);
			case CoordMode::PosGap:
				return dyn_right.enabled ? (le + fw) : -1;
			case CoordMode::PosFar:
				return dyn_right.enabled ? (le + fw + 1) : -1;
		}
		return -1;
	}

	int get_row_for_slot(CoordMode mode, int fixed_dy = 0) const {
		int te = top_extra();
		int fh = fixed_height();
		switch (mode) {
			case CoordMode::NegFar:
				return dyn_top.enabled ? 0 : -1;
			case CoordMode::NegGap:
				return dyn_top.enabled ? 1 : -1;
			case CoordMode::Fixed:
				if (fixed_dy < min_dy || fixed_dy > max_dy)
					return -1;
				return te + (fixed_dy - min_dy);
			case CoordMode::PosGap:
				return dyn_bottom.enabled ? (te + fh) : -1;
			case CoordMode::PosFar:
				return dyn_bottom.enabled ? (te + fh + 1) : -1;
		}
		return -1;
	}

	int get_vcell_idx(int vcol, int vrow) const {
		if (vcol < 0 || vcol >= width() || vrow < 0 || vrow >= height())
			return -1;
		return vrow * width() + vcol;
	}

	int get_slot_idx(CoordMode xm, int dx, CoordMode ym, int dy) const {
		int c = get_col_for_slot(xm, dx);
		int r = get_row_for_slot(ym, dy);
		return get_vcell_idx(c, r);
	}

	int get_cell_idx(int dx, int dy) const { return get_slot_idx(CoordMode::Fixed, dx, CoordMode::Fixed, dy); }
	int get_center_idx() const { return get_cell_idx(0, 0); }

	void expand_top();
	void shrink_top();
	void expand_bottom();
	void shrink_bottom();
	void expand_left();
	void shrink_left();
	void expand_right();
	void shrink_right();
	void set_dyn_left(bool enable);
	void set_dyn_right(bool enable);
	void set_dyn_top(bool enable);
	void set_dyn_bottom(bool enable);
	void flip_x();
	void flip_y();
	void rotate_cw();
	void rotate_ccw();
	void reset_to_3x3(MaterialID center_id);
};

enum class RuleGroupOrder : uint8_t { Random = 0, Sequential = 1 };
inline constexpr int MAX_GROUP_NESTING_DEPTH = 6;

struct RuleEntry;

struct RuleGroupDefinition {
	std::string name = "Rule Group";
	RuleGroupOrder order = RuleGroupOrder::Random;
	bool run_all = false;
	bool continue_to_next = false;
	float chance = 100.0f;
	bool enabled = true;
	bool collapsed = false;
	std::vector<RuleEntry> entries;

	size_t count_rules() const;
};

struct RuleEntry {
	bool is_group = false;
	RuleDefinition rule;
	RuleGroupDefinition group;

	static RuleEntry make_rule(const RuleDefinition& r) {
		RuleEntry e;
		e.is_group = false;
		e.rule = r;
		return e;
	}

	static RuleEntry make_group(const RuleGroupDefinition& g) {
		RuleEntry e;
		e.is_group = true;
		e.group = g;
		return e;
	}

	[[nodiscard]] size_t count_rules() const { return is_group ? group.count_rules() : 1; }
};

inline size_t RuleGroupDefinition::count_rules() const {
	size_t total = 0;
	for (const auto& e : entries) {
		total += e.count_rules();
	}
	return total;
}

struct RuleReference {
	bool is_inherited = false;
	size_t index = 0;

	bool operator==(const RuleReference& other) const {
		return is_inherited == other.is_inherited && index == other.index;
	}
};

#include "gradient.hpp"

struct AttributeColorModifier {
	bool enabled = false;
	ColorGradient gradient;
};

struct MaterialDefinition {
	std::string name;
	MaterialID id = 0;
	MaterialID inherits_from = MATERIAL_NONE;
	std::array<uint8_t, 3> color = {0, 0, 0};
	std::array<double, MAX_ATTRIBUTES> default_attributes = {};
	std::array<AttributeColorModifier, MAX_ATTRIBUTES> attr_color_modifiers = {};
	std::vector<RuleEntry> rule_entries;
	std::vector<RuleReference> rule_order;
	size_t last_synced_parent_rule_count = 0;

	void sync_rule_order();
	RuleEntry get_effective_entry(size_t order_idx) const;
	size_t count_total_rules() const {
		size_t total = 0;
		for (const auto& e : rule_entries) {
			total += e.count_rules();
		}
		return total;
	}
	bool has_any_rules() const { return !rule_entries.empty(); }
};

struct CompiledCondition {
	CompareOp op = CompareOp::None;
	uint8_t attr_index = 0;
	std::vector<ExprOp> expr_ops;

	bool operator==(const CompiledCondition& other) const {
		return op == other.op && attr_index == other.attr_index && expr_ops == other.expr_ops;
	}
	bool operator!=(const CompiledCondition& other) const { return !(*this == other); }
};

struct ConditionCheck {
	int offset = 0;
	int8_t dx = 0;
	int8_t dy = 0;
	CoordMode x_mode = CoordMode::Fixed;
	CoordMode y_mode = CoordMode::Fixed;
	std::bitset<256> allowed;
	bool invert_high = false;
	std::vector<MaterialID> high_allowed;
	std::array<CompiledCondition, MAX_ATTRIBUTES> attr_conds = {};
	bool has_attr_cond = false;

	inline bool is_allowed(MaterialID mat) const noexcept {
		if (mat < 256) [[likely]] {
			return allowed.test(mat);
		}
		if (high_allowed.empty()) [[likely]] {
			return invert_high;
		}
		bool found = std::binary_search(high_allowed.begin(), high_allowed.end(), mat);
		return invert_high ? !found : found;
	}
};

struct OutputAction {
	int offset = 0;
	int8_t dx = 0;
	int8_t dy = 0;
	CoordMode x_mode = CoordMode::Fixed;
	CoordMode y_mode = CoordMode::Fixed;
	MaterialID target_material = MATERIAL_NONE;
	std::array<std::vector<ExprOp>, MAX_ATTRIBUTES> attr_expr_ops = {};
	bool updated = true;
};

struct CompiledDynamicSide {
	bool enabled = false;
	bool is_non_local = false;
	int max_dist = 0;
	std::vector<ExprOp> expr_ops;

	bool operator==(const CompiledDynamicSide& o) const {
		return enabled == o.enabled && is_non_local == o.is_non_local && max_dist == o.max_dist &&
			   expr_ops == o.expr_ops;
	}
	bool operator!=(const CompiledDynamicSide& o) const { return !(*this == o); }
};

struct CompiledRuleVariant {
	std::vector<ConditionCheck> conditions;
	std::vector<OutputAction> actions;
	int8_t min_dx = 0;
	int8_t max_dx = 0;
	int8_t min_dy = 0;
	int8_t max_dy = 0;
	CompiledDynamicSide dyn_left;
	CompiledDynamicSide dyn_right;
	CompiledDynamicSide dyn_top;
	CompiledDynamicSide dyn_bottom;
	bool has_attribute_logic = false;
	bool has_dynamic_expansion = false;
};

struct CompiledRule {
	std::vector<CompiledRuleVariant> variants;
	float chance = 100.0f;
	bool multi_apply = false;
	bool continue_to_next = false;
};

struct CompiledRuleChild;

struct CompiledRuleGroup {
	std::vector<CompiledRuleChild> children;
	float chance = 100.0f;
	bool random_order = false;
	bool run_all = false;
	bool continue_to_next = false;
};

struct CompiledRuleChild {
	bool is_group = false;
	CompiledRule rule;
	CompiledRuleGroup group;

	static CompiledRuleChild make_rule(CompiledRule&& r) {
		CompiledRuleChild c;
		c.is_group = false;
		c.rule = std::move(r);
		return c;
	}

	static CompiledRuleChild make_group(CompiledRuleGroup&& g) {
		CompiledRuleChild c;
		c.is_group = true;
		c.group = std::move(g);
		return c;
	}
};

struct RuntimeColorMod {
	uint8_t attr_index = 0;
	float attr_min = 0.0f;
	float attr_max = 1.0f;
	ColorGradient gradient;
};

struct RuntimeMaterial {
	MaterialID id = 0;
	uint32_t packed_color = 0;
	std::vector<CompiledRuleGroup> rule_groups;
	bool has_color_modifiers = false;
	bool has_dynamic_rules = false;
	std::array<uint8_t, 3> base_color = {0, 0, 0};
	std::vector<RuntimeColorMod> color_modifiers;
};

class MaterialManager {
public:
	MaterialManager() = delete;

	static void load_all_materials(std::string_view directory_path);
	static void save_all_materials(std::string_view directory_path);

	static MaterialID add_material(const MaterialDefinition& mat);
	static void update_material_name(MaterialID id, std::string_view name);
	static void update_material_rules(MaterialID id, const MaterialDefinition& mat);
	static void update_material_color(MaterialID id, const MaterialDefinition& mat);
	static void set_material_inheritance(MaterialID id, MaterialID parent_id);
	static void remove_material(MaterialID id);

	static void rebuild_compiled_rules();
	static void update_rule_offsets_for_width(uint32_t new_width);
	[[nodiscard]] static MaterialID get_unused_id();

	static void replace_self_references(RuleDefinition& rule, MaterialID old_id, MaterialID new_id);
	static void replace_self_references_in_material(MaterialDefinition& mat, MaterialID old_id, MaterialID new_id);
	static void sync_inherited_rules(MaterialID id);
	static void on_attribute_removed(size_t removed_idx);

	[[nodiscard]] static bool is_valid_name(std::string_view name);
	[[nodiscard]] static uint32_t pack_color(const std::array<uint8_t, 3>& color);

	[[nodiscard]] static const MaterialDefinition& get_material(MaterialID id);
	[[nodiscard]] static const RuntimeMaterial& get_runtime_material(MaterialID id);
	[[nodiscard]] static size_t get_material_count();
	[[nodiscard]] static MaterialID get_max_material_id();
	[[nodiscard]] static std::vector<MaterialDefinition>& get_materials();

private:
	static std::vector<MaterialDefinition> materials;
	static std::vector<RuntimeMaterial> runtime_materials;
	static std::array<uint16_t, 65536> material_by_id;
	static MaterialID max_material_id;
	static MaterialDefinition default_empty;
	static RuntimeMaterial default_runtime_empty;
};

std::string transform_expr_coords(const std::string& expr, int mode /* 0: flip_x, 1: flip_y, 2: rot_cw, 3: rot_ccw */);
std::string shift_expr_coords(const std::string& expr, int delta_x, int delta_y);
