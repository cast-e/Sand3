#include "material_manager.hpp"

#include <fmt/format.h>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <nlohmann/json.hpp>
#include <tuple>
#include <unordered_map>

#include "grid.hpp"
#include "set_manager.hpp"
#include "vulkan.hpp"

namespace fs = std::filesystem;

std::vector<MaterialDefinition> MaterialManager::materials{};
std::vector<RuntimeMaterial> MaterialManager::runtime_materials{};
std::array<uint16_t, 65536> MaterialManager::material_by_id{};
MaterialID MaterialManager::max_material_id = 0;
MaterialDefinition MaterialManager::default_empty{"empty", MATERIAL_NONE, MATERIAL_NONE, {64, 64, 64}};
RuntimeMaterial MaterialManager::default_runtime_empty{MATERIAL_NONE, MaterialManager::pack_color({64, 64, 64}), {}};

uint32_t MaterialManager::pack_color(const std::array<uint8_t, 3>& color) {
	return (255u << 24) | (color[2] << 16) | (color[1] << 8) | color[0];
}

MaterialID MaterialManager::get_unused_id() {
	std::bitset<65536> used{};
	used.set(0);
	used.set(MATERIAL_NONE);

	for (const auto& m : materials) {
		if (m.id < MATERIAL_NONE) {
			used.set(m.id);
		}
	}

	for (size_t i = 1; i < MATERIAL_NONE; ++i) {
		if (!used.test(i)) {
			return static_cast<MaterialID>(i);
		}
	}

	return static_cast<MaterialID>(MATERIAL_NONE - 1);
}

bool MaterialManager::is_valid_name(std::string_view name) {
	if (name.empty()) {
		return false;
	}
	return std::ranges::all_of(materials, [&](const auto& m) { return m.name != name; });
}

static std::string trim_copy(std::string_view sv) {
	size_t s = 0;
	while (s < sv.size() && std::isspace(static_cast<unsigned char>(sv[s])))
		s++;
	size_t e = sv.size();
	while (e > s && std::isspace(static_cast<unsigned char>(sv[e - 1])))
		e--;
	return std::string(sv.substr(s, e - s));
}

