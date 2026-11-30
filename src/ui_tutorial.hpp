#pragma once

class UITutorial {
public:
	UITutorial() = delete;

	static void init();
	static void render();
	static void start();
	static void stop();
	[[nodiscard]] static bool is_active();
	[[nodiscard]] static int get_step();
	static void set_step(int step);
	static void next_step();
	static void prev_step();
};