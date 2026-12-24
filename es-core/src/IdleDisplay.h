#pragma once

struct Input;
class Window;

// Called only from the frontend UI thread, never from the emulator process.
namespace IdleDisplay
{
	bool available();
	void init();
	void reset();
	bool consumeWake(const Input& input);
	bool dimmed();
	bool blanked();
	void update(Window& window, bool canSuspend);
	int waitTimeout(int timeout);
}
