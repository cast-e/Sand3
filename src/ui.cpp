#include "ui.hpp"

#include <fmt/format.h>
#include <imgui.h>
#include <imgui_impl_sdl3.h>
#include <imgui_impl_sdlrenderer3.h>
#include <imgui_internal.h>

#include <algorithm>
#include <cmath>
#include <string>
#include <vector>

#include "config_manager.hpp"
#include "gradient.hpp"
#include "grid.hpp"
#include "icon_manager.hpp"
#include "material_manager.hpp"
#include "resources/roboto_ttf.h"
#include "save_manager.hpp"
#include "set_manager.hpp"
#include "shortcut_manager.hpp"
#include "toast_manager.hpp"
#include "ui_advanced.hpp"
#include "ui_material_editor.hpp"
#include "ui_modals.hpp"
#include "ui_onboarding.hpp"
#include "ui_rule_editor.hpp"
#include "ui_save_manager.hpp"
#include "ui_set_manager.hpp"
#include "ui_shortcuts.hpp"
#include "ui_theme.hpp"
#include "ui_thumbnails.hpp"
#include "ui_tutorial.hpp"
#include "ui_widgets.hpp"
#include "ui_workshop.hpp"
#include "undo_manager.hpp"
#include "vulkan.hpp"
#include "window.hpp"
#include "workshop_cache.hpp"
#include "workshop_client.hpp"

void UI::apply_theme_style(ImGuiStyle& style, const UIConfig& cfg) { UITheme::apply_theme_style(style, cfg); }

float UI::get_spacing(float offset) { return UITheme::get_spacing(offset); }

float UI::get_button_height(float offset) { return UITheme::get_button_height(offset); }

const ImVec4* UI::get_default_colors() { return UITheme::get_default_colors(); }

void UI::reset_theme_colors() { UITheme::reset_theme_colors(); }

struct GridRect {
	int x, y, w, h;
};

struct ScreenRect {
	float x1, y1, x2, y2;
};

static ImVec2 screen_to_grid_pos(ImVec2 screen_pos) {
	SDL_FRect dst_rect = Window::get_dst_rect();
	float norm_x = (screen_pos.x - dst_rect.x) / dst_rect.w;
	float norm_y = (screen_pos.y - dst_rect.y) / dst_rect.h;
	return {norm_x * static_cast<float>(Grid::get_width()), norm_y * static_cast<float>(Grid::get_height())};
}

static std::pair<float, float> screen_to_grid(float sx, float sy) {
	ImVec2 g = screen_to_grid_pos(ImVec2(sx, sy));
	return {g.x, g.y};
}

static ScreenRect grid_to_screen_rect(int start_x, int start_y, int size) {
	SDL_FRect dst_rect = Window::get_dst_rect();
	float sx1 = dst_rect.x + (static_cast<float>(start_x) / static_cast<float>(Grid::get_width())) * dst_rect.w;
	float sy1 = dst_rect.y + (static_cast<float>(start_y) / static_cast<float>(Grid::get_height())) * dst_rect.h;
	float sx2 = dst_rect.x + (static_cast<float>(start_x + size) / static_cast<float>(Grid::get_width())) * dst_rect.w;
	float sy2 = dst_rect.y + (static_cast<float>(start_y + size) / static_cast<float>(Grid::get_height())) * dst_rect.h;
	return {sx1, sy1, sx2, sy2};
}

static ScreenRect grid_to_screen_rect_wh(int start_x, int start_y, int w, int h) {
	SDL_FRect dst_rect = Window::get_dst_rect();
	float sx1 = dst_rect.x + (static_cast<float>(start_x) / static_cast<float>(Grid::get_width())) * dst_rect.w;
	float sy1 = dst_rect.y + (static_cast<float>(start_y) / static_cast<float>(Grid::get_height())) * dst_rect.h;
	float sx2 = dst_rect.x + (static_cast<float>(start_x + w) / static_cast<float>(Grid::get_width())) * dst_rect.w;
	float sy2 = dst_rect.y + (static_cast<float>(start_y + h) / static_cast<float>(Grid::get_height())) * dst_rect.h;
	return {sx1, sy1, sx2, sy2};
}

static GridRect calculate_brush_bounds(ImVec2 grid_pos, int brush_size) {
	float half = static_cast<float>(brush_size) * 0.5f;
	int x_start = static_cast<int>(std::floor(grid_pos.x - half + 0.5f));
	int y_start = static_cast<int>(std::floor(grid_pos.y - half + 0.5f));
	return {x_start, y_start, brush_size, brush_size};
}

static ResizeHandle get_hovered_resize_handle(const ScreenRect& srect, ImVec2 mouse_pos) {
	ImVec2 handle_pts[8] = {ImVec2(srect.x1, srect.y1), ImVec2((srect.x1 + srect.x2) * 0.5f, srect.y1),
							ImVec2(srect.x2, srect.y1), ImVec2(srect.x2, (srect.y1 + srect.y2) * 0.5f),
							ImVec2(srect.x2, srect.y2), ImVec2((srect.x1 + srect.x2) * 0.5f, srect.y2),
							ImVec2(srect.x1, srect.y2), ImVec2(srect.x1, (srect.y1 + srect.y2) * 0.5f)};

	ResizeHandle handle_enums[8] = {ResizeHandle::TopLeft,	  ResizeHandle::Top,		 ResizeHandle::TopRight,
									ResizeHandle::Right,	  ResizeHandle::BottomRight, ResizeHandle::Bottom,
									ResizeHandle::BottomLeft, ResizeHandle::Left};

	const float hit_dist = 12.0f;
	float min_d = 1e9f;
	ResizeHandle closest = ResizeHandle::None;

	for (int i = 0; i < 8; ++i) {
		float d = std::hypot(mouse_pos.x - handle_pts[i].x, mouse_pos.y - handle_pts[i].y);
		if (d < min_d) {
			min_d = d;
			closest = handle_enums[i];
		}
	}

	if (min_d <= hit_dist) {
		return closest;
	}
	return ResizeHandle::None;
}

static ImGuiMouseCursor get_cursor_for_resize_handle(ResizeHandle h) {
	switch (h) {
		case ResizeHandle::TopLeft:
		case ResizeHandle::BottomRight:
			return ImGuiMouseCursor_ResizeNWSE;
		case ResizeHandle::TopRight:
		case ResizeHandle::BottomLeft:
			return ImGuiMouseCursor_ResizeNESW;
		case ResizeHandle::Top:
		case ResizeHandle::Bottom:
			return ImGuiMouseCursor_ResizeNS;
		case ResizeHandle::Left:
		case ResizeHandle::Right:
			return ImGuiMouseCursor_ResizeEW;
		default:
			return ImGuiMouseCursor_Arrow;
	}
}

struct LineSpan {
	int y;
	int x0;
	int x1;
};

static bool s_line_brush_active = false;
static ImVec2 s_line_brush_start_grid(0.0f, 0.0f);

static std::vector<LineSpan> compute_line_spans(ImVec2 start_grid, ImVec2 end_grid, int brush_size, BrushShape shape) {
	GridRect b_start = calculate_brush_bounds(start_grid, brush_size);
	GridRect b_end = calculate_brush_bounds(end_grid, brush_size);

	float cx_start = static_cast<float>(b_start.x) + static_cast<float>(brush_size) * 0.5f;
	float cy_start = static_cast<float>(b_start.y) + static_cast<float>(brush_size) * 0.5f;
	float cx_end = static_cast<float>(b_end.x) + static_cast<float>(brush_size) * 0.5f;
	float cy_end = static_cast<float>(b_end.y) + static_cast<float>(brush_size) * 0.5f;

	float dx = cx_end - cx_start;
	float dy = cy_end - cy_start;
	float dist = std::max(std::abs(dx), std::abs(dy));

	int min_y = std::min(b_start.y, b_end.y);
	int max_y = std::max(b_start.y + brush_size, b_end.y + brush_size);

	int total_rows = max_y - min_y;
	if (total_rows <= 0)
		return {};

	std::vector<int> row_min_x(total_rows, std::numeric_limits<int>::max());
	std::vector<int> row_max_x(total_rows, std::numeric_limits<int>::min());

	auto stamp = [&](const GridRect& b) {
		if (shape == BrushShape::Square || brush_size <= 1) {
			for (int y = b.y; y < b.y + brush_size; ++y) {
				int r_idx = y - min_y;
				if (r_idx >= 0 && r_idx < total_rows) {
					row_min_x[r_idx] = std::min(row_min_x[r_idx], b.x);
					row_max_x[r_idx] = std::max(row_max_x[r_idx], b.x + brush_size);
				}
			}
		} else {
			float cx = static_cast<float>(b.x) + static_cast<float>(brush_size) * 0.5f;
			float cy = static_cast<float>(b.y) + static_cast<float>(brush_size) * 0.5f;
			float r = static_cast<float>(brush_size) * 0.5f;
			float r_sq = r * r;

			for (int i = 0; i < brush_size; ++i) {
				int y = b.y + i;
				int r_idx = y - min_y;
				if (r_idx < 0 || r_idx >= total_rows)
					continue;

				float cdy = (static_cast<float>(y) + 0.5f) - cy;
				float dy_sq = cdy * cdy;
				if (dy_sq <= r_sq) {
					float dx_max = std::sqrt(r_sq - dy_sq);
					int x0 = static_cast<int>(std::ceil(cx - dx_max - 0.5f));
					int x1 = static_cast<int>(std::floor(cx + dx_max - 0.5f)) + 1;
					if (x0 < x1) {
						row_min_x[r_idx] = std::min(row_min_x[r_idx], x0);
						row_max_x[r_idx] = std::max(row_max_x[r_idx], x1);
					}
				}
			}
		}
	};

	if (dist < 0.001f) {
		stamp(b_start);
	} else {
		int steps = static_cast<int>(std::ceil(dist));
		int last_bx = std::numeric_limits<int>::min();
		int last_by = std::numeric_limits<int>::min();

		for (int i = 0; i <= steps; ++i) {
			float t = static_cast<float>(i) / static_cast<float>(steps);
			ImVec2 pos(cx_start + t * dx, cy_start + t * dy);
			GridRect b = calculate_brush_bounds(pos, brush_size);
			if (b.x != last_bx || b.y != last_by) {
				stamp(b);
				last_bx = b.x;
				last_by = b.y;
			}
		}
	}

	std::vector<LineSpan> spans;
	spans.reserve(total_rows);
	for (int i = 0; i < total_rows; ++i) {
		int y = min_y + i;
		if (row_min_x[i] < row_max_x[i]) {
			spans.push_back({y, row_min_x[i], row_max_x[i]});
		} else {
			spans.push_back({y, 1, 0});
		}
	}
	return spans;
}

static void render_pixel_spans(ImDrawList* draw_list, const std::vector<LineSpan>& spans, ImU32 fill_color,
							   ImU32 line_color, ImU32 inner_line_color) {
	SDL_FRect dst_rect = Window::get_dst_rect();

	for (const auto& span : spans) {
		if (span.x0 < span.x1) {
			ScreenRect r_srect = grid_to_screen_rect_wh(span.x0, span.y, span.x1 - span.x0, 1);
			draw_list->AddRectFilled(ImVec2(r_srect.x1, r_srect.y1), ImVec2(r_srect.x2, r_srect.y2), fill_color);
		}
	}

	struct GridSeg {
		int x1, y1, x2, y2;
	};
	std::vector<GridSeg> segs;
	segs.reserve(spans.size() * 4);

	for (size_t k = 0; k < spans.size(); ++k) {
		int y = spans[k].y;
		int x0 = spans[k].x0;
		int x1 = spans[k].x1;
		if (x0 >= x1)
			continue;

		segs.push_back({x0, y, x0, y + 1});
		segs.push_back({x1, y, x1, y + 1});

		int prev_x0 = (k > 0) ? spans[k - 1].x0 : 1;
		int prev_x1 = (k > 0) ? spans[k - 1].x1 : 0;
		if (prev_x0 >= prev_x1) {
			segs.push_back({x0, y, x1, y});
		} else {
			if (x0 < prev_x0)
				segs.push_back({x0, y, prev_x0, y});
			if (x1 > prev_x1)
				segs.push_back({prev_x1, y, x1, y});
		}

		int next_x0 = (k + 1 < spans.size()) ? spans[k + 1].x0 : 1;
		int next_x1 = (k + 1 < spans.size()) ? spans[k + 1].x1 : 0;
		if (next_x0 >= next_x1) {
			segs.push_back({x0, y + 1, x1, y + 1});
		} else {
			if (x0 < next_x0)
				segs.push_back({x0, y + 1, next_x0, y + 1});
			if (x1 > next_x1)
				segs.push_back({next_x1, y + 1, x1, y + 1});
		}
	}

	for (const auto& seg : segs) {
		float sx1 = dst_rect.x + (static_cast<float>(seg.x1) / static_cast<float>(Grid::get_width())) * dst_rect.w;
		float sy1 = dst_rect.y + (static_cast<float>(seg.y1) / static_cast<float>(Grid::get_height())) * dst_rect.h;
		float sx2 = dst_rect.x + (static_cast<float>(seg.x2) / static_cast<float>(Grid::get_width())) * dst_rect.w;
		float sy2 = dst_rect.y + (static_cast<float>(seg.y2) / static_cast<float>(Grid::get_height())) * dst_rect.h;

		draw_list->AddLine(ImVec2(sx1, sy1), ImVec2(sx2, sy2), line_color, 3.0f);
		draw_list->AddLine(ImVec2(sx1, sy1), ImVec2(sx2, sy2), inner_line_color, 1.5f);
	}
}

template <typename Func>
static void parallel_for_rows(int min_y, int max_y, Func&& func) {
	int count = max_y - min_y;
	if (count <= 0)
		return;

	unsigned int num_threads = std::thread::hardware_concurrency();
	if (num_threads == 0)
		num_threads = 4;

	if (count < 16 || num_threads <= 1) {
		for (int y = min_y; y < max_y; ++y) {
			func(y);
		}
		return;
	}

	num_threads = std::min<unsigned int>(num_threads, static_cast<unsigned int>(count));
	std::vector<std::thread> workers;
	workers.reserve(num_threads);

	int rows_per_thread = static_cast<int>(count / num_threads);
	int extra = static_cast<int>(count % num_threads);

	int start_y = min_y;
	for (unsigned int t = 0; t < num_threads; ++t) {
		int end_y = start_y + rows_per_thread + (t < static_cast<unsigned int>(extra) ? 1 : 0);
		workers.emplace_back([start_y, end_y, &func]() {
			for (int y = start_y; y < end_y; ++y) {
				func(y);
			}
		});
		start_y = end_y;
	}

	for (auto& worker : workers) {
		worker.join();
	}
}

static void paint_brush_at(int start_x, int start_y, int brush_size, MaterialID mat_id, BrushShape shape) {
	int min_x = std::clamp(start_x, 0, static_cast<int>(Grid::get_width()));
	int max_x = std::clamp(start_x + brush_size, 0, static_cast<int>(Grid::get_width()));
	int min_y = std::clamp(start_y, 0, static_cast<int>(Grid::get_height()));
	int max_y = std::clamp(start_y + brush_size, 0, static_cast<int>(Grid::get_height()));

	if (min_x >= max_x || min_y >= max_y)
		return;

	Grid::ensure_cpu_synced_from_gpu();

	if (shape == BrushShape::Square || brush_size <= 1) {
		parallel_for_rows(min_y, max_y, [min_x, max_x, mat_id](int y) {
			for (int x = min_x; x < max_x; ++x) {
				if (UI::brush_air_mask && mat_id != 0 &&
					Grid::get_cell(static_cast<uint32_t>(x), static_cast<uint32_t>(y)) != 0) {
					continue;
				}
				if (UI::brush_overwrite_attributes) {
					Grid::set_cell(static_cast<uint32_t>(x), static_cast<uint32_t>(y), mat_id);
				} else {
					Grid::set_cell_material_only(static_cast<uint32_t>(x), static_cast<uint32_t>(y), mat_id);
				}
			}
		});
	} else {
		float cx = static_cast<float>(start_x) + static_cast<float>(brush_size) * 0.5f;
		float cy = static_cast<float>(start_y) + static_cast<float>(brush_size) * 0.5f;
		float r = static_cast<float>(brush_size) * 0.5f;
		float r_sq = r * r;

		parallel_for_rows(min_y, max_y, [min_x, max_x, cx, cy, r_sq, mat_id](int y) {
			float dy = (static_cast<float>(y) + 0.5f) - cy;
			float dy_sq = dy * dy;
			if (dy_sq <= r_sq) {
				float dx_max = std::sqrt(r_sq - dy_sq);
				int rx_min = static_cast<int>(std::ceil(cx - dx_max - 0.5f));
				int rx_max = static_cast<int>(std::floor(cx + dx_max - 0.5f)) + 1;
				rx_min = std::clamp(rx_min, min_x, max_x);
				rx_max = std::clamp(rx_max, min_x, max_x);
				for (int x = rx_min; x < rx_max; ++x) {
					if (UI::brush_air_mask && mat_id != 0 &&
						Grid::get_cell(static_cast<uint32_t>(x), static_cast<uint32_t>(y)) != 0) {
						continue;
					}
					if (UI::brush_overwrite_attributes) {
						Grid::set_cell(static_cast<uint32_t>(x), static_cast<uint32_t>(y), mat_id);
					} else {
						Grid::set_cell_material_only(static_cast<uint32_t>(x), static_cast<uint32_t>(y), mat_id);
					}
				}
			}
		});
	}
}

