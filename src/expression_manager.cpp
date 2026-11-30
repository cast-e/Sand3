#include "expression_manager.hpp"

#include <fmt/format.h>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <utility>

#include "grid.hpp"
#include "set_manager.hpp"

static std::string expr_trim_copy(std::string_view sv) {
	size_t s = 0;
	while (s < sv.size() && std::isspace(static_cast<unsigned char>(sv[s])))
		s++;
	size_t e = sv.size();
	while (e > s && std::isspace(static_cast<unsigned char>(sv[e - 1])))
		e--;
	return std::string(sv.substr(s, e - s));
}

bool ExpressionManager::parse_axis_token(const std::string& raw, bool is_y, CoordMode& out_mode, int& out_val) {
	std::string t = expr_trim_copy(raw);
	if (t.empty())
		return false;
	if (!is_y && (t == "L" || t == "l")) {
		out_mode = CoordMode::NegFar;
		out_val = 0;
		return true;
	}
	if (!is_y && (t == "R" || t == "r")) {
		out_mode = CoordMode::PosFar;
		out_val = 0;
		return true;
	}
	if (is_y && (t == "T" || t == "t")) {
		out_mode = CoordMode::NegFar;
		out_val = 0;
		return true;
	}
	if (is_y && (t == "B" || t == "b")) {
		out_mode = CoordMode::PosFar;
		out_val = 0;
		return true;
	}
	try {
		size_t pos = 0;
		int v = std::stoi(t, &pos);
		if (pos != t.size())
			return false;
		out_mode = CoordMode::Fixed;
		out_val = v;
		return true;
	} catch (...) {
		return false;
	}
}

std::string ExpressionManager::format_axis_token(CoordMode mode, int val, bool is_y) {
	if (!is_y) {
		if (mode == CoordMode::NegFar)
			return "L";
		if (mode == CoordMode::PosFar)
			return "R";
	} else {
		if (mode == CoordMode::NegFar)
			return "T";
		if (mode == CoordMode::PosFar)
			return "B";
	}
	return std::to_string(val);
}

