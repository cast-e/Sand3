#pragma once

#include <SDL3/SDL.h>

enum class IconID {
	Brush,
	Select,
	Copy,
	Cut,
	Paste,
	Delete,
	Cross,
	Fill,
	RotateCW,
	RotateCCW,
	Save,
	Folder,
	Pause,
	Play,
	Step,
	Clear,
	Add,
	Refresh,
	World,
	Heart,
	Star,
	Report,
	Package,
	Transmit,
	Magnifier,
	ArrowDown,
	User,
	Tag,
	Edit,
	Update,
	ArrowUp = Update,
	Accept,
	Information,
	Warning,
	Branch,
	Lock,
	FlipHorizontal,
	FlipVertical,
	MultiApply,
	ChartCurve,
	ArrowInOut,
	Monitor,
	Lightning,
	Clock,
	ColorWheel,
	Photo,
	Zoom,
	Brick,
	Cog,
	ArrowSwitch,
	ListNumbers,
	Stop,
	ArrowDivide,
	FolderAdd,
	FolderGo,
	Count
};

class IconManager {
public:
	static void init();
	static void shutdown();
	[[nodiscard]] static SDL_Texture* get(IconID id);
};