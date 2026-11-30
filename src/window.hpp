#pragma once

#include <SDL3/SDL.h>
#include <fmt/base.h>
#include <imgui.h>

#include <string>
#include <utility>
#include <vector>

class Window {
public:
	Window() = delete;

	static void init(uint32_t t_width = 1280, uint32_t t_height = 720);
	static void shutdown();
	static void resize_texture_and_buffer(uint32_t new_width, uint32_t new_height);

	static void present();

	[[nodiscard]] static SDL_Window* get_window();
	[[nodiscard]] static SDL_Renderer* get_renderer();
	[[nodiscard]] static uint32_t* get_buffer();

	[[nodiscard]] static uint64_t get_frame_count();

	[[nodiscard]] static uint32_t get_target_fps();
	static void set_target_fps(uint32_t target);

	[[nodiscard]] static bool get_vsync();
	static void set_vsync(bool enabled);
	static void update_vsync_for_pause(bool paused);

	[[nodiscard]] static std::pair<int, int> get_size();

	static void set_dst_rect(const SDL_FRect& rect);
	[[nodiscard]] static SDL_FRect get_dst_rect();

	static void set_background_color(const ImVec4& color);
	[[nodiscard]] static ImVec4 get_background_color();

	static void set_window_title(const std::string& title);

	static void set_cursor_wait(bool wait);
	static void increment_busy();
	static void decrement_busy();
	[[nodiscard]] static bool is_busy();

private:
	static SDL_Window* window;
	static SDL_Renderer* renderer;
	static SDL_Texture* texture;

	static std::vector<uint32_t> buffer;
	static SDL_FRect dst_rect;
	static ImVec4 background_color;

	static uint64_t frame_count;
	static uint64_t next_frame_counter;
	static uint32_t target_fps;

	static bool vsync_enabled;
};