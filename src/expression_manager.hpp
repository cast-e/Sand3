#pragma once

#include <stdint.h>

#include <algorithm>
#include <cmath>
#include <functional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

enum class CompareOp : uint8_t { None = 0, Equal, NotEqual, Less, LessOrEqual, Greater, GreaterOrEqual };

inline constexpr size_t MAX_ATTRIBUTES = 8;
inline constexpr uint8_t ATTR_TARGET_NONE = 255;

enum class CoordMode : uint8_t { Fixed = 0, NegFar = 1, NegGap = 2, PosGap = 3, PosFar = 4 };

inline constexpr bool is_gap_mode(CoordMode m) noexcept { return m == CoordMode::NegGap || m == CoordMode::PosGap; }

inline constexpr bool is_far_mode(CoordMode m) noexcept { return m == CoordMode::NegFar || m == CoordMode::PosFar; }

inline constexpr CoordMode flip_coord_mode(CoordMode m) noexcept {
	switch (m) {
		case CoordMode::NegFar:
			return CoordMode::PosFar;
		case CoordMode::NegGap:
			return CoordMode::PosGap;
		case CoordMode::PosGap:
			return CoordMode::NegGap;
		case CoordMode::PosFar:
			return CoordMode::NegFar;
		default:
			return CoordMode::Fixed;
	}
}

inline void resolve_coord_range(CoordMode mode, int fixed_d, int min_d, int max_d, int neg_d, int pos_d, int& out_lo,
								int& out_hi) noexcept {
	switch (mode) {
		case CoordMode::Fixed:
			out_lo = fixed_d;
			out_hi = fixed_d;
			break;
		case CoordMode::NegFar:
			out_lo = min_d - neg_d;
			out_hi = min_d - neg_d;
			break;
		case CoordMode::NegGap:
			out_lo = min_d - neg_d + 1;
			out_hi = min_d - 1;
			break;
		case CoordMode::PosGap:
			out_lo = max_d + 1;
			out_hi = max_d + pos_d - 1;
			break;
		case CoordMode::PosFar:
			out_lo = max_d + pos_d;
			out_hi = max_d + pos_d;
			break;
	}
}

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
	Round = 20,
	LoadRelCellAttr = 21,
	LoadDynCellAttr = 22,
	LoadWorldX = 23,
	LoadWorldY = 24,
	Sin = 25,
	Cos = 26,
	Tan = 27,
	Asin = 28,
	Acos = 29,
	Atan = 30,
	Atan2 = 31,
	Sqrt = 32,
	Exp = 33,
	Ln = 34,
	Log10 = 35,
	Log2 = 36,
	Sign = 37,
	Fract = 38,
	Lerp = 39,
	RandFloat = 40,
	RandInt = 41
};

struct ExprOp {
	ExprOpType type = ExprOpType::PushConst;
	int8_t dx = 0;
	int8_t dy = 0;
	uint8_t attr = 0;
	float val = 0.0f;
	CoordMode x_mode = CoordMode::Fixed;
	CoordMode y_mode = CoordMode::Fixed;

	bool operator==(const ExprOp& other) const {
		return type == other.type && dx == other.dx && dy == other.dy && attr == other.attr && val == other.val &&
			   x_mode == other.x_mode && y_mode == other.y_mode;
	}
};

struct ExprEvalContext {
	int cur_dx = 0;
	int cur_dy = 0;
	int min_dx = 0;
	int max_dx = 0;
	int min_dy = 0;
	int max_dy = 0;
	int dyn_l = 0;
	int dyn_r = 0;
	int dyn_t = 0;
	int dyn_b = 0;
	int world_x = 0;
	int world_y = 0;
	uint32_t* rng_state = nullptr;
};

class ExpressionManager {
public:
	ExpressionManager() = delete;

	static bool parse_axis_token(const std::string& raw, bool is_y, CoordMode& out_mode, int& out_val);
	static std::string format_axis_token(CoordMode mode, int val, bool is_y);

	static bool parse_and_compile(const std::string& expr, uint8_t target_attr, std::vector<ExprOp>& out_ops,
								  std::string* error_out = nullptr, int cell_dx = 0, int cell_dy = 0,
								  bool is_dynamic_cell = false);