static void paint_spans(const std::vector<LineSpan>& spans, MaterialID mat_id) {
	Grid::ensure_cpu_synced_from_gpu();
	for (const auto& span : spans) {
		if (span.x0 >= span.x1)
			continue;
		int y = span.y;
		if (y < 0 || y >= static_cast<int>(Grid::get_height()))
			continue;
		int x0 = std::clamp(span.x0, 0, static_cast<int>(Grid::get_width()));
		int x1 = std::clamp(span.x1, 0, static_cast<int>(Grid::get_width()));
		for (int x = x0; x < x1; ++x) {
			if (UI::brush_air_mask && mat_id != 0 &&
				Grid::get_cell(static_cast<uint32_t>(x), static_cast<uint32_t>(y)) != 0) {
				continue;
			}
			if (UI::brush_overwrite_attributes) {
				Grid::set_cell(static_cast<uint32_t>(x), static_cast<uint32_t>(y), mat_id);
			} else {
				Grid::set_cell_material_only(static_cast<uint32_t>(x), static_cast<uint32_t>(y), mat_id);
			}
		}
	}
}

static void paint_line(ImVec2 start_grid, ImVec2 end_grid, int brush_size, MaterialID mat_id, BrushShape shape) {
	std::vector<LineSpan> spans = compute_line_spans(start_grid, end_grid, brush_size, shape);
	paint_spans(spans, mat_id);
}

static uint32_t s_attr_stroke_id = 0;
static std::vector<uint32_t> s_attr_cell_stroke;

static void paint_attribute_brush_at(int start_x, int start_y, int brush_size, uint8_t attr_idx, float val,
									 bool set_exact, BrushShape shape) {
	int min_x = std::clamp(start_x, 0, static_cast<int>(Grid::get_width()));
	int max_x = std::clamp(start_x + brush_size, 0, static_cast<int>(Grid::get_width()));
	int min_y = std::clamp(start_y, 0, static_cast<int>(Grid::get_height()));
	int max_y = std::clamp(start_y + brush_size, 0, static_cast<int>(Grid::get_height()));

	if (min_x >= max_x || min_y >= max_y)
		return;

	Grid::ensure_cpu_synced_from_gpu();

	uint32_t grid_sz = Grid::get_size();
	if (s_attr_cell_stroke.size() != grid_sz) {
		s_attr_cell_stroke.assign(grid_sz, 0);
	}
	uint32_t w = Grid::get_width();

	if (shape == BrushShape::Square || brush_size <= 1) {
		parallel_for_rows(min_y, max_y, [min_x, max_x, w, attr_idx, val, set_exact](int y) {
			for (int x = min_x; x < max_x; ++x) {
				uint32_t idx = static_cast<uint32_t>(y) * w + static_cast<uint32_t>(x);
				if (!UI::attr_brush_continuous && s_attr_stroke_id != 0 &&
					s_attr_cell_stroke[idx] == s_attr_stroke_id) {
					continue;
				}
				if (s_attr_stroke_id != 0) {
					s_attr_cell_stroke[idx] = s_attr_stroke_id;
				}
				Grid::adjust_cell_attr(static_cast<uint32_t>(x), static_cast<uint32_t>(y), attr_idx, val, set_exact);
			}
		});
	} else {
		float cx = static_cast<float>(start_x) + static_cast<float>(brush_size) * 0.5f;
		float cy = static_cast<float>(start_y) + static_cast<float>(brush_size) * 0.5f;
		float r = static_cast<float>(brush_size) * 0.5f;
		float r_sq = r * r;

		parallel_for_rows(min_y, max_y, [min_x, max_x, cx, cy, r_sq, w, attr_idx, val, set_exact](int y) {
			float dy = (static_cast<float>(y) + 0.5f) - cy;
			float dy_sq = dy * dy;
			if (dy_sq <= r_sq) {
				float dx_max = std::sqrt(r_sq - dy_sq);
				int rx_min = static_cast<int>(std::ceil(cx - dx_max - 0.5f));
				int rx_max = static_cast<int>(std::floor(cx + dx_max - 0.5f)) + 1;
				rx_min = std::clamp(rx_min, min_x, max_x);
				rx_max = std::clamp(rx_max, min_x, max_x);
				for (int x = rx_min; x < rx_max; ++x) {
					uint32_t idx = static_cast<uint32_t>(y) * w + static_cast<uint32_t>(x);
					if (!UI::attr_brush_continuous && s_attr_stroke_id != 0 &&
						s_attr_cell_stroke[idx] == s_attr_stroke_id) {
						continue;
					}
					if (s_attr_stroke_id != 0) {
						s_attr_cell_stroke[idx] = s_attr_stroke_id;
					}
					Grid::adjust_cell_attr(static_cast<uint32_t>(x), static_cast<uint32_t>(y), attr_idx, val,
										   set_exact);
				}
			}
		});
	}
}

static void paint_attribute_spans(const std::vector<LineSpan>& spans, uint8_t attr_idx, float val, bool set_exact) {
	Grid::ensure_cpu_synced_from_gpu();
	uint32_t grid_sz = Grid::get_size();
	if (s_attr_cell_stroke.size() != grid_sz) {
		s_attr_cell_stroke.assign(grid_sz, 0);
	}
	uint32_t w = Grid::get_width();

	for (const auto& span : spans) {
		if (span.x0 >= span.x1)
			continue;
		int y = span.y;
		if (y < 0 || y >= static_cast<int>(Grid::get_height()))
			continue;
		int x0 = std::clamp(span.x0, 0, static_cast<int>(w));
		int x1 = std::clamp(span.x1, 0, static_cast<int>(w));
		for (int x = x0; x < x1; ++x) {
			uint32_t idx = static_cast<uint32_t>(y) * w + static_cast<uint32_t>(x);
			if (!UI::attr_brush_continuous && s_attr_stroke_id != 0 && s_attr_cell_stroke[idx] == s_attr_stroke_id) {
				continue;
			}
			if (s_attr_stroke_id != 0) {
				s_attr_cell_stroke[idx] = s_attr_stroke_id;
			}
			Grid::adjust_cell_attr(static_cast<uint32_t>(x), static_cast<uint32_t>(y), attr_idx, val, set_exact);
		}
	}
}

static void paint_attribute_line(ImVec2 start_grid, ImVec2 end_grid, int brush_size, uint8_t attr_idx, float val,
								 bool set_exact, BrushShape shape) {
	std::vector<LineSpan> spans = compute_line_spans(start_grid, end_grid, brush_size, shape);
	paint_attribute_spans(spans, attr_idx, val, set_exact);
}

static std::vector<LineSpan> compute_continuous_stroke_spans(ImVec2& prev_grid, ImVec2 target_grid, int brush_size,
															 BrushShape shape) {
	float dx = target_grid.x - prev_grid.x;
	float dy = target_grid.y - prev_grid.y;
	float dist = std::max(std::abs(dx), std::abs(dy));
	if (dist < 1.0f) {
		return {};
	}

	int num_steps = static_cast<int>(std::floor(dist));
	float ux = dx / dist;
	float uy = dy / dist;

	GridRect b_first = calculate_brush_bounds(prev_grid, brush_size);
	ImVec2 final_pos(prev_grid.x + static_cast<float>(num_steps) * ux,
					 prev_grid.y + static_cast<float>(num_steps) * uy);
	GridRect b_last = calculate_brush_bounds(final_pos, brush_size);

	int min_y = std::min(b_first.y, b_last.y) - 1;
	int max_y = std::max(b_first.y + brush_size, b_last.y + brush_size) + 1;
	int total_rows = max_y - min_y;
	if (total_rows <= 0) {
		prev_grid = final_pos;
		return {};
	}

	std::vector<int> row_min_x(total_rows, std::numeric_limits<int>::max());
	std::vector<int> row_max_x(total_rows, std::numeric_limits<int>::min());

	auto stamp = [&](const GridRect& b) {
		if (shape == BrushShape::Square || brush_size <= 1) {
			for (int y = b.y; y < b.y + brush_size; ++y) {
				int r_idx = y - min_y;
				if (r_idx >= 0 && r_idx < total_rows) {
					row_min_x[r_idx] = std::min(row_min_x[r_idx], b.x);
					row_max_x[r_idx] = std::max(row_max_x[r_idx], b.x + brush_size);
				}
			}
		} else {
			float cx = static_cast<float>(b.x) + static_cast<float>(brush_size) * 0.5f;
			float cy = static_cast<float>(b.y) + static_cast<float>(brush_size) * 0.5f;
			float r = static_cast<float>(brush_size) * 0.5f;
			float r_sq = r * r;

			for (int i = 0; i < brush_size; ++i) {
				int y = b.y + i;
				int r_idx = y - min_y;
				if (r_idx < 0 || r_idx >= total_rows)
					continue;

				float cdy = (static_cast<float>(y) + 0.5f) - cy;
				float dy_sq = cdy * cdy;
				if (dy_sq <= r_sq) {
					float dx_max = std::sqrt(r_sq - dy_sq);
					int x0 = static_cast<int>(std::ceil(cx - dx_max - 0.5f));
					int x1 = static_cast<int>(std::floor(cx + dx_max - 0.5f)) + 1;
					if (x0 < x1) {
						row_min_x[r_idx] = std::min(row_min_x[r_idx], x0);
						row_max_x[r_idx] = std::max(row_max_x[r_idx], x1);
					}
				}
			}
		}
	};

	int last_bx = std::numeric_limits<int>::min();
	int last_by = std::numeric_limits<int>::min();
	for (int s = 0; s <= num_steps; ++s) {
		ImVec2 pos(prev_grid.x + static_cast<float>(s) * ux, prev_grid.y + static_cast<float>(s) * uy);
		GridRect b = calculate_brush_bounds(pos, brush_size);
		if (b.x != last_bx || b.y != last_by) {
			stamp(b);
			last_bx = b.x;
			last_by = b.y;
		}
	}

	prev_grid = final_pos;

	std::vector<LineSpan> spans;
	spans.reserve(total_rows);
	for (int i = 0; i < total_rows; ++i) {
		if (row_min_x[i] < row_max_x[i]) {
			spans.push_back({min_y + i, row_min_x[i], row_max_x[i]});
		}
	}
	return spans;
}

void UI::flood_fill(uint32_t start_x, uint32_t start_y, MaterialID fill_mat) {
	uint32_t width = Grid::get_width();
	uint32_t height = Grid::get_height();
	if (start_x >= width || start_y >= height)
		return;
	MaterialID target_mat = Grid::get_cell(start_x, start_y);
	if (target_mat == fill_mat && !UI::brush_overwrite_attributes)
		return;

	static std::vector<uint32_t> s_visited;
	static uint32_t s_fill_gen = 0;

	if (s_visited.size() != static_cast<size_t>(width) * height) {
		s_visited.assign(static_cast<size_t>(width) * height, 0);
		s_fill_gen = 0;
	}
	s_fill_gen++;
	if (s_fill_gen == 0) {
		s_visited.assign(static_cast<size_t>(width) * height, 0);
		s_fill_gen = 1;
	}

	uint32_t start_idx = start_y * width + start_x;
	s_visited[start_idx] = s_fill_gen;

	std::vector<std::pair<uint32_t, uint32_t>> queue;
	queue.reserve(4096);
	queue.push_back({start_x, start_y});

	if (UI::brush_overwrite_attributes) {
		Grid::set_cell(start_x, start_y, fill_mat);
	} else {
		Grid::set_cell_material_only(start_x, start_y, fill_mat);
	}

	size_t head = 0;
	while (head < queue.size()) {
		auto [x, y] = queue[head++];

		const int dx[4] = {-1, 1, 0, 0};
		const int dy[4] = {0, 0, -1, 1};

		for (int i = 0; i < 4; ++i) {
			int nx = static_cast<int>(x) + dx[i];
			int ny = static_cast<int>(y) + dy[i];

			if (nx >= 0 && nx < static_cast<int>(width) && ny >= 0 && ny < static_cast<int>(height)) {
				uint32_t unx = static_cast<uint32_t>(nx);
				uint32_t uny = static_cast<uint32_t>(ny);
				uint32_t nidx = uny * width + unx;

				if (s_visited[nidx] != s_fill_gen && Grid::get_cell(unx, uny) == target_mat) {
					s_visited[nidx] = s_fill_gen;
					if (UI::brush_overwrite_attributes) {
						Grid::set_cell(unx, uny, fill_mat);
					} else {
						Grid::set_cell_material_only(unx, uny, fill_mat);
					}
					queue.push_back({unx, uny});
				}
			}
		}
	}
}

void UI::flood_fill_attribute(uint32_t start_x, uint32_t start_y, uint8_t attr_idx, float val, bool set_exact) {
	uint32_t width = Grid::get_width();
	uint32_t height = Grid::get_height();
	if (start_x >= width || start_y >= height)
		return;
	MaterialID target_mat = Grid::get_cell(start_x, start_y);

	static std::vector<uint32_t> s_visited_attr;
	static uint32_t s_fill_attr_gen = 0;

	if (s_visited_attr.size() != static_cast<size_t>(width) * height) {
		s_visited_attr.assign(static_cast<size_t>(width) * height, 0);
		s_fill_attr_gen = 0;
	}
	s_fill_attr_gen++;
	if (s_fill_attr_gen == 0) {
		s_visited_attr.assign(static_cast<size_t>(width) * height, 0);
		s_fill_attr_gen = 1;
	}

	uint32_t start_idx = start_y * width + start_x;
	s_visited_attr[start_idx] = s_fill_attr_gen;

	std::vector<std::pair<uint32_t, uint32_t>> queue;
	queue.reserve(4096);
	queue.push_back({start_x, start_y});

	Grid::adjust_cell_attr(start_x, start_y, attr_idx, val, set_exact);

	size_t head = 0;
	while (head < queue.size()) {
		auto [x, y] = queue[head++];

		const int dx[4] = {-1, 1, 0, 0};
		const int dy[4] = {0, 0, -1, 1};

		for (int i = 0; i < 4; ++i) {
			int nx = static_cast<int>(x) + dx[i];
			int ny = static_cast<int>(y) + dy[i];

			if (nx >= 0 && nx < static_cast<int>(width) && ny >= 0 && ny < static_cast<int>(height)) {
				uint32_t unx = static_cast<uint32_t>(nx);
				uint32_t uny = static_cast<uint32_t>(ny);
				uint32_t nidx = uny * width + unx;

				if (s_visited_attr[nidx] != s_fill_attr_gen && Grid::get_cell(unx, uny) == target_mat) {
					s_visited_attr[nidx] = s_fill_attr_gen;
					Grid::adjust_cell_attr(unx, uny, attr_idx, val, set_exact);
					queue.push_back({unx, uny});
				}
			}
		}
	}
}
void UI::trigger_exit() { UIModals::open_exit(); }

char UI::save_file_name_buf[128] = "";
char UI::save_as_buf[64] = "";
char UI::new_set_name_buf[64] = "";

int UI::selected_save_id = -1;
int UI::selected_stamp_id = -1;
MaterialID UI::selected_id = 0;
int UI::mouse_size = 5;
BrushShape UI::brush_shape = BrushShape::Square;

enum class ExpandSide { Top, Bottom, Left, Right };
static int s_pending_expand_rule_idx = -1;
static MaterialID s_pending_expand_mat_id = 0;
static ExpandSide s_pending_expand_side = ExpandSide::Top;

bool UI::duplicate_set_checkbox = false;
bool UI::exit_save_as_new_set = false;

bool UI::update = false;
bool UI::step_frame = false;
bool UI::stepping_sequence_active = false;

bool UI::unsaved_changes = false;
std::string UI::pending_set_switch;
std::string UI::pending_save_load;
bool UI::ui_compact = false;

float UI::zoom = 1.0f;
float UI::pan_x = 0.0f;
float UI::pan_y = 0.0f;
float UI::target_zoom = 1.0f;
float UI::target_pan_x = 0.0f;
float UI::target_pan_y = 0.0f;

ToolMode UI::current_tool = ToolMode::Brush;
int UI::attr_tool_target_index = 0;
int UI::attr_tool_mode = 0;
float UI::attr_tool_value = 10.0f;
bool UI::brush_overwrite_attributes = true;
bool UI::brush_air_mask = false;
bool UI::attr_brush_continuous = false;
SelectionState UI::selection_state = SelectionState::None;
ResizeHandle UI::active_resize_handle = ResizeHandle::None;
SelectionBox UI::selection_box = {};
ClipboardData UI::clipboard = {};
std::vector<Cell> UI::floating_cells = {};
std::vector<Cell> UI::move_initial_cells = {};
int UI::floating_width = 0;
int UI::floating_height = 0;
int UI::move_initial_width = 0;
int UI::move_initial_height = 0;
int UI::move_origin_x = 0;
int UI::move_origin_y = 0;
int UI::move_grab_offset_x = 0;
int UI::move_grab_offset_y = 0;
int UI::current_floating_x = 0;
int UI::current_floating_y = 0;
bool UI::transparent_mode = false;

