#pragma once

#include <stdint.h>

#include <algorithm>
#include <array>
#include <bitset>
#include <cmath>
#include <functional>
#include <string>
#include <string_view>
#include <vector>

enum class CompareOp : uint8_t { None = 0, Equal, NotEqual, Less, LessOrEqual, Greater, GreaterOrEqual };

using MaterialID = uint16_t;
inline constexpr MaterialID MATERIAL_NONE = 0xFFFF;
inline constexpr size_t MAX_MATERIALS = 65535;

struct WhenCellAction {
	std::array<std::string, 3> attr_exprs = {"", "", ""};

	bool operator==(const WhenCellAction& other) const {
		return attr_exprs == other.attr_exprs;
	}
	bool operator!=(const WhenCellAction& other) const { return !(*this == other); }
};

enum class ExprOpType : uint8_t {
	PushConst = 1,
	LoadSelf = 2,
	LoadCenter = 3,
	LoadCellAttr = 4,
	LoadMin = 5,
	LoadMax = 6,
	Add = 7,
	Sub = 8,
	Mul = 9,
	Div = 10,
	Mod = 11,
	Pow = 12,
	Neg = 13,
	Abs = 14,
	Min = 15,
	Max = 16,
	Clamp = 17,
	Floor = 18,
	Ceil = 19,
	Round = 20
};

struct ExprOp {
	ExprOpType type = ExprOpType::PushConst;
	int8_t dx = 0;
	int8_t dy = 0;
	uint8_t attr = 0;
	float val = 0.0f;

	bool operator==(const ExprOp& other) const {
		return type == other.type && dx == other.dx && dy == other.dy && attr == other.attr && val == other.val;
	}
};

struct ThenCellAction {
	std::array<std::string, 3> attr_exprs = {"", "", ""};
	bool updated = true;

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

	int width() const { return max_dx - min_dx + 1; }
	int height() const { return max_dy - min_dy + 1; }
	int total_cells() const { return width() * height(); }

	int get_cell_idx(int dx, int dy) const {
		if (dx < min_dx || dx > max_dx || dy < min_dy || dy > max_dy)
			return -1;
		return (dy - min_dy) * width() + (dx - min_dx);
	}
	int get_dx(int idx) const { return min_dx + (idx % width()); }
	int get_dy(int idx) const { return min_dy + (idx / width()); }
	int get_center_idx() const { return get_cell_idx(0, 0); }

	void expand_top();
	void shrink_top();
	void expand_bottom();
	void shrink_bottom();
	void expand_left();
	void shrink_left();
	void expand_right();
	void shrink_right();
	void flip_x();
	void flip_y();
	void rotate_cw();
	void rotate_ccw();
	void reset_to_3x3(MaterialID center_id);
};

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
	std::array<double, 3> default_attributes = {0.0, 0.0, 0.0};
	std::array<AttributeColorModifier, 3> attr_color_modifiers = {};
	std::vector<RuleDefinition> rules;
	std::vector<RuleReference> rule_order;
	size_t last_synced_parent_rule_count = 0;

	void sync_rule_order();
	RuleDefinition get_effective_rule(size_t order_idx) const;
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
	std::bitset<256> allowed;
	bool invert_high = false;
	std::vector<MaterialID> high_allowed;
	std::array<CompiledCondition, 3> attr_conds = {};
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
	MaterialID target_material = MATERIAL_NONE;
	std::array<std::vector<ExprOp>, 3> attr_expr_ops = {};
	bool updated = true;
};

struct CompiledRuleVariant {
	std::vector<ConditionCheck> conditions;
	std::vector<OutputAction> actions;
	int8_t min_dx = 0;
	int8_t max_dx = 0;
	int8_t min_dy = 0;
	int8_t max_dy = 0;
	bool has_attribute_logic = false;
};

struct CompiledRule {
	std::vector<CompiledRuleVariant> variants;
	float chance = 1.0f;
	bool multi_apply = false;
	bool continue_to_next = false;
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
	std::vector<CompiledRule> rules;
	bool has_color_modifiers = false;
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
	static MaterialID get_unused_id();

	static void replace_self_references(RuleDefinition& rule, MaterialID old_id, MaterialID new_id);
	static void replace_self_references_in_material(MaterialDefinition& mat, MaterialID old_id, MaterialID new_id);
	static void sync_inherited_rules(MaterialID id);
	static void on_attribute_removed(size_t removed_idx);

	static bool is_valid_name(std::string_view name);
	static uint32_t pack_color(const std::array<uint8_t, 3>& color);

