#pragma once

struct SDL_Window;

namespace KmsHandoff
{
	enum class Screen { Launch, Shutdown };
#ifdef DARSOS_KMS_HANDOFF
	void capture(SDL_Window* window);
	void prepare(Screen screen);
#else
	inline void capture(SDL_Window*) {}
	inline void prepare(Screen) {}
#endif
}