static int s_forced_sidebar_tab = -1;
static int s_active_sidebar_tab = 0;
static ImVec2 s_header_min(0, 0);
static ImVec2 s_header_max(0, 0);
static ImVec2 s_toolbar_min(0, 0);
static ImVec2 s_toolbar_max(0, 0);
static ImVec2 s_canvas_min(0, 0);
static ImVec2 s_canvas_max(0, 0);
static ImVec2 s_sidebar_min(0, 0);
static ImVec2 s_sidebar_max(0, 0);
static ImVec2 s_mat_list_min(0, 0);
static ImVec2 s_mat_list_max(0, 0);

void UI::set_sidebar_tab(int tab_idx) {
	s_forced_sidebar_tab = tab_idx;
	s_active_sidebar_tab = tab_idx;
	if (tab_idx == 4) {
		extern bool s_force_workshop_tab_selected;
		s_force_workshop_tab_selected = true;
	}
}

int UI::get_sidebar_tab() { return s_active_sidebar_tab; }

ImVec2 UI::get_header_min() { return s_header_min; }
ImVec2 UI::get_header_max() { return s_header_max; }
ImVec2 UI::get_toolbar_min() { return s_toolbar_min; }
ImVec2 UI::get_toolbar_max() { return s_toolbar_max; }
ImVec2 UI::get_canvas_min() { return s_canvas_min; }
ImVec2 UI::get_canvas_max() { return s_canvas_max; }
ImVec2 UI::get_sidebar_min() { return s_sidebar_min; }
ImVec2 UI::get_sidebar_max() { return s_sidebar_max; }
ImVec2 UI::get_material_list_min() { return s_mat_list_min; }
ImVec2 UI::get_material_list_max() { return s_mat_list_max; }
void UI::set_material_list_bounds(ImVec2 min, ImVec2 max) {
	s_mat_list_min = min;
	s_mat_list_max = max;
}

bool UI::has_attributes = false;

void UI::update_attribute_status() {
	has_attributes = SetManager::has_attributes();
	const auto& attrs = SetManager::get_current_metadata().attributes;
	if (attrs.empty()) {
		attr_tool_target_index = 0;
	} else if (attr_tool_target_index >= static_cast<int>(attrs.size())) {
		attr_tool_target_index = 0;
	}
}

void UI::init() {
	update_attribute_status();
	IMGUI_CHECKVERSION();
	ImGui::CreateContext();
	ImGuiIO& io = ImGui::GetIO();
	io.IniFilename = nullptr;
	io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
	io.ConfigInputTrickleEventQueue = false;
	io.ConfigWindowsMoveFromTitleBarOnly = true;

	const auto& cfg = ConfigManager::get_config();
	float font_sz = std::clamp(cfg.ui.font_size, 10.0f, 48.0f);
	ImFontConfig font_cfg;
	font_cfg.FontDataOwnedByAtlas = false;
	io.Fonts->AddFontFromMemoryTTF(const_cast<uint8_t*>(roboto_ttf), static_cast<int>(roboto_ttf_len), font_sz,
								   &font_cfg);

	UITheme::init_style();

	ImGui_ImplSDL3_InitForSDLRenderer(Window::get_window(), Window::get_renderer());
	ImGui_ImplSDLRenderer3_Init(Window::get_renderer());

	UndoManager::init();
	IconManager::init();
	UITutorial::init();
	UIOnboarding::init();
	WorkshopCache::init();
	WorkshopClient::init();

	if (!cfg.workshop.token.empty()) {
		WorkshopClient::set_auth_token(cfg.workshop.token);
		WorkshopClient::check_auth([](bool ok, const std::string& username) {
			if (!ok) {
				ConfigManager::get_config().workshop.token = "";
				ConfigManager::get_config().workshop.username = "";
				ConfigManager::save();
			} else {
				ConfigManager::get_config().workshop.username = username;
				ConfigManager::save();
			}
		});
	}
}

void UI::shutdown() {
	if (ImGui::GetCurrentContext()) {
		ImGui_ImplSDLRenderer3_Shutdown();
		ImGui_ImplSDL3_Shutdown();
		ImGui::DestroyContext();
	}
}

void UI::render() {
	WorkshopClient::update();
	ImGui_ImplSDLRenderer3_NewFrame();
	ImGui_ImplSDL3_NewFrame();
	ImGui::NewFrame();

	if (Window::is_busy()) {
		ImGui::SetMouseCursor(ImGuiMouseCursor_Wait);
		Window::set_cursor_wait(true);
	} else {
		Window::set_cursor_wait(false);
	}

	ImGuiIO& io = ImGui::GetIO();
	auto& cfg = ConfigManager::get_config();

	if (ui_compact) {
		ImGui::SetNextWindowPos(ImVec2(static_cast<float>(cfg.ui.compact_x), static_cast<float>(cfg.ui.compact_y)),
								ImGuiCond_Once);
		ImGui::SetNextWindowSize(
			ImVec2(static_cast<float>(cfg.ui.compact_width), static_cast<float>(cfg.ui.compact_height)),
			ImGuiCond_Once);
		if (ImGui::Begin("Sand3 - Simulation Controls")) {
			ImVec2 pos = ImGui::GetWindowPos();
			ImVec2 sz = ImGui::GetWindowSize();
			cfg.ui.compact_x = static_cast<int>(pos.x);
			cfg.ui.compact_y = static_cast<int>(pos.y);
			cfg.ui.compact_width = static_cast<int>(sz.x);
			cfg.ui.compact_height = static_cast<int>(sz.y);
			render_sim_content();
		}
		ImGui::End();
	} else {
		float screen_w = io.DisplaySize.x > 0.0f ? io.DisplaySize.x : static_cast<float>(Window::get_size().first);
		float screen_h = io.DisplaySize.y > 0.0f ? io.DisplaySize.y : static_cast<float>(Window::get_size().second);
		float sidebar_y = (cfg.ui.sidebar_y <= 2) ? 0.0f : static_cast<float>(cfg.ui.sidebar_y);
		float sidebar_x = (cfg.ui.sidebar_x <= 2) ? 0.0f : static_cast<float>(cfg.ui.sidebar_x);
		float target_h = std::max(100.0f, screen_h - sidebar_y);

		float max_sb_w = std::max(1200.0f, screen_w * 0.85f);
		ImGui::SetNextWindowPos(ImVec2(sidebar_x, sidebar_y), ImGuiCond_Always);
		ImGui::SetNextWindowSize(ImVec2(static_cast<float>(cfg.ui.sidebar_width), target_h), ImGuiCond_Always);
		ImGui::SetNextWindowSizeConstraints(ImVec2(260.0f, target_h), ImVec2(max_sb_w, target_h));
		if (ImGui::Begin("##simulation_editor", nullptr,
						 ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoTitleBar |
							 ImGuiWindowFlags_NoResize)) {
			ImVec2 pos = ImGui::GetWindowPos();
			ImVec2 sz = ImGui::GetWindowSize();
			s_sidebar_min = pos;
			s_sidebar_max = ImVec2(pos.x + sz.x, pos.y + sz.y);
			s_canvas_min = ImVec2(s_sidebar_max.x, 0.0f);
			s_canvas_max = ImVec2(screen_w, screen_h);
			cfg.ui.sidebar_x = static_cast<int>(pos.x);
			cfg.ui.sidebar_y = static_cast<int>(pos.y);
			cfg.ui.sidebar_width = static_cast<int>(sz.x);
			render_header(io);

			if (ImGui::BeginTabBar("SidebarTabs")) {
				render_material_editor();
				render_save_load();
				render_manage_sets();
				UITheme::render_theme_editor();
				UIWorkshop::render();
				UIShortcuts::render();
				UIAdvanced::render();
				ImGui::EndTabBar();
			}

			ImGui::End();
		}

		float bar_x = sidebar_x + static_cast<float>(cfg.ui.sidebar_width);
		float hit_w = 4.0f;

		ImGui::SetNextWindowPos(ImVec2(bar_x - 3.0f, sidebar_y));
		ImGui::SetNextWindowSize(ImVec2(hit_w, target_h));
		ImGui::SetNextWindowBgAlpha(0.0f);
		ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0.0f, 0.0f));
		ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0.0f);
		constexpr ImGuiWindowFlags kSplitterFlags =
			ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoNav | ImGuiWindowFlags_NoMove |
			ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse | ImGuiWindowFlags_NoSavedSettings |
			ImGuiWindowFlags_NoBringToFrontOnFocus | ImGuiWindowFlags_NoFocusOnAppearing | ImGuiWindowFlags_NoTitleBar |
			ImGuiWindowFlags_NoResize;
		if (ImGui::Begin("##SidebarResizeOverlay", nullptr, kSplitterFlags)) {
			ImGui::InvisibleButton("##SidebarWidthResizeSplitter", ImVec2(hit_w, target_h));
			bool bar_hovered = ImGui::IsItemHovered();
			bool bar_held = ImGui::IsItemActive();
			if (bar_hovered || bar_held) {
				ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeEW);
			}
			if (bar_held && io.MouseDelta.x != 0.0f) {
				cfg.ui.sidebar_width = std::clamp(cfg.ui.sidebar_width + static_cast<int>(io.MouseDelta.x), 260,
												  static_cast<int>(screen_w * 0.85f));
			}
			if (ImGui::IsItemDeactivated()) {
				ConfigManager::save();
			}
			if (bar_hovered && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) {
				cfg.ui.sidebar_width = 520;
				ConfigManager::save();
			}

			ImDrawList* dl = ImGui::GetWindowDrawList();
			if (bar_hovered || bar_held) {
				ImU32 glow_col =
					bar_held ? ImGui::GetColorU32(ImGuiCol_ButtonActive) : ImGui::GetColorU32(ImGuiCol_SeparatorActive);
				dl->AddLine(ImVec2(bar_x, sidebar_y), ImVec2(bar_x, sidebar_y + target_h), glow_col,
							bar_held ? 3.0f : 2.0f);
				float mid_y = sidebar_y + target_h * 0.5f;
				dl->AddRectFilled(ImVec2(bar_x - 3.0f, mid_y - 20.0f), ImVec2(bar_x + 3.0f, mid_y + 20.0f), glow_col,
								  3.0f);
			} else {
				dl->AddLine(ImVec2(bar_x, sidebar_y), ImVec2(bar_x, sidebar_y + target_h),
							ImGui::GetColorU32(ImGuiCol_Separator), 1.0f);
			}
		}
		ImGui::End();
		ImGui::PopStyleVar(2);
	}

	render_floating_toolbar();

	UIModals::render();
	UITutorial::render();
	UIOnboarding::render();
}

void UI::set_tool_mode(ToolMode mode) {
	if (mode == ToolMode::Attribute && !UI::has_attributes) {
		return;
	}
	if (current_tool == mode)
		return;
	if (current_tool == ToolMode::Select) {
		deselect();
	}
	active_resize_handle = ResizeHandle::None;
	selection_state = SelectionState::None;
	s_line_brush_active = false;
	current_tool = mode;
	std::string tool_name = (current_tool == ToolMode::Brush)	 ? "Brush"
							: (current_tool == ToolMode::Select) ? "Select"
																 : "Attribute Tool";
	UndoManager::push_snapshot("Switched to " + tool_name);
}

void UI::deselect() {
	if (selection_state == SelectionState::Moving) {
		for (int y = 0; y < move_initial_height; ++y) {
			for (int x = 0; x < move_initial_width; ++x) {
				int gx = move_origin_x + x;
				int gy = move_origin_y + y;
				if (gx >= 0 && gx < static_cast<int>(Grid::get_width()) && gy >= 0 &&
					gy < static_cast<int>(Grid::get_height())) {
					Grid::set_cell_full(gx, gy, move_initial_cells[y * move_initial_width + x]);
				}
			}
		}
		floating_cells.clear();
		move_initial_cells.clear();
		floating_width = 0;
		floating_height = 0;
		move_initial_width = 0;
		move_initial_height = 0;
	}
	active_resize_handle = ResizeHandle::None;
	selection_state = SelectionState::None;
}

void UI::restore_selection_state(ToolMode mode, SelectionState state, const SelectionBox& box) {
	if (selection_state == SelectionState::Moving) {
		floating_cells.clear();
		move_initial_cells.clear();
		floating_width = 0;
		floating_height = 0;
		move_initial_width = 0;
		move_initial_height = 0;
	}
	active_resize_handle = ResizeHandle::None;
	current_tool = mode;
	if (state == SelectionState::Moving || state == SelectionState::Pasting || state == SelectionState::Resizing) {
		selection_state = SelectionState::Selected;
	} else {
		selection_state = state;
	}
	selection_box = box;
}

void UI::copy_selection() {
	if (selection_state != SelectionState::Selected)
		return;
	if (Grid::get_processing_mode() == ProcessingMode::GPU) {
		Grid::sync_from_gpu();
	}
	int min_x = selection_box.min_x();
	int min_y = selection_box.min_y();
	int bw = selection_box.width();
	int bh = selection_box.height();
	clipboard.width = bw;
	clipboard.height = bh;
	clipboard.cells.resize(bw * bh);
	for (int y = 0; y < bh; ++y) {
		for (int x = 0; x < bw; ++x) {
			clipboard.cells[y * bw + x] = Grid::get_cell_full_const(min_x + x, min_y + y);
		}
	}
}

void UI::cut_selection() {
	if (selection_state != SelectionState::Selected)
		return;
	if (Grid::get_processing_mode() == ProcessingMode::GPU) {
		Grid::sync_from_gpu();
	}
	copy_selection();
	int min_x = selection_box.min_x();
	int min_y = selection_box.min_y();
	int bw = selection_box.width();
	int bh = selection_box.height();
	Cell empty_cell{};
	for (int y = 0; y < bh; ++y) {
		for (int x = 0; x < bw; ++x) {
			Grid::set_cell_full(min_x + x, min_y + y, empty_cell);
		}
	}
	UndoManager::push_snapshot("Cut Selection");
	deselect();
}

void UI::fill_selection(MaterialID id) {
	if (selection_state != SelectionState::Selected)
		return;
	int min_x = selection_box.min_x();
	int min_y = selection_box.min_y();
	int bw = selection_box.width();
	int bh = selection_box.height();
	for (int y = 0; y < bh; ++y) {
		for (int x = 0; x < bw; ++x) {
			if (UI::brush_overwrite_attributes) {
				Grid::set_cell(min_x + x, min_y + y, id);
			} else {
				Grid::set_cell_material_only(min_x + x, min_y + y, id);
			}
		}
	}
	UndoManager::push_snapshot("Filled Selection");
}

