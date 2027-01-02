#include "IdleDisplay.h"
#include "InputConfig.h"
#include "Log.h"
#include "Settings.h"
#include "SystemConf.h"
#include "Window.h"
#include <SDL_timer.h>
#include <algorithm>
#include <cstdlib>
#include <fstream>
#include <ctime>

namespace IdleDisplay
{
namespace
{
	const char* const brightness = "/sys/class/backlight/backlight/brightness";
	int readNumber(const char* path)
	{
		int value;
		return std::ifstream(path) >> value ? value : -1;
	}

	const int maximum = readNumber("/sys/class/backlight/backlight/max_brightness");
	int original = -1;
	bool off = false;
	bool suspendAttempted = false;
	Uint32 lastInput = 0;
	Uint32 lastCheck = 0;
	Input wakeButton;

	// SDL ticks exclude system sleep. Detect a power-key wake even when
	// logind handled both key presses and ES received no input event.
	long long sleepMillis()
	{
#ifdef CLOCK_BOOTTIME
		timespec boot{}, mono{};
		if (!clock_gettime(CLOCK_BOOTTIME, &boot) && !clock_gettime(CLOCK_MONOTONIC, &mono))
			return (boot.tv_sec - mono.tv_sec) * 1000LL + (boot.tv_nsec - mono.tv_nsec) / 1000000;
#endif
		return 0;
	}

	long long slept = 0;

	bool setRaw(int value)
	{
		std::ofstream out(brightness);
		out << value << std::endl;
		if (!out)
		{
			LOG(LogWarning) << "Cannot set backlight to " << value;
		}
		return out.good();
	}
}

bool available()
{
	static const bool enabled = maximum > 0 &&
		(std::ifstream("/sys/class/power_supply/axp2202-battery/status").good() ||
		 std::ifstream("/sys/class/power_supply/axp20x-battery/status").good());
	return enabled;
}

bool dimmed() { return original >= 0; }
bool blanked() { return off; }

void reset()
{
	if (dimmed() && setRaw(original))
	{
		original = -1;
		off = false;
	}
	lastInput = SDL_GetTicks();
	suspendAttempted = false;
}

void init()
{
	if (!available())
		return;

	const int saved = std::atoi(SystemConf::getInstance()->get("brightness.level").c_str());
	const int level = saved > 0 && saved <= 100 ? saved : 65;
	setRaw(std::max(1, (maximum * level + 50) / 100));
	slept = sleepMillis();
	reset();
}

bool consumeWake(const Input& input)
{
	if (!available())
		return false;

	// Ignore the matching release too. Some menus act on button-up.
	if (wakeButton.id >= 0 && wakeButton.device == input.device &&
		wakeButton.type == input.type && wakeButton.id == input.id)
	{
		if (!input.value)
			wakeButton = Input();
		return true;
	}

	const bool consume = off;
	if (consume && input.value)
		wakeButton = input;
	reset();
	return consume;
}

void update(Window& window, bool canSuspend)
{
	if (!available())
		return;

	const Uint32 now = SDL_GetTicks();
	if (now - lastCheck < 250)
		return;
	lastCheck = now;

	const auto elapsedSleep = sleepMillis();
	if (elapsedSleep > slept + 250)
	{
		slept = elapsedSleep;
		reset();
		window.cancelScreenSaver();
		return;
	}

	auto settings = Settings::getInstance();
	const auto& saver = settings->getString("ScreenSaverBehavior");
	if (!window.getAllowSleep() || (Settings::ScreenSaverTime() > 0 &&
		(saver == "slideshow" || saver == "random video")))
	{
		reset();
		return;
	}

	const auto seconds = (now - lastInput) / 1000;
	const auto due = [seconds](int delay) { return delay > 0 && seconds >= static_cast<Uint32>(delay); };
	const bool blank = due(settings->getInt("BacklightOffSeconds"));
	if (!off && (blank || (!dimmed() && due(settings->getInt("BacklightDimSeconds")))))
	{
		const int current = dimmed() ? original : readNumber(brightness);
		const int target = blank ? 0 : std::max(1, maximum / 5);
		if (current > 0 && (target >= current || setRaw(target)))
		{
			original = current;
			off = blank;
		}
	}

	const int minutes = settings->getInt("AutoSuspendMinutes");
	static const char* const usbOnline = std::ifstream("/sys/class/power_supply/axp2202-usb/online").good()
		? "/sys/class/power_supply/axp2202-usb/online" : "/sys/class/power_supply/axp20x-usb/online";
	if (canSuspend && !suspendAttempted && minutes > 0 && seconds / 60 >= static_cast<Uint32>(minutes) &&
		readNumber(usbOnline) == 0)
	{
		suspendAttempted = true;
		if (std::system("sudo -n /usr/bin/systemctl suspend") != 0)
		{
			LOG(LogWarning) << "Could not suspend on idle";
		}
	}
}

int waitTimeout(int timeout)
{
	// Keep idle deadlines and external wake detection working even in
	// instant power-saver mode, where the SDL wait can be indefinite.
	return available() && (timeout < 0 || timeout > 500) ? 500 : timeout;
}
}