	static bool parse_comparison(const std::string& expr, uint8_t target_attr, CompareOp& out_op,
								 std::vector<ExprOp>& out_ops, std::string* error_out = nullptr, int cell_dx = 0,
								 int cell_dy = 0, bool is_dynamic_cell = false);

	static std::pair<float, float> estimate_bounds(const std::vector<ExprOp>& ops,
												   uint8_t target_attr = ATTR_TARGET_NONE);

	static void transform_ops(std::vector<ExprOp>& ops, int sym_mode);

	static float evaluate(const std::vector<ExprOp>& ops, float self_val, float center_val, float min_val,
						  float max_val, uint8_t cur_attr,
						  const std::function<float(int dx, int dy, uint8_t attr)>& get_cell_attr,
						  const ExprEvalContext& ctx = ExprEvalContext{});

	static inline uint32_t next_random_u32(uint32_t* rng_state) noexcept {
		thread_local uint32_t fallback_rng = 0x9E3779B9u;
		uint32_t& st = rng_state ? *rng_state : fallback_rng;
		if (st == 0u)
			st = 0x9E3779B9u;
		st ^= st << 13;
		st ^= st >> 17;
		st ^= st << 5;
		return st;
	}

	template <typename F>
	static inline float evaluate_fast(const std::vector<ExprOp>& ops, float self_val, float center_val, float min_val,
									  float max_val, uint8_t cur_attr, F&& get_cell_attr,
									  const ExprEvalContext& ctx = ExprEvalContext{}) {
		if (ops.empty())
			return self_val;
		float stack[32];
		int top = 0;
		for (const auto& op : ops) {
			switch (op.type) {
				case ExprOpType::PushConst:
					if (top < 32)
						stack[top++] = op.val;
					break;
				case ExprOpType::LoadSelf:
					if (top < 32)
						stack[top++] = self_val;
					break;
				case ExprOpType::LoadCenter:
					if (top < 32)
						stack[top++] = center_val;
					break;
				case ExprOpType::LoadCellAttr: {
					uint8_t a = (op.attr < MAX_ATTRIBUTES) ? op.attr : cur_attr;
					if (top < 32)
						stack[top++] = get_cell_attr(static_cast<int>(op.dx), static_cast<int>(op.dy), a);
					break;
				}
				case ExprOpType::LoadRelCellAttr: {
					uint8_t a = (op.attr < MAX_ATTRIBUTES) ? op.attr : cur_attr;
					if (top < 32)
						stack[top++] = get_cell_attr(ctx.cur_dx + static_cast<int>(op.dx),
													 ctx.cur_dy + static_cast<int>(op.dy), a);
					break;
				}
				case ExprOpType::LoadDynCellAttr: {
					uint8_t a = (op.attr < MAX_ATTRIBUTES) ? op.attr : cur_attr;
					int rdx = static_cast<int>(op.dx);
					if (op.x_mode == CoordMode::NegFar)
						rdx = ctx.min_dx - ctx.dyn_l;
					else if (op.x_mode == CoordMode::PosFar)
						rdx = ctx.max_dx + ctx.dyn_r;
					int rdy = static_cast<int>(op.dy);
					if (op.y_mode == CoordMode::NegFar)
						rdy = ctx.min_dy - ctx.dyn_t;
					else if (op.y_mode == CoordMode::PosFar)
						rdy = ctx.max_dy + ctx.dyn_b;
					if (top < 32)
						stack[top++] = get_cell_attr(rdx, rdy, a);
					break;
				}
				case ExprOpType::LoadMin:
					if (top < 32)
						stack[top++] = min_val;
					break;
				case ExprOpType::LoadMax:
					if (top < 32)
						stack[top++] = max_val;
					break;
				case ExprOpType::LoadWorldX:
					if (top < 32)
						stack[top++] = static_cast<float>(ctx.world_x + ctx.cur_dx);
					break;
				case ExprOpType::LoadWorldY:
					if (top < 32)
						stack[top++] = static_cast<float>(ctx.world_y + ctx.cur_dy);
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
					if (top >= 1)
						stack[top - 1] = -stack[top - 1];
					break;
				case ExprOpType::Abs:
					if (top >= 1)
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
						if (lo > hi)
							std::swap(lo, hi);
						stack[top - 1] = std::clamp(stack[top - 1], lo, hi);
					}
					break;
				case ExprOpType::Floor:
					if (top >= 1)
						stack[top - 1] = std::floor(stack[top - 1]);
					break;
				case ExprOpType::Ceil:
					if (top >= 1)
						stack[top - 1] = std::ceil(stack[top - 1]);
					break;
				case ExprOpType::Round:
					if (top >= 1)
						stack[top - 1] = std::round(stack[top - 1]);
					break;
				case ExprOpType::Sin:
					if (top >= 1)
						stack[top - 1] = std::sin(stack[top - 1]);
					break;
				case ExprOpType::Cos:
					if (top >= 1)
						stack[top - 1] = std::cos(stack[top - 1]);
					break;
				case ExprOpType::Tan:
					if (top >= 1)
						stack[top - 1] = std::tan(stack[top - 1]);
					break;
				case ExprOpType::Asin:
					if (top >= 1)
						stack[top - 1] = std::asin(std::clamp(stack[top - 1], -1.0f, 1.0f));
					break;
				case ExprOpType::Acos:
					if (top >= 1)
						stack[top - 1] = std::acos(std::clamp(stack[top - 1], -1.0f, 1.0f));
					break;
				case ExprOpType::Atan:
					if (top >= 1)
						stack[top - 1] = std::atan(stack[top - 1]);
					break;
				case ExprOpType::Atan2:
					if (top >= 2) {
						float x = stack[--top];
						float y = stack[top - 1];
						stack[top - 1] = std::atan2(y, x);
					}
					break;
				case ExprOpType::Sqrt:
					if (top >= 1)
						stack[top - 1] = std::sqrt(std::max(0.0f, stack[top - 1]));
					break;
				case ExprOpType::Exp:
					if (top >= 1)
						stack[top - 1] = std::exp(stack[top - 1]);
					break;
				case ExprOpType::Ln:
					if (top >= 1)
						stack[top - 1] = (stack[top - 1] > 0.0f) ? std::log(stack[top - 1]) : 0.0f;
					break;
				case ExprOpType::Log10:
					if (top >= 1)
						stack[top - 1] = (stack[top - 1] > 0.0f) ? std::log10(stack[top - 1]) : 0.0f;
					break;
				case ExprOpType::Log2:
					if (top >= 1)
						stack[top - 1] = (stack[top - 1] > 0.0f) ? std::log2(stack[top - 1]) : 0.0f;
					break;
				case ExprOpType::Sign:
					if (top >= 1) {
						float v = stack[top - 1];
						stack[top - 1] = (v > 0.0f) ? 1.0f : ((v < 0.0f) ? -1.0f : 0.0f);
					}
					break;
				case ExprOpType::Fract:
					if (top >= 1)
						stack[top - 1] = stack[top - 1] - std::floor(stack[top - 1]);
					break;
				case ExprOpType::Lerp:
					if (top >= 3) {
						float t = stack[--top];
						float b = stack[--top];
						float a = stack[top - 1];
						stack[top - 1] = a + (b - a) * t;
					}
					break;
				case ExprOpType::RandFloat:
					if (top >= 2) {
						float b = stack[--top];
						float a = stack[top - 1];
						if (a > b)
							std::swap(a, b);
						uint32_t r = next_random_u32(ctx.rng_state);
						float u = static_cast<float>(r >> 8) * (1.0f / 16777216.0f);
						stack[top - 1] = a + u * (b - a);
					}
					break;
				case ExprOpType::RandInt:
					if (top >= 2) {
						float b = stack[--top];
						float a = stack[top - 1];
						int lo = static_cast<int>(std::floor(std::min(a, b)));
						int hi = static_cast<int>(std::floor(std::max(a, b)));
						uint32_t span = static_cast<uint32_t>(std::max(0, hi - lo)) + 1u;
						uint32_t r = next_random_u32(ctx.rng_state);
						stack[top - 1] = static_cast<float>(lo + static_cast<int>(r % span));
					}
					break;
			}
		}
		if (top > 0 && std::isfinite(stack[top - 1]))
			return stack[top - 1];
		return self_val;
	}
};