void UI::rotate_selection(bool clockwise) {
	if (selection_state == SelectionState::Selected) {
		int min_x = selection_box.min_x();
		int min_y = selection_box.min_y();
		int w = selection_box.width();
		int h = selection_box.height();
		if (w <= 0 || h <= 0)
			return;

		if (Grid::get_processing_mode() == ProcessingMode::GPU) {
			Grid::sync_from_gpu();
		}
		std::vector<Cell> old_cells(w * h);
		for (int y = 0; y < h; ++y) {
			for (int x = 0; x < w; ++x) {
				old_cells[y * w + x] = Grid::get_cell_full_const(min_x + x, min_y + y);
			}
		}

		Cell empty_cell{};
		for (int y = 0; y < h; ++y) {
			for (int x = 0; x < w; ++x) {
				if (!transparent_mode || old_cells[y * w + x].get_material() != 0) {
					Grid::set_cell_full(min_x + x, min_y + y, empty_cell);
				}
			}
		}

		int new_w = h;
		int new_h = w;
		std::vector<Cell> new_cells(new_w * new_h);
		for (int y = 0; y < h; ++y) {
			for (int x = 0; x < w; ++x) {
				int nx, ny;
				if (clockwise) {
					nx = (h - 1) - y;
					ny = x;
				} else {
					nx = y;
					ny = (w - 1) - x;
				}
				new_cells[ny * new_w + nx] = old_cells[y * w + x];
			}
		}

		int cx = min_x + w / 2;
		int cy = min_y + h / 2;
		int new_min_x = std::clamp(cx - new_w / 2, 0, std::max(0, static_cast<int>(Grid::get_width()) - new_w));
		int new_min_y = std::clamp(cy - new_h / 2, 0, std::max(0, static_cast<int>(Grid::get_height()) - new_h));

		for (int ny = 0; ny < new_h; ++ny) {
			for (int nx = 0; nx < new_w; ++nx) {
				const auto& c = new_cells[ny * new_w + nx];
				if (!transparent_mode || c.get_material() != 0) {
					Grid::set_cell_full(new_min_x + nx, new_min_y + ny, c);
				}
			}
		}

		selection_box.start_x = new_min_x;
		selection_box.start_y = new_min_y;
		selection_box.current_x = new_min_x + new_w - 1;
		selection_box.current_y = new_min_y + new_h - 1;

		UndoManager::push_snapshot(clockwise ? "Rotate Selection CW" : "Rotate Selection CCW");
	} else if (selection_state == SelectionState::Moving) {
		int w = floating_width;
		int h = floating_height;
		if (w <= 0 || h <= 0 || floating_cells.size() < w * h)
			return;

		int new_w = h;
		int new_h = w;
		std::vector<Cell> new_cells(new_w * new_h);
		for (int y = 0; y < h; ++y) {
			for (int x = 0; x < w; ++x) {
				int nx, ny;
				if (clockwise) {
					nx = (h - 1) - y;
					ny = x;
				} else {
					nx = y;
					ny = (w - 1) - x;
				}
				new_cells[ny * new_w + nx] = floating_cells[y * w + x];
			}
		}
		floating_cells = std::move(new_cells);
		floating_width = new_w;
		floating_height = new_h;

		int old_gx = move_grab_offset_x;
		int old_gy = move_grab_offset_y;
		if (clockwise) {
			move_grab_offset_x = (h - 1) - old_gy;
			move_grab_offset_y = old_gx;
		} else {
			move_grab_offset_x = old_gy;
			move_grab_offset_y = (w - 1) - old_gx;
		}

		int cx = current_floating_x + w / 2;
		int cy = current_floating_y + h / 2;
		current_floating_x = std::clamp(cx - new_w / 2, 0, std::max(0, static_cast<int>(Grid::get_width()) - new_w));
		current_floating_y = std::clamp(cy - new_h / 2, 0, std::max(0, static_cast<int>(Grid::get_height()) - new_h));

		move_grab_offset_x = std::clamp(move_grab_offset_x, 0, new_w - 1);
		move_grab_offset_y = std::clamp(move_grab_offset_y, 0, new_h - 1);

		selection_box.start_x = current_floating_x;
		selection_box.start_y = current_floating_y;
		selection_box.current_x = current_floating_x + new_w - 1;
		selection_box.current_y = current_floating_y + new_h - 1;
	} else if (selection_state == SelectionState::Pasting && !clipboard.empty()) {
		int w = clipboard.width;
		int h = clipboard.height;
		if (w <= 0 || h <= 0 || clipboard.cells.size() < w * h)
			return;

		int new_w = h;
		int new_h = w;
		std::vector<Cell> new_cells(new_w * new_h);
		for (int y = 0; y < h; ++y) {
			for (int x = 0; x < w; ++x) {
				int nx, ny;
				if (clockwise) {
					nx = (h - 1) - y;
					ny = x;
				} else {
					nx = y;
					ny = (w - 1) - x;
				}
				new_cells[ny * new_w + nx] = clipboard.cells[y * w + x];
			}
		}
		clipboard.cells = std::move(new_cells);
		clipboard.width = new_w;
		clipboard.height = new_h;

		int cx = current_floating_x + w / 2;
		int cy = current_floating_y + h / 2;
		current_floating_x = std::clamp(cx - new_w / 2, 0, std::max(0, static_cast<int>(Grid::get_width()) - new_w));
		current_floating_y = std::clamp(cy - new_h / 2, 0, std::max(0, static_cast<int>(Grid::get_height()) - new_h));
	}
}

void UI::paste_clipboard() {
	if (clipboard.empty())
		return;
	current_tool = ToolMode::Select;
	selection_state = SelectionState::Pasting;
}

void UI::clear_clipboard() {
	clipboard.cells.clear();
	clipboard.width = 0;
	clipboard.height = 0;
}

void UI::load_stamp(const std::vector<Cell>& cells, uint32_t w, uint32_t h) {
	if (cells.empty() || w == 0 || h == 0)
		return;
	clipboard.cells = cells;
	clipboard.width = static_cast<int>(w);
	clipboard.height = static_cast<int>(h);
	paste_clipboard();
}

void UI::load_stamp(const std::vector<uint8_t>& cells, uint32_t w, uint32_t h) {
	if (cells.empty() || w == 0 || h == 0)
		return;
	const CellBitLayout& layout = Grid::get_cell_layout();
	clipboard.cells.assign(cells.size(), Cell{0});
	for (size_t i = 0; i < cells.size(); ++i) {
		clipboard.cells[i].set_material(cells[i], layout);
	}
	clipboard.width = static_cast<int>(w);
	clipboard.height = static_cast<int>(h);
	paste_clipboard();
}

void UI::start_moving_selection(int gx, int gy) {
	if (selection_state != SelectionState::Selected)
		return;
	if (Grid::get_processing_mode() == ProcessingMode::GPU) {
		Grid::sync_from_gpu();
	}
	int min_x = selection_box.min_x();
	int min_y = selection_box.min_y();
	int bw = selection_box.width();
	int bh = selection_box.height();
	floating_width = bw;
	floating_height = bh;
	move_initial_width = bw;
	move_initial_height = bh;
	floating_cells.resize(bw * bh);
	move_initial_cells.resize(bw * bh);
	Cell empty_cell{};
	for (int y = 0; y < bh; ++y) {
		for (int x = 0; x < bw; ++x) {
			Cell c = Grid::get_cell_full_const(min_x + x, min_y + y);
			floating_cells[y * bw + x] = c;
			move_initial_cells[y * bw + x] = c;
			if (!transparent_mode || c.get_material() != 0) {
				Grid::set_cell_full(min_x + x, min_y + y, empty_cell);
			}
		}
	}
	move_origin_x = min_x;
	move_origin_y = min_y;
	move_grab_offset_x = gx - min_x;
	move_grab_offset_y = gy - min_y;
	current_floating_x = min_x;
	current_floating_y = min_y;
	selection_state = SelectionState::Moving;
}

void UI::move_floating_selection(int gx, int gy) {
	if (selection_state != SelectionState::Moving)
		return;
	int bw = floating_width;
	int bh = floating_height;
	current_floating_x = std::clamp(gx - move_grab_offset_x, 0, std::max(0, static_cast<int>(Grid::get_width()) - bw));
	current_floating_y = std::clamp(gy - move_grab_offset_y, 0, std::max(0, static_cast<int>(Grid::get_height()) - bh));
	selection_box.start_x = current_floating_x;
	selection_box.start_y = current_floating_y;
	selection_box.current_x = current_floating_x + bw - 1;
	selection_box.current_y = current_floating_y + bh - 1;
}

void UI::drop_moving_selection() {
	if (selection_state != SelectionState::Moving)
		return;
	int bw = floating_width;
	int bh = floating_height;
	for (int y = 0; y < bh; ++y) {
		for (int x = 0; x < bw; ++x) {
			int fgx = current_floating_x + x;
			int fgy = current_floating_y + y;
			if (fgx >= 0 && fgx < static_cast<int>(Grid::get_width()) && fgy >= 0 &&
				fgy < static_cast<int>(Grid::get_height())) {
				const Cell& cell = floating_cells[y * bw + x];
				if (!transparent_mode || cell.get_material() != 0) {
					Grid::set_cell_full(fgx, fgy, cell);
				}
			}
		}
	}
	floating_cells.clear();
	move_initial_cells.clear();
	floating_width = 0;
	floating_height = 0;
	move_initial_width = 0;
	move_initial_height = 0;
	if (current_floating_x != move_origin_x || current_floating_y != move_origin_y) {
		UndoManager::push_snapshot("Move Selection");
	}
	selection_box.start_x = current_floating_x;
	selection_box.start_y = current_floating_y;
	selection_box.current_x = current_floating_x + bw - 1;
	selection_box.current_y = current_floating_y + bh - 1;
	selection_state = SelectionState::Selected;
}

bool UI::button_with_icon(const char* label, SDL_Texture* icon, const ImVec2& size_arg) {
	return UIWidgets::button_with_icon(label, icon, size_arg);
}

bool UI::selectable_with_color(const char* label, const ImVec4& color, bool selected, ImGuiSelectableFlags flags,
							   const ImVec2& size_arg, bool show_checkbox) {
	return UIWidgets::selectable_with_color(label, color, selected, flags, size_arg, show_checkbox);
}

bool UI::custom_checkbox(const char* label, bool* val, IconID icon_id, const char* tooltip, const ImVec2& size) {
	return UIWidgets::custom_checkbox(label, val, icon_id, tooltip, size);
}

bool UI::gradient_editor(const char* label, ColorGradient& gradient, float min_val, float max_val, float width) {
	return UIWidgets::gradient_editor(label, gradient, min_val, max_val, width);
}

void UI::render_floating_toolbar() {
	ImGuiViewport* vp = ImGui::GetMainViewport();
	float screen_w = vp->WorkSize.x;
	float screen_h = vp->WorkSize.y;
	ImVec2 pivot(1.0f, 0.0f);
	ImVec2 target_pos(vp->WorkPos.x + screen_w - 12.0f, vp->WorkPos.y + 12.0f);

	ImGui::SetNextWindowPos(target_pos, ImGuiCond_Always, pivot);
	ImGuiWindowFlags flags = ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_AlwaysAutoResize |
							 ImGuiWindowFlags_NoCollapse;

	const auto& cfg = ConfigManager::get_config();
	float btn_sz = (cfg.ui.button_size > 0) ? static_cast<float>(cfg.ui.button_size) : 32.0f;
	bool has_attrs = UI::has_attributes;

	if (current_tool == ToolMode::Attribute && !has_attrs) {
		set_tool_mode(ToolMode::Brush);
	}

	const auto& style = ImGui::GetStyle();
	ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, style.WindowRounding);
	ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, style.WindowPadding);

	if (ImGui::Begin("Sand3 - Toolbar", nullptr, flags)) {
		s_toolbar_min = ImGui::GetWindowPos();
		s_toolbar_max = ImVec2(s_toolbar_min.x + ImGui::GetWindowWidth(), s_toolbar_min.y + ImGui::GetWindowHeight());

		bool is_brush = (current_tool == ToolMode::Brush);
		bool is_select = (current_tool == ToolMode::Select);
		bool is_attr = (current_tool == ToolMode::Attribute);

		const ImVec4& btn_active_col = ImGui::GetStyle().Colors[ImGuiCol_ButtonActive];
		ImVec4 btn_active_hover =
			ImVec4(std::min(1.0f, btn_active_col.x * 1.15f + 0.05f), std::min(1.0f, btn_active_col.y * 1.15f + 0.05f),
				   std::min(1.0f, btn_active_col.z * 1.15f + 0.05f), btn_active_col.w);

		if (is_brush) {
			ImGui::PushStyleColor(ImGuiCol_Button, btn_active_col);
			ImGui::PushStyleColor(ImGuiCol_ButtonHovered, btn_active_hover);
		}
		if (button_with_icon("##BrushTool", IconManager::get(IconID::Brush), ImVec2(btn_sz, btn_sz))) {
			set_tool_mode(ToolMode::Brush);
		}
		if (is_brush) {
			ImGui::PopStyleColor(2);
		}
		if (ImGui::IsItemHovered()) {
			ImGui::SetTooltip("Drawing brush tool (%s)\nDraw cells on the canvas",
							  ShortcutManager::get_key_string(ShortcutAction::ToolBrush).c_str());
		}

		ImGui::SameLine(0.0f, get_spacing());

		if (is_select) {
			ImGui::PushStyleColor(ImGuiCol_Button, btn_active_col);
			ImGui::PushStyleColor(ImGuiCol_ButtonHovered, btn_active_hover);
		}
		if (button_with_icon("##SelectTool", IconManager::get(IconID::Select), ImVec2(btn_sz, btn_sz))) {
			set_tool_mode(ToolMode::Select);
		}
		if (is_select) {
			ImGui::PopStyleColor(2);
		}
		if (ImGui::IsItemHovered()) {
			ImGui::SetTooltip("Box selection and transform tool (%s)\nSelect rectangular regions",
							  ShortcutManager::get_key_string(ShortcutAction::ToolSelect).c_str());
		}

		ImGui::SameLine(0.0f, get_spacing());

		if (!has_attrs) {
			ImGui::BeginDisabled();
		}
		if (is_attr) {
			ImGui::PushStyleColor(ImGuiCol_Button, btn_active_col);
			ImGui::PushStyleColor(ImGuiCol_ButtonHovered, btn_active_hover);
		}
		if (button_with_icon("##AttrTool", IconManager::get(IconID::Edit), ImVec2(btn_sz, btn_sz))) {
			set_tool_mode(ToolMode::Attribute);
		}
		if (is_attr) {
			ImGui::PopStyleColor(2);
		}
		if (!has_attrs) {
			ImGui::EndDisabled();
		}
		if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
			if (!has_attrs) {
				ImGui::SetTooltip("Attribute brush tool (current set has no attributes)");
			} else {
				ImGui::SetTooltip("Attribute brush tool (%s)\nApply attributes to cells on the canvas",
								  ShortcutManager::get_key_string(ShortcutAction::ToolAttribute).c_str());
			}
		}

		ImGui::SameLine(0.0f, get_spacing());

		ImGui::Separator();
		ImGui::Spacing();

		if (current_tool == ToolMode::Brush) {
			ImGui::TextDisabled("Brush Settings");
			ImGui::SetNextItemWidth(130.0f);
			if (ImGui::InputInt("Size##_brush_sz", &mouse_size, 1, 5)) {
				mouse_size = std::clamp(mouse_size, 1, static_cast<int>(Grid::get_width() >> 1));
			}
			if (ImGui::IsItemHovered()) {
				ImGui::SetTooltip("Brush diameter in cells (Mouse Scroll)");
			}

			const char* shape_names[] = {"Square", "Circle"};
			int current_shape = static_cast<int>(brush_shape);
			ImGui::SetNextItemWidth(130.0f);
			if (ImGui::Combo("Shape##_brush_shape", &current_shape, shape_names, IM_ARRAYSIZE(shape_names))) {
				brush_shape = static_cast<BrushShape>(current_shape);
			}
			if (ImGui::IsItemHovered()) {
				ImGui::SetTooltip("Toggle shape (%s)",
								  ShortcutManager::get_key_string(ShortcutAction::BrushShape).c_str());
			}

			if (has_attrs) {
				std::string ow_tip =
					fmt::format("When checked, painting or filling changes the attributes to that material's "
								"default values. ({})",
								ShortcutManager::get_key_string(ShortcutAction::ToggleBrushOption));
				custom_checkbox("Overwrite##_ow_brush", &brush_overwrite_attributes, IconID::Cog, ow_tip.c_str());
				ImGui::SameLine(0.0f, get_spacing(2.0f));
			}
			std::string air_tip = fmt::format("When checked, painting only places material into empty air cells "
											  "without replacing existing materials. ({})",
											  ShortcutManager::get_key_string(ShortcutAction::ToggleAirMask));
			custom_checkbox("Air Mask##_air_mask_brush", &brush_air_mask, IconID::Select, air_tip.c_str());
		} else if (current_tool == ToolMode::Select) {
			ImGui::TextDisabled("Selection Settings");
			bool has_selection = (selection_state == SelectionState::Selected);
			bool has_clipboard = !clipboard.empty();
			bool can_rotate = (has_selection || selection_state == SelectionState::Moving ||
							   (selection_state == SelectionState::Pasting && !clipboard.empty()));

			ImVec2 act_btn_sz(28.0f, 28.0f);

			if (!has_selection)
				ImGui::BeginDisabled();
			if (button_with_icon("##CopySel", IconManager::get(IconID::Copy), act_btn_sz))
				copy_selection();
			if (!has_selection)
				ImGui::EndDisabled();
			if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
				ImGui::SetTooltip("Copy (%s)", ShortcutManager::get_key_string(ShortcutAction::Copy).c_str());

			ImGui::SameLine(0.0f, get_spacing(-2.0f));
			if (!has_selection)
				ImGui::BeginDisabled();
			if (button_with_icon("##CutSel", IconManager::get(IconID::Cut), act_btn_sz))
				cut_selection();
			if (!has_selection)
				ImGui::EndDisabled();
			if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
				ImGui::SetTooltip("Cut (%s)", ShortcutManager::get_key_string(ShortcutAction::Cut).c_str());

			ImGui::SameLine(0.0f, get_spacing(-2.0f));
			if (!has_clipboard)
				ImGui::BeginDisabled();
			if (button_with_icon("##PasteSel", IconManager::get(IconID::Paste), act_btn_sz))
				paste_clipboard();
			if (!has_clipboard)
				ImGui::EndDisabled();
			if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
				ImGui::SetTooltip("Paste (%s)", ShortcutManager::get_key_string(ShortcutAction::Paste).c_str());

			ImGui::SameLine(0.0f, get_spacing(-2.0f));
			if (!has_selection)
				ImGui::BeginDisabled();
			if (button_with_icon("##DeleteSel", IconManager::get(IconID::Delete), act_btn_sz)) {
				fill_selection(0);
				deselect();
			}
			if (!has_selection)
				ImGui::EndDisabled();
			if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
				ImGui::SetTooltip("Delete (%s)", ShortcutManager::get_key_string(ShortcutAction::Delete).c_str());

			if (!has_selection)
				ImGui::BeginDisabled();
			if (button_with_icon("##FillSel", IconManager::get(IconID::Fill), act_btn_sz))
				fill_selection(selected_id);
			if (!has_selection)
				ImGui::EndDisabled();
			if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
				ImGui::SetTooltip("Fill (%s)", ShortcutManager::get_key_string(ShortcutAction::Fill).c_str());

			ImGui::SameLine(0.0f, get_spacing(-2.0f));
			if (!has_selection)
				ImGui::BeginDisabled();
			if (button_with_icon("##TransparentSel", IconManager::get(IconID::Select), act_btn_sz))
				transparent_mode = !transparent_mode;
			if (!has_selection)
				ImGui::EndDisabled();
			if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
				ImGui::SetTooltip("When enabled, air/empty cells in clipboard or moved selection will not "
								  "overwrite existing cells. (%s)",
								  ShortcutManager::get_key_string(ShortcutAction::ToggleTransparent).c_str());

			ImGui::SameLine(0.0f, get_spacing(-2.0f));
			if (!can_rotate)
				ImGui::BeginDisabled();
			if (button_with_icon("##RotateCWSel", IconManager::get(IconID::RotateCW), act_btn_sz))
				rotate_selection(true);
			if (!can_rotate)
				ImGui::EndDisabled();
			if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
				ImGui::SetTooltip("Rotate CW (%s)", ShortcutManager::get_key_string(ShortcutAction::RotateCW).c_str());

			ImGui::SameLine(0.0f, get_spacing(-2.0f));
			if (!can_rotate)
				ImGui::BeginDisabled();
			if (button_with_icon("##RotateCCWSel", IconManager::get(IconID::RotateCCW), act_btn_sz))
				rotate_selection(false);
			if (!can_rotate)
				ImGui::EndDisabled();
			if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
				ImGui::SetTooltip("Rotate CCW (%s)",
								  ShortcutManager::get_key_string(ShortcutAction::RotateCCW).c_str());
		} else if (current_tool == ToolMode::Attribute) {
			const auto& set_meta = SetManager::get_current_metadata();
			ImGui::TextDisabled("Attribute Brush Settings");
			ImGui::SetNextItemWidth(130.0f);
			if (ImGui::InputInt("Size##_attr_sz", &mouse_size, 1, 5)) {
				mouse_size = std::clamp(mouse_size, 1, static_cast<int>(Grid::get_width() >> 1));
			}
			if (ImGui::IsItemHovered()) {
				ImGui::SetTooltip("Brush diameter in cells (Mouse Scroll)");
			}

			const char* shape_names[] = {"Square", "Circle"};
			int current_shape = static_cast<int>(brush_shape);
			ImGui::SetNextItemWidth(130.0f);
			if (ImGui::Combo("Shape##_attr_shape", &current_shape, shape_names, IM_ARRAYSIZE(shape_names))) {
				brush_shape = static_cast<BrushShape>(current_shape);
			}

			std::string current_attr_name =
				(attr_tool_target_index >= 0 && attr_tool_target_index < static_cast<int>(set_meta.attributes.size()))
					? set_meta.attributes[attr_tool_target_index].name
					: "Select Attribute";
			ImGui::SetNextItemWidth(150.0f);
			if (ImGui::BeginCombo("Attr##_target_attr", current_attr_name.c_str())) {
				for (size_t a = 0; a < set_meta.attributes.size(); ++a) {
					if (ImGui::Selectable(set_meta.attributes[a].name.c_str(),
										  attr_tool_target_index == static_cast<int>(a))) {
						attr_tool_target_index = static_cast<int>(a);
					}
				}
				ImGui::EndCombo();
			}

			const char* tool_modes[] = {"Add", "Set"};
			ImGui::SetNextItemWidth(150.0f);
			std::string mode_tip = fmt::format("Mode for attribute brush (Shortcut: {}).",
											   ShortcutManager::get_key_string(ShortcutAction::ToggleBrushOption));
			ImGui::Combo("Mode##_attr_mode", &attr_tool_mode, tool_modes, IM_ARRAYSIZE(tool_modes));
			if (ImGui::IsItemHovered()) {
				ImGui::SetTooltip("%s", mode_tip.c_str());
			}

			custom_checkbox("Continuous##_attr_cont", &attr_brush_continuous, IconID::Cog,
							"When enabled, holding the mouse button continuously applies attribute values each frame.");

			ImGui::SetNextItemWidth(150.0f);
			ImGui::InputFloat(attr_tool_mode == 0 ? "Delta##_val" : "Value##_val", &attr_tool_value, 1.0f, 10.0f,
							  "%.2f");
			if (ImGui::IsItemHovered()) {
				ImGui::SetTooltip("Shortcut keys: [ to decrease, ] to increase");
			}
		}
	}

	ImGui::End();

	ImGui::PopStyleVar(2);
}