	static const MaterialDefinition& get_material(MaterialID id);
	static const RuntimeMaterial& get_runtime_material(MaterialID id);
	static size_t get_material_count();
	static MaterialID get_max_material_id();
	static std::vector<MaterialDefinition>& get_materials();

private:
	static std::vector<MaterialDefinition> materials;
	static std::vector<RuntimeMaterial> runtime_materials;
	static std::array<uint16_t, 65536> material_by_id;
	static MaterialID max_material_id;
	static MaterialDefinition default_empty;
	static RuntimeMaterial default_runtime_empty;
};

bool parse_and_compile_expr(const std::string& expr, uint8_t target_attr, std::vector<ExprOp>& out_ops,
							std::string* error_out = nullptr, int cell_dx = 0, int cell_dy = 0);
bool parse_comparison_expr(const std::string& expr, uint8_t target_attr, CompareOp& out_op,
						   std::vector<ExprOp>& out_ops, std::string* error_out = nullptr,
						   int cell_dx = 0, int cell_dy = 0);
std::string transform_expr_coords(const std::string& expr, int mode /* 0: flip_x, 1: flip_y, 2: rot_cw, 3: rot_ccw */);
std::string shift_expr_coords(const std::string& expr, int delta_x, int delta_y);
float eval_expr(const std::vector<ExprOp>& ops, float self_val, float center_val, float min_val, float max_val,
				uint8_t cur_attr, const std::function<float(int8_t dx, int8_t dy, uint8_t attr)>& get_cell_attr);

template <typename F>
inline float eval_expr_fast(const std::vector<ExprOp>& ops, float self_val, float center_val, float min_val, float max_val,
							uint8_t cur_attr, F&& get_cell_attr) {
	if (ops.empty())
		return self_val;
	float stack[32];
	int top = 0;
	for (const auto& op : ops) {
		switch (op.type) {
			case ExprOpType::PushConst:
				if (top < 32) stack[top++] = op.val;
				break;
			case ExprOpType::LoadSelf:
				if (top < 32) stack[top++] = self_val;
				break;
			case ExprOpType::LoadCenter:
				if (top < 32) stack[top++] = center_val;
				break;
			case ExprOpType::LoadCellAttr: {
				uint8_t a = (op.attr < 3) ? op.attr : cur_attr;
				if (top < 32) stack[top++] = get_cell_attr(op.dx, op.dy, a);
				break;
			}
			case ExprOpType::LoadMin:
				if (top < 32) stack[top++] = min_val;
				break;
			case ExprOpType::LoadMax:
				if (top < 32) stack[top++] = max_val;
				break;
			case ExprOpType::Add:
				if (top >= 2) {
					float b = stack[--top];
					stack[top - 1] += b;
				}
				break;
			case ExprOpType::Sub:
				if (top >= 2) {
					float b = stack[--top];
					stack[top - 1] -= b;
				}
				break;
			case ExprOpType::Mul:
				if (top >= 2) {
					float b = stack[--top];
					stack[top - 1] *= b;
				}
				break;
			case ExprOpType::Div:
				if (top >= 2) {
					float b = stack[--top];
					stack[top - 1] = (b != 0.0f) ? (stack[top - 1] / b) : 0.0f;
				}
				break;
			case ExprOpType::Mod:
				if (top >= 2) {
					float b = stack[--top];
					stack[top - 1] = (b != 0.0f) ? std::fmod(stack[top - 1], b) : 0.0f;
				}
				break;
			case ExprOpType::Pow:
				if (top >= 2) {
					float b = stack[--top];
					float a = stack[top - 1];
					stack[top - 1] = (a >= 0.0f || std::floor(b) == b) ? std::pow(a, b) : 0.0f;
				}
				break;
			case ExprOpType::Neg:
				if (top > 0)
					stack[top - 1] = -stack[top - 1];
				break;
			case ExprOpType::Abs:
				if (top > 0)
					stack[top - 1] = std::abs(stack[top - 1]);
				break;
			case ExprOpType::Min:
				if (top >= 2) {
					float b = stack[--top];
					stack[top - 1] = std::min(stack[top - 1], b);
				}
				break;
			case ExprOpType::Max:
				if (top >= 2) {
					float b = stack[--top];
					stack[top - 1] = std::max(stack[top - 1], b);
				}
				break;
			case ExprOpType::Clamp:
				if (top >= 3) {
					float hi = stack[--top];
					float lo = stack[--top];
					float x = stack[top - 1];
					stack[top - 1] = std::clamp(x, lo, hi);
				}
				break;
			case ExprOpType::Floor:
				if (top > 0)
					stack[top - 1] = std::floor(stack[top - 1]);
				break;
			case ExprOpType::Ceil:
				if (top > 0)
					stack[top - 1] = std::ceil(stack[top - 1]);
				break;
			case ExprOpType::Round:
				if (top > 0)
					stack[top - 1] = std::round(stack[top - 1]);
				break;
		}
	}
	return (top == 0) ? self_val : stack[top - 1];
}