bool ExpressionManager::parse_and_compile(const std::string& expr, uint8_t target_attr, std::vector<ExprOp>& out_ops,
										  std::string* error_out, int cell_dx, int cell_dy, bool is_dynamic_cell) {
	out_ops.clear();
	auto set_err = [&](std::string_view msg) {
		if (error_out)
			*error_out = std::string(msg);
		return false;
	};

	size_t start_idx = 0;
	while (start_idx < expr.size() && std::isspace(static_cast<unsigned char>(expr[start_idx])))
		start_idx++;
	size_t end_idx = expr.size();
	while (end_idx > start_idx && std::isspace(static_cast<unsigned char>(expr[end_idx - 1])))
		end_idx--;
	if (start_idx >= end_idx) {
		return set_err("Empty expression");
	}

	const auto& attributes = SetManager::get_current_metadata().attributes;
	const size_t num_attrs = std::min(attributes.size(), MAX_ATTRIBUTES);
	auto get_attr_name = [&](size_t idx) -> std::string {
		if (idx < num_attrs)
			return attributes[idx].name;
		return "";
	};
	const bool has_target_attr = (target_attr < MAX_ATTRIBUTES);
	std::string cur_attr_name = has_target_attr ? get_attr_name(target_attr) : "";

	auto parse_optional_attr_suffix = [&](size_t& cursor, uint8_t& resolved_attr) -> bool {
		if (cursor < end_idx && expr[cursor] == '.') {
			size_t a_start = cursor + 1;
			size_t a_end = a_start;
			while (a_end < end_idx && (std::isalnum(static_cast<unsigned char>(expr[a_end])) || expr[a_end] == '_')) {
				a_end++;
			}
			std::string aname = expr.substr(a_start, a_end - a_start);
			if (aname.empty()) {
				return set_err("Missing attribute name after '.'");
			}
			for (size_t a = 0; a < num_attrs; ++a) {
				if (attributes[a].name == aname) {
					resolved_attr = static_cast<uint8_t>(a);
					cursor = a_end;
					return true;
				}
			}
			return set_err(fmt::format("Unknown attribute: '{}'", aname));
		}
		if (!has_target_attr) {
			return set_err("Specify an attribute after cell reference, e.g. [0,0].vy");
		}
		resolved_attr = target_attr;
		return true;
	};

	enum class TokenType {
		Number,
		LoadSelf,
		LoadCenter,
		LoadMin,
		LoadMax,
		LoadCellAttr,
		LoadRelCellAttr,
		LoadDynCellAttr,
		LoadWorldX,
		LoadWorldY,
		OpAdd,
		OpSub,
		OpMul,
		OpDiv,
		OpMod,
		OpPow,
		OpNeg,
		OpenParen,
		CloseParen,
		Comma,
		FuncAbs,
		FuncMin,
		FuncMax,
		FuncClamp,
		FuncFloor,
		FuncCeil,
		FuncRound,
		FuncSin,
		FuncCos,
		FuncTan,
		FuncAsin,
		FuncAcos,
		FuncAtan,
		FuncAtan2,
		FuncSqrt,
		FuncExp,
		FuncLn,
		FuncLog10,
		FuncLog2,
		FuncSign,
		FuncFract,
		FuncLerp,
		FuncRandFloat,
		FuncRandInt
	};

	auto is_func = [](TokenType t) -> bool { return t >= TokenType::FuncAbs && t <= TokenType::FuncRandInt; };

	struct Token {
		TokenType type;
		float num_val = 0.0f;
		int8_t dx = 0;
		int8_t dy = 0;
		uint8_t attr = 0;
		CoordMode x_mode = CoordMode::Fixed;
		CoordMode y_mode = CoordMode::Fixed;
	};

	std::vector<Token> tokens;
	size_t i = start_idx;
	bool can_be_unary = true;
	int func_paren_depth = 0;

	while (i < end_idx) {
		char c = expr[i];
		if (std::isspace(static_cast<unsigned char>(c))) {
			i++;
			continue;
		}

		if (c == '~' && i + 1 < end_idx && expr[i + 1] == '[') {
			size_t close_bracket = expr.find(']', i + 1);
			if (close_bracket != std::string::npos && close_bracket < end_idx) {
				std::string inner = expr.substr(i + 2, close_bracket - i - 2);
				size_t comma_pos = inner.find(',');
				if (comma_pos != std::string::npos) {
					try {
						int rdx = std::stoi(inner.substr(0, comma_pos));
						int rdy = std::stoi(inner.substr(comma_pos + 1));
						size_t after = close_bracket + 1;
						uint8_t resolved_attr = target_attr;
						if (!parse_optional_attr_suffix(after, resolved_attr)) {
							return false;
						}
						if (is_dynamic_cell) {
							tokens.emplace_back(TokenType::LoadRelCellAttr, 0.0f, static_cast<int8_t>(rdx),
												static_cast<int8_t>(rdy), resolved_attr);
						} else {
							tokens.emplace_back(TokenType::LoadCellAttr, 0.0f, static_cast<int8_t>(cell_dx + rdx),
												static_cast<int8_t>(cell_dy + rdy), resolved_attr);
						}
						i = after;
						can_be_unary = false;
						continue;
					} catch (...) {}
				}
			}
		}

		if (c == '[') {
			size_t close_bracket = expr.find(']', i);
			if (close_bracket != std::string::npos && close_bracket < end_idx) {
				std::string inner = expr.substr(i + 1, close_bracket - i - 1);
				size_t comma_pos = inner.find(',');
				if (comma_pos != std::string::npos) {
					CoordMode xm = CoordMode::Fixed;
					CoordMode ym = CoordMode::Fixed;
					int dx = 0;
					int dy = 0;
					if (parse_axis_token(inner.substr(0, comma_pos), false, xm, dx) &&
						parse_axis_token(inner.substr(comma_pos + 1), true, ym, dy)) {
						size_t after = close_bracket + 1;
						uint8_t resolved_attr = target_attr;
						if (!parse_optional_attr_suffix(after, resolved_attr)) {
							return false;
						}
						if (xm == CoordMode::Fixed && ym == CoordMode::Fixed) {
							tokens.emplace_back(TokenType::LoadCellAttr, 0.0f, static_cast<int8_t>(dx),
												static_cast<int8_t>(dy), resolved_attr);
						} else {
							tokens.emplace_back(TokenType::LoadDynCellAttr, 0.0f, static_cast<int8_t>(dx),
												static_cast<int8_t>(dy), resolved_attr, xm, ym);
						}
						i = after;
						can_be_unary = false;
						continue;
					}
				}
			}
		}

		bool is_func_call = !tokens.empty() && is_func(tokens.back().type);

		if (has_target_attr && c == '(' && !is_func_call) {
			size_t close_paren = expr.find(')', i);
			if (close_paren != std::string::npos && close_paren < end_idx) {
				std::string inner = expr.substr(i + 1, close_paren - i - 1);
				size_t comma_pos = inner.find(',');
				if (comma_pos != std::string::npos) {
					bool valid_coord = true;
					for (char ic : inner) {
						if (!std::isdigit(static_cast<unsigned char>(ic)) && ic != '+' && ic != '-' && ic != ' ' &&
							ic != '\t' && ic != ',') {
							valid_coord = false;
							break;
						}
					}
					if (valid_coord) {
						try {
							int dx = std::stoi(inner.substr(0, comma_pos));
							int dy = std::stoi(inner.substr(comma_pos + 1));
							size_t after = close_paren + 1;
							uint8_t resolved_attr = target_attr;
							if (!parse_optional_attr_suffix(after, resolved_attr)) {
								return false;
							}
							tokens.emplace_back(TokenType::LoadCellAttr, 0.0f, static_cast<int8_t>(dx),
												static_cast<int8_t>(dy), resolved_attr);
							i = after;
							can_be_unary = false;
							continue;
						} catch (...) {}
					}
				}
			}
		}

		if (c == '-' && can_be_unary) {
			tokens.emplace_back(TokenType::OpNeg);
			i++;
			can_be_unary = true;
			continue;
		}
		if (c == '+' && can_be_unary) {
			i++;
			continue;
		}

		if (c == '+') {
			tokens.emplace_back(TokenType::OpAdd);
			i++;
			can_be_unary = true;
			continue;
		}
		if (c == '-') {
			tokens.emplace_back(TokenType::OpSub);
			i++;
			can_be_unary = true;
			continue;
		}
		if (c == '*') {
			tokens.emplace_back(TokenType::OpMul);
			i++;
			can_be_unary = true;
			continue;
		}
		if (c == '/') {
			tokens.emplace_back(TokenType::OpDiv);
			i++;
			can_be_unary = true;
			continue;
		}
		if (c == '%') {
			tokens.emplace_back(TokenType::OpMod);
			i++;
			can_be_unary = true;
			continue;
		}
		if (c == '^') {
			tokens.emplace_back(TokenType::OpPow);
			i++;
			can_be_unary = true;
			continue;
		}
		if (c == '(') {
			tokens.emplace_back(TokenType::OpenParen);
			i++;
			can_be_unary = true;
			continue;
		}
		if (c == ')') {
			tokens.emplace_back(TokenType::CloseParen);
			i++;
			can_be_unary = false;
			if (func_paren_depth > 0)
				func_paren_depth--;
			continue;
		}
		if (c == ',') {
			tokens.emplace_back(TokenType::Comma);
			i++;
			can_be_unary = true;
			continue;
		}

		if (std::isdigit(static_cast<unsigned char>(c)) ||
			(c == '.' && i + 1 < end_idx && std::isdigit(static_cast<unsigned char>(expr[i + 1])))) {
			size_t num_start = i;
			while (i < end_idx && (std::isdigit(static_cast<unsigned char>(expr[i])) || expr[i] == '.'))
				i++;
			float val = 0.0f;
			try {
				val = std::stof(expr.substr(num_start, i - num_start));
			} catch (...) {
				return set_err(fmt::format("Invalid number: {}", expr.substr(num_start, i - num_start)));
			}
			tokens.emplace_back(TokenType::Number, val);
			can_be_unary = false;
			continue;
		}

		if (std::isalpha(static_cast<unsigned char>(c)) || c == '_') {
			size_t id_start = i;
			while (i < end_idx &&
				   (std::isalnum(static_cast<unsigned char>(expr[i])) || expr[i] == '_' || expr[i] == '.'))
				i++;
			std::string id = expr.substr(id_start, i - id_start);

			size_t peek = i;
			while (peek < end_idx && std::isspace(static_cast<unsigned char>(expr[peek])))
				peek++;
			bool has_open_paren = (peek < end_idx && expr[peek] == '(');

			auto push_func = [&](TokenType ft) {
				tokens.emplace_back(ft);
				func_paren_depth++;
				can_be_unary = true;
			};

			if (has_open_paren && id == "abs") {
				push_func(TokenType::FuncAbs);
			} else if (has_open_paren && id == "min") {
				push_func(TokenType::FuncMin);
			} else if (has_open_paren && id == "max") {
				push_func(TokenType::FuncMax);
			} else if (has_open_paren && id == "clamp") {
				push_func(TokenType::FuncClamp);
			} else if (has_open_paren && id == "floor") {
				push_func(TokenType::FuncFloor);
			} else if (has_open_paren && id == "ceil") {
				push_func(TokenType::FuncCeil);
			} else if (has_open_paren && id == "round") {
				push_func(TokenType::FuncRound);
			} else if (has_open_paren && id == "sin") {
				push_func(TokenType::FuncSin);
			} else if (has_open_paren && id == "cos") {
				push_func(TokenType::FuncCos);
			} else if (has_open_paren && id == "tan") {
				push_func(TokenType::FuncTan);
			} else if (has_open_paren && id == "asin") {
				push_func(TokenType::FuncAsin);
			} else if (has_open_paren && id == "acos") {
				push_func(TokenType::FuncAcos);
			} else if (has_open_paren && id == "atan") {
				push_func(TokenType::FuncAtan);
			} else if (has_open_paren && id == "atan2") {
				push_func(TokenType::FuncAtan2);
			} else if (has_open_paren && id == "sqrt") {
				push_func(TokenType::FuncSqrt);
			} else if (has_open_paren && id == "exp") {
				push_func(TokenType::FuncExp);
			} else if (has_open_paren && id == "ln") {
				push_func(TokenType::FuncLn);
			} else if (has_open_paren && (id == "log" || id == "log10")) {
				push_func(TokenType::FuncLog10);
			} else if (has_open_paren && id == "log2") {
				push_func(TokenType::FuncLog2);
			} else if (has_open_paren && id == "sign") {
				push_func(TokenType::FuncSign);
			} else if (has_open_paren && id == "fract") {
				push_func(TokenType::FuncFract);
			} else if (has_open_paren && (id == "lerp" || id == "mix")) {
				push_func(TokenType::FuncLerp);
			} else if (has_open_paren && (id == "rand" || id == "randf")) {
				push_func(TokenType::FuncRandFloat);
			} else if (has_open_paren && (id == "randi" || id == "randint")) {
				push_func(TokenType::FuncRandInt);
			} else if (id == "world.x" || id == "world_x") {
				tokens.emplace_back(TokenType::LoadWorldX);
				can_be_unary = false;
			} else if (id == "world.y" || id == "world_y") {
				tokens.emplace_back(TokenType::LoadWorldY);
				can_be_unary = false;
			} else if (id == "pi" || id == "PI") {
				tokens.emplace_back(TokenType::Number, 3.14159265358979323846f);
				can_be_unary = false;
			} else if (id == "tau" || id == "TAU") {
				tokens.emplace_back(TokenType::Number, 6.28318530717958647692f);
				can_be_unary = false;
			} else if (has_target_attr &&
					   (id == "m" || id == "min" ||
						(!cur_attr_name.empty() && (id == cur_attr_name + ".min" || id == "min." + cur_attr_name ||
													id == "m." + cur_attr_name)))) {
				tokens.emplace_back(TokenType::LoadMin, 0.0f, 0, 0, target_attr);
				can_be_unary = false;
			} else if (has_target_attr &&
					   (id == "M" || id == "max" ||
						(!cur_attr_name.empty() && (id == cur_attr_name + ".max" || id == "max." + cur_attr_name ||
													id == "M." + cur_attr_name)))) {
				tokens.emplace_back(TokenType::LoadMax, 0.0f, 0, 0, target_attr);
				can_be_unary = false;
			} else if (has_target_attr &&
					   (id == "self" || id == "s" || id == "val" || (!cur_attr_name.empty() && id == cur_attr_name))) {
				tokens.emplace_back(TokenType::LoadSelf, 0.0f, 0, 0, target_attr);
				can_be_unary = false;
			} else if (has_target_attr &&
					   (id == "center" || id == "c" ||
						(!cur_attr_name.empty() && (id == "center." + cur_attr_name || id == "c." + cur_attr_name)))) {
				tokens.emplace_back(TokenType::LoadCenter, 0.0f, 0, 0, target_attr);
				can_be_unary = false;
			} else {
				bool matched_attr = false;
				for (size_t a = 0; a < num_attrs; ++a) {
					const std::string& aname = attributes[a].name;
					std::string idx_str = std::to_string(a);
					if (id == "m" + idx_str || id == "min" + idx_str ||
						(!aname.empty() && (id == aname + ".min" || id == "min." + aname || id == "m." + aname))) {
						if (has_target_attr && a == target_attr) {
							tokens.emplace_back(TokenType::LoadMin, 0.0f, 0, 0, target_attr);
						} else {
							tokens.emplace_back(TokenType::Number, static_cast<float>(attributes[a].min_val));
						}
						can_be_unary = false;
						matched_attr = true;
						break;
					}
					if (id == "M" + idx_str || id == "max" + idx_str ||
						(!aname.empty() && (id == aname + ".max" || id == "max." + aname || id == "M." + aname))) {
						if (has_target_attr && a == target_attr) {
							tokens.emplace_back(TokenType::LoadMax, 0.0f, 0, 0, target_attr);
						} else {
							tokens.emplace_back(TokenType::Number, static_cast<float>(attributes[a].max_val));
						}
						can_be_unary = false;
						matched_attr = true;
						break;
					}
					if (!aname.empty() && id == aname) {
						if (has_target_attr && a == target_attr) {
							tokens.emplace_back(TokenType::LoadSelf, 0.0f, 0, 0, target_attr);
						} else if (is_dynamic_cell) {
							tokens.emplace_back(TokenType::LoadRelCellAttr, 0.0f, 0, 0, static_cast<uint8_t>(a));
						} else {
							tokens.emplace_back(TokenType::LoadCellAttr, 0.0f, static_cast<int8_t>(cell_dx),
												static_cast<int8_t>(cell_dy), static_cast<uint8_t>(a));
						}
						can_be_unary = false;
						matched_attr = true;
						break;
					}
					if (!aname.empty() && (id == "center." + aname || id == "c." + aname)) {
						if (has_target_attr && a == target_attr) {
							tokens.emplace_back(TokenType::LoadCenter, 0.0f, 0, 0, target_attr);
						} else {
							tokens.emplace_back(TokenType::LoadCellAttr, 0.0f, 0, 0, static_cast<uint8_t>(a));
						}
						can_be_unary = false;
						matched_attr = true;
						break;
					}
				}
				if (!matched_attr) {
					if (id == "x") {
						tokens.emplace_back(TokenType::LoadWorldX);
						can_be_unary = false;
					} else if (id == "y") {
						tokens.emplace_back(TokenType::LoadWorldY);
						can_be_unary = false;
					} else if (id == "e" || id == "E") {
						tokens.emplace_back(TokenType::Number, 2.71828182845904523536f);
						can_be_unary = false;
					} else {
						return set_err(fmt::format("Unknown identifier: '{}'", id));
					}
				}
			}
			continue;
		}

		return set_err(fmt::format("Unexpected character: '{}'", c));
	}

	if (tokens.empty()) {
		return set_err("Empty expression");
	}

	std::vector<Token> op_stack;
	std::vector<int> func_arg_counts;

	auto precedence = [](TokenType t) -> int {
		switch (t) {
			case TokenType::OpNeg:
				return 5;
			case TokenType::OpPow:
				return 4;
			case TokenType::OpMul:
			case TokenType::OpDiv:
			case TokenType::OpMod:
				return 3;
			case TokenType::OpAdd:
			case TokenType::OpSub:
				return 2;
			default:
				return 0;
		}
	};

	auto is_right_assoc = [](TokenType t) -> bool { return t == TokenType::OpNeg || t == TokenType::OpPow; };

	auto emit_op_token = [&](TokenType t) {
		switch (t) {
			case TokenType::OpAdd:
				out_ops.push_back({ExprOpType::Add});
				break;
			case TokenType::OpSub:
				out_ops.push_back({ExprOpType::Sub});
				break;
			case TokenType::OpMul:
				out_ops.push_back({ExprOpType::Mul});
				break;
			case TokenType::OpDiv:
				out_ops.push_back({ExprOpType::Div});
				break;
			case TokenType::OpMod:
				out_ops.push_back({ExprOpType::Mod});
				break;
			case TokenType::OpPow:
				out_ops.push_back({ExprOpType::Pow});
				break;
			case TokenType::OpNeg:
				out_ops.push_back({ExprOpType::Neg});
				break;
			default:
				break;
		}
	};

	TokenType prev_tok_type = TokenType::OpAdd;
	for (const auto& tok : tokens) {
		switch (tok.type) {
			case TokenType::Number:
				out_ops.push_back({ExprOpType::PushConst, 0, 0, 0, tok.num_val});
				break;
			case TokenType::LoadSelf:
				out_ops.push_back({ExprOpType::LoadSelf, 0, 0, tok.attr, 0.0f});
				break;
			case TokenType::LoadCenter:
				out_ops.push_back({ExprOpType::LoadCenter, 0, 0, tok.attr, 0.0f});
				break;
			case TokenType::LoadMin:
				out_ops.push_back({ExprOpType::LoadMin, 0, 0, tok.attr, 0.0f});
				break;
			case TokenType::LoadMax:
				out_ops.push_back({ExprOpType::LoadMax, 0, 0, tok.attr, 0.0f});
				break;
			case TokenType::LoadCellAttr:
				out_ops.emplace_back(ExprOpType::LoadCellAttr, tok.dx, tok.dy, tok.attr, 0.0f);
				break;
			case TokenType::LoadRelCellAttr:
				out_ops.emplace_back(ExprOpType::LoadRelCellAttr, tok.dx, tok.dy, tok.attr, 0.0f);
				break;
			case TokenType::LoadDynCellAttr:
				out_ops.emplace_back(ExprOpType::LoadDynCellAttr, tok.dx, tok.dy, tok.attr, 0.0f, tok.x_mode,
									 tok.y_mode);
				break;
			case TokenType::LoadWorldX:
				out_ops.push_back({ExprOpType::LoadWorldX});
				break;
			case TokenType::LoadWorldY:
				out_ops.push_back({ExprOpType::LoadWorldY});
				break;
			case TokenType::Comma: {
				while (!op_stack.empty() && op_stack.back().type != TokenType::OpenParen) {
					auto top = op_stack.back();
					op_stack.pop_back();
					emit_op_token(top.type);
				}
				if (op_stack.empty()) {
					return set_err("Misplaced comma outside parentheses");
				}
				if (!func_arg_counts.empty()) {
					func_arg_counts.back()++;
				}
				break;
			}
			case TokenType::OpenParen:
				op_stack.push_back(tok);
				break;
			case TokenType::CloseParen: {
				while (!op_stack.empty() && op_stack.back().type != TokenType::OpenParen) {
					auto top = op_stack.back();
					op_stack.pop_back();
					emit_op_token(top.type);
				}
				if (op_stack.empty()) {
					return set_err("Mismatched closing parenthesis");
				}
				op_stack.pop_back();
				if (!op_stack.empty() && is_func(op_stack.back().type)) {
					auto func_tok = op_stack.back();
					op_stack.pop_back();
					int commas = func_arg_counts.empty() ? 0 : func_arg_counts.back();
					if (!func_arg_counts.empty())
						func_arg_counts.pop_back();
					int args = (prev_tok_type == TokenType::OpenParen) ? 0 : (commas + 1);

					auto require_args = [&](int expected, const char* name, ExprOpType op_t) -> bool {
						if (args != expected) {
							set_err(
								fmt::format("{}() expects {} argument{}", name, expected, expected == 1 ? "" : "s"));
							return false;
						}
						out_ops.push_back({op_t});
						return true;
					};

					switch (func_tok.type) {
						case TokenType::FuncAbs:
							if (!require_args(1, "abs", ExprOpType::Abs))
								return false;
							break;
						case TokenType::FuncFloor:
							if (!require_args(1, "floor", ExprOpType::Floor))
								return false;
							break;
						case TokenType::FuncCeil:
							if (!require_args(1, "ceil", ExprOpType::Ceil))
								return false;
							break;
						case TokenType::FuncRound:
							if (!require_args(1, "round", ExprOpType::Round))
								return false;
							break;
						case TokenType::FuncMin:
							if (!require_args(2, "min", ExprOpType::Min))
								return false;
							break;
						case TokenType::FuncMax:
							if (!require_args(2, "max", ExprOpType::Max))
								return false;
							break;
						case TokenType::FuncClamp:
							if (!require_args(3, "clamp", ExprOpType::Clamp))
								return false;
							break;
						case TokenType::FuncSin:
							if (!require_args(1, "sin", ExprOpType::Sin))
								return false;
							break;
						case TokenType::FuncCos:
							if (!require_args(1, "cos", ExprOpType::Cos))
								return false;
							break;
						case TokenType::FuncTan:
							if (!require_args(1, "tan", ExprOpType::Tan))
								return false;
							break;
						case TokenType::FuncAsin:
							if (!require_args(1, "asin", ExprOpType::Asin))
								return false;
							break;
						case TokenType::FuncAcos:
							if (!require_args(1, "acos", ExprOpType::Acos))
								return false;
							break;
						case TokenType::FuncAtan:
							if (!require_args(1, "atan", ExprOpType::Atan))
								return false;
							break;
						case TokenType::FuncAtan2:
							if (!require_args(2, "atan2", ExprOpType::Atan2))
								return false;
							break;
						case TokenType::FuncSqrt:
							if (!require_args(1, "sqrt", ExprOpType::Sqrt))
								return false;
							break;
						case TokenType::FuncExp:
							if (!require_args(1, "exp", ExprOpType::Exp))
								return false;
							break;
						case TokenType::FuncLn:
							if (!require_args(1, "ln", ExprOpType::Ln))
								return false;
							break;
						case TokenType::FuncLog10:
							if (!require_args(1, "log", ExprOpType::Log10))
								return false;
							break;
						case TokenType::FuncLog2:
							if (!require_args(1, "log2", ExprOpType::Log2))
								return false;
							break;
						case TokenType::FuncSign:
							if (!require_args(1, "sign", ExprOpType::Sign))
								return false;
							break;
						case TokenType::FuncFract:
							if (!require_args(1, "fract", ExprOpType::Fract))
								return false;
							break;
						case TokenType::FuncLerp:
							if (!require_args(3, "lerp", ExprOpType::Lerp))
								return false;
							break;
						case TokenType::FuncRandFloat:
							if (args == 0) {
								out_ops.push_back({ExprOpType::PushConst, 0, 0, 0, 0.0f});
								out_ops.push_back({ExprOpType::PushConst, 0, 0, 0, 1.0f});
								out_ops.push_back({ExprOpType::RandFloat});
							} else if (args == 1) {
								out_ops.push_back({ExprOpType::PushConst, 0, 0, 0, 0.0f});
								out_ops.push_back({ExprOpType::RandFloat});
							} else if (args == 2) {
								out_ops.push_back({ExprOpType::RandFloat});
							} else {
								return set_err("rand() expects 0, 1, or 2 arguments");
							}
							break;
						case TokenType::FuncRandInt:
							if (args == 0) {
								out_ops.push_back({ExprOpType::PushConst, 0, 0, 0, 0.0f});
								out_ops.push_back({ExprOpType::PushConst, 0, 0, 0, 1.0f});
								out_ops.push_back({ExprOpType::RandInt});
							} else if (args == 1) {
								out_ops.push_back({ExprOpType::PushConst, 0, 0, 0, 0.0f});
								out_ops.push_back({ExprOpType::RandInt});
							} else if (args == 2) {
								out_ops.push_back({ExprOpType::RandInt});
							} else {
								return set_err("randi() expects 0, 1, or 2 arguments");
							}
							break;
						default:
							break;
					}
				}
				break;
			}
			case TokenType::OpAdd:
			case TokenType::OpSub:
			case TokenType::OpMul:
			case TokenType::OpDiv:
			case TokenType::OpMod:
			case TokenType::OpPow:
			case TokenType::OpNeg: {
				int p1 = precedence(tok.type);
				bool r_assoc = is_right_assoc(tok.type);
				while (!op_stack.empty() && op_stack.back().type != TokenType::OpenParen) {
					TokenType top = op_stack.back().type;
					int p2 = precedence(top);
					if (is_func(top) || p2 > p1 || (p2 == p1 && !r_assoc)) {
						op_stack.pop_back();
						emit_op_token(top);
					} else {
						break;
					}
				}
				op_stack.push_back(tok);
				break;
			}
			default:
				if (is_func(tok.type)) {
					op_stack.push_back(tok);
					func_arg_counts.push_back(0);
				}
				break;
		}
		prev_tok_type = tok.type;
	}

	while (!op_stack.empty()) {
		auto top = op_stack.back();
		op_stack.pop_back();
		if (top.type == TokenType::OpenParen) {
			return set_err("Mismatched open parenthesis");
		}
		emit_op_token(top.type);
	}

	int stack_depth = 0;
	for (const auto& op : out_ops) {
		switch (op.type) {
			case ExprOpType::PushConst:
			case ExprOpType::LoadSelf:
			case ExprOpType::LoadCenter:
			case ExprOpType::LoadMin:
			case ExprOpType::LoadMax:
			case ExprOpType::LoadCellAttr:
			case ExprOpType::LoadRelCellAttr:
			case ExprOpType::LoadDynCellAttr:
			case ExprOpType::LoadWorldX:
			case ExprOpType::LoadWorldY:
				stack_depth++;
				break;
			case ExprOpType::Neg:
			case ExprOpType::Abs:
			case ExprOpType::Floor:
			case ExprOpType::Ceil:
			case ExprOpType::Round:
			case ExprOpType::Sin:
			case ExprOpType::Cos:
			case ExprOpType::Tan:
			case ExprOpType::Asin:
			case ExprOpType::Acos:
			case ExprOpType::Atan:
			case ExprOpType::Sqrt:
			case ExprOpType::Exp:
			case ExprOpType::Ln:
			case ExprOpType::Log10:
			case ExprOpType::Log2:
			case ExprOpType::Sign:
			case ExprOpType::Fract:
				if (stack_depth < 1)
					return set_err("Missing operand");
				break;
			case ExprOpType::Add:
			case ExprOpType::Sub:
			case ExprOpType::Mul:
			case ExprOpType::Div:
			case ExprOpType::Mod:
			case ExprOpType::Pow:
			case ExprOpType::Min:
			case ExprOpType::Max:
			case ExprOpType::Atan2:
			case ExprOpType::RandFloat:
			case ExprOpType::RandInt:
				if (stack_depth < 2)
					return set_err("Missing operand");
				stack_depth--;
				break;
			case ExprOpType::Clamp:
			case ExprOpType::Lerp:
				if (stack_depth < 3)
					return set_err("Missing operand");
				stack_depth -= 2;
				break;
		}
	}

	if (stack_depth != 1) {
		out_ops.clear();
		return set_err("Invalid expression syntax");
	}
	return true;
}