void UI::render_mouse_overlay() {
	ImGuiIO& io = ImGui::GetIO();
	ImDrawList* draw_list = ImGui::GetBackgroundDrawList();

	if (current_tool == ToolMode::Select) {
		if (selection_state == SelectionState::Selecting || selection_state == SelectionState::Selected ||
			selection_state == SelectionState::Resizing) {
			int min_x = selection_box.min_x();
			int min_y = selection_box.min_y();
			int bw = selection_box.width();
			int bh = selection_box.height();
			ScreenRect srect = grid_to_screen_rect_wh(min_x, min_y, bw, bh);

			const auto& ui_cfg = ConfigManager::get_config().ui;
			ImU32 fill_col = ImGui::ColorConvertFloat4ToU32(ui_cfg.selection_box_fill);
			ImU32 border_col = ImGui::ColorConvertFloat4ToU32(ui_cfg.selection_box_color);

			draw_list->AddRectFilled(ImVec2(srect.x1, srect.y1), ImVec2(srect.x2, srect.y2), fill_col);

			draw_list->AddRect(ImVec2(srect.x1 - 1.0f, srect.y1 - 1.0f), ImVec2(srect.x2 + 1.0f, srect.y2 + 1.0f),
							   IM_COL32(0, 0, 0, 220), 0.0f, 0, 2.0f);
			draw_list->AddRect(ImVec2(srect.x1, srect.y1), ImVec2(srect.x2, srect.y2), border_col, 0.0f, 0, 1.5f);

			if (selection_state == SelectionState::Selected || selection_state == SelectionState::Resizing) {
				float handle_size = 5.0f;
				ImVec2 handle_pts[8] = {ImVec2(srect.x1, srect.y1), ImVec2((srect.x1 + srect.x2) * 0.5f, srect.y1),
										ImVec2(srect.x2, srect.y1), ImVec2(srect.x2, (srect.y1 + srect.y2) * 0.5f),
										ImVec2(srect.x2, srect.y2), ImVec2((srect.x1 + srect.x2) * 0.5f, srect.y2),
										ImVec2(srect.x1, srect.y2), ImVec2(srect.x1, (srect.y1 + srect.y2) * 0.5f)};
				ResizeHandle handle_enums[8] = {
					ResizeHandle::TopLeft,	   ResizeHandle::Top,	 ResizeHandle::TopRight,   ResizeHandle::Right,
					ResizeHandle::BottomRight, ResizeHandle::Bottom, ResizeHandle::BottomLeft, ResizeHandle::Left};
				ResizeHandle hovered_handle = (selection_state == SelectionState::Resizing)
												  ? active_resize_handle
												  : get_hovered_resize_handle(srect, io.MousePos);

				for (int i = 0; i < 8; ++i) {
					bool is_active = (hovered_handle == handle_enums[i]);
					float sz = is_active ? (handle_size + 1.5f) : handle_size;
					ImU32 handle_fill_col = is_active ? border_col : IM_COL32(255, 255, 255, 255);
					ImU32 handle_border_col = is_active ? IM_COL32(0, 50, 100, 255) : IM_COL32(0, 0, 0, 255);
					draw_list->AddRectFilled(ImVec2(handle_pts[i].x - sz, handle_pts[i].y - sz),
											 ImVec2(handle_pts[i].x + sz, handle_pts[i].y + sz), handle_fill_col);
					draw_list->AddRect(ImVec2(handle_pts[i].x - sz, handle_pts[i].y - sz),
									   ImVec2(handle_pts[i].x + sz, handle_pts[i].y + sz), handle_border_col, 0.0f, 0,
									   is_active ? 1.5f : 1.0f);
				}

				char dim_buf[32];
				std::snprintf(dim_buf, sizeof(dim_buf), "%d x %d", bw, bh);
				ImVec2 text_size = ImGui::CalcTextSize(dim_buf);
				float badge_pad_x = 4.0f;
				float badge_pad_y = 2.0f;
				float badge_x = srect.x1;
				float badge_y = srect.y1 - text_size.y - badge_pad_y * 2.0f - 4.0f;
				if (badge_y < 10.0f) {
					badge_y = srect.y2 + 4.0f;
				}
				draw_list->AddRectFilled(
					ImVec2(badge_x, badge_y),
					ImVec2(badge_x + text_size.x + badge_pad_x * 2.0f, badge_y + text_size.y + badge_pad_y * 2.0f),
					IM_COL32(20, 20, 20, 220), 3.0f);
				draw_list->AddText(ImVec2(badge_x + badge_pad_x, badge_y + badge_pad_y), IM_COL32(220, 220, 220, 255),
								   dim_buf);
			}
		} else if (selection_state == SelectionState::Moving) {
			int bw = floating_width;
			int bh = floating_height;
			ScreenRect srect = grid_to_screen_rect_wh(current_floating_x, current_floating_y, bw, bh);
			const CellBitLayout& layout = Grid::get_cell_layout();

			for (int y = 0; y < bh; ++y) {
				int x = 0;
				while (x < bw) {
					MaterialID m = floating_cells[y * bw + x].get_material(layout);
					if (m == 0 && transparent_mode) {
						x++;
						continue;
					}
					int start_x = x;
					while (x < bw && floating_cells[y * bw + x].get_material(layout) == m) {
						x++;
					}
					int len = x - start_x;
					ScreenRect r = grid_to_screen_rect_wh(current_floating_x + start_x, current_floating_y + y, len, 1);
					if (m != 0) {
						const auto& mat_def = MaterialManager::get_material(m);
						draw_list->AddRectFilled(ImVec2(r.x1, r.y1), ImVec2(r.x2, r.y2),
												 IM_COL32(mat_def.color[0], mat_def.color[1], mat_def.color[2], 210));
					} else {
						draw_list->AddRectFilled(ImVec2(r.x1, r.y1), ImVec2(r.x2, r.y2), IM_COL32(40, 40, 40, 160));
					}
				}
			}

			draw_list->AddRect(ImVec2(srect.x1 - 1.0f, srect.y1 - 1.0f), ImVec2(srect.x2 + 1.0f, srect.y2 + 1.0f),
							   IM_COL32(0, 0, 0, 220), 0.0f, 0, 2.0f);
			draw_list->AddRect(ImVec2(srect.x1, srect.y1), ImVec2(srect.x2, srect.y2), IM_COL32(255, 200, 50, 255),
							   0.0f, 0, 1.5f);
		} else if (selection_state == SelectionState::Pasting && !clipboard.empty()) {
			int bw = clipboard.width;
			int bh = clipboard.height;
			ScreenRect srect = grid_to_screen_rect_wh(current_floating_x, current_floating_y, bw, bh);
			const CellBitLayout& layout = Grid::get_cell_layout();

			for (int y = 0; y < bh; ++y) {
				int x = 0;
				while (x < bw) {
					MaterialID m = clipboard.cells[y * bw + x].get_material(layout);
					if (m == 0 && transparent_mode) {
						x++;
						continue;
					}
					int start_x = x;
					while (x < bw && clipboard.cells[y * bw + x].get_material(layout) == m) {
						x++;
					}
					int len = x - start_x;
					ScreenRect r = grid_to_screen_rect_wh(current_floating_x + start_x, current_floating_y + y, len, 1);
					if (m != 0) {
						const auto& mat_def = MaterialManager::get_material(m);
						draw_list->AddRectFilled(ImVec2(r.x1, r.y1), ImVec2(r.x2, r.y2),
												 IM_COL32(mat_def.color[0], mat_def.color[1], mat_def.color[2], 210));
					} else {
						draw_list->AddRectFilled(ImVec2(r.x1, r.y1), ImVec2(r.x2, r.y2), IM_COL32(40, 40, 40, 160));
					}
				}
			}

			draw_list->AddRect(ImVec2(srect.x1 - 1.0f, srect.y1 - 1.0f), ImVec2(srect.x2 + 1.0f, srect.y2 + 1.0f),
							   IM_COL32(0, 0, 0, 220), 0.0f, 0, 2.0f);
			draw_list->AddRect(ImVec2(srect.x1, srect.y1), ImVec2(srect.x2, srect.y2), IM_COL32(50, 255, 120, 255),
							   0.0f, 0, 1.5f);

			char paste_buf[64];
			std::snprintf(paste_buf, sizeof(paste_buf), "Paste (%dx%d) - Left Click to Stamp", bw, bh);
			ImVec2 text_size = ImGui::CalcTextSize(paste_buf);
			float badge_x = srect.x1;
			float badge_y = srect.y1 - text_size.y - 8.0f;
			if (badge_y < 10.0f)
				badge_y = srect.y2 + 4.0f;
			draw_list->AddRectFilled(ImVec2(badge_x, badge_y),
									 ImVec2(badge_x + text_size.x + 8.0f, badge_y + text_size.y + 4.0f),
									 IM_COL32(20, 20, 20, 220), 3.0f);
			draw_list->AddText(ImVec2(badge_x + 4.0f, badge_y + 2.0f), IM_COL32(100, 255, 150, 255), paste_buf);
		}

		if (!io.WantCaptureMouse) {
			if (selection_state == SelectionState::Moving) {
				ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeAll);
			} else if (selection_state == SelectionState::Pasting) {
				ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
			} else if (selection_state == SelectionState::Selecting) {
				ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeNWSE);
			} else if (selection_state == SelectionState::Resizing) {
				ImGui::SetMouseCursor(get_cursor_for_resize_handle(active_resize_handle));
			} else if (selection_state == SelectionState::Selected) {
				ScreenRect srect = grid_to_screen_rect_wh(selection_box.min_x(), selection_box.min_y(),
														  selection_box.width(), selection_box.height());
				ResizeHandle h = get_hovered_resize_handle(srect, io.MousePos);
				if (h != ResizeHandle::None) {
					ImGui::SetMouseCursor(get_cursor_for_resize_handle(h));
				} else {
					ImVec2 gp = screen_to_grid_pos(io.MousePos);
					if (selection_box.contains(static_cast<int>(gp.x), static_cast<int>(gp.y))) {
						ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeAll);
					}
				}
			} else if (selection_state == SelectionState::None) {
				ImVec2 cur_mouse = io.MousePos;
				float ch_size = 8.0f;
				draw_list->AddLine(ImVec2(cur_mouse.x - ch_size, cur_mouse.y),
								   ImVec2(cur_mouse.x + ch_size, cur_mouse.y), IM_COL32(255, 255, 255, 200), 1.5f);
				draw_list->AddLine(ImVec2(cur_mouse.x, cur_mouse.y - ch_size),
								   ImVec2(cur_mouse.x, cur_mouse.y + ch_size), IM_COL32(255, 255, 255, 200), 1.5f);
			}
		}
		s_line_brush_active = false;
		return;
	}

	if (io.WantCaptureMouse) {
		s_line_brush_active = false;
		return;
	}

	ImVec2 cur_mouse = io.MousePos;

	bool is_shift_down = io.KeyShift;
	bool is_alt_down = io.KeyAlt;
	bool is_left_down = ImGui::IsMouseDown(ImGuiMouseButton_Left);
	bool is_right_down = ImGui::IsMouseDown(ImGuiMouseButton_Right);

	if (is_shift_down && is_alt_down) {
		ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
	} else if (is_shift_down || ImGui::IsMouseDown(ImGuiMouseButton_Middle)) {
		ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeAll);
	}

	const auto& mat = MaterialManager::get_material(is_right_down ? 0 : selected_id);
	uint8_t r = mat.color[0];
	uint8_t g = mat.color[1];
	uint8_t b = mat.color[2];

	float lum = 0.299f * static_cast<float>(r) + 0.587f * static_cast<float>(g) + 0.114f * static_cast<float>(b);
	uint8_t cr, cg, cb;
	if (lum > 128.0f) {
		cr = static_cast<uint8_t>(static_cast<float>(r) * 0.25f);
		cg = static_cast<uint8_t>(static_cast<float>(g) * 0.25f);
		cb = static_cast<uint8_t>(static_cast<float>(b) * 0.25f);
	} else {
		cr = static_cast<uint8_t>(
			std::min(255.0f, static_cast<float>(r) + (255.0f - static_cast<float>(r)) * 0.75f + 40.0f));
		cg = static_cast<uint8_t>(
			std::min(255.0f, static_cast<float>(g) + (255.0f - static_cast<float>(g)) * 0.75f + 40.0f));
		cb = static_cast<uint8_t>(
			std::min(255.0f, static_cast<float>(b) + (255.0f - static_cast<float>(b)) * 0.75f + 40.0f));
	}

	ImU32 fill_color;
	ImU32 line_color;
	ImU32 inner_line_color;
	if (current_tool == ToolMode::Attribute) {
		fill_color = IM_COL32(255, 175, 50, 70);
		line_color = IM_COL32(255, 210, 80, 255);
		inner_line_color = IM_COL32(255, 140, 20, 240);
	} else {
		fill_color = IM_COL32(r, g, b, 70);
		line_color = IM_COL32(cr, cg, cb, 255);
		inner_line_color = IM_COL32(r, g, b, 240);
	}

	if (is_shift_down && is_alt_down) {
		float cross_size = 14.0f;

		draw_list->AddLine(ImVec2(cur_mouse.x - cross_size - 1.0f, cur_mouse.y),
						   ImVec2(cur_mouse.x + cross_size + 1.0f, cur_mouse.y), line_color, 4.0f);
		draw_list->AddLine(ImVec2(cur_mouse.x, cur_mouse.y - cross_size - 1.0f),
						   ImVec2(cur_mouse.x, cur_mouse.y + cross_size + 1.0f), line_color, 4.0f);

		draw_list->AddLine(ImVec2(cur_mouse.x - cross_size, cur_mouse.y), ImVec2(cur_mouse.x + cross_size, cur_mouse.y),
						   inner_line_color, 2.0f);
		draw_list->AddLine(ImVec2(cur_mouse.x, cur_mouse.y - cross_size), ImVec2(cur_mouse.x, cur_mouse.y + cross_size),
						   inner_line_color, 2.0f);

		ImVec2 grid_pos = screen_to_grid_pos(cur_mouse);
		int cx = static_cast<int>(std::floor(grid_pos.x));
		int cy = static_cast<int>(std::floor(grid_pos.y));
		ScreenRect scell = grid_to_screen_rect(cx, cy, 1);
		draw_list->AddRect(ImVec2(scell.x1, scell.y1), ImVec2(scell.x2, scell.y2), line_color, 0.0f, 0, 3.0f);
		draw_list->AddRect(ImVec2(scell.x1, scell.y1), ImVec2(scell.x2, scell.y2), inner_line_color, 0.0f, 0, 1.5f);
	} else if (s_line_brush_active && (is_left_down || is_right_down)) {
		ImVec2 start_grid = s_line_brush_start_grid;
		ImVec2 end_grid = screen_to_grid_pos(cur_mouse);

		std::vector<LineSpan> spans = compute_line_spans(start_grid, end_grid, mouse_size, brush_shape);
		render_pixel_spans(draw_list, spans, fill_color, line_color, inner_line_color);
	} else {
		if (!is_left_down && !is_right_down && !ImGui::IsMouseReleased(ImGuiMouseButton_Left) &&
			!ImGui::IsMouseReleased(ImGuiMouseButton_Right)) {
			s_line_brush_active = false;
		}
		ImVec2 grid_pos = screen_to_grid_pos(cur_mouse);
		GridRect brush = calculate_brush_bounds(grid_pos, mouse_size);

		if (brush_shape == BrushShape::Square || mouse_size <= 1) {
			ScreenRect srect = grid_to_screen_rect_wh(brush.x, brush.y, brush.w, brush.w);
			draw_list->AddRectFilled(ImVec2(srect.x1, srect.y1), ImVec2(srect.x2, srect.y2), fill_color, 0.0f, 0);
			draw_list->AddRect(ImVec2(srect.x1, srect.y1), ImVec2(srect.x2, srect.y2), line_color, 0.0f, 0, 3.0f);
			draw_list->AddRect(ImVec2(srect.x1, srect.y1), ImVec2(srect.x2, srect.y2), inner_line_color, 0.0f, 0, 1.5f);
		} else {
			std::vector<LineSpan> spans = compute_line_spans(grid_pos, grid_pos, mouse_size, BrushShape::Circle);
			render_pixel_spans(draw_list, spans, fill_color, line_color, inner_line_color);
		}
	}
}