static bool parse_axis_token(const std::string& raw, bool is_y, CoordMode& out_mode, int& out_val) {
	std::string t = trim_copy(raw);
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

static std::string format_axis_token(CoordMode mode, int val, bool is_y) {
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

std::string transform_expr_coords(const std::string& expr, int mode) {
	std::string res;
	res.reserve(expr.size());
	size_t i = 0;
	size_t n = expr.size();
	int func_paren_depth = 0;

	auto transform_pt = [mode](int dx, int dy) -> std::pair<int, int> {
		if (mode == 0)
			return {-dx, dy};
		if (mode == 1)
			return {dx, -dy};
		if (mode == 2)
			return {-dy, dx};
		if (mode == 3)
			return {dy, -dx};
		return {dx, dy};
	};

	auto transform_slot_pair = [mode](CoordMode xm, int dx, CoordMode ym,
									  int dy) -> std::tuple<CoordMode, int, CoordMode, int> {
		if (mode == 0)
			return {flip_coord_mode(xm), -dx, ym, dy};
		if (mode == 1)
			return {xm, dx, flip_coord_mode(ym), -dy};
		if (mode == 2)
			return {flip_coord_mode(ym), -dy, xm, dx};
		if (mode == 3)
			return {ym, dy, flip_coord_mode(xm), -dx};
		return {xm, dx, ym, dy};
	};

	while (i < n) {
		char c = expr[i];

		if (c == ')') {
			if (func_paren_depth > 0)
				func_paren_depth--;
			res += c;
			i++;
			continue;
		}

		if (c == '~' && i + 1 < n && expr[i + 1] == '[') {
			size_t close = expr.find(']', i + 1);
			if (close != std::string::npos) {
				std::string inner = expr.substr(i + 2, close - i - 2);
				size_t comma = inner.find(',');
				if (comma != std::string::npos) {
					try {
						int dx = std::stoi(inner.substr(0, comma));
						int dy = std::stoi(inner.substr(comma + 1));
						auto [ndx, ndy] = transform_pt(dx, dy);
						res += fmt::format("~[{},{}]", ndx, ndy);
						i = close + 1;
						continue;
					} catch (...) {}
				}
			}
		}

		if (c == '[') {
			size_t close = expr.find(']', i);
			if (close != std::string::npos) {
				std::string inner = expr.substr(i + 1, close - i - 1);
				size_t comma = inner.find(',');
				if (comma != std::string::npos) {
					CoordMode xm = CoordMode::Fixed;
					CoordMode ym = CoordMode::Fixed;
					int dx = 0;
					int dy = 0;
					if (parse_axis_token(inner.substr(0, comma), false, xm, dx) &&
						parse_axis_token(inner.substr(comma + 1), true, ym, dy)) {
						auto [nxm, ndx, nym, ndy] = transform_slot_pair(xm, dx, ym, dy);
						res += fmt::format("[{},{}]", format_axis_token(nxm, ndx, false),
										   format_axis_token(nym, ndy, true));
						i = close + 1;
						continue;
					}
				}
			}
		}

		if (c == '(') {
			bool is_func_call = false;
			if (!res.empty()) {
				size_t prev = res.size();
				while (prev > 0 && std::isspace(static_cast<unsigned char>(res[prev - 1])))
					prev--;
				if (prev > 0 && (std::isalnum(static_cast<unsigned char>(res[prev - 1])) || res[prev - 1] == '_')) {
					is_func_call = true;
				}
			}

			if (is_func_call) {
				func_paren_depth++;
				res += c;
				i++;
				continue;
			}

			size_t close = expr.find(')', i);
			if (close != std::string::npos) {
				std::string inner = expr.substr(i + 1, close - i - 1);
				size_t comma = inner.find(',');
				if (comma != std::string::npos) {
					bool only_nums = true;
					for (char ic : inner) {
						if (!std::isdigit(static_cast<unsigned char>(ic)) && ic != '+' && ic != '-' && ic != ' ' &&
							ic != '\t' && ic != ',') {
							only_nums = false;
							break;
						}
					}
					if (only_nums) {
						try {
							int dx = std::stoi(inner.substr(0, comma));
							int dy = std::stoi(inner.substr(comma + 1));
							auto [ndx, ndy] = transform_pt(dx, dy);
							res += fmt::format("({},{})", ndx, ndy);
							i = close + 1;
							continue;
						} catch (...) {}
					}
				}
			}
		}

		if (func_paren_depth == 0 &&
			(std::isdigit(static_cast<unsigned char>(c)) ||
			 ((c == '+' || c == '-') && i + 1 < n && std::isdigit(static_cast<unsigned char>(expr[i + 1]))))) {
			size_t j = i;
			if (expr[j] == '+' || expr[j] == '-')
				j++;
			while (j < n && std::isdigit(static_cast<unsigned char>(expr[j])))
				j++;
			if (j < n && expr[j] == ',') {
				size_t k = j + 1;
				while (k < n && std::isspace(static_cast<unsigned char>(expr[k])))
					k++;
				if (k < n && (std::isdigit(static_cast<unsigned char>(expr[k])) ||
							  ((expr[k] == '+' || expr[k] == '-') && k + 1 < n &&
							   std::isdigit(static_cast<unsigned char>(expr[k + 1]))))) {
					size_t l = k;
					if (expr[l] == '+' || expr[l] == '-')
						l++;
					while (l < n && std::isdigit(static_cast<unsigned char>(expr[l])))
						l++;
					if (l >= n || expr[l] != '.') {
						try {
							int dx = std::stoi(expr.substr(i, j - i));
							int dy = std::stoi(expr.substr(k, l - k));
							auto [ndx, ndy] = transform_pt(dx, dy);
							res += fmt::format("{},{}", ndx, ndy);
							i = l;
							continue;
						} catch (...) {}
					}
				}
			}
		}

		res += c;
		i++;
	}
	return res;
}

std::string shift_expr_coords(const std::string& expr, int delta_x, int delta_y) {
	(void)delta_x;
	(void)delta_y;
	return expr;
}

static void remap_rule_grid(RuleDefinition& r, int8_t new_min_dx, int8_t new_max_dx, int8_t new_min_dy,
							int8_t new_max_dy, DynamicSideExpansion new_dl, DynamicSideExpansion new_dr,
							DynamicSideExpansion new_dt, DynamicSideExpansion new_db) {
	RuleDefinition dst;
	dst.min_dx = new_min_dx;
	dst.max_dx = new_max_dx;
	dst.min_dy = new_min_dy;
	dst.max_dy = new_max_dy;
	dst.dyn_left = std::move(new_dl);
	dst.dyn_right = std::move(new_dr);
	dst.dyn_top = std::move(new_dt);
	dst.dyn_bottom = std::move(new_db);

	const int total = dst.total_cells();
	dst.when.assign(total, std::vector<MaterialID>{});
	dst.when_actions.assign(total, WhenCellAction{});
	dst.then.assign(total, MATERIAL_NONE);
	dst.then_actions.assign(total, ThenCellAction{});

	const int old_w = r.width();
	const int old_h = r.height();
	for (int vrow = 0; vrow < old_h; ++vrow) {
		VirtualSlot ys = r.get_row_slot(vrow);
		for (int vcol = 0; vcol < old_w; ++vcol) {
			VirtualSlot xs = r.get_col_slot(vcol);
			int old_i = r.get_vcell_idx(vcol, vrow);
			int new_i = dst.get_slot_idx(xs.mode, xs.fixed_offset, ys.mode, ys.fixed_offset);
			if (old_i >= 0 && new_i >= 0 && new_i < total) {
				if (old_i < static_cast<int>(r.when.size()))
					dst.when[new_i] = std::move(r.when[old_i]);
				if (old_i < static_cast<int>(r.when_actions.size()))
					dst.when_actions[new_i] = std::move(r.when_actions[old_i]);
				if (old_i < static_cast<int>(r.then.size()))
					dst.then[new_i] = r.then[old_i];
				if (old_i < static_cast<int>(r.then_actions.size()))
					dst.then_actions[new_i] = std::move(r.then_actions[old_i]);
			}
		}
	}

	r.min_dx = dst.min_dx;
	r.max_dx = dst.max_dx;
	r.min_dy = dst.min_dy;
	r.max_dy = dst.max_dy;
	r.dyn_left = std::move(dst.dyn_left);
	r.dyn_right = std::move(dst.dyn_right);
	r.dyn_top = std::move(dst.dyn_top);
	r.dyn_bottom = std::move(dst.dyn_bottom);
	r.when = std::move(dst.when);
	r.when_actions = std::move(dst.when_actions);
	r.then = std::move(dst.then);
	r.then_actions = std::move(dst.then_actions);
}

static void transform_rule_grid(RuleDefinition& r, int mode /* 0: flip_x, 1: flip_y, 2: rot_cw, 3: rot_ccw */) {
	RuleDefinition dst;
	if (mode == 0) {
		dst.min_dx = static_cast<int8_t>(-static_cast<int>(r.max_dx));
		dst.max_dx = static_cast<int8_t>(-static_cast<int>(r.min_dx));
		dst.min_dy = r.min_dy;
		dst.max_dy = r.max_dy;
		dst.dyn_left = r.dyn_right;
		dst.dyn_right = r.dyn_left;
		dst.dyn_top = r.dyn_top;
		dst.dyn_bottom = r.dyn_bottom;
	} else if (mode == 1) {
		dst.min_dx = r.min_dx;
		dst.max_dx = r.max_dx;
		dst.min_dy = static_cast<int8_t>(-static_cast<int>(r.max_dy));
		dst.max_dy = static_cast<int8_t>(-static_cast<int>(r.min_dy));
		dst.dyn_left = r.dyn_left;
		dst.dyn_right = r.dyn_right;
		dst.dyn_top = r.dyn_bottom;
		dst.dyn_bottom = r.dyn_top;
	} else if (mode == 2) {
		dst.min_dx = static_cast<int8_t>(-static_cast<int>(r.max_dy));
		dst.max_dx = static_cast<int8_t>(-static_cast<int>(r.min_dy));
		dst.min_dy = r.min_dx;
		dst.max_dy = r.max_dx;
		dst.dyn_right = r.dyn_top;
		dst.dyn_bottom = r.dyn_right;
		dst.dyn_left = r.dyn_bottom;
		dst.dyn_top = r.dyn_left;
	} else {
		dst.min_dx = r.min_dy;
		dst.max_dx = r.max_dy;
		dst.min_dy = static_cast<int8_t>(-static_cast<int>(r.max_dx));
		dst.max_dy = static_cast<int8_t>(-static_cast<int>(r.min_dx));
		dst.dyn_left = r.dyn_top;
		dst.dyn_bottom = r.dyn_left;
		dst.dyn_right = r.dyn_bottom;
		dst.dyn_top = r.dyn_right;
	}

	auto transform_dyn_expr = [mode](DynamicSideExpansion& side) {
		if (!side.expr.empty()) {
			side.expr = transform_expr_coords(side.expr, mode);
		}
	};
	transform_dyn_expr(dst.dyn_left);
	transform_dyn_expr(dst.dyn_right);
	transform_dyn_expr(dst.dyn_top);
	transform_dyn_expr(dst.dyn_bottom);

	const int total = dst.total_cells();
	dst.when.assign(total, std::vector<MaterialID>{});
	dst.when_actions.assign(total, WhenCellAction{});
	dst.then.assign(total, MATERIAL_NONE);
	dst.then_actions.assign(total, ThenCellAction{});

	const int old_w = r.width();
	const int old_h = r.height();
	for (int vrow = 0; vrow < old_h; ++vrow) {
		VirtualSlot ys = r.get_row_slot(vrow);
		for (int vcol = 0; vcol < old_w; ++vcol) {
			VirtualSlot xs = r.get_col_slot(vcol);
			VirtualSlot nxs = xs;
			VirtualSlot nys = ys;
			if (mode == 0) {
				nxs = {flip_coord_mode(xs.mode), -xs.fixed_offset};
			} else if (mode == 1) {
				nys = {flip_coord_mode(ys.mode), -ys.fixed_offset};
			} else if (mode == 2) {
				nxs = {flip_coord_mode(ys.mode), -ys.fixed_offset};
				nys = xs;
			} else {
				nxs = ys;
				nys = {flip_coord_mode(xs.mode), -xs.fixed_offset};
			}

			int old_i = r.get_vcell_idx(vcol, vrow);
			int new_i = dst.get_slot_idx(nxs.mode, nxs.fixed_offset, nys.mode, nys.fixed_offset);
			if (old_i >= 0 && new_i >= 0 && new_i < total) {
				if (old_i < static_cast<int>(r.when.size()))
					dst.when[new_i] = std::move(r.when[old_i]);
				if (old_i < static_cast<int>(r.when_actions.size())) {
					dst.when_actions[new_i] = std::move(r.when_actions[old_i]);
					for (size_t a = 0; a < MAX_ATTRIBUTES; ++a) {
						if (!dst.when_actions[new_i].attr_exprs[a].empty()) {
							dst.when_actions[new_i].attr_exprs[a] =
								transform_expr_coords(dst.when_actions[new_i].attr_exprs[a], mode);
						}
					}
				}
				if (old_i < static_cast<int>(r.then.size()))
					dst.then[new_i] = r.then[old_i];
				if (old_i < static_cast<int>(r.then_actions.size())) {
					dst.then_actions[new_i] = std::move(r.then_actions[old_i]);
					for (size_t a = 0; a < MAX_ATTRIBUTES; ++a) {
						if (!dst.then_actions[new_i].attr_exprs[a].empty()) {
							dst.then_actions[new_i].attr_exprs[a] =
								transform_expr_coords(dst.then_actions[new_i].attr_exprs[a], mode);
						}
					}
				}
			}
		}
	}

	r.min_dx = dst.min_dx;
	r.max_dx = dst.max_dx;
	r.min_dy = dst.min_dy;
	r.max_dy = dst.max_dy;
	r.dyn_left = std::move(dst.dyn_left);
	r.dyn_right = std::move(dst.dyn_right);
	r.dyn_top = std::move(dst.dyn_top);
	r.dyn_bottom = std::move(dst.dyn_bottom);
	r.when = std::move(dst.when);
	r.when_actions = std::move(dst.when_actions);
	r.then = std::move(dst.then);
	r.then_actions = std::move(dst.then_actions);
}

void RuleDefinition::expand_top() {
	remap_rule_grid(*this, min_dx, max_dx, static_cast<int8_t>(min_dy - 1), max_dy, dyn_left, dyn_right, dyn_top,
					dyn_bottom);
}

void RuleDefinition::shrink_top() {
	if (min_dy >= 0 || fixed_height() <= 1)
		return;
	remap_rule_grid(*this, min_dx, max_dx, static_cast<int8_t>(min_dy + 1), max_dy, dyn_left, dyn_right, dyn_top,
					dyn_bottom);
}

void RuleDefinition::expand_bottom() {
	remap_rule_grid(*this, min_dx, max_dx, min_dy, static_cast<int8_t>(max_dy + 1), dyn_left, dyn_right, dyn_top,
					dyn_bottom);
}

void RuleDefinition::shrink_bottom() {
	if (max_dy <= 0 || fixed_height() <= 1)
		return;
	remap_rule_grid(*this, min_dx, max_dx, min_dy, static_cast<int8_t>(max_dy - 1), dyn_left, dyn_right, dyn_top,
					dyn_bottom);
}

void RuleDefinition::expand_left() {
	remap_rule_grid(*this, static_cast<int8_t>(min_dx - 1), max_dx, min_dy, max_dy, dyn_left, dyn_right, dyn_top,
					dyn_bottom);
}

void RuleDefinition::shrink_left() {
	if (min_dx >= 0 || fixed_width() <= 1)
		return;
	remap_rule_grid(*this, static_cast<int8_t>(min_dx + 1), max_dx, min_dy, max_dy, dyn_left, dyn_right, dyn_top,
					dyn_bottom);
}

void RuleDefinition::expand_right() {
	remap_rule_grid(*this, min_dx, static_cast<int8_t>(max_dx + 1), min_dy, max_dy, dyn_left, dyn_right, dyn_top,
					dyn_bottom);
}

void RuleDefinition::shrink_right() {
	if (max_dx <= 0 || fixed_width() <= 1)
		return;
	remap_rule_grid(*this, min_dx, static_cast<int8_t>(max_dx - 1), min_dy, max_dy, dyn_left, dyn_right, dyn_top,
					dyn_bottom);
}

void RuleDefinition::set_dyn_left(bool enable) {
	if (dyn_left.enabled == enable)
		return;
	DynamicSideExpansion dl = dyn_left;
	dl.enabled = enable;
	remap_rule_grid(*this, min_dx, max_dx, min_dy, max_dy, dl, dyn_right, dyn_top, dyn_bottom);
}

void RuleDefinition::set_dyn_right(bool enable) {
	if (dyn_right.enabled == enable)
		return;
	DynamicSideExpansion dr = dyn_right;
	dr.enabled = enable;
	remap_rule_grid(*this, min_dx, max_dx, min_dy, max_dy, dyn_left, dr, dyn_top, dyn_bottom);
}

void RuleDefinition::set_dyn_top(bool enable) {
	if (dyn_top.enabled == enable)
		return;
	DynamicSideExpansion dt = dyn_top;
	dt.enabled = enable;
	remap_rule_grid(*this, min_dx, max_dx, min_dy, max_dy, dyn_left, dyn_right, dt, dyn_bottom);
}

void RuleDefinition::set_dyn_bottom(bool enable) {
	if (dyn_bottom.enabled == enable)
		return;
	DynamicSideExpansion db = dyn_bottom;
	db.enabled = enable;
	remap_rule_grid(*this, min_dx, max_dx, min_dy, max_dy, dyn_left, dyn_right, dyn_top, db);
}

void RuleDefinition::flip_x() { transform_rule_grid(*this, 0); }
void RuleDefinition::flip_y() { transform_rule_grid(*this, 1); }
void RuleDefinition::rotate_cw() { transform_rule_grid(*this, 2); }
void RuleDefinition::rotate_ccw() { transform_rule_grid(*this, 3); }

void RuleDefinition::reset_to_3x3(MaterialID center_id) {
	remap_rule_grid(*this, -1, 1, -1, 1, DynamicSideExpansion{}, DynamicSideExpansion{}, DynamicSideExpansion{},
					DynamicSideExpansion{});
	int c_idx = get_center_idx();
	if (c_idx >= 0 && c_idx < static_cast<int>(when.size()) && when[c_idx].empty()) {
		when[c_idx] = {center_id};
	}
}

template <typename F>
static void for_each_rule_in_entry(RuleEntry& entry, F&& fn) {
	if (entry.is_group) {
		for (auto& child : entry.group.entries) {
			for_each_rule_in_entry(child, fn);
		}
	} else {
		fn(entry.rule);
	}
}

template <typename F>
static void for_each_rule_in_material(MaterialDefinition& mat, F&& fn) {
	for (auto& entry : mat.rule_entries) {
		for_each_rule_in_entry(entry, fn);
	}
}

void MaterialDefinition::sync_rule_order() {
	const MaterialDefinition* parent = nullptr;
	if (inherits_from != MATERIAL_NONE) {
		const auto& p = MaterialManager::get_material(inherits_from);
		if (p.id == inherits_from) {
			parent = &p;
		}
	}

	size_t parent_entry_count = parent ? parent->rule_entries.size() : 0;
	size_t custom_entry_count = rule_entries.size();

	if (!parent) {
		std::vector<RuleReference> valid_refs;
		std::vector<bool> seen_custom(custom_entry_count, false);
		for (const auto& ref : rule_order) {
			if (!ref.is_inherited && ref.index < custom_entry_count && !seen_custom[ref.index]) {
				seen_custom[ref.index] = true;
				valid_refs.emplace_back(ref);
			}
		}
		for (size_t i = 0; i < custom_entry_count; ++i) {
			if (!seen_custom[i]) {
				valid_refs.emplace_back(false, i);
			}
		}
		rule_order = valid_refs;
		last_synced_parent_rule_count = 0;
		return;
	}

	std::vector<size_t> inherited_indices;
	for (const auto& ref : rule_order) {
		if (ref.is_inherited && ref.index < parent_entry_count) {
			if (std::find(inherited_indices.begin(), inherited_indices.end(), ref.index) == inherited_indices.end()) {
				inherited_indices.emplace_back(ref.index);
			}
		}
	}

	if (parent_entry_count > last_synced_parent_rule_count) {
		for (size_t i = last_synced_parent_rule_count; i < parent_entry_count; ++i) {
			if (std::find(inherited_indices.begin(), inherited_indices.end(), i) == inherited_indices.end()) {
				inherited_indices.emplace_back(i);
			}
		}
	}

	std::sort(inherited_indices.begin(), inherited_indices.end());

	std::vector<RuleReference> new_order;
	std::vector<bool> seen_custom(custom_entry_count, false);

	size_t cursor = 0;
	for (const auto& ref : rule_order) {
		if (ref.is_inherited) {
			if (cursor < inherited_indices.size()) {
				new_order.emplace_back(true, inherited_indices[cursor++]);
			}
		} else {
			if (ref.index < custom_entry_count && !seen_custom[ref.index]) {
				seen_custom[ref.index] = true;
				new_order.emplace_back(ref);
			}
		}
	}

	while (cursor < inherited_indices.size()) {
		new_order.emplace_back(true, inherited_indices[cursor++]);
	}

	for (size_t i = 0; i < custom_entry_count; ++i) {
		if (!seen_custom[i]) {
			new_order.emplace_back(false, i);
		}
	}

	last_synced_parent_rule_count = parent_entry_count;
	rule_order = new_order;
}

RuleEntry MaterialDefinition::get_effective_entry(size_t order_idx) const {
	auto fix_rule_center = [&](RuleDefinition& r) {
		int c_idx = r.get_center_idx();
		if (c_idx >= 0 && c_idx < static_cast<int>(r.when.size())) {
			r.when[c_idx] = {id};
		}
	};

	if (order_idx >= rule_order.size()) {
		RuleDefinition dummy;
		dummy.init_default(id);
		return RuleEntry::make_rule(dummy);
	}

	const RuleReference& reference = rule_order[order_idx];
	if (reference.is_inherited && inherits_from != MATERIAL_NONE) {
		const auto& parent = MaterialManager::get_material(inherits_from);
		if (parent.id == inherits_from && reference.index < parent.rule_entries.size()) {
			RuleEntry entry = parent.rule_entries[reference.index];
			for_each_rule_in_entry(entry, [&](RuleDefinition& r) {
				MaterialManager::replace_self_references(r, parent.id, id);
				fix_rule_center(r);
			});
			return entry;
		}
	} else if (!reference.is_inherited) {
		if (reference.index < rule_entries.size()) {
			RuleEntry entry = rule_entries[reference.index];
			for_each_rule_in_entry(entry, [&](RuleDefinition& r) { fix_rule_center(r); });
			return entry;
		}
	}

	RuleDefinition dummy;
	dummy.init_default(id);
	return RuleEntry::make_rule(dummy);
}

void MaterialManager::replace_self_references(RuleDefinition& rule, MaterialID old_id, MaterialID new_id) {
	for (auto& when_cell : rule.when) {
		for (auto& id : when_cell) {
			if (id == old_id) {
				id = new_id;
			}
		}
	}
	for (auto& then_cell : rule.then) {
		if (then_cell == old_id) {
			then_cell = new_id;
		}
	}
}

void MaterialManager::replace_self_references_in_material(MaterialDefinition& mat, MaterialID old_id,
														  MaterialID new_id) {
	for_each_rule_in_material(mat, [&](RuleDefinition& r) { replace_self_references(r, old_id, new_id); });
}

void MaterialManager::sync_inherited_rules(MaterialID id) {
	uint16_t idx = material_by_id[id];
	if (idx < materials.size() && materials[idx].id == id) {
		materials[idx].sync_rule_order();
	}
}

static int find_attr_index_by_name(const SetMetadata& meta, const std::string& name) {
	for (size_t i = 0; i < meta.attributes.size() && i < MAX_ATTRIBUTES; ++i) {
		if (meta.attributes[i].name == name) {
			return static_cast<int>(i);
		}
	}
	std::string lower = name;
	std::transform(lower.begin(), lower.end(), lower.begin(),
				   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
	for (size_t i = 0; i < meta.attributes.size() && i < MAX_ATTRIBUTES; ++i) {
		std::string cmp = meta.attributes[i].name;
		std::transform(cmp.begin(), cmp.end(), cmp.begin(),
					   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
		if (cmp == lower) {
			return static_cast<int>(i);
		}
	}
	return -1;
}

static nlohmann::ordered_json json_clean_number(double v, bool prefer_int = false) {
	if (prefer_int || std::abs(v - std::round(v)) < 1e-6) {
		return nlohmann::ordered_json(static_cast<int64_t>(std::llround(v)));
	}
	return nlohmann::ordered_json(v);
}

static std::string format_json_axis(const VirtualSlot& s, bool is_y) {
	if (!is_y) {
		if (s.mode == CoordMode::NegFar)
			return "L";
		if (s.mode == CoordMode::NegGap)
			return "L...";
		if (s.mode == CoordMode::PosGap)
			return "R...";
		if (s.mode == CoordMode::PosFar)
			return "R";
	} else {
		if (s.mode == CoordMode::NegFar)
			return "T";
		if (s.mode == CoordMode::NegGap)
			return "T...";
		if (s.mode == CoordMode::PosGap)
			return "B...";
		if (s.mode == CoordMode::PosFar)
			return "B";
	}
	return std::to_string(s.fixed_offset);
}

static std::string format_json_cell_key(const VirtualSlot& xs, const VirtualSlot& ys) {
	return fmt::format("[{},{}]", format_json_axis(xs, false), format_json_axis(ys, true));
}

static bool parse_json_axis(const std::string& raw, bool is_y, CoordMode& out_mode, int& out_offset) {
	size_t s = 0;
	while (s < raw.size() && std::isspace(static_cast<unsigned char>(raw[s])))
		s++;
	size_t e = raw.size();
	while (e > s && std::isspace(static_cast<unsigned char>(raw[e - 1])))
		e--;
	if (s >= e)
		return false;
	std::string t = raw.substr(s, e - s);
	std::string upper = t;
	std::transform(upper.begin(), upper.end(), upper.begin(),
				   [](unsigned char c) { return static_cast<char>(std::toupper(c)); });

	out_offset = 0;
	if (!is_y) {
		if (upper == "L") {
			out_mode = CoordMode::NegFar;
			return true;
		}
		if (upper == "L...") {
			out_mode = CoordMode::NegGap;
			return true;
		}
		if (upper == "R...") {
			out_mode = CoordMode::PosGap;
			return true;
		}
		if (upper == "R") {
			out_mode = CoordMode::PosFar;
			return true;
		}
	} else {
		if (upper == "T") {
			out_mode = CoordMode::NegFar;
			return true;
		}
		if (upper == "T...") {
			out_mode = CoordMode::NegGap;
			return true;
		}
		if (upper == "B...") {
			out_mode = CoordMode::PosGap;
			return true;
		}
		if (upper == "B") {
			out_mode = CoordMode::PosFar;
			return true;
		}
	}

	try {
		size_t pos = 0;
		int val = std::stoi(t, &pos);
		if (pos != t.size())
			return false;
		out_mode = CoordMode::Fixed;
		out_offset = val;
		return true;
	} catch (...) {
		return false;
	}
}

static bool parse_json_cell_key(const std::string& key, CoordMode& xm, int& dx, CoordMode& ym, int& dy) {
	size_t lb = key.find('[');
	size_t rb = key.rfind(']');
	if (lb == std::string::npos || rb == std::string::npos || rb <= lb + 1)
		return false;
	std::string inner = key.substr(lb + 1, rb - lb - 1);
	size_t comma = inner.find(',');
	if (comma == std::string::npos)
		return false;
	return parse_json_axis(inner.substr(0, comma), false, xm, dx) &&
		   parse_json_axis(inner.substr(comma + 1), true, ym, dy);
}

static MaterialID resolve_json_material_ref(const nlohmann::ordered_json& val, MaterialID none_sentinel,
											const std::unordered_map<std::string, MaterialID>& name_to_id) {
	if (val.is_string()) {
		const std::string& name = val.get_ref<const std::string&>();
		auto it = name_to_id.find(name);
		if (it != name_to_id.end()) {
			return it->second;
		}
		return MATERIAL_NONE;
	}
	if (val.is_number_integer()) {
		int64_t id_v = val.get<int64_t>();
		if (id_v < 0 || id_v >= 65535 || static_cast<MaterialID>(id_v) == none_sentinel) {
			return MATERIAL_NONE;
		}
		return static_cast<MaterialID>(id_v);
	}
	return MATERIAL_NONE;
}

static RuleDefinition deserialize_rule_from_json(const nlohmann::ordered_json& r_j, MaterialID owner_id, int fmt_ver,
												 MaterialID none_sentinel,
												 const std::unordered_map<std::string, MaterialID>& name_to_id,
												 const SetMetadata& meta) {
	(void)fmt_ver;
	RuleDefinition r;

	int8_t min_dx = -1, max_dx = 1, min_dy = -1, max_dy = 1;
	bool has_explicit_bounds = false;
	if (r_j.contains("bounds")) {
		const auto& b = r_j["bounds"];
		if (b.is_object()) {
			has_explicit_bounds = true;
			int l = b.value("left", 1);
			int ri = b.value("right", 1);
			int t = b.value("top", 1);
			int bo = b.value("bottom", 1);
			min_dx = static_cast<int8_t>(-std::abs(l));
			max_dx = static_cast<int8_t>(std::abs(ri));
			min_dy = static_cast<int8_t>(-std::abs(t));
			max_dy = static_cast<int8_t>(std::abs(bo));
		} else if (b.is_array() && b.size() >= 4) {
			has_explicit_bounds = true;
			min_dx = b[0].get<int8_t>();
			max_dx = b[1].get<int8_t>();
			min_dy = b[2].get<int8_t>();
			max_dy = b[3].get<int8_t>();
		}
	} else if (r_j.contains("when") && r_j["when"].is_array() && r_j["when"].size() == 25) {
		min_dx = -2;
		max_dx = 2;
		min_dy = -2;
		max_dy = 2;
	}

	const bool is_sparse_format =
		(r_j.contains("when") && r_j["when"].is_object()) || (r_j.contains("then") && r_j["then"].is_object()) ||
		(r_j.contains("expand") && r_j["expand"].is_object()) || (r_j.contains("bounds") && r_j["bounds"].is_object());

	if (is_sparse_format && !has_explicit_bounds) {
		auto scan_bounds = [&](const char* section_key) {
			if (!r_j.contains(section_key) || !r_j[section_key].is_object())
				return;
			for (const auto& [k, _] : r_j[section_key].items()) {
				CoordMode xm = CoordMode::Fixed, ym = CoordMode::Fixed;
				int dx = 0, dy = 0;
				if (parse_json_cell_key(k, xm, dx, ym, dy)) {
					if (xm == CoordMode::Fixed) {
						min_dx = static_cast<int8_t>(std::min<int>(min_dx, dx));
						max_dx = static_cast<int8_t>(std::max<int>(max_dx, dx));
					}
					if (ym == CoordMode::Fixed) {
						min_dy = static_cast<int8_t>(std::min<int>(min_dy, dy));
						max_dy = static_cast<int8_t>(std::max<int>(max_dy, dy));
					}
				}
			}
		};
		scan_bounds("when");
		scan_bounds("then");
	}

	r.min_dx = min_dx;
	r.max_dx = max_dx;
	r.min_dy = min_dy;
	r.max_dy = max_dy;

	auto load_expand_obj = [&](const nlohmann::ordered_json& de) {
		auto load_side = [&](const char* key, DynamicSideExpansion& side) {
			if (de.contains(key) && de[key].is_object()) {
				const auto& sj = de[key];
				side.enabled = true;
				if (sj.contains("formula")) {
					side.expr = sj.value("formula", std::string(""));
				} else {
					side.expr = sj.value("expr", std::string(""));
				}
				side.max_dist = sj.contains("max_distance") ? sj.value("max_distance", DEFAULT_DYNAMIC_MAX_DIST)
															: sj.value("max_dist", DEFAULT_DYNAMIC_MAX_DIST);
			}
		};
		load_side("left", r.dyn_left);
		load_side("right", r.dyn_right);
		load_side("top", r.dyn_top);
		load_side("bottom", r.dyn_bottom);
	};

	if (r_j.contains("expand") && r_j["expand"].is_object()) {
		load_expand_obj(r_j["expand"]);
	} else if (r_j.contains("dyn_expand") && r_j["dyn_expand"].is_object()) {
		load_expand_obj(r_j["dyn_expand"]);
	}

	const int total = r.total_cells();
	r.when.assign(total, std::vector<MaterialID>{});
	r.when_actions.assign(total, WhenCellAction{});
	r.then.assign(total, MATERIAL_NONE);
	r.then_actions.assign(total, ThenCellAction{});

	auto load_expr_map = [&](const nlohmann::ordered_json& exprs_j, std::array<std::string, MAX_ATTRIBUTES>& dst) {
		if (exprs_j.is_object()) {
			for (const auto& [attr_name, val] : exprs_j.items()) {
				if (!val.is_string())
					continue;
				int a_idx = find_attr_index_by_name(meta, attr_name);
				if (a_idx >= 0 && a_idx < static_cast<int>(MAX_ATTRIBUTES)) {
					dst[a_idx] = val.get<std::string>();
				}
			}
		} else if (exprs_j.is_array()) {
			for (size_t a = 0; a < std::min(exprs_j.size(), MAX_ATTRIBUTES); ++a) {
				if (exprs_j[a].is_string()) {
					dst[a] = exprs_j[a].get<std::string>();
				}
			}
		}
	};

	if (r_j.contains("when") && r_j["when"].is_object()) {
		for (const auto& [key, cell_j] : r_j["when"].items()) {
			CoordMode xm = CoordMode::Fixed, ym = CoordMode::Fixed;
			int dx = 0, dy = 0;
			if (!parse_json_cell_key(key, xm, dx, ym, dy))
				continue;
			int idx = r.get_slot_idx(xm, dx, ym, dy);
			if (idx < 0 || idx >= total || !cell_j.is_object())
				continue;
			if (cell_j.contains("materials") && cell_j["materials"].is_array()) {
				for (const auto& m_ref : cell_j["materials"]) {
					MaterialID mid = resolve_json_material_ref(m_ref, none_sentinel, name_to_id);
					if (mid != MATERIAL_NONE) {
						r.when[idx].emplace_back(mid);
					}
				}
			}
			if (cell_j.contains("expressions")) {
				load_expr_map(cell_j["expressions"], r.when_actions[idx].attr_exprs);
			}
		}
	} else if (r_j.contains("when") && r_j["when"].is_array()) {
		const auto& when_arr = r_j["when"];
		if (!r.has_dynamic_expansion() && when_arr.size() == 25 && total != 25) {
			for (int dy = static_cast<int>(min_dy); dy <= max_dy; ++dy) {
				for (int dx = static_cast<int>(min_dx); dx <= max_dx; ++dx) {
					if (dx >= -2 && dx <= 2 && dy >= -2 && dy <= 2) {
						int old_idx = (dy + 2) * 5 + (dx + 2);
						int new_idx = r.get_cell_idx(dx, dy);
						if (new_idx >= 0 && new_idx < static_cast<int>(r.when.size())) {
							r.when[new_idx] = when_arr[old_idx].get<std::vector<MaterialID>>();
						}
					}
				}
			}
		} else {
			size_t count = std::min(when_arr.size(), static_cast<size_t>(total));
			for (size_t i = 0; i < count; ++i) {
				r.when[i] = when_arr[i].get<std::vector<MaterialID>>();
			}
		}
	}

	if (r_j.contains("when_actions") && r_j["when_actions"].is_array()) {
		const auto& wa_arr = r_j["when_actions"];
		size_t count = std::min(wa_arr.size(), static_cast<size_t>(total));
		for (size_t i = 0; i < count; ++i) {
			const auto& act_j = wa_arr[i];
			if (act_j.is_object()) {
				if (act_j.contains("expressions")) {
					load_expr_map(act_j["expressions"], r.when_actions[i].attr_exprs);
				} else if (act_j.contains("exprs")) {
					load_expr_map(act_j["exprs"], r.when_actions[i].attr_exprs);
				}
			}
		}
	}

	if (r_j.contains("then") && r_j["then"].is_object()) {
		for (const auto& [key, cell_j] : r_j["then"].items()) {
			CoordMode xm = CoordMode::Fixed, ym = CoordMode::Fixed;
			int dx = 0, dy = 0;
			if (!parse_json_cell_key(key, xm, dx, ym, dy))
				continue;
			int idx = r.get_slot_idx(xm, dx, ym, dy);
			if (idx < 0 || idx >= total || !cell_j.is_object())
				continue;
			if (cell_j.contains("material")) {
				r.then[idx] = resolve_json_material_ref(cell_j["material"], none_sentinel, name_to_id);
			}
			if (cell_j.contains("expressions")) {
				load_expr_map(cell_j["expressions"], r.then_actions[idx].attr_exprs);
			}
			if (cell_j.contains("updated") && cell_j["updated"].is_boolean()) {
				r.then_actions[idx].updated = cell_j["updated"].get<bool>();
			}
		}
	} else if (r_j.contains("then") && r_j["then"].is_array()) {
		const auto& then_arr = r_j["then"];
		if (!r.has_dynamic_expansion() && then_arr.size() == 25 && total != 25) {
			for (int dy = static_cast<int>(min_dy); dy <= max_dy; ++dy) {
				for (int dx = static_cast<int>(min_dx); dx <= max_dx; ++dx) {
					if (dx >= -2 && dx <= 2 && dy >= -2 && dy <= 2) {
						int old_idx = (dy + 2) * 5 + (dx + 2);
						int new_idx = r.get_cell_idx(dx, dy);
						if (new_idx >= 0 && new_idx < static_cast<int>(r.then.size())) {
							MaterialID tv = then_arr[old_idx].get<MaterialID>();
							r.then[new_idx] = (tv == none_sentinel) ? MATERIAL_NONE : tv;
						}
					}
				}
			}
		} else {
			size_t count = std::min(then_arr.size(), static_cast<size_t>(total));
			for (size_t i = 0; i < count; ++i) {
				MaterialID tv = then_arr[i].get<MaterialID>();
				r.then[i] = (tv == none_sentinel) ? MATERIAL_NONE : tv;
			}
		}
	}

	if (r_j.contains("then_actions") && r_j["then_actions"].is_array()) {
		const auto& ta_arr = r_j["then_actions"];
		size_t count = std::min(ta_arr.size(), static_cast<size_t>(total));
		for (size_t i = 0; i < count; ++i) {
			const auto& act_j = ta_arr[i];
			if (act_j.is_object()) {
				if (act_j.contains("expressions")) {
					load_expr_map(act_j["expressions"], r.then_actions[i].attr_exprs);
				} else if (act_j.contains("exprs")) {
					load_expr_map(act_j["exprs"], r.then_actions[i].attr_exprs);
				}
				if (act_j.contains("updated") && act_j["updated"].is_boolean()) {
					r.then_actions[i].updated = act_j["updated"].get<bool>();
				}
			}
		}
	}

	if (r_j.contains("symmetry") && r_j["symmetry"].is_object()) {
		const auto& sym_j = r_j["symmetry"];
		r.symmetry.flip_x = sym_j.value("flip_x", false);
		r.symmetry.flip_y = sym_j.value("flip_y", false);
		r.symmetry.rotate = sym_j.value("rotate", false);
	} else {
		r.symmetry.flip_x = r_j.value("sym_x", false);
		r.symmetry.flip_y = r_j.value("sym_y", false);
		r.symmetry.rotate = r_j.value("sym_rot", false);
	}
	r.enabled = r_j.value("enabled", true);
	r.multi_apply = r_j.value("multi_apply", false);
	r.continue_to_next = r_j.value("continue_to_next", false);
	r.chance = std::clamp(r_j.value("chance", 100.0f), 0.000001f, 100.0f);

	int c_idx = r.get_center_idx();
	if (c_idx >= 0 && c_idx < static_cast<int>(r.when.size())) {
		r.when[c_idx] = {owner_id};
	}
	return r;
}

static nlohmann::ordered_json serialize_rule_to_json(const RuleDefinition& rule,
													 const std::unordered_map<MaterialID, std::string>& id_to_name,
													 const SetMetadata& meta) {
	nlohmann::ordered_json r;

	auto mat_ref_json = [&](MaterialID mid) -> nlohmann::ordered_json {
		auto it = id_to_name.find(mid);
		if (it != id_to_name.end() && !it->second.empty()) {
			return nlohmann::ordered_json(it->second);
		}
		return nlohmann::ordered_json(mid);
	};

	const bool is_default_3x3 = (rule.min_dx == -1 && rule.max_dx == 1 && rule.min_dy == -1 && rule.max_dy == 1);
	if (!is_default_3x3) {
		nlohmann::ordered_json b;
		b["left"] = -static_cast<int>(rule.min_dx);
		b["right"] = static_cast<int>(rule.max_dx);
		b["top"] = -static_cast<int>(rule.min_dy);
		b["bottom"] = static_cast<int>(rule.max_dy);
		r["bounds"] = b;
	}

	if (rule.has_dynamic_expansion()) {
		nlohmann::ordered_json ex;
		auto save_side = [&](const char* key, const DynamicSideExpansion& side) {
			if (!side.enabled)
				return;
			nlohmann::ordered_json sj;
			sj["formula"] = side.expr;
			if (side.max_dist != DEFAULT_DYNAMIC_MAX_DIST) {
				sj["max_distance"] = side.max_dist;
			}
			ex[key] = sj;
		};
		save_side("left", rule.dyn_left);
		save_side("right", rule.dyn_right);
		save_side("top", rule.dyn_top);
		save_side("bottom", rule.dyn_bottom);
		r["expand"] = ex;
	}

	const int vcols = rule.width();
	const int vrows = rule.height();
	const size_t active_attrs = std::min(meta.attributes.size(), MAX_ATTRIBUTES);

	nlohmann::ordered_json when_obj = nlohmann::ordered_json::object();
	nlohmann::ordered_json then_obj = nlohmann::ordered_json::object();

	for (int vrow = 0; vrow < vrows; ++vrow) {
		VirtualSlot ys = rule.get_row_slot(vrow);
		for (int vcol = 0; vcol < vcols; ++vcol) {
			VirtualSlot xs = rule.get_col_slot(vcol);
			int idx = rule.get_vcell_idx(vcol, vrow);
			if (idx < 0)
				continue;

			const bool is_center = (xs.mode == CoordMode::Fixed && xs.fixed_offset == 0 &&
									ys.mode == CoordMode::Fixed && ys.fixed_offset == 0);
			const std::string cell_key = format_json_cell_key(xs, ys);

			nlohmann::ordered_json w_exprs = nlohmann::ordered_json::object();
			if (idx < static_cast<int>(rule.when_actions.size())) {
				for (size_t a = 0; a < active_attrs; ++a) {
					if (!meta.attributes[a].name.empty() && !rule.when_actions[idx].attr_exprs[a].empty()) {
						w_exprs[meta.attributes[a].name] = rule.when_actions[idx].attr_exprs[a];
					}
				}
			}

			bool has_when_mats = (!is_center && idx < static_cast<int>(rule.when.size()) && !rule.when[idx].empty());
			if (has_when_mats || !w_exprs.empty()) {
				nlohmann::ordered_json wc = nlohmann::ordered_json::object();
				if (has_when_mats) {
					nlohmann::ordered_json mats_arr = nlohmann::ordered_json::array();
					for (MaterialID wid : rule.when[idx]) {
						mats_arr.emplace_back(mat_ref_json(wid));
					}
					wc["materials"] = mats_arr;
				}
				if (!w_exprs.empty()) {
					wc["expressions"] = w_exprs;
				}
				when_obj[cell_key] = wc;
			}

			MaterialID then_id = (idx < static_cast<int>(rule.then.size())) ? rule.then[idx] : MATERIAL_NONE;
			bool then_updated =
				(idx < static_cast<int>(rule.then_actions.size())) ? rule.then_actions[idx].updated : true;
			nlohmann::ordered_json t_exprs = nlohmann::ordered_json::object();
			if (idx < static_cast<int>(rule.then_actions.size())) {
				for (size_t a = 0; a < active_attrs; ++a) {
					if (!meta.attributes[a].name.empty() && !rule.then_actions[idx].attr_exprs[a].empty()) {
						t_exprs[meta.attributes[a].name] = rule.then_actions[idx].attr_exprs[a];
					}
				}
			}

			if (then_id != MATERIAL_NONE || !t_exprs.empty() || !then_updated) {
				nlohmann::ordered_json tc = nlohmann::ordered_json::object();
				if (then_id != MATERIAL_NONE) {
					tc["material"] = mat_ref_json(then_id);
				}
				if (!t_exprs.empty()) {
					tc["expressions"] = t_exprs;
				}
				if (!then_updated) {
					tc["updated"] = false;
				}
				then_obj[cell_key] = tc;
			}
		}
	}

	if (!when_obj.empty()) {
		r["when"] = when_obj;
	}
	if (!then_obj.empty()) {
		r["then"] = then_obj;
	}

	if (rule.symmetry.flip_x || rule.symmetry.flip_y || rule.symmetry.rotate) {
		nlohmann::ordered_json sym = nlohmann::ordered_json::object();
		if (rule.symmetry.flip_x)
			sym["flip_x"] = true;
		if (rule.symmetry.flip_y)
			sym["flip_y"] = true;
		if (rule.symmetry.rotate)
			sym["rotate"] = true;
		r["symmetry"] = sym;
	}

	if (rule.chance != 100.0f) {
		r["chance"] = json_clean_number(rule.chance);
	}
	if (rule.multi_apply) {
		r["multi_apply"] = true;
	}
	if (rule.continue_to_next) {
		r["continue_to_next"] = true;
	}
	if (!rule.enabled) {
		r["enabled"] = false;
	}

	return r;
}

static MaterialDefinition parse_material_from_json(const nlohmann::ordered_json& j, const std::string& default_name,
												   MaterialID resolved_id,
												   const std::unordered_map<std::string, MaterialID>& name_to_id,
												   const SetMetadata& meta) {
	MaterialDefinition mat;
	int fmt_ver = j.value("format_version", 1);
	MaterialID none_sentinel = (fmt_ver >= 2) ? MATERIAL_NONE : static_cast<MaterialID>(255);

	mat.name = j.value("name", default_name);
	mat.id = resolved_id;

	if (j.contains("inherits_from")) {
		mat.inherits_from = resolve_json_material_ref(j["inherits_from"], none_sentinel, name_to_id);
	} else {
		mat.inherits_from = MATERIAL_NONE;
	}

	if (j.contains("color") && j["color"].is_array() && j["color"].size() >= 3) {
		mat.color = {static_cast<uint8_t>(std::clamp(j["color"][0].get<int>(), 0, 255)),
					 static_cast<uint8_t>(std::clamp(j["color"][1].get<int>(), 0, 255)),
					 static_cast<uint8_t>(std::clamp(j["color"][2].get<int>(), 0, 255))};
	} else {
		mat.color = {64, 64, 64};
	}

	if (j.contains("default_attributes")) {
		const auto& da = j["default_attributes"];
		if (da.is_object()) {
			for (const auto& [attr_name, val] : da.items()) {
				if (!val.is_number())
					continue;
				int a_idx = find_attr_index_by_name(meta, attr_name);
				if (a_idx >= 0 && a_idx < static_cast<int>(MAX_ATTRIBUTES)) {
					mat.default_attributes[a_idx] = val.get<double>();
				}
			}
		} else if (da.is_array()) {
			for (size_t i = 0; i < std::min(da.size(), MAX_ATTRIBUTES); ++i) {
				mat.default_attributes[i] = da[i].get<double>();
			}
		}
	}

	if (j.contains("color_modifiers")) {
		const auto& cm = j["color_modifiers"];
		if (cm.is_object()) {
			for (const auto& [attr_name, stops_j] : cm.items()) {
				int a_idx = find_attr_index_by_name(meta, attr_name);
				if (a_idx < 0 || a_idx >= static_cast<int>(MAX_ATTRIBUTES) || !stops_j.is_array())
					continue;
				mat.attr_color_modifiers[a_idx].enabled = true;
				mat.attr_color_modifiers[a_idx].gradient.stops.clear();
				for (const auto& s_j : stops_j) {
					if (!s_j.is_object())
						continue;
					GradientStop s;
					s.pos = s_j.contains("position") ? s_j.value("position", 0.0f) : s_j.value("pos", 0.0f);
					if (s_j.contains("color") && s_j["color"].is_array()) {
						for (size_t c = 0; c < std::min(s_j["color"].size(), size_t(4)); ++c) {
							s.color[c] = std::clamp(s_j["color"][c].get<float>() / 255.0f, 0.0f, 1.0f);
						}
					}
					mat.attr_color_modifiers[a_idx].gradient.stops.emplace_back(s);
				}
				mat.attr_color_modifiers[a_idx].gradient.sort_stops();
			}
		} else if (cm.is_array()) {
			for (size_t i = 0; i < std::min(cm.size(), MAX_ATTRIBUTES); ++i) {
				const auto& c_j = cm[i];
				if (c_j.is_object()) {
					mat.attr_color_modifiers[i].enabled = c_j.value("enabled", false);
					if (c_j.contains("gradient") && c_j["gradient"].is_array()) {
						mat.attr_color_modifiers[i].gradient.stops.clear();
						for (const auto& s_j : c_j["gradient"]) {
							if (s_j.is_object()) {
								GradientStop s;
								s.pos = s_j.contains("position") ? s_j.value("position", 0.0f) : s_j.value("pos", 0.0f);
								if (s_j.contains("color") && s_j["color"].is_array()) {
									for (size_t c = 0; c < std::min(s_j["color"].size(), size_t(4)); ++c) {
										s.color[c] = s_j["color"][c].get<float>();
									}
								}
								mat.attr_color_modifiers[i].gradient.stops.emplace_back(s);
							}
						}
						mat.attr_color_modifiers[i].gradient.sort_stops();
					}
				}
			}
		}
	}

	if (j.contains("rules") && j["rules"].is_array()) {
		std::function<RuleEntry(const nlohmann::json&, int)> parse_entry = [&](const nlohmann::json& r_j,
																			   int depth) -> RuleEntry {
			if ((r_j.contains("group") || (r_j.contains("rules") && r_j["rules"].is_array())) &&
				depth < MAX_GROUP_NESTING_DEPTH) {
				RuleGroupDefinition grp;
				grp.name = r_j.value("group", std::string("Rule Group"));
				std::string ord_str = r_j.value("order", std::string("random"));
				grp.order = (ord_str == "sequential") ? RuleGroupOrder::Sequential : RuleGroupOrder::Random;
				std::string match_str = r_j.value("match", std::string("first"));
				grp.run_all = (match_str == "all");
				grp.continue_to_next = r_j.value("continue_to_next", false);
				grp.chance = std::clamp(r_j.value("chance", 100.0f), 0.000001f, 100.0f);
				grp.enabled = r_j.value("enabled", true);
				if (r_j.contains("rules") && r_j["rules"].is_array()) {
					for (const auto& sub_j : r_j["rules"]) {
						if (sub_j.is_object()) {
							grp.entries.emplace_back(parse_entry(sub_j, depth + 1));
						}
					}
				}
				return RuleEntry::make_group(std::move(grp));
			}
			return RuleEntry::make_rule(
				deserialize_rule_from_json(r_j, mat.id, fmt_ver, none_sentinel, name_to_id, meta));
		};

		for (const auto& r_j : j["rules"]) {
			if (!r_j.is_object())
				continue;
			if (r_j.contains("inherited")) {
				size_t parent_idx = r_j["inherited"].get<size_t>();
				mat.rule_order.emplace_back(true, parent_idx);
			} else if (r_j.contains("inherited_rule")) {
				size_t parent_idx = r_j["inherited_rule"].get<size_t>();
				mat.rule_order.emplace_back(true, parent_idx);
			} else {
				mat.rule_entries.emplace_back(parse_entry(r_j, 0));
				mat.rule_order.emplace_back(false, mat.rule_entries.size() - 1);
			}
		}
	}

	mat.last_synced_parent_rule_count = j.value("last_synced_parent_rule_count", (size_t)0);

	return mat;
}

static bool is_empty_material_default(const MaterialDefinition& m) {
	if (m.id != 0)
		return false;
	if (m.color[0] != 64 || m.color[1] != 64 || m.color[2] != 64)
		return false;
	if (!m.rule_entries.empty() || !m.rule_order.empty())
		return false;
	if (m.inherits_from != MATERIAL_NONE)
		return false;
	for (size_t a = 0; a < MAX_ATTRIBUTES; ++a) {
		if (m.default_attributes[a] != 0.0)
			return false;
		if (m.attr_color_modifiers[a].enabled)
			return false;
	}
	return true;
}

void MaterialManager::load_all_materials(std::string_view directory_path) {
	materials.clear();

	const auto& meta = SetManager::get_current_metadata();

	struct PendingMatFile {
		std::string stem;
		std::string name;
		MaterialID raw_id = MATERIAL_NONE;
		bool is_empty = false;
		nlohmann::ordered_json json;
	};
	std::vector<PendingMatFile> pending;

	if (fs::exists(directory_path.data()) && fs::is_directory(directory_path.data())) {
		for (const auto& entry : fs::directory_iterator(directory_path.data())) {
			if (entry.is_regular_file() && entry.path().extension().string() == ".mat") {
				std::ifstream file(entry.path());
				if (!file.is_open())
					continue;
				try {
					nlohmann::ordered_json j = nlohmann::ordered_json::parse(file);
					PendingMatFile pf;
					pf.stem = entry.path().stem().string();
					pf.name = j.value("name", pf.stem);
					int fmt_ver = j.value("format_version", 1);
					MaterialID raw_id = j.value("id", MATERIAL_NONE);
					if (fmt_ver < 2 && raw_id == 255) {
						raw_id = MATERIAL_NONE;
					}
					pf.raw_id = raw_id;
					pf.is_empty = (raw_id == 0 || pf.stem == "empty");
					if (pf.is_empty) {
						pf.name = "empty";
						pf.raw_id = 0;
					}
					pf.json = std::move(j);
					pending.emplace_back(std::move(pf));
				} catch (...) {}
			}
		}
	}

	std::sort(pending.begin(), pending.end(), [](const PendingMatFile& a, const PendingMatFile& b) {
		if (a.is_empty != b.is_empty)
			return a.is_empty;
		return std::tie(a.raw_id, a.name) < std::tie(b.raw_id, b.name);
	});

	std::bitset<65536> id_taken{};
	id_taken.set(0);
	std::unordered_map<std::string, MaterialID> name_to_id;
	name_to_id["empty"] = 0;

	for (auto& pf : pending) {
		if (pf.is_empty) {
			pf.raw_id = 0;
			continue;
		}
		if (pf.raw_id == 0 || pf.raw_id == MATERIAL_NONE || id_taken.test(pf.raw_id)) {
			MaterialID next_id = 1;
			while (next_id < MATERIAL_NONE && id_taken.test(next_id)) {
				++next_id;
			}
			pf.raw_id = next_id;
		}
		id_taken.set(pf.raw_id);
		name_to_id[pf.name] = pf.raw_id;
	}

	MaterialDefinition empty_mat = default_empty;
	empty_mat.id = 0;
	std::vector<MaterialDefinition> loaded_mats;

	for (const auto& pf : pending) {
		MaterialDefinition mat = parse_material_from_json(pf.json, pf.stem, pf.raw_id, name_to_id, meta);
		if (pf.is_empty) {
			mat.id = 0;
			mat.name = "empty";
			empty_mat = std::move(mat);
		} else {
			loaded_mats.emplace_back(std::move(mat));
		}
	}

	for_each_rule_in_material(empty_mat, [](RuleDefinition& r) {
		int c_idx = r.get_center_idx();
		if (c_idx >= 0 && c_idx < static_cast<int>(r.when.size())) {
			r.when[c_idx] = {0};
		}
	});
	materials.emplace_back(std::move(empty_mat));

	std::sort(loaded_mats.begin(), loaded_mats.end(),
			  [](const MaterialDefinition& a, const MaterialDefinition& b) { return a.id < b.id; });

	for (auto& mat : loaded_mats) {
		for_each_rule_in_material(mat, [&](RuleDefinition& r) {
			int c_idx = r.get_center_idx();
			if (c_idx >= 0 && c_idx < static_cast<int>(r.when.size())) {
				r.when[c_idx] = {mat.id};
			}
		});
		materials.emplace_back(std::move(mat));
	}

	rebuild_compiled_rules();
}

void MaterialManager::save_all_materials(std::string_view directory_path) {
	fs::create_directories(directory_path.data());

	for (const auto& entry : fs::directory_iterator(directory_path.data())) {
		if (entry.is_regular_file() && entry.path().extension().string() == ".mat") {
			std::string stem = entry.path().stem().string();
			bool found = false;
			for (const auto& m : materials) {
				if (m.name == stem) {
					if (is_empty_material_default(m)) {
						break;
					}
					found = true;
					break;
				}
			}
			if (!found) {
				fs::remove(entry.path());
			}
		}
	}

	const auto& meta = SetManager::get_current_metadata();
	const size_t active_attrs = std::min(meta.attributes.size(), MAX_ATTRIBUTES);

	std::unordered_map<MaterialID, std::string> id_to_name;
	id_to_name[0] = "empty";
	for (const auto& m : materials) {
		id_to_name[m.id] = m.name;
	}

	auto to_u8 = [](float v) -> int { return std::clamp(static_cast<int>(std::lround(v * 255.0f)), 0, 255); };

	for (const auto& mat : materials) {
		if (is_empty_material_default(mat)) {
			continue;
		}

		nlohmann::ordered_json j;
		j["name"] = mat.name;
		j["id"] = mat.id;
		j["color"] = mat.color;

		if (mat.inherits_from != MATERIAL_NONE) {
			auto pit = id_to_name.find(mat.inherits_from);
			if (pit != id_to_name.end() && !pit->second.empty()) {
				j["inherits_from"] = pit->second;
			} else {
				j["inherits_from"] = mat.inherits_from;
			}
			j["last_synced_parent_rule_count"] = mat.last_synced_parent_rule_count;
		}

		nlohmann::ordered_json def_attrs = nlohmann::ordered_json::object();
		for (size_t a = 0; a < active_attrs; ++a) {
			if (!meta.attributes[a].name.empty() && mat.default_attributes[a] != 0.0) {
				bool prefer_int = (meta.attributes[a].type == AttributeType::Int);
				def_attrs[meta.attributes[a].name] = json_clean_number(mat.default_attributes[a], prefer_int);
			}
		}
		if (!def_attrs.empty()) {
			j["default_attributes"] = def_attrs;
		}

		nlohmann::ordered_json color_mods = nlohmann::ordered_json::object();
		for (size_t a = 0; a < active_attrs; ++a) {
			if (meta.attributes[a].name.empty() || !mat.attr_color_modifiers[a].enabled)
				continue;
			nlohmann::ordered_json grad_arr = nlohmann::ordered_json::array();
			for (const auto& stop : mat.attr_color_modifiers[a].gradient.stops) {
				nlohmann::ordered_json stop_j;
				stop_j["position"] = json_clean_number(stop.pos);
				stop_j["color"] = {to_u8(stop.color[0]), to_u8(stop.color[1]), to_u8(stop.color[2]),
								   to_u8(stop.color[3])};
				grad_arr.emplace_back(stop_j);
			}
			color_mods[meta.attributes[a].name] = grad_arr;
		}
		if (!color_mods.empty()) {
			j["color_modifiers"] = color_mods;
		}

		std::function<nlohmann::ordered_json(const RuleEntry&)> serialize_entry =
			[&](const RuleEntry& entry) -> nlohmann::ordered_json {
			if (entry.is_group) {
				const auto& g = entry.group;
				nlohmann::ordered_json gj = nlohmann::ordered_json::object();
				gj["group"] = g.name.empty() ? std::string("Rule Group") : g.name;
				gj["order"] = (g.order == RuleGroupOrder::Sequential) ? "sequential" : "random";
				if (g.run_all) {
					gj["match"] = "all";
				}
				if (g.continue_to_next) {
					gj["continue_to_next"] = true;
				}
				if (g.chance != 100.0f) {
					gj["chance"] = json_clean_number(g.chance);
				}
				if (!g.enabled) {
					gj["enabled"] = false;
				}
				nlohmann::ordered_json sub_rules = nlohmann::ordered_json::array();
				for (const auto& sub_e : g.entries) {
					sub_rules.emplace_back(serialize_entry(sub_e));
				}
				gj["rules"] = sub_rules;
				return gj;
			}
			return serialize_rule_to_json(entry.rule, id_to_name, meta);
		};

		nlohmann::ordered_json rules_arr = nlohmann::ordered_json::array();
		for (const auto& reference : mat.rule_order) {
			if (reference.is_inherited) {
				nlohmann::ordered_json r = nlohmann::ordered_json::object();
				r["inherited"] = reference.index;
				rules_arr.emplace_back(r);
			} else if (reference.index < mat.rule_entries.size()) {
				rules_arr.emplace_back(serialize_entry(mat.rule_entries[reference.index]));
			}
		}
		if (!rules_arr.empty()) {
			j["rules"] = rules_arr;
		}

		std::string filename = std::string(directory_path) + "/" + mat.name + ".mat";
		std::ofstream file(filename);
		if (file.is_open()) {
			file << j.dump(4);
		}
	}
}

MaterialID MaterialManager::add_material(const MaterialDefinition& mat) {
	MaterialDefinition m = mat;
	MaterialID old_id = mat.id;
	m.id = get_unused_id();
	replace_self_references_in_material(m, old_id, m.id);
	for_each_rule_in_material(m, [&](RuleDefinition& r) {
		int c_idx = r.get_center_idx();
		if (c_idx >= 0 && c_idx < static_cast<int>(r.when.size())) {
			r.when[c_idx] = {m.id};
		}
	});
	materials.emplace_back(m);
	rebuild_compiled_rules();
	return m.id;
}

void MaterialManager::update_material_name(MaterialID id, std::string_view name) {
	uint16_t idx = material_by_id[id];
	if (idx < materials.size() && materials[idx].id == id) {
		materials[idx].name = name;
	}
}

void MaterialManager::update_material_rules(MaterialID id, const MaterialDefinition& mat) {
	uint16_t idx = material_by_id[id];
	if (idx < materials.size() && materials[idx].id == id) {
		materials[idx].rule_entries = mat.rule_entries;
		materials[idx].rule_order = mat.rule_order;
		materials[idx].last_synced_parent_rule_count = mat.last_synced_parent_rule_count;
		rebuild_compiled_rules();
	}
}

void MaterialManager::set_material_inheritance(MaterialID id, MaterialID parent_id) {
	uint16_t idx = material_by_id[id];
	if (idx >= materials.size() || materials[idx].id != id)
		return;

	if (parent_id != MATERIAL_NONE) {
		MaterialID curr = parent_id;
		while (curr != MATERIAL_NONE) {
			if (curr == id) {
				return;
			}
			const auto& p = get_material(curr);
			if (p.id != curr)
				break;
			curr = p.inherits_from;
		}
	}

	auto& mat = materials[idx];
	mat.inherits_from = parent_id;

	std::erase_if(mat.rule_order, [](const RuleReference& r) { return r.is_inherited; });
	mat.last_synced_parent_rule_count = 0;

	if (parent_id != MATERIAL_NONE) {
		const auto& parent = get_material(parent_id);
		if (parent.id == parent_id) {
			std::vector<RuleReference> new_order;
			new_order.reserve(parent.rule_entries.size() + mat.rule_order.size());
			for (size_t i = 0; i < parent.rule_entries.size(); ++i) {
				new_order.emplace_back(true, i);
			}
			for (const auto& reference : mat.rule_order) {
				if (!reference.is_inherited) {
					new_order.emplace_back(reference);
				}
			}
			mat.rule_order = new_order;
			mat.last_synced_parent_rule_count = parent.rule_entries.size();
		}
	}

	mat.sync_rule_order();
	rebuild_compiled_rules();
}

void MaterialManager::update_material_color(MaterialID id, const MaterialDefinition& mat) {
	uint16_t idx = material_by_id[id];
	if (idx >= materials.size() || materials[idx].id != id)
		return;
	materials[idx].color = mat.color;
	if (id < runtime_materials.size()) {
		runtime_materials[id].packed_color = pack_color(mat.color);
		runtime_materials[id].base_color = mat.color;
	}

	if (Vulkan::is_available()) {
		Vulkan::update_rules();
	}

	Grid::draw_material(id);
}

void MaterialManager::remove_material(MaterialID id) {
	uint16_t idx = material_by_id[id];
	if (idx >= materials.size() || materials[idx].id != id)
		return;

	size_t map_size = std::max<size_t>(256, static_cast<size_t>(max_material_id) + 1);
	if (id >= map_size)
		map_size = static_cast<size_t>(id) + 1;
	std::vector<MaterialID> old_to_new(map_size);
	for (size_t i = 0; i < map_size; ++i) {
		old_to_new[i] = static_cast<MaterialID>(i);
	}
	old_to_new[id] = 0;

	Grid::remap_materials(old_to_new);
	Grid::draw_material(0);

	materials.erase(materials.begin() + idx);

	for (auto& m : materials) {
		if (m.inherits_from == id) {
			m.inherits_from = MATERIAL_NONE;
			std::erase_if(m.rule_order, [](const RuleReference& r) { return r.is_inherited; });
			m.last_synced_parent_rule_count = 0;
		}
		for_each_rule_in_material(m, [&](RuleDefinition& r) {
			for (auto& when_cell : r.when) {
				std::erase(when_cell, id);
			}
			for (auto& then_cell : r.then) {
				if (then_cell == id) {
					then_cell = MATERIAL_NONE;
				}
			}
		});
	}

	rebuild_compiled_rules();
}

void MaterialManager::update_rule_offsets_for_width(uint32_t new_width) {
	const int gw = static_cast<int>(new_width);
	std::function<void(CompiledRuleGroup&)> update_grp = [&](CompiledRuleGroup& grp) {
		for (auto& child : grp.children) {
			if (child.is_group) {
				update_grp(child.group);
			} else {
				for (auto& var : child.rule.variants) {
					for (auto& cond : var.conditions) {
						cond.offset = cond.dy * gw + cond.dx;
					}
					for (auto& act : var.actions) {
						act.offset = act.dy * gw + act.dx;
					}
				}
			}
		}
	};
	for (auto& rm : runtime_materials) {
		for (auto& grp : rm.rule_groups) {
			update_grp(grp);
		}
	}
}

void MaterialManager::rebuild_compiled_rules() {
	material_by_id.fill(MATERIAL_NONE);
	max_material_id = 0;
	for (size_t i = 0; i < materials.size(); ++i) {
		MaterialID mid = materials[i].id;
		material_by_id[mid] = static_cast<uint16_t>(i);
		if (mid != MATERIAL_NONE && mid > max_material_id) {
			max_material_id = mid;
		}
	}

	for (size_t i = 0; i < materials.size(); ++i) {
		materials[i].sync_rule_order();
	}

	size_t rt_size = std::max<size_t>(256, static_cast<size_t>(max_material_id) + 1);
	runtime_materials.assign(rt_size, default_runtime_empty);

	Grid::RuleReachInfo reach_info{};
	const int gw = static_cast<int>(Grid::get_width());

	auto transform_pt = [](int dx, int dy, int mode) -> std::pair<int, int> {
		if (mode == 0)
			return {-dx, dy};
		if (mode == 1)
			return {dx, -dy};
		return {-dy, dx};
	};

	auto transform_slot = [](CoordMode xm, int dx, CoordMode ym, int dy,
							 int mode) -> std::tuple<CoordMode, int, CoordMode, int> {
		if (mode == 0)
			return {flip_coord_mode(xm), -dx, ym, dy};
		if (mode == 1)
			return {xm, dx, flip_coord_mode(ym), -dy};
		return {flip_coord_mode(ym), -dy, xm, dx};
	};

	auto transform_ops = [&transform_pt, &transform_slot](std::vector<ExprOp>& ops, int mode) {
		for (auto& op : ops) {
			if (op.type == ExprOpType::LoadCellAttr || op.type == ExprOpType::LoadRelCellAttr) {
				auto [ndx_op, ndy_op] = transform_pt(op.dx, op.dy, mode);
				op.dx = static_cast<int8_t>(ndx_op);
				op.dy = static_cast<int8_t>(ndy_op);
			} else if (op.type == ExprOpType::LoadDynCellAttr) {
				auto [nxm, ndx_op, nym, ndy_op] = transform_slot(op.x_mode, op.dx, op.y_mode, op.dy, mode);
				op.x_mode = nxm;
				op.dx = static_cast<int8_t>(ndx_op);
				op.y_mode = nym;
				op.dy = static_cast<int8_t>(ndy_op);
			}
		}
	};

	auto transform_variant = [gw, &transform_slot, &transform_ops](const CompiledRuleVariant& src, int mode) {
		CompiledRuleVariant dst;
		if (mode == 0) {
			dst.min_dx = static_cast<int8_t>(-static_cast<int>(src.max_dx));
			dst.max_dx = static_cast<int8_t>(-static_cast<int>(src.min_dx));
			dst.min_dy = src.min_dy;
			dst.max_dy = src.max_dy;
			dst.dyn_left = src.dyn_right;
			dst.dyn_right = src.dyn_left;
			dst.dyn_top = src.dyn_top;
			dst.dyn_bottom = src.dyn_bottom;
		} else if (mode == 1) {
			dst.min_dx = src.min_dx;
			dst.max_dx = src.max_dx;
			dst.min_dy = static_cast<int8_t>(-static_cast<int>(src.max_dy));
			dst.max_dy = static_cast<int8_t>(-static_cast<int>(src.min_dy));
			dst.dyn_left = src.dyn_left;
			dst.dyn_right = src.dyn_right;
			dst.dyn_top = src.dyn_bottom;
			dst.dyn_bottom = src.dyn_top;
		} else {
			dst.min_dx = static_cast<int8_t>(-static_cast<int>(src.max_dy));
			dst.max_dx = static_cast<int8_t>(-static_cast<int>(src.min_dy));
			dst.min_dy = src.min_dx;
			dst.max_dy = src.max_dx;
			dst.dyn_right = src.dyn_top;
			dst.dyn_bottom = src.dyn_right;
			dst.dyn_left = src.dyn_bottom;
			dst.dyn_top = src.dyn_left;
		}
		transform_ops(dst.dyn_left.expr_ops, mode);
		transform_ops(dst.dyn_right.expr_ops, mode);
		transform_ops(dst.dyn_top.expr_ops, mode);
		transform_ops(dst.dyn_bottom.expr_ops, mode);
		dst.has_attribute_logic = src.has_attribute_logic;
		dst.has_dynamic_expansion = src.has_dynamic_expansion;

		for (const auto& cond : src.conditions) {
			auto [nxm, ndx, nym, ndy] = transform_slot(cond.x_mode, cond.dx, cond.y_mode, cond.dy, mode);
			ConditionCheck dst_cond;
			dst_cond.x_mode = nxm;
			dst_cond.y_mode = nym;
			dst_cond.dx = static_cast<int8_t>(ndx);
			dst_cond.dy = static_cast<int8_t>(ndy);
			dst_cond.offset = (nxm == CoordMode::Fixed && nym == CoordMode::Fixed) ? (ndy * gw + ndx) : 0;
			dst_cond.allowed = cond.allowed;
			dst_cond.invert_high = cond.invert_high;
			dst_cond.high_allowed = cond.high_allowed;
			dst_cond.has_attr_cond = cond.has_attr_cond;
			for (size_t a = 0; a < MAX_ATTRIBUTES; ++a) {
				dst_cond.attr_conds[a] = cond.attr_conds[a];
				transform_ops(dst_cond.attr_conds[a].expr_ops, mode);
			}
			dst.conditions.emplace_back(std::move(dst_cond));
		}
		for (const auto& act : src.actions) {
			auto [nxm, ndx, nym, ndy] = transform_slot(act.x_mode, act.dx, act.y_mode, act.dy, mode);
			OutputAction dst_act;
			dst_act.x_mode = nxm;
			dst_act.y_mode = nym;
			dst_act.dx = static_cast<int8_t>(ndx);
			dst_act.dy = static_cast<int8_t>(ndy);
			dst_act.offset = (nxm == CoordMode::Fixed && nym == CoordMode::Fixed) ? (ndy * gw + ndx) : 0;
			dst_act.target_material = act.target_material;
			dst_act.updated = act.updated;
			for (size_t a = 0; a < MAX_ATTRIBUTES; ++a) {
				dst_act.attr_expr_ops[a] = act.attr_expr_ops[a];
				transform_ops(dst_act.attr_expr_ops[a], mode);
			}
			dst.actions.emplace_back(std::move(dst_act));
		}
		std::sort(dst.conditions.begin(), dst.conditions.end(), [](const ConditionCheck& a, const ConditionCheck& b) {
			return std::tie(a.y_mode, a.dy, a.x_mode, a.dx) < std::tie(b.y_mode, b.dy, b.x_mode, b.dx);
		});
		std::sort(dst.actions.begin(), dst.actions.end(), [](const OutputAction& a, const OutputAction& b) {
			return std::tie(a.y_mode, a.dy, a.x_mode, a.dx) < std::tie(b.y_mode, b.dy, b.x_mode, b.dx);
		});
		return dst;
	};

	auto are_variants_equal = [](const CompiledRuleVariant& a, const CompiledRuleVariant& b) {
		if (a.has_dynamic_expansion != b.has_dynamic_expansion || a.dyn_left != b.dyn_left ||
			a.dyn_right != b.dyn_right || a.dyn_top != b.dyn_top || a.dyn_bottom != b.dyn_bottom)
			return false;
		if (a.has_dynamic_expansion &&
			(a.min_dx != b.min_dx || a.max_dx != b.max_dx || a.min_dy != b.min_dy || a.max_dy != b.max_dy))
			return false;
		if (a.conditions.size() != b.conditions.size() || a.actions.size() != b.actions.size())
			return false;
		for (size_t i = 0; i < a.conditions.size(); ++i) {
			if (a.conditions[i].x_mode != b.conditions[i].x_mode || a.conditions[i].y_mode != b.conditions[i].y_mode ||
				a.conditions[i].dx != b.conditions[i].dx || a.conditions[i].dy != b.conditions[i].dy ||
				a.conditions[i].allowed != b.conditions[i].allowed ||
				a.conditions[i].invert_high != b.conditions[i].invert_high ||
				a.conditions[i].high_allowed != b.conditions[i].high_allowed ||
				a.conditions[i].attr_conds != b.conditions[i].attr_conds)
				return false;
		}
		for (size_t i = 0; i < a.actions.size(); ++i) {
			if (a.actions[i].x_mode != b.actions[i].x_mode || a.actions[i].y_mode != b.actions[i].y_mode ||
				a.actions[i].dx != b.actions[i].dx || a.actions[i].dy != b.actions[i].dy ||
				a.actions[i].target_material != b.actions[i].target_material ||
				a.actions[i].updated != b.actions[i].updated ||
				a.actions[i].attr_expr_ops != b.actions[i].attr_expr_ops)
				return false;
		}
		return true;
	};

	auto compile_dyn_side = [](const DynamicSideExpansion& side) -> CompiledDynamicSide {
		CompiledDynamicSide out;
		out.enabled = side.enabled;
		if (!side.enabled || side.expr.empty()) {
			out.max_dist = 0;
			return out;
		}
		if (ExpressionManager::parse_and_compile(side.expr, ATTR_TARGET_NONE, out.expr_ops, nullptr, 0, 0, false)) {
			auto [lo, hi] = ExpressionManager::estimate_bounds(out.expr_ops, ATTR_TARGET_NONE);
			int est_hi = static_cast<int>(std::ceil(std::max(0.0f, hi)));
			out.max_dist = std::clamp(est_hi, 0, side.max_dist);
			for (const auto& op : out.expr_ops) {
				if (op.type == ExprOpType::LoadRelCellAttr || op.type == ExprOpType::LoadDynCellAttr ||
					(op.type == ExprOpType::LoadCellAttr && (op.dx != 0 || op.dy != 0))) {
					out.is_non_local = true;
					break;
				}
			}
		} else {
			out.expr_ops.clear();
			out.max_dist = 0;
		}
		return out;
	};

	for (const auto& m : materials) {
		RuntimeMaterial rm;
		rm.id = m.id;
		rm.packed_color = pack_color(m.color);
		rm.base_color = m.color;
		rm.has_color_modifiers = false;
		rm.color_modifiers.clear();
		const auto& meta = SetManager::get_current_metadata();
		for (size_t a = 0; a < MAX_ATTRIBUTES; ++a) {
			if (m.attr_color_modifiers[a].enabled) {
				RuntimeColorMod rcm;
				rcm.attr_index = static_cast<uint8_t>(a);
				rcm.attr_min = (a < meta.attributes.size()) ? static_cast<float>(meta.attributes[a].min_val) : 0.0f;
				rcm.attr_max = (a < meta.attributes.size()) ? static_cast<float>(meta.attributes[a].max_val) : 1.0f;
				rcm.gradient = m.attr_color_modifiers[a].gradient;
				rcm.gradient.sort_stops();
				rm.color_modifiers.emplace_back(rcm);
				rm.has_color_modifiers = true;
			}
		}

		auto compile_single_rule = [&](const RuleDefinition& ur) -> CompiledRule {
			CompiledRule cur;
			cur.chance = ur.chance;
			cur.multi_apply = ur.multi_apply;
			cur.continue_to_next = ur.continue_to_next;

			CompiledRuleVariant base_rule;
			base_rule.min_dx = ur.min_dx;
			base_rule.max_dx = ur.max_dx;
			base_rule.min_dy = ur.min_dy;
			base_rule.max_dy = ur.max_dy;
			base_rule.dyn_left = compile_dyn_side(ur.dyn_left);
			base_rule.dyn_right = compile_dyn_side(ur.dyn_right);
			base_rule.dyn_top = compile_dyn_side(ur.dyn_top);
			base_rule.dyn_bottom = compile_dyn_side(ur.dyn_bottom);
			base_rule.has_dynamic_expansion = ur.has_dynamic_expansion();

			const int vcols = ur.width();
			const int vrows = ur.height();
			for (int vrow = 0; vrow < vrows; ++vrow) {
				VirtualSlot ys = ur.get_row_slot(vrow);
				for (int vcol = 0; vcol < vcols; ++vcol) {
					VirtualSlot xs = ur.get_col_slot(vcol);
					int idx = ur.get_vcell_idx(vcol, vrow);
					if (idx < 0 || idx >= static_cast<int>(ur.when.size()))
						continue;

					const int dx = xs.fixed_offset;
					const int dy = ys.fixed_offset;
					const bool is_dyn_cell = (xs.mode != CoordMode::Fixed || ys.mode != CoordMode::Fixed);
					const bool is_center = (!is_dyn_cell && dx == 0 && dy == 0);

					const auto& w_list = ur.when[idx];
					MaterialID then_val = (idx < static_cast<int>(ur.then.size())) ? ur.then[idx] : MATERIAL_NONE;
					const WhenCellAction& wa =
						(idx < static_cast<int>(ur.when_actions.size())) ? ur.when_actions[idx] : WhenCellAction{};
					const ThenCellAction& ta =
						(idx < static_cast<int>(ur.then_actions.size())) ? ur.then_actions[idx] : ThenCellAction{};

					bool has_when_cond = false;
					std::array<CompiledCondition, MAX_ATTRIBUTES> cell_conds = {};
					for (size_t a = 0; a < MAX_ATTRIBUTES; ++a) {
						if (!wa.attr_exprs[a].empty()) {
							CompareOp op = CompareOp::None;
							std::vector<ExprOp> ops;
							if (ExpressionManager::parse_comparison(wa.attr_exprs[a], static_cast<uint8_t>(a), op, ops, nullptr, dx,
													  dy, is_dyn_cell) &&
								op != CompareOp::None) {
								cell_conds[a].op = op;
								cell_conds[a].attr_index = static_cast<uint8_t>(a);
								cell_conds[a].expr_ops = std::move(ops);
								has_when_cond = true;
							}
						}
					}

					if (has_when_cond) {
						base_rule.has_attribute_logic = true;
					}
					bool has_attr_act = ta.has_any_expr();
					if (has_attr_act) {
						base_rule.has_attribute_logic = true;
					}

					if (is_center) {
						if (has_when_cond) {
							ConditionCheck cond;
							cond.offset = 0;
							cond.dx = 0;
							cond.dy = 0;
							cond.x_mode = CoordMode::Fixed;
							cond.y_mode = CoordMode::Fixed;
							if (m.id < 256) {
								cond.allowed.set(m.id);
							} else {
								cond.high_allowed.emplace_back(m.id);
							}
							cond.attr_conds = cell_conds;
							cond.has_attr_cond = true;
							base_rule.conditions.emplace_back(std::move(cond));
						}
						if (then_val != MATERIAL_NONE || has_attr_act || ta.updated) {
							OutputAction act;
							act.offset = 0;
							act.dx = 0;
							act.dy = 0;
							act.x_mode = CoordMode::Fixed;
							act.y_mode = CoordMode::Fixed;
							act.target_material = then_val;
							act.updated = ta.updated;
							for (size_t a = 0; a < MAX_ATTRIBUTES; ++a) {
								if (!ta.attr_exprs[a].empty()) {
									std::vector<ExprOp> ops;
									if (ExpressionManager::parse_and_compile(ta.attr_exprs[a], static_cast<uint8_t>(a), ops, nullptr,
															   0, 0, false)) {
										act.attr_expr_ops[a] = std::move(ops);
									}
								}
							}
							base_rule.actions.emplace_back(std::move(act));
						}
						continue;
					}

					if (!w_list.empty() || has_when_cond) {
						ConditionCheck cond;
						cond.offset = is_dyn_cell ? 0 : (dy * gw + dx);
						cond.dx = static_cast<int8_t>(dx);
						cond.dy = static_cast<int8_t>(dy);
						cond.x_mode = xs.mode;
						cond.y_mode = ys.mode;
						if (w_list.empty()) {
							cond.allowed.set();
							cond.invert_high = true;
						} else {
							cond.allowed.reset();
							cond.invert_high = false;
							for (MaterialID wid : w_list) {
								if (wid < 256) {
									cond.allowed.set(wid);
								} else if (wid != MATERIAL_NONE) {
									cond.high_allowed.emplace_back(wid);
								}
							}
							if (!cond.high_allowed.empty()) {
								std::sort(cond.high_allowed.begin(), cond.high_allowed.end());
								cond.high_allowed.erase(std::unique(cond.high_allowed.begin(), cond.high_allowed.end()),
														cond.high_allowed.end());
							}
						}
						cond.attr_conds = cell_conds;
						cond.has_attr_cond = has_when_cond;
						base_rule.conditions.emplace_back(std::move(cond));
					}

					if (then_val != MATERIAL_NONE || has_attr_act) {
						OutputAction act;
						act.offset = is_dyn_cell ? 0 : (dy * gw + dx);
						act.dx = static_cast<int8_t>(dx);
						act.dy = static_cast<int8_t>(dy);
						act.x_mode = xs.mode;
						act.y_mode = ys.mode;
						act.target_material = then_val;
						act.updated = ta.updated;
						for (size_t a = 0; a < MAX_ATTRIBUTES; ++a) {
							if (!ta.attr_exprs[a].empty()) {
								std::vector<ExprOp> ops;
								if (ExpressionManager::parse_and_compile(ta.attr_exprs[a], static_cast<uint8_t>(a), ops, nullptr, dx,
														   dy, is_dyn_cell)) {
									act.attr_expr_ops[a] = std::move(ops);
								}
							}
						}
						base_rule.actions.emplace_back(std::move(act));
					}
				}
			}

			std::sort(base_rule.conditions.begin(), base_rule.conditions.end(),
					  [](const ConditionCheck& a, const ConditionCheck& b) {
						  return std::tie(a.y_mode, a.dy, a.x_mode, a.dx) < std::tie(b.y_mode, b.dy, b.x_mode, b.dx);
					  });
			std::sort(base_rule.actions.begin(), base_rule.actions.end(),
					  [](const OutputAction& a, const OutputAction& b) {
						  return std::tie(a.y_mode, a.dy, a.x_mode, a.dx) < std::tie(b.y_mode, b.dy, b.x_mode, b.dx);
					  });

			cur.variants.emplace_back(base_rule);

			auto add_unique_variant = [&cur, &are_variants_equal](const CompiledRuleVariant& candidate) {
				for (const auto& existing : cur.variants) {
					if (are_variants_equal(existing, candidate)) {
						return;
					}
				}
				cur.variants.emplace_back(candidate);
			};

			if (ur.symmetry.rotate) {
				CompiledRuleVariant r_90 = transform_variant(base_rule, 2);
				add_unique_variant(r_90);

				CompiledRuleVariant r_180 = transform_variant(r_90, 2);
				add_unique_variant(r_180);

				CompiledRuleVariant r_270 = transform_variant(r_180, 2);
				add_unique_variant(r_270);
			}

			if (ur.symmetry.flip_x || ur.symmetry.flip_y) {
				std::vector<CompiledRuleVariant> current_variants = cur.variants;
				for (const auto& src : current_variants) {
					if (ur.symmetry.flip_x) {
						add_unique_variant(transform_variant(src, 0));
					}
					if (ur.symmetry.flip_y) {
						add_unique_variant(transform_variant(src, 1));
					}
					if (ur.symmetry.flip_x && ur.symmetry.flip_y) {
						add_unique_variant(transform_variant(transform_variant(src, 0), 1));
					}
				}
			}

			for (const auto& v : cur.variants) {
				int f_neg_x = std::max(0, -static_cast<int>(v.min_dx));
				int f_pos_x = std::max(0, static_cast<int>(v.max_dx));
				int f_neg_y = std::max(0, -static_cast<int>(v.min_dy));
				int f_pos_y = std::max(0, static_cast<int>(v.max_dy));
				reach_info.fixed_neg_x = std::max(reach_info.fixed_neg_x, f_neg_x);
				reach_info.fixed_pos_x = std::max(reach_info.fixed_pos_x, f_pos_x);
				reach_info.fixed_neg_y = std::max(reach_info.fixed_neg_y, f_neg_y);
				reach_info.fixed_pos_y = std::max(reach_info.fixed_pos_y, f_pos_y);

				int s_neg_x = f_neg_x + (v.dyn_left.enabled ? v.dyn_left.max_dist : 0);
				int s_pos_x = f_pos_x + (v.dyn_right.enabled ? v.dyn_right.max_dist : 0);
				int s_neg_y = f_neg_y + (v.dyn_top.enabled ? v.dyn_top.max_dist : 0);
				int s_pos_y = f_pos_y + (v.dyn_bottom.enabled ? v.dyn_bottom.max_dist : 0);
				reach_info.static_neg_x = std::max(reach_info.static_neg_x, s_neg_x);
				reach_info.static_pos_x = std::max(reach_info.static_pos_x, s_pos_x);
				reach_info.static_neg_y = std::max(reach_info.static_neg_y, s_neg_y);
				reach_info.static_pos_y = std::max(reach_info.static_pos_y, s_pos_y);

				if (v.has_dynamic_expansion) {
					reach_info.has_dynamic_rules = true;
					rm.has_dynamic_rules = true;
					if (v.dyn_left.is_non_local || v.dyn_right.is_non_local || v.dyn_top.is_non_local ||
						v.dyn_bottom.is_non_local) {
						reach_info.has_non_local_dyn = true;
					}
				}
			}

			return cur;
		};

		std::function<CompiledRuleGroup(const RuleGroupDefinition&, int)> compile_group =
			[&](const RuleGroupDefinition& ug, int depth) -> CompiledRuleGroup {
			CompiledRuleGroup grp;
			grp.chance = ug.chance;
			grp.run_all = ug.run_all;
			grp.continue_to_next = ug.continue_to_next;
			for (const auto& sub_e : ug.entries) {
				if (!sub_e.is_group) {
					if (!sub_e.rule.enabled) {
						continue;
					}
					grp.children.emplace_back(CompiledRuleChild::make_rule(compile_single_rule(sub_e.rule)));
				} else if (depth < MAX_GROUP_NESTING_DEPTH) {
					if (!sub_e.group.enabled) {
						continue;
					}
					CompiledRuleGroup sub_g = compile_group(sub_e.group, depth + 1);
					if (!sub_g.children.empty()) {
						grp.children.emplace_back(CompiledRuleChild::make_group(std::move(sub_g)));
					}
				}
			}
			grp.random_order = (ug.order == RuleGroupOrder::Random && grp.children.size() > 1);
			return grp;
		};

		for (size_t e_idx = 0; e_idx < m.rule_order.size(); ++e_idx) {
			RuleEntry eff = m.get_effective_entry(e_idx);
			if (!eff.is_group) {
				if (!eff.rule.enabled) {
					continue;
				}
				CompiledRuleGroup grp;
				grp.chance = 100.0f;
				grp.random_order = false;
				grp.run_all = false;
				grp.continue_to_next = eff.rule.continue_to_next;
				grp.children.emplace_back(CompiledRuleChild::make_rule(compile_single_rule(eff.rule)));
				rm.rule_groups.emplace_back(std::move(grp));
			} else {
				if (!eff.group.enabled) {
					continue;
				}
				CompiledRuleGroup grp = compile_group(eff.group, 0);
				if (!grp.children.empty()) {
					rm.rule_groups.emplace_back(std::move(grp));
				}
			}
		}

		runtime_materials[m.id] = std::move(rm);
	}

	Grid::set_rule_reach(reach_info);
	Grid::update_attr_layout();

	if (Vulkan::is_available()) {
		Vulkan::update_rules();
		if (Grid::get_processing_mode() == ProcessingMode::GPU) {
			Grid::refresh_gpu_display();
		}
	}
}

const MaterialDefinition& MaterialManager::get_material(MaterialID id) {
	uint16_t idx = material_by_id[id];
	if (idx < materials.size() && materials[idx].id == id) {
		return materials[idx];
	}
	return default_empty;
}

const RuntimeMaterial& MaterialManager::get_runtime_material(MaterialID id) {
	if (id < runtime_materials.size()) [[likely]] {
		return runtime_materials[id];
	}
	return default_runtime_empty;
}

size_t MaterialManager::get_material_count() { return materials.size(); }

MaterialID MaterialManager::get_max_material_id() { return max_material_id; }

std::vector<MaterialDefinition>& MaterialManager::get_materials() { return materials; }

void MaterialManager::on_attribute_removed(size_t removed_idx) {
	for (auto& mat : materials) {
		for (size_t i = removed_idx; i + 1 < mat.default_attributes.size(); ++i) {
			mat.default_attributes[i] = mat.default_attributes[i + 1];
			mat.attr_color_modifiers[i] = mat.attr_color_modifiers[i + 1];
		}
		mat.default_attributes.back() = 0.0;
		mat.attr_color_modifiers.back() = AttributeColorModifier{};

		for_each_rule_in_material(mat, [&](RuleDefinition& rule) {
			for (auto& wa : rule.when_actions) {
				for (size_t i = removed_idx; i + 1 < wa.attr_exprs.size(); ++i) {
					wa.attr_exprs[i] = std::move(wa.attr_exprs[i + 1]);
				}
				wa.attr_exprs.back().clear();
			}
			for (auto& ta : rule.then_actions) {
				for (size_t i = removed_idx; i + 1 < ta.attr_exprs.size(); ++i) {
					ta.attr_exprs[i] = std::move(ta.attr_exprs[i + 1]);
				}
				ta.attr_exprs.back().clear();
			}
		});
	}
	rebuild_compiled_rules();
}