bool ExpressionManager::parse_comparison(const std::string& expr, uint8_t target_attr, CompareOp& out_op,
										 std::vector<ExprOp>& out_ops, std::string* error_out, int cell_dx, int cell_dy,
										 bool is_dynamic_cell) {
	out_op = CompareOp::None;
	out_ops.clear();
	auto set_err = [&](std::string_view msg) {
		if (error_out)
			*error_out = std::string(msg);
		return false;
	};

	size_t i = 0;
	while (i < expr.size() && std::isspace(static_cast<unsigned char>(expr[i])))
		i++;

	if (i >= expr.size()) {
		return true;
	}

	if (std::isalpha(static_cast<unsigned char>(expr[i])) || expr[i] == '_') {
		size_t scan = i;
		while (scan < expr.size() && (std::isalnum(static_cast<unsigned char>(expr[scan])) || expr[scan] == '_')) {
			scan++;
		}
		std::string prefix = expr.substr(i, scan - i);
		const auto& attributes = SetManager::get_current_metadata().attributes;
		std::string cur_attr_name = (target_attr < attributes.size()) ? attributes[target_attr].name : "";
		if (prefix == "self" || prefix == "s" || prefix == "val" ||
			(!cur_attr_name.empty() && prefix == cur_attr_name)) {
			size_t after_prefix = scan;
			while (after_prefix < expr.size() && std::isspace(static_cast<unsigned char>(expr[after_prefix])))
				after_prefix++;
			if (after_prefix < expr.size() && (expr[after_prefix] == '=' || expr[after_prefix] == '!' ||
											   expr[after_prefix] == '<' || expr[after_prefix] == '>')) {
				i = after_prefix;
			}
		}
	}

	CompareOp op = CompareOp::None;
	if (i + 1 < expr.size() && expr[i] == '=' && expr[i + 1] == '=') {
		op = CompareOp::Equal;
		i += 2;
	} else if (i + 1 < expr.size() && expr[i] == '!' && expr[i + 1] == '=') {
		op = CompareOp::NotEqual;
		i += 2;
	} else if (i + 1 < expr.size() && expr[i] == '<' && expr[i + 1] == '=') {
		op = CompareOp::LessOrEqual;
		i += 2;
	} else if (i + 1 < expr.size() && expr[i] == '>' && expr[i + 1] == '=') {
		op = CompareOp::GreaterOrEqual;
		i += 2;
	} else if (i < expr.size() && expr[i] == '<') {
		op = CompareOp::Less;
		i += 1;
	} else if (i < expr.size() && expr[i] == '>') {
		op = CompareOp::Greater;
		i += 1;
	} else if (i < expr.size() && expr[i] == '=') {
		op = CompareOp::Equal;
		i += 1;
	} else {
		op = CompareOp::Equal;
	}

	while (i < expr.size() && std::isspace(static_cast<unsigned char>(expr[i])))
		i++;

	if (i >= expr.size()) {
		return set_err("Missing expression after comparison operator");
	}

	std::string rhs_expr = expr.substr(i);
	if (!parse_and_compile(rhs_expr, target_attr, out_ops, error_out, cell_dx, cell_dy, is_dynamic_cell)) {
		return false;
	}

	out_op = op;
	return true;
}