static ImVec2 s_cam_pan_delta_grid(0.0f, 0.0f);
static ImVec2 s_current_pan_dir(0.0f, 0.0f);

void UI::handle_zoom_and_pan(ImGuiIO& io) {
	auto [win_w, win_h] = Window::get_size();
	float rem_w = static_cast<float>(win_w);
	float rem_h = static_cast<float>(win_h);
	float sim_aspect = static_cast<float>(Grid::get_width()) / static_cast<float>(Grid::get_height());

	float target_w = rem_w;
	float target_h = rem_w / sim_aspect;
	if (target_h > rem_h) {
		target_h = rem_h;
		target_w = rem_h * sim_aspect;
	}

	if (!io.WantCaptureMouse && io.MouseWheel != 0.0f && io.KeyShift) {
		target_zoom += io.MouseWheel * 0.2f * target_zoom;
		target_zoom = std::clamp(target_zoom, 0.05f, 100.0f);
	}

	float dt = std::min(io.DeltaTime, 0.1f);
	if (dt <= 0.0f)
		dt = 0.016f;

	float t = 1.0f - std::exp(-10.0f * dt);
	zoom = zoom + (target_zoom - zoom) * t;

	float w_new = std::max(target_w * zoom, 1.0f);
	float h_new = std::max(target_h * zoom, 1.0f);

	float prev_pan_x = pan_x;
	float prev_pan_y = pan_y;
	float pan_dir_x = 0.0f;
	float pan_dir_y = 0.0f;

	if (!io.WantTextInput && !io.KeyCtrl && !io.KeyAlt) {
		if (ShortcutManager::is_action_down(ShortcutAction::CameraUp))
			pan_dir_y -= 1.0f;
		if (ShortcutManager::is_action_down(ShortcutAction::CameraDown))
			pan_dir_y += 1.0f;
		if (ShortcutManager::is_action_down(ShortcutAction::CameraLeft))
			pan_dir_x -= 1.0f;
		if (ShortcutManager::is_action_down(ShortcutAction::CameraRight))
			pan_dir_x += 1.0f;

		if (pan_dir_x != 0.0f || pan_dir_y != 0.0f) {
			float len = std::hypot(pan_dir_x, pan_dir_y);
			if (len > 0.0f) {
				pan_dir_x /= len;
				pan_dir_y /= len;
			}
			float screen_speed = 800.0f * (io.KeyShift ? 2.5f : 1.0f);
			float speed_x = screen_speed * (static_cast<float>(Grid::get_width()) / w_new);
			float speed_y = screen_speed * (static_cast<float>(Grid::get_height()) / h_new);
			target_pan_x += pan_dir_x * speed_x * dt;
			target_pan_y += pan_dir_y * speed_y * dt;
			target_pan_x =
				std::clamp(target_pan_x, -static_cast<float>(Grid::get_width()), static_cast<float>(Grid::get_width()));
			target_pan_y = std::clamp(target_pan_y, -static_cast<float>(Grid::get_height()),
									  static_cast<float>(Grid::get_height()));
		}
	}

	if (!io.WantCaptureMouse && ImGui::IsMouseDragging(ImGuiMouseButton_Middle)) {
		ImVec2 delta = io.MouseDelta;
		target_pan_x -= delta.x * static_cast<float>(Grid::get_width()) / w_new;
		target_pan_y -= delta.y * static_cast<float>(Grid::get_height()) / h_new;
		target_pan_x =
			std::clamp(target_pan_x, -static_cast<float>(Grid::get_width()), static_cast<float>(Grid::get_width()));
		target_pan_y =
			std::clamp(target_pan_y, -static_cast<float>(Grid::get_height()), static_cast<float>(Grid::get_height()));
	}

	pan_x = target_pan_x;
	pan_y = target_pan_y;

	s_cam_pan_delta_grid = ImVec2(pan_x - prev_pan_x, pan_y - prev_pan_y);
	s_current_pan_dir = ImVec2(pan_dir_x, pan_dir_y);

	float offset_screen_x = pan_x * (w_new / static_cast<float>(Grid::get_width()));
	float offset_screen_y = pan_y * (h_new / static_cast<float>(Grid::get_height()));
	float center_x_shifted = rem_w / 2.0f - offset_screen_x;
	float center_y_shifted = rem_h / 2.0f - offset_screen_y;

	SDL_FRect dst_rect;
	dst_rect.x = center_x_shifted - w_new / 2.0f;
	dst_rect.y = center_y_shifted - h_new / 2.0f;
	dst_rect.w = w_new;
	dst_rect.h = h_new;
	Window::set_dst_rect(dst_rect);
}

void UI::handle_keyboard_shortcuts(ImGuiIO& io) {
	if (io.WantTextInput)
		return;

	if (ShortcutManager::is_action_pressed(ShortcutAction::Undo)) {
		UndoManager::undo();
	} else if (ShortcutManager::is_action_pressed(ShortcutAction::Redo)) {
		UndoManager::redo();
	}

	if (ShortcutManager::is_action_pressed(ShortcutAction::Copy)) {
		if (current_tool != ToolMode::Select) {
			set_tool_mode(ToolMode::Select);
		}
		copy_selection();
	} else if (ShortcutManager::is_action_pressed(ShortcutAction::Cut)) {
		if (selection_state != SelectionState::Selected) {
			set_tool_mode(ToolMode::Select);
		}
		cut_selection();
	} else if (ShortcutManager::is_action_pressed(ShortcutAction::Paste)) {
		if (selection_state != SelectionState::Selected) {
			set_tool_mode(ToolMode::Select);
		}
		paste_clipboard();
	} else if (ShortcutManager::is_action_pressed(ShortcutAction::ToolBrush)) {
		set_tool_mode(ToolMode::Brush);
	} else if (ShortcutManager::is_action_pressed(ShortcutAction::ToolSelect)) {
		set_tool_mode(ToolMode::Select);
	} else if (ShortcutManager::is_action_pressed(ShortcutAction::ToolAttribute)) {
		if (UI::has_attributes) {
			set_tool_mode(ToolMode::Attribute);
		}
	} else if (ShortcutManager::is_action_pressed(ShortcutAction::IncreaseAttrValue, true)) {
		if (current_tool == ToolMode::Attribute) {
			const auto& set_meta = SetManager::get_current_metadata();
			float step = 1.0f;
			if (attr_tool_target_index >= 0 && attr_tool_target_index < static_cast<int>(set_meta.attributes.size())) {
				const auto& attr_def = set_meta.attributes[attr_tool_target_index];
				if (attr_def.type == AttributeType::Float && (attr_def.max_val - attr_def.min_val <= 2.0)) {
					step = 0.05f;
				} else if (attr_def.type == AttributeType::Float && (attr_def.max_val - attr_def.min_val <= 10.0)) {
					step = 0.5f;
				}
			}
			if (io.KeyShift)
				step *= 5.0f;
			attr_tool_value += step;
			if (attr_tool_mode == 1 && attr_tool_target_index >= 0 &&
				attr_tool_target_index < static_cast<int>(set_meta.attributes.size())) {
				const auto& attr_def = set_meta.attributes[attr_tool_target_index];
				attr_tool_value = std::clamp(attr_tool_value, static_cast<float>(attr_def.min_val),
											 static_cast<float>(attr_def.max_val));
			}
		}
	} else if (ShortcutManager::is_action_pressed(ShortcutAction::DecreaseAttrValue, true)) {
		if (current_tool == ToolMode::Attribute) {
			const auto& set_meta = SetManager::get_current_metadata();
			float step = 1.0f;
			if (attr_tool_target_index >= 0 && attr_tool_target_index < static_cast<int>(set_meta.attributes.size())) {
				const auto& attr_def = set_meta.attributes[attr_tool_target_index];
				if (attr_def.type == AttributeType::Float && (attr_def.max_val - attr_def.min_val <= 2.0)) {
					step = 0.05f;
				} else if (attr_def.type == AttributeType::Float && (attr_def.max_val - attr_def.min_val <= 10.0)) {
					step = 0.5f;
				}
			}
			if (io.KeyShift)
				step *= 5.0f;
			attr_tool_value -= step;
			if (attr_tool_mode == 1 && attr_tool_target_index >= 0 &&
				attr_tool_target_index < static_cast<int>(set_meta.attributes.size())) {
				const auto& attr_def = set_meta.attributes[attr_tool_target_index];
				attr_tool_value = std::clamp(attr_tool_value, static_cast<float>(attr_def.min_val),
											 static_cast<float>(attr_def.max_val));
			}
		}
	} else if (ShortcutManager::is_action_pressed(ShortcutAction::CycleDisplayMode)) {
		if (UI::has_attributes) {
			const auto& set_meta = SetManager::get_current_metadata();
			int cur_hm = Grid::get_heatmap_mode();
			int total_attrs = static_cast<int>(set_meta.attributes.size());
			int next_hm = cur_hm + 1;
			if (next_hm >= total_attrs) {
				next_hm = -1;
			}
			Grid::set_heatmap_mode(next_hm);
			if (next_hm == -1) {
				ToastManager::info("Display Mode: Normal Colors");
			} else {
				ToastManager::info(fmt::format("Display Mode: Heatmap ({})", set_meta.attributes[next_hm].name));
			}
		}
	} else if (ShortcutManager::is_action_pressed(ShortcutAction::ToggleBrushOption)) {
		if (current_tool == ToolMode::Brush) {
			brush_overwrite_attributes = !brush_overwrite_attributes;
			ToastManager::info(brush_overwrite_attributes ? "Brush Overwrite: Enabled" : "Brush Overwrite: Disabled");
		} else if (current_tool == ToolMode::Attribute) {
			attr_tool_mode = (attr_tool_mode == 0) ? 1 : 0;
			ToastManager::info(attr_tool_mode == 1 ? "Attribute Mode: Set" : "Attribute Mode: Add");
		} else {
			brush_overwrite_attributes = !brush_overwrite_attributes;
			attr_tool_mode = (attr_tool_mode == 0) ? 1 : 0;
		}
	} else if (ShortcutManager::is_action_pressed(ShortcutAction::ToggleAirMask)) {
		brush_air_mask = !brush_air_mask;
		ToastManager::info(brush_air_mask ? "Air Mask: Enabled" : "Air Mask: Disabled");
	} else if (ShortcutManager::is_action_pressed(ShortcutAction::Delete)) {
		if (selection_state == SelectionState::Selected) {
			fill_selection(0);
			deselect();
		}
	} else if (!update && ShortcutManager::is_action_pressed(ShortcutAction::StepFrame, true)) {
		step_frame = true;
	} else if (selection_state == SelectionState::Selected) {
		if (ShortcutManager::is_action_pressed(ShortcutAction::Fill)) {
			fill_selection(selected_id);
		}

		int nudge_x = 0;
		int nudge_y = 0;
		int step = io.KeyShift ? 10 : 1;
		if (ImGui::IsKeyPressed(ImGuiKey_LeftArrow))
			nudge_x -= step;
		if (ImGui::IsKeyPressed(ImGuiKey_RightArrow))
			nudge_x += step;
		if (ImGui::IsKeyPressed(ImGuiKey_UpArrow))
			nudge_y -= step;
		if (ImGui::IsKeyPressed(ImGuiKey_DownArrow))
			nudge_y += step;

		if (nudge_x != 0 || nudge_y != 0) {
			int min_x = selection_box.min_x();
			int min_y = selection_box.min_y();
			int bw = selection_box.width();
			int bh = selection_box.height();
			int new_x = std::clamp(min_x + nudge_x, 0, static_cast<int>(Grid::get_width()) - bw);
			int new_y = std::clamp(min_y + nudge_y, 0, static_cast<int>(Grid::get_height()) - bh);
			if (new_x != min_x || new_y != min_y) {
				std::vector<Cell> temp(bw * bh);
				Cell empty_cell{};
				for (int y = 0; y < bh; ++y) {
					for (int x = 0; x < bw; ++x) {
						temp[y * bw + x] = Grid::get_cell_full_const(min_x + x, min_y + y);
						Grid::set_cell_full(min_x + x, min_y + y, empty_cell);
					}
				}
				for (int y = 0; y < bh; ++y) {
					for (int x = 0; x < bw; ++x) {
						Grid::set_cell_full(new_x + x, new_y + y, temp[y * bw + x]);
					}
				}
				selection_box.start_x = new_x;
				selection_box.start_y = new_y;
				selection_box.current_x = new_x + bw - 1;
				selection_box.current_y = new_y + bh - 1;
			}
			UndoManager::push_snapshot("Nudge Selection");
		}
	}

	if (ShortcutManager::is_action_pressed(ShortcutAction::ToggleSimulation)) {
		update = !update;
		if (update) {
			Window::set_window_title("Sand3");
			UndoManager::push_snapshot("Resume Simulation");
		} else {
			Window::set_window_title("Sand3 (Paused)");
		}
		return;
	} else if (ShortcutManager::is_action_pressed(ShortcutAction::BrushShape)) {
		brush_shape = static_cast<BrushShape>((static_cast<int>(brush_shape) + 1) % static_cast<int>(BrushShape::Size));
		return;
	} else if (ShortcutManager::is_action_pressed(ShortcutAction::ToggleCompact)) {
		ui_compact = !ui_compact;
		return;
	} else if (ShortcutManager::is_action_pressed(ShortcutAction::ToggleTransparent)) {
		transparent_mode = !transparent_mode;
		return;
	}

	bool can_rotate = (selection_state == SelectionState::Selected || selection_state == SelectionState::Moving ||
					   (selection_state == SelectionState::Pasting && !clipboard.empty()));
	if (can_rotate) {
		if (ShortcutManager::is_action_pressed(ShortcutAction::RotateCW)) {
			rotate_selection(true);
			return;
		}
		if (ShortcutManager::is_action_pressed(ShortcutAction::RotateCCW)) {
			rotate_selection(false);
			return;
		}
	}

	if (ShortcutManager::is_action_pressed(ShortcutAction::ClearGrid)) {
		Grid::clear();
		UndoManager::push_snapshot("Clear Grid");
		return;
	} else if (ShortcutManager::is_action_pressed(ShortcutAction::ZoomIn)) {
		target_zoom = std::clamp(target_zoom * 1.2f, 0.05f, 100.0f);
		return;
	} else if (ShortcutManager::is_action_pressed(ShortcutAction::ZoomOut)) {
		target_zoom = std::clamp(target_zoom / 1.2f, 0.05f, 100.0f);
		return;
	}

	if (ShortcutManager::is_action_pressed(ShortcutAction::Fullscreen)) {
		SDL_Window* window = Window::get_window();
		SDL_SetWindowFullscreen(window, !(SDL_GetWindowFlags(window) & SDL_WINDOW_FULLSCREEN));
		return;
	} else if (ShortcutManager::is_action_pressed(ShortcutAction::CancelOrQuit)) {
		if (selection_state == SelectionState::Moving || selection_state == SelectionState::Selected ||
			selection_state == SelectionState::Selecting || selection_state == SelectionState::Resizing) {
			deselect();
		} else if (selection_state == SelectionState::Pasting) {
			selection_state = SelectionState::None;
		} else {
			UIModals::open_exit();
		}
		return;
	}

	auto mat_shortcuts = get_all_material_shortcuts();
	for (const auto& item : mat_shortcuts) {
		if (item.effective_shortcut.empty())
			continue;
		ImGuiKey k;
		bool c, s, a;
		if (ShortcutManager::parse_key_combo(item.effective_shortcut, k, c, s, a)) {
			if (k != ImGuiKey_None && io.KeyCtrl == c && io.KeyShift == s && io.KeyAlt == a) {
				if (ImGui::IsKeyPressed(k, false)) {
					selected_id = item.id;
					break;
				}
			}
		}
	}
}

