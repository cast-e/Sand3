#include "window.hpp"

#include <SDL3/SDL_iostream.h>
#include <SDL3/SDL_surface.h>
#include <imgui.h>
#include <imgui_impl_sdl3.h>
#include <imgui_impl_sdlrenderer3.h>

#include <atomic>

#include "SDL3/SDL_video.h"
#include "grid.hpp"
#include "resources/sand3_png.h"
#include "vulkan.hpp"

static SDL_Cursor* s_wait_cursor = nullptr;
static SDL_Cursor* s_default_cursor = nullptr;
static bool s_is_wait_cursor = false;
static std::atomic<int> s_busy_count{0};

SDL_Window* Window::window = nullptr;
SDL_Renderer* Window::renderer = nullptr;
SDL_Texture* Window::texture = nullptr;
std::vector<uint32_t> Window::buffer;
SDL_FRect Window::dst_rect{0.0f, 0.0f, 0.0f, 0.0f};
ImVec4 Window::background_color{0.0f, 0.0f, 0.0f, 1.0f};
uint64_t Window::frame_count = 0;
uint64_t Window::next_frame_counter = 0;
uint32_t Window::target_fps = 500;
bool Window::vsync_enabled = false;

void Window::init(uint32_t t_width, uint32_t t_height) {
	if (!SDL_Init(SDL_INIT_VIDEO)) {
		fmt::print("SDL_Init failed: {}\n", SDL_GetError());
	}

	uint32_t init_w = t_width;
	uint32_t init_h = t_height;
	SDL_DisplayID primary = SDL_GetPrimaryDisplay();
	SDL_Rect usable{0, 0, 0, 0};
	if (primary != 0 && SDL_GetDisplayUsableBounds(primary, &usable) && usable.w > 200 && usable.h > 200) {
		init_w = std::min(init_w, static_cast<uint32_t>(usable.w));
		init_h = std::min(init_h, static_cast<uint32_t>(usable.h));
	}
	dst_rect = {0.0f, 0.0f, static_cast<float>(init_w), static_cast<float>(init_h)};

	window = SDL_CreateWindow("Welcome to Sand3 (Paused)", static_cast<int>(init_w), static_cast<int>(init_h),
							  SDL_WINDOW_RESIZABLE | SDL_WINDOW_MAXIMIZED);
	if (window == nullptr) {
		fmt::print("SDL_CreateWindow failed: {}\n", SDL_GetError());
	}
	SDL_IOStream* io_stream = SDL_IOFromMem(sand3_png, sand3_png_len);
	SDL_Surface* surface = SDL_LoadPNG_IO(io_stream, true);
	if (surface == nullptr) {
		fmt::print("SDL_LoadPNG_IO failed: {}\n", SDL_GetError());
	}
	SDL_SetWindowIcon(window, surface);
	SDL_DestroySurface(surface);

	renderer = SDL_CreateRenderer(window, nullptr);
	if (renderer == nullptr) {
		fmt::print("SDL_CreateRenderer failed: {}\n", SDL_GetError());
	}

	texture = SDL_CreateTexture(renderer, SDL_PIXELFORMAT_RGBA32, SDL_TEXTUREACCESS_STREAMING,
								static_cast<int>(Grid::get_width()), static_cast<int>(Grid::get_height()));
	if (texture == nullptr) {
		fmt::print("SDL_CreateTexture failed: {}\n", SDL_GetError());
	}
	SDL_SetTextureScaleMode(texture, SDL_SCALEMODE_PIXELART);

	buffer.resize(Grid::get_size(), 0);
}

void Window::shutdown() {
	if (ImGui::GetCurrentContext()) {
		ImGui_ImplSDLRenderer3_Shutdown();
		ImGui_ImplSDL3_Shutdown();
		ImGui::DestroyContext();
	}
	if (texture) {
		SDL_DestroyTexture(texture);
		texture = nullptr;
	}
	if (renderer) {
		SDL_DestroyRenderer(renderer);
		renderer = nullptr;
	}
	if (window) {
		SDL_DestroyWindow(window);
		window = nullptr;
	}
	if (s_wait_cursor) {
		SDL_DestroyCursor(s_wait_cursor);
		s_wait_cursor = nullptr;
	}
	if (s_default_cursor) {
		SDL_DestroyCursor(s_default_cursor);
		s_default_cursor = nullptr;
	}
	s_is_wait_cursor = false;
	SDL_Quit();
}

void Window::resize_texture_and_buffer(uint32_t new_width, uint32_t new_height) {
	if (texture) {
		SDL_DestroyTexture(texture);
		texture = nullptr;
	}
	texture = SDL_CreateTexture(renderer, SDL_PIXELFORMAT_RGBA32, SDL_TEXTUREACCESS_STREAMING,
								static_cast<int>(new_width), static_cast<int>(new_height));
	if (texture == nullptr) {
		fmt::print("SDL_CreateTexture failed: {}\n", SDL_GetError());
	}
	SDL_SetTextureScaleMode(texture, SDL_SCALEMODE_PIXELART);
	buffer.assign(new_width * new_height, 0);
}