std::pair<float, float> ExpressionManager::estimate_bounds(const std::vector<ExprOp>& ops, uint8_t target_attr) {
	if (ops.empty()) {
		return {0.0f, 0.0f};
	}
	const auto& attributes = SetManager::get_current_metadata().attributes;
	constexpr float INF_CAP = 1e6f;

	auto get_attr_bounds = [&](uint8_t a) -> std::pair<float, float> {
		uint8_t idx = (a < MAX_ATTRIBUTES) ? a : target_attr;
		if (idx < attributes.size()) {
			float lo = static_cast<float>(attributes[idx].min_val);
			float hi = static_cast<float>(attributes[idx].max_val);
			if (lo > hi)
				std::swap(lo, hi);
			return {lo, hi};
		}
		return {0.0f, 0.0f};
	};

	std::pair<float, float> stack[32];
	int top = 0;

	for (const auto& op : ops) {
		switch (op.type) {
			case ExprOpType::PushConst:
				if (top < 32)
					stack[top++] = {op.val, op.val};
				break;
			case ExprOpType::LoadSelf:
			case ExprOpType::LoadCenter:
			case ExprOpType::LoadCellAttr:
			case ExprOpType::LoadRelCellAttr:
			case ExprOpType::LoadDynCellAttr:
				if (top < 32)
					stack[top++] = get_attr_bounds(op.attr);
				break;
			case ExprOpType::LoadMin: {
				auto b = get_attr_bounds(op.attr);
				if (top < 32)
					stack[top++] = {b.first, b.first};
				break;
			}
			case ExprOpType::LoadMax: {
				auto b = get_attr_bounds(op.attr);
				if (top < 32)
					stack[top++] = {b.second, b.second};
				break;
			}
			case ExprOpType::LoadWorldX:
				if (top < 32)
					stack[top++] = {0.0f, static_cast<float>(std::max<uint32_t>(1u, Grid::get_width()) - 1u)};
				break;
			case ExprOpType::LoadWorldY:
				if (top < 32)
					stack[top++] = {0.0f, static_cast<float>(std::max<uint32_t>(1u, Grid::get_height()) - 1u)};
				break;
			case ExprOpType::Add:
				if (top >= 2) {
					auto b = stack[--top];
					auto a = stack[top - 1];
					stack[top - 1] = {std::clamp(a.first + b.first, -INF_CAP, INF_CAP),
									  std::clamp(a.second + b.second, -INF_CAP, INF_CAP)};
				}
				break;
			case ExprOpType::Sub:
				if (top >= 2) {
					auto b = stack[--top];
					auto a = stack[top - 1];
					stack[top - 1] = {std::clamp(a.first - b.second, -INF_CAP, INF_CAP),
									  std::clamp(a.second - b.first, -INF_CAP, INF_CAP)};
				}
				break;
			case ExprOpType::Mul:
				if (top >= 2) {
					auto b = stack[--top];
					auto a = stack[top - 1];
					float p1 = a.first * b.first;
					float p2 = a.first * b.second;
					float p3 = a.second * b.first;
					float p4 = a.second * b.second;
					stack[top - 1] = {std::clamp(std::min({p1, p2, p3, p4}), -INF_CAP, INF_CAP),
									  std::clamp(std::max({p1, p2, p3, p4}), -INF_CAP, INF_CAP)};
				}
				break;
			case ExprOpType::Div:
				if (top >= 2) {
					auto b = stack[--top];
					auto a = stack[top - 1];
					if (b.first <= 0.0f && b.second >= 0.0f) {
						stack[top - 1] = {-INF_CAP, INF_CAP};
					} else {
						float q1 = a.first / b.first;
						float q2 = a.first / b.second;
						float q3 = a.second / b.first;
						float q4 = a.second / b.second;
						stack[top - 1] = {std::clamp(std::min({q1, q2, q3, q4}), -INF_CAP, INF_CAP),
										  std::clamp(std::max({q1, q2, q3, q4}), -INF_CAP, INF_CAP)};
					}
				}
				break;
			case ExprOpType::Mod:
				if (top >= 2) {
					auto b = stack[--top];
					auto a = stack[top - 1];
					float m = std::max(std::abs(b.first), std::abs(b.second));
					stack[top - 1] = {(a.first < 0.0f) ? -m : 0.0f, (a.second > 0.0f) ? m : 0.0f};
				}
				break;
			case ExprOpType::Pow:
				if (top >= 2) {
					auto b = stack[--top];
					auto a = stack[top - 1];
					if (a.first >= 0.0f) {
						float p1 = std::pow(a.first, b.first);
						float p2 = std::pow(a.first, b.second);
						float p3 = std::pow(a.second, b.first);
						float p4 = std::pow(a.second, b.second);
						float lo = std::isfinite(std::min({p1, p2, p3, p4})) ? std::min({p1, p2, p3, p4}) : 0.0f;
						float hi = std::isfinite(std::max({p1, p2, p3, p4})) ? std::max({p1, p2, p3, p4}) : INF_CAP;
						stack[top - 1] = {std::clamp(lo, -INF_CAP, INF_CAP), std::clamp(hi, -INF_CAP, INF_CAP)};
					} else {
						stack[top - 1] = {-INF_CAP, INF_CAP};
					}
				}
				break;
			case ExprOpType::Neg:
				if (top >= 1) {
					auto a = stack[top - 1];
					stack[top - 1] = {-a.second, -a.first};
				}
				break;
			case ExprOpType::Abs:
				if (top >= 1) {
					auto a = stack[top - 1];
					if (a.first <= 0.0f && a.second >= 0.0f) {
						stack[top - 1] = {0.0f, std::max(-a.first, a.second)};
					} else {
						stack[top - 1] = {std::min(std::abs(a.first), std::abs(a.second)),
										  std::max(std::abs(a.first), std::abs(a.second))};
					}
				}
				break;
			case ExprOpType::Min:
				if (top >= 2) {
					auto b = stack[--top];
					auto a = stack[top - 1];
					stack[top - 1] = {std::min(a.first, b.first), std::min(a.second, b.second)};
				}
				break;
			case ExprOpType::Max:
				if (top >= 2) {
					auto b = stack[--top];
					auto a = stack[top - 1];
					stack[top - 1] = {std::max(a.first, b.first), std::max(a.second, b.second)};
				}
				break;
			case ExprOpType::Clamp:
				if (top >= 3) {
					auto hi = stack[--top];
					auto lo = stack[--top];
					auto x = stack[top - 1];
					float r_lo = std::clamp(x.first, lo.first, std::max(lo.first, hi.second));
					float r_hi = std::clamp(x.second, lo.first, std::max(lo.first, hi.second));
					if (r_lo > r_hi)
						std::swap(r_lo, r_hi);
					stack[top - 1] = {r_lo, r_hi};
				}
				break;
			case ExprOpType::Floor:
				if (top >= 1)
					stack[top - 1] = {std::floor(stack[top - 1].first), std::floor(stack[top - 1].second)};
				break;
			case ExprOpType::Ceil:
				if (top >= 1)
					stack[top - 1] = {std::ceil(stack[top - 1].first), std::ceil(stack[top - 1].second)};
				break;
			case ExprOpType::Round:
				if (top >= 1)
					stack[top - 1] = {std::round(stack[top - 1].first), std::round(stack[top - 1].second)};
				break;
			case ExprOpType::Sin:
			case ExprOpType::Cos:
			case ExprOpType::Sign:
				if (top >= 1)
					stack[top - 1] = {-1.0f, 1.0f};
				break;
			case ExprOpType::Tan:
				if (top >= 1)
					stack[top - 1] = {-INF_CAP, INF_CAP};
				break;
			case ExprOpType::Asin:
				if (top >= 1)
					stack[top - 1] = {-1.5707964f, 1.5707964f};
				break;
			case ExprOpType::Acos:
				if (top >= 1)
					stack[top - 1] = {0.0f, 3.1415927f};
				break;
			case ExprOpType::Atan:
				if (top >= 1)
					stack[top - 1] = {-1.5707964f, 1.5707964f};
				break;
			case ExprOpType::Atan2:
				if (top >= 2) {
					--top;
					stack[top - 1] = {-3.1415927f, 3.1415927f};
				}
				break;
			case ExprOpType::Sqrt:
				if (top >= 1) {
					auto a = stack[top - 1];
					stack[top - 1] = {std::sqrt(std::max(0.0f, a.first)), std::sqrt(std::max(0.0f, a.second))};
				}
				break;
			case ExprOpType::Exp:
				if (top >= 1) {
					auto a = stack[top - 1];
					float lo = std::clamp(std::exp(std::clamp(a.first, -80.0f, 20.0f)), 0.0f, INF_CAP);
					float hi = std::clamp(std::exp(std::clamp(a.second, -80.0f, 20.0f)), 0.0f, INF_CAP);
					stack[top - 1] = {lo, hi};
				}
				break;
			case ExprOpType::Ln:
				if (top >= 1) {
					auto a = stack[top - 1];
					float lo = (a.first > 0.0f) ? std::log(a.first) : -INF_CAP;
					float hi = (a.second > 0.0f) ? std::log(a.second) : 0.0f;
					stack[top - 1] = {std::clamp(lo, -INF_CAP, INF_CAP), std::clamp(hi, -INF_CAP, INF_CAP)};
				}
				break;
			case ExprOpType::Log10:
				if (top >= 1) {
					auto a = stack[top - 1];
					float lo = (a.first > 0.0f) ? std::log10(a.first) : -INF_CAP;
					float hi = (a.second > 0.0f) ? std::log10(a.second) : 0.0f;
					stack[top - 1] = {std::clamp(lo, -INF_CAP, INF_CAP), std::clamp(hi, -INF_CAP, INF_CAP)};
				}
				break;
			case ExprOpType::Log2:
				if (top >= 1) {
					auto a = stack[top - 1];
					float lo = (a.first > 0.0f) ? std::log2(a.first) : -INF_CAP;
					float hi = (a.second > 0.0f) ? std::log2(a.second) : 0.0f;
					stack[top - 1] = {std::clamp(lo, -INF_CAP, INF_CAP), std::clamp(hi, -INF_CAP, INF_CAP)};
				}
				break;
			case ExprOpType::Fract:
				if (top >= 1)
					stack[top - 1] = {0.0f, 1.0f};
				break;
			case ExprOpType::Lerp:
				if (top >= 3) {
					auto t = stack[--top];
					auto b = stack[--top];
					auto a = stack[top - 1];
					if (t.first >= 0.0f && t.second <= 1.0f) {
						stack[top - 1] = {std::min(a.first, b.first), std::max(a.second, b.second)};
					} else {
						stack[top - 1] = {-INF_CAP, INF_CAP};
					}
				}
				break;
			case ExprOpType::RandFloat:
				if (top >= 2) {
					auto b = stack[--top];
					auto a = stack[top - 1];
					stack[top - 1] = {std::min(a.first, b.first), std::max(a.second, b.second)};
				}
				break;
			case ExprOpType::RandInt:
				if (top >= 2) {
					auto b = stack[--top];
					auto a = stack[top - 1];
					stack[top - 1] = {std::floor(std::min(a.first, b.first)), std::floor(std::max(a.second, b.second))};
				}
				break;
		}
	}
	if (top > 0) {
		return stack[top - 1];
	}
	return {0.0f, 0.0f};
}