void UI::handle_mouse_wheel_brush_size(ImGuiIO& io) {
	if (!io.WantCaptureMouse && io.MouseWheel != 0.0f && !io.KeyShift) {
		bool fast = io.KeyCtrl;
		mouse_size +=
			static_cast<int>(io.MouseWheel * std::ceil(static_cast<float>(mouse_size) * (fast ? 0.2f : 0.05f)));
		mouse_size = std::clamp(mouse_size, 1, static_cast<int>(Grid::get_width() >> 1));
	}
}

static bool s_is_canvas_dragging = false;
static ImVec2 s_prev_canvas_grid(0, 0);
static ImVec2 s_target_canvas_grid(0, 0);
static ImVec2 s_prev_pan_dir(0, 0);
static bool s_mouse_moving_in_drag = false;
static float s_time_since_mouse_move = 0.0f;

static void reset_freehand_stroke_state() {
	s_is_canvas_dragging = false;
	s_mouse_moving_in_drag = false;
	s_time_since_mouse_move = 0.0f;
	s_prev_pan_dir = ImVec2(0.0f, 0.0f);
}

static void finalize_canvas_drag() {
	if (s_is_canvas_dragging) {
		reset_freehand_stroke_state();
		UndoManager::commit_grid_snapshot_if_changed(UI::get_tool_mode() == ToolMode::Attribute ? "Paint Attribute"
																								: "Paint Brush");
	}
	s_line_brush_active = false;
}

template <typename StampAtFunc, typename PaintSpansFunc>
static void step_freehand_stroke(ImVec2 grid_pos, int brush_size, BrushShape shape, bool continuous_stationary,
								 const ImGuiIO& io, StampAtFunc&& stamp_at, PaintSpansFunc&& paint_spans_fn) {
	float half = static_cast<float>(brush_size) * 0.5f;
	float dt = std::min(io.DeltaTime, 0.1f);
	if (dt <= 0.0f)
		dt = 0.016f;

	if (!s_is_canvas_dragging) {
		GridRect brush = calculate_brush_bounds(grid_pos, brush_size);
		stamp_at(brush);
		s_prev_canvas_grid = ImVec2(static_cast<float>(brush.x) + half, static_cast<float>(brush.y) + half);
		s_target_canvas_grid = s_prev_canvas_grid;
		s_prev_pan_dir = s_current_pan_dir;
		s_mouse_moving_in_drag = false;
		s_time_since_mouse_move = 0.0f;
		s_is_canvas_dragging = true;
		ImGui::ResetMouseDragDelta();
		return;
	}

	bool mouse_moved = (io.MouseDelta.x != 0.0f || io.MouseDelta.y != 0.0f);
	if (mouse_moved) {
		s_mouse_moving_in_drag = true;
		s_time_since_mouse_move = 0.0f;
		s_target_canvas_grid = grid_pos;
	} else {
		if (s_mouse_moving_in_drag) {
			s_time_since_mouse_move += dt;
			if (s_time_since_mouse_move >= 0.035f) {
				s_mouse_moving_in_drag = false;
				s_target_canvas_grid = grid_pos;
				std::vector<LineSpan> flush_spans =
					compute_continuous_stroke_spans(s_prev_canvas_grid, s_target_canvas_grid, brush_size, shape);
				if (!flush_spans.empty()) {
					paint_spans_fn(flush_spans);
				}
				GridRect b_cur = calculate_brush_bounds(grid_pos, brush_size);
				s_prev_canvas_grid = ImVec2(static_cast<float>(b_cur.x) + half, static_cast<float>(b_cur.y) + half);
				s_target_canvas_grid = s_prev_canvas_grid;
				s_prev_pan_dir = s_current_pan_dir;
			}
		} else {
			if (s_current_pan_dir.x != s_prev_pan_dir.x || s_current_pan_dir.y != s_prev_pan_dir.y) {
				s_target_canvas_grid = s_prev_canvas_grid;
				s_prev_pan_dir = s_current_pan_dir;
			}
			s_target_canvas_grid.x += s_cam_pan_delta_grid.x;
			s_target_canvas_grid.y += s_cam_pan_delta_grid.y;
		}
	}

	std::vector<LineSpan> spans =
		compute_continuous_stroke_spans(s_prev_canvas_grid, s_target_canvas_grid, brush_size, shape);
	if (!spans.empty()) {
		paint_spans_fn(spans);
	} else if (continuous_stationary) {
		GridRect brush = calculate_brush_bounds(s_prev_canvas_grid, brush_size);
		stamp_at(brush);
	}
	ImGui::ResetMouseDragDelta();
}

void UI::handle_canvas_interaction() {
	ImGuiIO& io = ImGui::GetIO();

	static bool s_middle_dragged = false;
	static ImVec2 s_middle_down_pos(0, 0);
	static bool s_middle_down_on_canvas = false;

	if (ImGui::IsMouseClicked(ImGuiMouseButton_Middle)) {
		s_middle_down_pos = io.MousePos;
		s_middle_dragged = false;
		s_middle_down_on_canvas = !io.WantCaptureMouse;
	}
	if (ImGui::IsMouseDown(ImGuiMouseButton_Middle)) {
		float dx = io.MousePos.x - s_middle_down_pos.x;
		float dy = io.MousePos.y - s_middle_down_pos.y;
		if (dx * dx + dy * dy > 1.0f) {
			s_middle_dragged = true;
		}
	}

	if (io.WantCaptureMouse && selection_state != SelectionState::Moving &&
		selection_state != SelectionState::Resizing) {
		finalize_canvas_drag();
		s_line_brush_active = false;
		return;
	}

	ImVec2 grid_pos = screen_to_grid_pos(io.MousePos);

	if (ImGui::IsMouseReleased(ImGuiMouseButton_Middle)) {
		if (!s_middle_dragged && s_middle_down_on_canvas && !io.WantCaptureMouse) {
			float dx = io.MousePos.x - s_middle_down_pos.x;
			float dy = io.MousePos.y - s_middle_down_pos.y;
			if (dx * dx + dy * dy <= 1.0f) {
				int x_cell = static_cast<int>(std::floor(grid_pos.x));
				int y_cell = static_cast<int>(std::floor(grid_pos.y));
				if (x_cell >= 0 && x_cell < static_cast<int>(Grid::get_width()) && y_cell >= 0 &&
					y_cell < static_cast<int>(Grid::get_height())) {
					MaterialID cell =
						Grid::inspect_cell(static_cast<uint32_t>(x_cell), static_cast<uint32_t>(y_cell)).get_material();
					selected_id = MaterialManager::get_material(cell).id;
				}
			}
		}
		s_middle_dragged = false;
		s_middle_down_on_canvas = false;
	}

	if (current_tool == ToolMode::Select) {
		if (selection_state == SelectionState::Pasting) {
			if (clipboard.empty()) {
				selection_state = SelectionState::None;
				return;
			}
			int px = static_cast<int>(grid_pos.x) - clipboard.width / 2;
			int py = static_cast<int>(grid_pos.y) - clipboard.height / 2;
			current_floating_x = std::clamp(px, 0, std::max(0, static_cast<int>(Grid::get_width()) - clipboard.width));
			current_floating_y =
				std::clamp(py, 0, std::max(0, static_cast<int>(Grid::get_height()) - clipboard.height));

			if (ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
				for (int y = 0; y < clipboard.height; ++y) {
					for (int x = 0; x < clipboard.width; ++x) {
						int gx = current_floating_x + x;
						int gy = current_floating_y + y;
						if (gx >= 0 && gx < static_cast<int>(Grid::get_width()) && gy >= 0 &&
							gy < static_cast<int>(Grid::get_height())) {
							const Cell& cell = clipboard.cells[y * clipboard.width + x];
							if (!transparent_mode || cell.get_material() != 0) {
								Grid::set_cell_full(gx, gy, cell);
							}
						}
					}
				}
				UndoManager::push_snapshot("Paste");
				selection_box.start_x = current_floating_x;
				selection_box.start_y = current_floating_y;
				selection_box.current_x = current_floating_x + clipboard.width - 1;
				selection_box.current_y = current_floating_y + clipboard.height - 1;
				selection_state = SelectionState::Selected;
			} else if (ImGui::IsMouseClicked(ImGuiMouseButton_Right)) {
				selection_state = SelectionState::None;
			}
			return;
		}

		if (selection_state == SelectionState::Moving) {
			int gx = static_cast<int>(grid_pos.x);
			int gy = static_cast<int>(grid_pos.y);
			move_floating_selection(gx, gy);

			if (ImGui::IsMouseReleased(ImGuiMouseButton_Left)) {
				drop_moving_selection();
			} else if (ImGui::IsMouseClicked(ImGuiMouseButton_Right)) {
				deselect();
			}
			return;
		}

		if (selection_state == SelectionState::Resizing) {
			int gx = std::clamp(static_cast<int>(grid_pos.x), 0, static_cast<int>(Grid::get_width()) - 1);
			int gy = std::clamp(static_cast<int>(grid_pos.y), 0, static_cast<int>(Grid::get_height()) - 1);

			if (ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
				if (active_resize_handle == ResizeHandle::Top || active_resize_handle == ResizeHandle::Bottom) {
					selection_box.current_y = gy;
				} else if (active_resize_handle == ResizeHandle::Left || active_resize_handle == ResizeHandle::Right) {
					selection_box.current_x = gx;
				} else {
					selection_box.current_x = gx;
					selection_box.current_y = gy;
				}
			} else if (ImGui::IsMouseReleased(ImGuiMouseButton_Left)) {
				if (active_resize_handle == ResizeHandle::Top || active_resize_handle == ResizeHandle::Bottom) {
					selection_box.current_y = gy;
				} else if (active_resize_handle == ResizeHandle::Left || active_resize_handle == ResizeHandle::Right) {
					selection_box.current_x = gx;
				} else {
					selection_box.current_x = gx;
					selection_box.current_y = gy;
				}
				int min_x = selection_box.min_x();
				int min_y = selection_box.min_y();
				int max_x = selection_box.max_x();
				int max_y = selection_box.max_y();
				selection_box.start_x = min_x;
				selection_box.start_y = min_y;
				selection_box.current_x = max_x;
				selection_box.current_y = max_y;
				selection_state = SelectionState::Selected;
				active_resize_handle = ResizeHandle::None;
				UndoManager::push_snapshot("Resize Selection");
			} else if (ImGui::IsMouseClicked(ImGuiMouseButton_Right)) {
				int min_x = selection_box.min_x();
				int min_y = selection_box.min_y();
				int max_x = selection_box.max_x();
				int max_y = selection_box.max_y();
				selection_box.start_x = min_x;
				selection_box.start_y = min_y;
				selection_box.current_x = max_x;
				selection_box.current_y = max_y;
				selection_state = SelectionState::Selected;
				active_resize_handle = ResizeHandle::None;
			}
			return;
		}

		int gx = std::clamp(static_cast<int>(grid_pos.x), 0, static_cast<int>(Grid::get_width()) - 1);
		int gy = std::clamp(static_cast<int>(grid_pos.y), 0, static_cast<int>(Grid::get_height()) - 1);

		if (ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
			if (selection_state == SelectionState::Selected) {
				ScreenRect srect = grid_to_screen_rect_wh(selection_box.min_x(), selection_box.min_y(),
														  selection_box.width(), selection_box.height());
				ResizeHandle h = get_hovered_resize_handle(srect, io.MousePos);
				if (h != ResizeHandle::None) {
					active_resize_handle = h;
					selection_state = SelectionState::Resizing;
					int x1 = selection_box.min_x();
					int y1 = selection_box.min_y();
					int x2 = selection_box.max_x();
					int y2 = selection_box.max_y();
					if (h == ResizeHandle::TopLeft) {
						selection_box.start_x = x2;
						selection_box.start_y = y2;
						selection_box.current_x = gx;
						selection_box.current_y = gy;
					} else if (h == ResizeHandle::TopRight) {
						selection_box.start_x = x1;
						selection_box.start_y = y2;
						selection_box.current_x = gx;
						selection_box.current_y = gy;
					} else if (h == ResizeHandle::BottomLeft) {
						selection_box.start_x = x2;
						selection_box.start_y = y1;
						selection_box.current_x = gx;
						selection_box.current_y = gy;
					} else if (h == ResizeHandle::BottomRight) {
						selection_box.start_x = x1;
						selection_box.start_y = y1;
						selection_box.current_x = gx;
						selection_box.current_y = gy;
					} else if (h == ResizeHandle::Top) {
						selection_box.start_x = x1;
						selection_box.current_x = x2;
						selection_box.start_y = y2;
						selection_box.current_y = gy;
					} else if (h == ResizeHandle::Bottom) {
						selection_box.start_x = x1;
						selection_box.current_x = x2;
						selection_box.start_y = y1;
						selection_box.current_y = gy;
					} else if (h == ResizeHandle::Left) {
						selection_box.start_y = y1;
						selection_box.current_y = y2;
						selection_box.start_x = x2;
						selection_box.current_x = gx;
					} else if (h == ResizeHandle::Right) {
						selection_box.start_y = y1;
						selection_box.current_y = y2;
						selection_box.start_x = x1;
						selection_box.current_x = gx;
					}
					return;
				}

				if (selection_box.contains(gx, gy)) {
					start_moving_selection(gx, gy);
					return;
				}
			}

			selection_box.start_x = gx;
			selection_box.start_y = gy;
			selection_box.current_x = gx;
			selection_box.current_y = gy;
			selection_state = SelectionState::Selecting;
		} else if (ImGui::IsMouseDown(ImGuiMouseButton_Left) && selection_state == SelectionState::Selecting) {
			selection_box.current_x = gx;
			selection_box.current_y = gy;
		} else if (ImGui::IsMouseReleased(ImGuiMouseButton_Left) && selection_state == SelectionState::Selecting) {
			selection_box.current_x = gx;
			selection_box.current_y = gy;
			ImVec2 drag_delta = ImGui::GetMouseDragDelta(ImGuiMouseButton_Left);
			float dist = std::hypot(drag_delta.x, drag_delta.y);
			int dx = std::abs(selection_box.current_x - selection_box.start_x);
			int dy = std::abs(selection_box.current_y - selection_box.start_y);

			if (dist < 6.0f || (dx == 0 && dy == 0)) {
				deselect();
			} else {
				int min_x = selection_box.min_x();
				int min_y = selection_box.min_y();
				int max_x = selection_box.max_x();
				int max_y = selection_box.max_y();
				selection_box.start_x = min_x;
				selection_box.start_y = min_y;
				selection_box.current_x = max_x;
				selection_box.current_y = max_y;
				selection_state = SelectionState::Selected;
			}
		} else if (ImGui::IsMouseClicked(ImGuiMouseButton_Right)) {
			deselect();
		}
		return;
	}

	if (current_tool == ToolMode::Attribute) {
		bool is_shift = io.KeyShift;
		bool is_alt = io.KeyAlt;
		bool left_clicked = ImGui::IsMouseClicked(ImGuiMouseButton_Left);
		bool right_clicked = ImGui::IsMouseClicked(ImGuiMouseButton_Right);
		bool left_released = ImGui::IsMouseReleased(ImGuiMouseButton_Left);
		bool right_released = ImGui::IsMouseReleased(ImGuiMouseButton_Right);
		bool left_down = ImGui::IsMouseDown(ImGuiMouseButton_Left);
		bool right_down = ImGui::IsMouseDown(ImGuiMouseButton_Right);

		if (left_clicked || right_clicked) {
			UndoManager::set_pending_grid_snapshot();
			s_attr_stroke_id++;
			if (s_attr_stroke_id == 0) {
				std::fill(s_attr_cell_stroke.begin(), s_attr_cell_stroke.end(), 0);
				s_attr_stroke_id = 1;
			}
			if (is_shift && !is_alt) {
				s_line_brush_start_grid = grid_pos;
				s_line_brush_active = true;
				reset_freehand_stroke_state();
			} else if (!is_shift && !is_alt) {
				s_line_brush_active = false;
			}
		}

		uint8_t target_attr = static_cast<uint8_t>(std::clamp(attr_tool_target_index, 0, 2));
		bool set_exact = (attr_tool_mode == 1);
		const auto& attrs = SetManager::get_current_metadata().attributes;
		float def_val = (target_attr < attrs.size()) ? static_cast<float>(attrs[target_attr].default_val) : 0.0f;

		if (is_shift && is_alt && (left_clicked || right_clicked)) {
			s_line_brush_active = false;
			reset_freehand_stroke_state();
			int target_x = static_cast<int>(std::floor(grid_pos.x));
			int target_y = static_cast<int>(std::floor(grid_pos.y));
			if (target_x >= 0 && target_x < static_cast<int>(Grid::get_width()) && target_y >= 0 &&
				target_y < static_cast<int>(Grid::get_height())) {
				float val = left_clicked ? attr_tool_value : (set_exact ? def_val : -attr_tool_value);
				flood_fill_attribute(static_cast<uint32_t>(target_x), static_cast<uint32_t>(target_y), target_attr, val,
									 set_exact);
				UndoManager::commit_grid_snapshot_if_changed("Flood Fill Attribute");
			}
		} else if (s_line_brush_active) {
			if (left_released || right_released) {
				float val = left_released ? attr_tool_value : (set_exact ? def_val : -attr_tool_value);
				ImVec2 start_grid = s_line_brush_start_grid;
				s_attr_stroke_id++;
				if (s_attr_stroke_id == 0) {
					std::fill(s_attr_cell_stroke.begin(), s_attr_cell_stroke.end(), 0);
					s_attr_stroke_id = 1;
				}
				paint_attribute_line(start_grid, grid_pos, mouse_size, target_attr, val, set_exact, brush_shape);
				UndoManager::commit_grid_snapshot_if_changed("Draw Attribute Line");
				s_line_brush_active = false;
			} else if (!left_down && !right_down) {
				s_line_brush_active = false;
			}
		} else if (!is_alt) {
			if (left_down || right_down) {
				float val = left_down ? attr_tool_value : (set_exact ? def_val : -attr_tool_value);
				step_freehand_stroke(
					grid_pos, mouse_size, brush_shape, attr_brush_continuous, io,
					[&](const GridRect& b) {
						paint_attribute_brush_at(b.x, b.y, b.w, target_attr, val, set_exact, brush_shape);
					},
					[&](const std::vector<LineSpan>& spans) {
						paint_attribute_spans(spans, target_attr, val, set_exact);
					});
			} else {
				reset_freehand_stroke_state();
			}

			if (left_released || right_released) {
				reset_freehand_stroke_state();
				UndoManager::commit_grid_snapshot_if_changed("Paint Attribute");
			}
		}
		return;
	}

	bool is_shift = io.KeyShift;
	bool is_alt = io.KeyAlt;
	bool left_clicked = ImGui::IsMouseClicked(ImGuiMouseButton_Left);
	bool right_clicked = ImGui::IsMouseClicked(ImGuiMouseButton_Right);
	bool left_released = ImGui::IsMouseReleased(ImGuiMouseButton_Left);
	bool right_released = ImGui::IsMouseReleased(ImGuiMouseButton_Right);
	bool left_down = ImGui::IsMouseDown(ImGuiMouseButton_Left);
	bool right_down = ImGui::IsMouseDown(ImGuiMouseButton_Right);

	if (left_clicked || right_clicked) {
		UndoManager::set_pending_grid_snapshot();
		if (is_shift && !is_alt) {
			s_line_brush_start_grid = grid_pos;
			s_line_brush_active = true;
			reset_freehand_stroke_state();
		} else if (!is_shift && !is_alt) {
			s_line_brush_active = false;
		}
	}

	if (is_shift && is_alt && (left_clicked || right_clicked)) {
		s_line_brush_active = false;
		reset_freehand_stroke_state();
		int target_x = static_cast<int>(std::floor(grid_pos.x));
		int target_y = static_cast<int>(std::floor(grid_pos.y));
		if (target_x >= 0 && target_x < static_cast<int>(Grid::get_width()) && target_y >= 0 &&
			target_y < static_cast<int>(Grid::get_height())) {
			MaterialID fill_mat = left_clicked ? selected_id : 0;
			flood_fill(static_cast<uint32_t>(target_x), static_cast<uint32_t>(target_y), fill_mat);
			UndoManager::commit_grid_snapshot_if_changed("Flood Fill");
		}
	} else if (s_line_brush_active) {
		if (left_released || right_released) {
			ImVec2 start_grid = s_line_brush_start_grid;
			MaterialID mat_id = left_released ? selected_id : 0;
			paint_line(start_grid, grid_pos, mouse_size, mat_id, brush_shape);
			UndoManager::commit_grid_snapshot_if_changed("Draw Line");
			s_line_brush_active = false;
		} else if (!left_down && !right_down) {
			s_line_brush_active = false;
		}
	} else if (!is_alt) {
		if (left_down || right_down) {
			MaterialID mat_id = left_down ? selected_id : 0;
			step_freehand_stroke(
				grid_pos, mouse_size, brush_shape, false, io,
				[&](const GridRect& b) { paint_brush_at(b.x, b.y, b.w, mat_id, brush_shape); },
				[&](const std::vector<LineSpan>& spans) { paint_spans(spans, mat_id); });
		} else {
			reset_freehand_stroke_state();
		}

		if (left_released || right_released) {
			reset_freehand_stroke_state();
			UndoManager::commit_grid_snapshot_if_changed("Paint Brush");
		}
	}
}

