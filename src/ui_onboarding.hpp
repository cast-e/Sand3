#pragma once

class UIOnboarding {
public:
	UIOnboarding() = delete;

	static void init();
	static void render();
	static void open();
	static void close();
	[[nodiscard]] static bool is_open();
	static void fetch_popular_sets();
};