void ExpressionManager::transform_ops(std::vector<ExprOp>& ops, int sym_mode) {
	auto transform_pt = [](int dx, int dy, int mode) -> std::pair<int, int> {
		if (mode == 0)
			return {-dx, dy};
		if (mode == 1)
			return {dx, -dy};
		if (mode == 2)
			return {-dy, dx};
		return {dy, -dx};
	};
	for (auto& op : ops) {
		if (op.type == ExprOpType::LoadCellAttr || op.type == ExprOpType::LoadRelCellAttr) {
			auto [ndx, ndy] = transform_pt(op.dx, op.dy, sym_mode);
			op.dx = static_cast<int8_t>(ndx);
			op.dy = static_cast<int8_t>(ndy);
		} else if (op.type == ExprOpType::LoadDynCellAttr) {
			CoordMode xm = op.x_mode;
			CoordMode ym = op.y_mode;
			int dx = op.dx;
			int dy = op.dy;
			if (sym_mode == 0) {
				xm = flip_coord_mode(xm);
				dx = -dx;
			} else if (sym_mode == 1) {
				ym = flip_coord_mode(ym);
				dy = -dy;
			} else if (sym_mode == 2) {
				CoordMode nxm = flip_coord_mode(ym);
				CoordMode nym = xm;
				int ndx = -dy;
				int ndy = dx;
				xm = nxm;
				ym = nym;
				dx = ndx;
				dy = ndy;
			} else {
				CoordMode nxm = ym;
				CoordMode nym = flip_coord_mode(xm);
				int ndx = dy;
				int ndy = -dx;
				xm = nxm;
				ym = nym;
				dx = ndx;
				dy = ndy;
			}
			op.x_mode = xm;
			op.y_mode = ym;
			op.dx = static_cast<int8_t>(dx);
			op.dy = static_cast<int8_t>(dy);
		}
	}
}

float ExpressionManager::evaluate(const std::vector<ExprOp>& ops, float self_val, float center_val, float min_val,
								  float max_val, uint8_t cur_attr,
								  const std::function<float(int dx, int dy, uint8_t attr)>& get_cell_attr,
								  const ExprEvalContext& ctx) {
	return evaluate_fast(ops, self_val, center_val, min_val, max_val, cur_attr, get_cell_attr, ctx);
}