void UI::handle_interaction() {
	ImGuiIO& io = ImGui::GetIO();
	handle_zoom_and_pan(io);
	handle_keyboard_shortcuts(io);
	handle_mouse_wheel_brush_size(io);
	handle_canvas_interaction();
	render_mouse_overlay();

	ImGuiContext& g = *GImGui;
	if (g.HoveredIdIsDisabled) {
		if (!UIRuleEditor::is_equation_picking_active()) {
			ImGui::SetMouseCursor(ImGuiMouseCursor_NotAllowed);
		}
	} else if (g.HoveredId != 0 && ImGui::GetMouseCursor() == ImGuiMouseCursor_Arrow) {
		ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
	}
}

void UI::on_step_completed() {
	if (!stepping_sequence_active) {
		UndoManager::push_snapshot("Step Simulation");
		stepping_sequence_active = true;
	}
}

void UI::render_header(ImGuiIO& io) {
	s_header_min = ImGui::GetCursorScreenPos();
	const auto& cfg = ConfigManager::get_config();
	bool first_stat = true;
	if (cfg.ui.show_fps) {
		ImGui::Text("FPS: %.1f", io.Framerate);
		first_stat = false;
	}

	if (cfg.ui.show_active_cells) {
		if (!first_stat)
			ImGui::SameLine(0.0f, get_spacing(4.0f));
		ImGui::Text("Cells: %u", Grid::get_changed_cells());
		first_stat = false;
	}

	if (UI::has_attributes) {
		const auto& set_meta = SetManager::get_current_metadata();
		int cur_hm = Grid::get_heatmap_mode();
		std::string preview = (cur_hm < 0 || cur_hm >= static_cast<int>(set_meta.attributes.size()))
								  ? "Normal Colors"
								  : ("Heatmap: " + set_meta.attributes[cur_hm].name);
		float avail_w = ImGui::GetContentRegionAvail().x;
		float combo_w = (cur_hm >= 0) ? std::min(130.0f, avail_w * 0.40f) : std::min(160.0f, avail_w * 0.50f);
		ImGui::SameLine(0.0f, get_spacing(4.0f));
		ImGui::SetNextItemWidth(combo_w);
		if (ImGui::BeginCombo("##heatmap_combo", preview.c_str())) {
			if (ImGui::Selectable("Normal Colors", cur_hm == -1)) {
				Grid::set_heatmap_mode(-1);
			}
			for (size_t a = 0; a < set_meta.attributes.size(); ++a) {
				std::string item_name = "Heatmap: " + set_meta.attributes[a].name;
				if (ImGui::Selectable(item_name.c_str(), cur_hm == static_cast<int>(a))) {
					Grid::set_heatmap_mode(static_cast<int>(a));
				}
			}
			ImGui::EndCombo();
		}
		if (ImGui::IsItemHovered()) {
			ImGui::SetTooltip("Switch display mode (%s)",
							  ShortcutManager::get_key_string(ShortcutAction::CycleDisplayMode).c_str());
		}
	}

	std::string info_str;
	if (!io.WantCaptureMouse) {
		ImVec2 gpos = screen_to_grid_pos(io.MousePos);
		int gx = static_cast<int>(std::floor(gpos.x));
		int gy = static_cast<int>(std::floor(gpos.y));
		if (gx >= 0 && gx < static_cast<int>(Grid::get_width()) && gy >= 0 &&
			gy < static_cast<int>(Grid::get_height())) {
			Grid::set_hovered_cell(gx, gy);
			Cell c = Grid::inspect_cell(static_cast<uint32_t>(gx), static_cast<uint32_t>(gy));
			const auto& mdef = MaterialManager::get_material(c.get_material());
			info_str = mdef.name;
			if (UI::has_attributes) {
				const auto& set_meta = SetManager::get_current_metadata();
				for (size_t a = 0; a < set_meta.attributes.size(); ++a) {
					float val = c.get_attr_f(a);
					if (set_meta.attributes[a].type == AttributeType::Int) {
						info_str += fmt::format(" | {}: {}", set_meta.attributes[a].name,
												static_cast<int64_t>(std::round(val)));
					} else {
						info_str += fmt::format(" | {}: {:.2f}", set_meta.attributes[a].name, val);
					}
				}
			}
		} else {
			Grid::set_hovered_cell(-1, -1);
		}
	} else {
		Grid::set_hovered_cell(-1, -1);
	}
	ImGui::SameLine(0.0f, get_spacing(4.0f));
	ImGui::TextDisabled("%s", info_str.c_str());

	float help_btn_sz = ImGui::GetFrameHeight();
	float avail_help_x = ImGui::GetContentRegionAvail().x;
	if (avail_help_x > help_btn_sz + get_spacing()) {
		ImGui::SameLine(ImGui::GetCursorPosX() + avail_help_x - help_btn_sz);
	} else {
		ImGui::SameLine(0.0f, get_spacing());
	}
	if (button_with_icon("##OpenHelpHeader", IconManager::get(IconID::Information), ImVec2(help_btn_sz, help_btn_sz))) {
		UIOnboarding::open();
	}
	if (ImGui::IsItemHovered()) {
		ImGui::SetTooltip("Open Sand3 Onboarding Menu & Interactive Tutorial");
	}

	s_header_max = ImVec2(s_header_min.x + ImGui::GetWindowWidth(), ImGui::GetCursorScreenPos().y);
	ImGui::Separator();
}

void UI::render_sim_content() {
	const auto& cfg = ConfigManager::get_config();
	float avail_w = ImGui::GetContentRegionAvail().x;
	float spacing_x = ImGui::GetStyle().ItemSpacing.x;
	float sim_col_w = (avail_w - spacing_x * 2.0f) / 3.0f;
	float btn_sz = (cfg.ui.button_size > 0) ? static_cast<float>(cfg.ui.button_size) : 30.0f;
	ImVec2 sim_btn_sz(sim_col_w, btn_sz);

	ImGui::Spacing();
	if (update) {
		if (button_with_icon("##SimPause", IconManager::get(IconID::Pause), sim_btn_sz)) {
			update = false;
			Window::set_window_title("Sand3 (Paused)");
		}
		if (ImGui::IsItemHovered()) {
			ImGui::SetTooltip("Pause simulation (%s)",
							  ShortcutManager::get_key_string(ShortcutAction::ToggleSimulation).c_str());
		}
	} else {
		if (button_with_icon("##SimResume", IconManager::get(IconID::Play), sim_btn_sz)) {
			update = true;
			Window::set_window_title("Sand3");
		}
		if (ImGui::IsItemHovered()) {
			ImGui::SetTooltip("Resume simulation (%s)",
							  ShortcutManager::get_key_string(ShortcutAction::ToggleSimulation).c_str());
		}
	}

	ImGui::SameLine();
	if (update) {
		ImGui::BeginDisabled();
	}
	if (button_with_icon("##SimStep", IconManager::get(IconID::Step), sim_btn_sz)) {
		step_frame = true;
	}
	if (ImGui::IsItemHovered()) {
		ImGui::SetTooltip("Step simulation by one frame (%s)",
						  ShortcutManager::get_key_string(ShortcutAction::StepFrame).c_str());
	}
	if (update) {
		ImGui::EndDisabled();
	}

	ImGui::SameLine();
	if (button_with_icon("##SimClear", IconManager::get(IconID::Clear), sim_btn_sz)) {
		Grid::clear();
		UndoManager::push_snapshot("Clear Grid");
	}
	if (ImGui::IsItemHovered()) {
		ImGui::SetTooltip("Clear / Reset grid (%s)",
						  ShortcutManager::get_key_string(ShortcutAction::ClearGrid).c_str());
	}

	ImGui::Separator();

	std::vector<MaterialDefinition>& materials = MaterialManager::get_materials();

	ImGui::Separator();
	ImGui::Text("Select Material:");
	ImGui::BeginChild("SimMaterialsList", ImVec2(0, -1), true);
	for (int i = 1; i < (int)materials.size(); ++i) {
		std::string label = materials[i].name;
		ImVec4 color =
			ImVec4(static_cast<float>(materials[i].color[0]) / 255.f, static_cast<float>(materials[i].color[1]) / 255.f,
				   static_cast<float>(materials[i].color[2]) / 255.f, 1.f);
		if (UI::selectable_with_color((label + "##sim_" + std::to_string(i)).c_str(), color,
									  selected_id == materials[i].id)) {
			selected_id = materials[i].id;
		}
		if (ImGui::IsItemHovered()) {
			std::string sc = get_effective_material_shortcut(materials[i].id);
			if (!sc.empty()) {
				ImGui::SetTooltip("Shortcut: %s", sc.c_str());
			}
		}
	}
	ImVec4 color =
		ImVec4(static_cast<float>(materials[0].color[0]) / 255.f, static_cast<float>(materials[0].color[1]) / 255.f,
			   static_cast<float>(materials[0].color[2]) / 255.f, 1.f);
	if (UI::selectable_with_color((materials[0].name + "##sim_0").c_str(), color, selected_id == 0)) {
		selected_id = 0;
	}
	if (ImGui::IsItemHovered()) {
		std::string sc = get_effective_material_shortcut(0);
		if (!sc.empty()) {
			ImGui::SetTooltip("Shortcut: %s", sc.c_str());
		}
	}
	ImGui::EndChild();
}
std::vector<UI::MaterialShortcutItem> UI::get_all_material_shortcuts() {
	auto raw = UIShortcuts::get_all_material_shortcuts();
	std::vector<UI::MaterialShortcutItem> res;
	res.reserve(raw.size());
	for (const auto& item : raw) {
		UI::MaterialShortcutItem m;
		m.name = item.name;
		m.id = item.id;
		m.custom_shortcut = item.custom_shortcut;
		m.effective_shortcut = item.effective_shortcut;
		m.is_custom = item.is_custom;
		res.push_back(std::move(m));
	}
	return res;
}

std::string UI::get_effective_material_shortcut(MaterialID id) {
	return UIShortcuts::get_effective_material_shortcut(id);
}

void UI::render_material_editor() {
	UIMaterialEditor::render(s_forced_sidebar_tab);
	if (s_forced_sidebar_tab == 0)
		s_forced_sidebar_tab = -1;
}

void UI::render_manage_sets() {
	UISetManager::render(s_forced_sidebar_tab);
	if (s_forced_sidebar_tab == 2)
		s_forced_sidebar_tab = -1;
}

void UI::render_save_load() {
	UISaveManager::render(s_forced_sidebar_tab);
	if (s_forced_sidebar_tab == 1)
		s_forced_sidebar_tab = -1;
}

void UI::refresh_workshop_items() { UIWorkshop::refresh_workshop_items(); }

void UI::remove_workshop_item(const std::string& item_id) { UIWorkshop::remove_workshop_item(item_id); }

void UI::validate_online_items(bool force) { UIWorkshop::validate_online_items(force); }

void UI::handle_uri(const std::string& uri) { UIWorkshop::handle_uri(uri); }

std::string UI::generate_thumbnail_base64(int type_idx, const std::string& target_set, const std::string& target_file) {
	return UIThumbnails::generate_thumbnail_base64(type_idx, target_set, target_file);
}