void Window::present() {
	const void* pixels = buffer.data();
	if (Grid::get_processing_mode() == ProcessingMode::GPU && Vulkan::is_available()) {
		uint32_t* gpu_pixels = Vulkan::get_display_buffer();
		if (gpu_pixels) {
			pixels = gpu_pixels;
		}
	}

	SDL_UpdateTexture(texture, nullptr, pixels, static_cast<int>(Grid::get_width()) * 4);
	SDL_SetRenderDrawColorFloat(renderer, background_color.x, background_color.y, background_color.z,
								background_color.w);
	SDL_RenderClear(renderer);
	SDL_RenderTexture(renderer, texture, nullptr, &dst_rect);

	if (ImGui::GetCurrentContext() && ImGui::GetDrawData()) {
		ImGui_ImplSDLRenderer3_RenderDrawData(ImGui::GetDrawData(), renderer);
	}

	SDL_RenderPresent(renderer);

	if (target_fps < 500 && target_fps > 0) {
		const uint64_t perf_freq = SDL_GetPerformanceFrequency();
		const double target_frame_duration = static_cast<double>(perf_freq) / static_cast<double>(target_fps);
		const uint64_t target_duration_ticks = static_cast<uint64_t>(target_frame_duration);

		uint64_t current = SDL_GetPerformanceCounter();

		if (next_frame_counter == 0 || current > next_frame_counter + perf_freq / 2) {
			next_frame_counter = current;
		}

		next_frame_counter += target_duration_ticks;

		current = SDL_GetPerformanceCounter();
		if (next_frame_counter > current) {
			uint64_t remaining_ticks = next_frame_counter - current;
			double remaining_ms = (static_cast<double>(remaining_ticks) * 1000.0) / static_cast<double>(perf_freq);

			if (remaining_ms > 2.0) {
				SDL_Delay(static_cast<uint32_t>(remaining_ms - 1.5));
			}

			while (SDL_GetPerformanceCounter() < next_frame_counter) {
				SDL_DelayNS(0);
			}
		}
	} else {
		next_frame_counter = 0;
	}
	frame_count++;
}

SDL_Window* Window::get_window() { return window; }
SDL_Renderer* Window::get_renderer() { return renderer; }
uint32_t* Window::get_buffer() {
	if (Grid::get_processing_mode() == ProcessingMode::GPU && Vulkan::is_available()) {
		uint32_t* gpu_pixels = Vulkan::get_display_buffer();
		if (gpu_pixels) {
			return gpu_pixels;
		}
	}
	return buffer.data();
}

uint64_t Window::get_frame_count() { return frame_count; }

uint32_t Window::get_target_fps() { return target_fps; }
void Window::set_target_fps(uint32_t target) { target_fps = target; }

bool Window::get_vsync() { return vsync_enabled; }
void Window::set_vsync(bool enabled) {
	vsync_enabled = enabled;
	bool target = vsync_enabled;
	if (renderer) {
		SDL_SetRenderVSync(renderer, target ? 1 : 0);
	}
}

std::pair<int, int> Window::get_size() {
	int w = 0, h = 0;
	if (window) {
		SDL_GetWindowSize(window, &w, &h);
	}
	return {w, h};
}

void Window::set_dst_rect(const SDL_FRect& rect) { dst_rect = rect; }
SDL_FRect Window::get_dst_rect() { return dst_rect; }

void Window::set_background_color(const ImVec4& color) { background_color = color; }
ImVec4 Window::get_background_color() { return background_color; }

void Window::set_window_title(const std::string& title) { SDL_SetWindowTitle(window, title.c_str()); }

void Window::increment_busy() { s_busy_count.fetch_add(1); }

void Window::decrement_busy() {
	int prev = s_busy_count.fetch_sub(1);
	if (prev <= 1) {
		s_busy_count.store(0);
	}
}

bool Window::is_busy() { return s_busy_count.load() > 0; }

void Window::set_cursor_wait(bool wait) {
	if (wait == s_is_wait_cursor) {
		return;
	}
	s_is_wait_cursor = wait;
	if (!s_wait_cursor) {
		s_wait_cursor = SDL_CreateSystemCursor(SDL_SYSTEM_CURSOR_WAIT);
	}
	if (!s_default_cursor) {
		s_default_cursor = SDL_CreateSystemCursor(SDL_SYSTEM_CURSOR_DEFAULT);
	}
	if (wait && s_wait_cursor) {
		SDL_SetCursor(s_wait_cursor);
	} else if (s_default_cursor) {
		SDL_SetCursor(s_default_cursor);
	}
}