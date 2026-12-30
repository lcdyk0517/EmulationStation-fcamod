#include "BrickControls.h"
#include "BrickLights.h"
#include "guis/arkos4clone/HardwareInfo.h"
#include "Log.h"
#include "Settings.h"

#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <mutex>
#include <string>
#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <fcntl.h>
#include <fstream>
#include <linux/input.h>
#include <poll.h>
#include <sys/eventfd.h>
#include <thread>
#include <unistd.h>
#include <vector>

namespace BrickControls
{
namespace
{
const std::string& modelName()
{
	static const std::string model = [] {
		std::ifstream file("/proc/device-tree/model");
		std::string name;
		std::getline(file, name, '\0');
		return name;
	}();
	return model;
}

const char* sliderDevice()
{
	return horizontalSlider() ? "/dev/input/by-path/platform-fn-keys-event"
	                          : "/dev/input/by-path/platform-volume-keys-event";
}

constexpr auto strip = "/sys/bus/platform/devices/5018000.ledc/light";
constexpr auto stick = "/sys/bus/platform/devices/joypad/dpad_as_stick";

bool writeFrame(const char* path, const void* data, size_t length)
{
	int fd = open(path, O_WRONLY | O_CLOEXEC);
	if (fd < 0)
		return false;
	bool ok = write(fd, data, length) == static_cast<ssize_t>(length);
	close(fd);
	return ok;
}

unsigned parseRgb(const std::string& color, unsigned fallback)
{
	if (color.size() != 6 || color.find_first_not_of("0123456789abcdefABCDEF") != std::string::npos)
		return fallback;
	return std::strtoul(color.c_str(), nullptr, 16);
}

unsigned int readColor(const std::string& key, unsigned int fallback)
{
	auto settings = Settings::getInstance();
	const auto color = settings->getString(key);
	if (color == "custom" && horizontalSlider())
	{
		auto rgb = parseRgb(settings->getString(key + ".rgb"), 0x1000000);
		return rgb <= 0xffffff ? BrickLights::scaleRgb(rgb, 255, BrickLights::maxLevel) : fallback;
	}
	const unsigned int rgb = parseRgb(color, fallback);
	if ((rgb >> 16) > BrickLights::maxLevel || ((rgb >> 8) & 255) > BrickLights::maxLevel || (rgb & 255) > BrickLights::maxLevel)
		return fallback;
	return rgb;
}

BrickLights::Config readLights()
{
	using namespace BrickLights;
	auto settings = Settings::getInstance();
	Config config;
	const auto base = readColor("BrickLedColor", 0x000014);
	config.rings = horizontalSlider();
	if (config.rings)
	{
		const auto left = readColor("TspLedLeft", base);
		const auto right = readColor("TspLedRight", base);
		config.colors[0] = readColor("TspLedLogo", base);
		for (int i = 1; i < frameSlots; ++i)
			config.colors[i] = i <= ringSize ? left : right;
		config.top = effect(settings->getString("TspLedEffect"));
	}
	else
	{
		const auto bar = readColor("BrickLedBar", base);
		for (int i = 0; i < ledCount; ++i)
			config.colors[i] = readColor("BrickLed." + std::to_string(i + 1), i < barSize ? bar : base);
		config.top = effect(settings->getString("BrickLedEffect"));
		config.buttons = effect(settings->getString("BrickLedButtons"));
	}
	const auto speed = settings->getString("BrickLedSpeed");
	config.periodMs = speed == "slow" ? 6400 : speed == "fast" ? 1600 : 3200;
	const auto brightness = settings->getString("BrickLedBrightness");
	if (brightness == "25" || brightness == "50" || brightness == "75")
		config.brightness = std::stoi(brightness);
	config.reversed = settings->getString("BrickLedDirection") == "reverse";
	return config;
}

// Only the UI reads Settings. The slider can change power during gameplay.
// Hold the lock through writes so a late animation frame cannot undo power-off.
class Lighting
{
	using Clock = std::chrono::steady_clock;
public:
	~Lighting() { stop(); }

	bool configure(const std::string& action)
	{
		std::lock_guard<std::mutex> lock(mMutex);
		mConfig = readLights();
		mFollow = action == "lights";
		return apply(mFollow ? mDown : Settings::getInstance()->getString("BrickLedPower") == "on");
	}

	bool onSwitch(bool down)
	{
		std::lock_guard<std::mutex> lock(mMutex);
		mDown = down;
		return !mFollow || apply(down);
	}

	void stop()
	{
		{
			std::lock_guard<std::mutex> lock(mMutex);
			mStop = true;
			mWake.notify_one();
			if (mHaveFrame)
				send({});
		}
		if (mWorker.joinable())
			mWorker.join();
	}

private:
	bool send(const BrickLights::Frame& frame)
	{
		if (mHaveFrame && frame == mLast)
			return true;
		if (!writeFrame(strip, frame.data(), frame.size()))
			return false;
		mHaveFrame = true;
		mLast = frame;
		return true;
	}

	bool apply(bool on)
	{
		mStart = Clock::now();
		bool ok = send(on ? BrickLights::render(mConfig, 0) : BrickLights::Frame{});
		mAnimating = ok && on && mConfig.animated();
		if (mAnimating && !mWorker.joinable())
			mWorker = std::thread(&Lighting::animate, this);
		mWake.notify_one();
		return ok;
	}

	void animate()
	{
		using namespace std::chrono;
		std::unique_lock<std::mutex> lock(mMutex);
		while (!mStop)
		{
			mWake.wait(lock, [this] { return mStop || mAnimating; });
			if (mStop)
				break;
			// Skip missed frames instead of issuing a burst of writes after a stall.
			const auto elapsed = duration_cast<milliseconds>(Clock::now() - mStart).count();
			if (mWake.wait_until(lock, mStart + milliseconds((elapsed / 40 + 1) * 40)) != std::cv_status::timeout)
				continue;
			if (mAnimating && !mStop && !send(BrickLights::render(mConfig,
					duration_cast<milliseconds>(Clock::now() - mStart).count())))
			{
				LOG(LogWarning) << "Cannot update TrimUI lighting";
				mAnimating = false;
			}
		}
	}

	BrickLights::Config mConfig;
	BrickLights::Frame mLast{};
	bool mHaveFrame = false, mAnimating = false, mStop = false, mDown = false, mFollow = false;
	Clock::time_point mStart;
	std::mutex mMutex;
	std::condition_variable mWake;
	std::thread mWorker;
};

Lighting lighting;
// Gameplay blocks the ES main loop. Keep the evdev reader independent of SDL
// and access Settings only from the main thread.
class Slider
{
public:
	~Slider() { stop(); }

	bool start(const std::string& action)
	{
		if (action == mAction)
			return true;
		stop();
		if (action.empty() || action == "off")
			return true;
		if (!available())
			return false;

		if (action == "performance")
		{
			for (auto device : { "policy0", "gpu", "dmc" })
			{
				auto control = HardwareInfo::getGovernorControl(device);
				if (!horizontalSlider())
				{
					if (!control.current.empty())
						mGovernors.push_back(control);
					continue;
				}
				if (control.current.empty() || control.choices.empty())
					continue;
				// Keep the configured value separate from the live override.
				const auto saved = Settings::getInstance()->getString(control.key);
				if (std::find(control.choices.begin(), control.choices.end(), saved) != control.choices.end())
					control.current = saved;
				mGovernors.push_back(control);
			}
			if (mGovernors.empty())
				return false;
		}
		else if (!(action == "lights" && hasLights()) && !(action == "stick" && hasStick()))
			return false;

		mInput = open(sliderDevice(), O_RDONLY | O_NONBLOCK | O_CLOEXEC);
		mCancel = eventfd(0, EFD_CLOEXEC);
		unsigned int switches = 0;
		if (mCancel < 0 || mInput < 0 || ioctl(mInput, EVIOCGBIT(EV_SW, sizeof(switches)), &switches) < 0 ||
			!(switches & (1u << SW_TABLET_MODE)))
		{
			stop();
			return false;
		}

		mAction = action;
		if (!update())
		{
			stop();
			return false;
		}
		if (horizontalSlider())
		{
			// Persist the initial profile too, so a frontend restart while boosted
			// cannot turn the temporary override into the user's configured values.
			bool changed = false;
			for (const auto& control : mGovernors)
				changed |= Settings::getInstance()->setString(control.key, control.current);
			if (changed)
				Settings::getInstance()->saveFile();
		}
		mWorker = std::thread(&Slider::watch, this);
		return true;
	}

	bool managesGovernors() const { return mAction == "performance"; }

	std::string configuredGovernor(const HardwareInfo::GovernorControl& control)
	{
		std::lock_guard<std::mutex> lock(mGovernorMutex);
		for (const auto& saved : mGovernors)
			if (saved.key == control.key)
				return saved.current;
		return control.current;
	}

	bool setGovernor(const HardwareInfo::GovernorControl& control, const std::string& value)
	{
		std::lock_guard<std::mutex> lock(mGovernorMutex);
		for (auto& saved : mGovernors)
		{
			if (saved.key != control.key)
				continue;
			if (std::find(saved.choices.begin(), saved.choices.end(), value) == saved.choices.end())
				return false;
			if (!mOverride && !saved.apply(value))
				return false;
			saved.current = value;
			return true;
		}
		return control.apply(value);
	}

	void stop()
	{
		if (mWorker.joinable())
		{
			eventfd_write(mCancel, 1);
			mWorker.join();
		}
		if (mAction == "stick")
			writeFrame(stick, "0", 1);
		else if (mAction == "performance")
			for (const auto& control : mGovernors)
				control.apply(control.current);

		if (mInput >= 0)
			close(mInput);
		if (mCancel >= 0)
			close(mCancel);
		mInput = mCancel = -1;
		mAction.clear();
		mGovernors.clear();
		mOverride = false;
	}

private:
	bool update()
	{
		unsigned int state = 0;
		if (ioctl(mInput, EVIOCGSW(sizeof(state)), &state) < 0)
			return false;
		bool down = state & (1u << SW_TABLET_MODE);
		if (mAction == "lights")
			return lighting.onSwitch(down);
		if (mAction == "stick")
			return writeFrame(stick, down ? "1" : "0", 1);

		std::lock_guard<std::mutex> lock(mGovernorMutex);
		for (const auto& control : mGovernors)
		{
			const char* normal = control.key == "Governor.policy0" ? "ondemand" : "simple_ondemand";
			if (!control.apply(down ? "performance" : (horizontalSlider() ? control.current.c_str() : normal)))
			{
				for (const auto& saved : mGovernors)
					saved.apply(saved.current);
				mOverride = false;
				return false;
			}
		}
		mOverride = down;
		return true;
	}

	void watch()
	{
		pollfd fds[] = {{mInput, POLLIN, 0}, {mCancel, POLLIN, 0}};
		for (;;)
		{
			int n = poll(fds, 2, -1);
			if (n < 0 && errno == EINTR)
				continue;
			if (n < 0 || fds[1].revents || !(fds[0].revents & POLLIN))
				return;
			input_event events[16];
			ssize_t bytes = read(mInput, events, sizeof(events));
			if (bytes < 0 && (errno == EAGAIN || errno == EINTR))
				continue;
			if (bytes <= 0)
				return;
			for (ssize_t i = 0; i < bytes / static_cast<ssize_t>(sizeof(input_event)); ++i)
			{
				const auto& e = events[i];
				if ((e.type == EV_SW && e.code == SW_TABLET_MODE) ||
					(e.type == EV_SYN && e.code == SYN_DROPPED))
				{
					if (!update())
						LOG(LogWarning) << "Unable to apply FN action " << mAction;
					break;
				}
			}
		}
	}

	std::string mAction;
	// Serialize menu edits with switches from the evdev thread.
	std::mutex mGovernorMutex;
	bool mOverride = false;
	std::vector<HardwareInfo::GovernorControl> mGovernors;
	int mInput = -1, mCancel = -1;
	std::thread mWorker;
};

Slider controller;
}

static bool isBrick() { return modelName() == "TrimUI Brick"; }
bool horizontalSlider() { return modelName() == "TrimUI Smart Pro"; }

bool available()
{
	if (!isBrick() && !horizontalSlider())
		return false;
	const char* node = horizontalSlider() ? "/proc/device-tree/fn-keys/switch-fn"
	                                      : "/proc/device-tree/volume-keys/switch-fn";
	return access(node, F_OK) == 0 && access(sliderDevice(), R_OK) == 0;
}

bool hasLights() { return (isBrick() || horizontalSlider()) && access(strip, W_OK) == 0; }
bool hasStick() { return isBrick() && access(stick, W_OK) == 0; }

unsigned customRgb(const std::string& key)
{
	auto settings = Settings::getInstance();
	const auto saved = parseRgb(settings->getString(key + ".rgb"), 0x1000000);
	if (saved <= 0xffffff)
		return saved;
	if (key != "BrickLedColor" && settings->getString(key).empty() &&
		settings->getString("BrickLedColor") == "custom")
		return customRgb("BrickLedColor");
	const auto base = readColor("BrickLedColor", 0x000014);
	return BrickLights::scaleRgb(readColor(key, base), BrickLights::maxLevel, 255);
}

bool previewRgb(const std::string& key, unsigned rgb)
{
	auto settings = Settings::getInstance();
	const auto previous = settings->getString(key + ".rgb");
	char hex[7];
	std::snprintf(hex, sizeof(hex), "%06x", rgb & 0xffffff);
	settings->setString(key + ".rgb", hex);
	const auto action = settings->getString("BrickFnAction");
	if (lighting.configure(action))
		return true;
	settings->setString(key + ".rgb", previous);
	lighting.configure(action);
	return false;
}

bool configure()
{
	const auto action = available() ? Settings::getInstance()->getString("BrickFnAction") : "";
	return controller.start(action) && (!hasLights() || lighting.configure(action));
}

bool managesGovernors() { return controller.managesGovernors(); }

std::string configuredGovernor(const HardwareInfo::GovernorControl& control)
{
	return controller.configuredGovernor(control);
}

bool setGovernor(const HardwareInfo::GovernorControl& control, const std::string& value)
{
	return controller.setGovernor(control, value);
}

void stop()
{
	controller.stop();
	lighting.stop();
}
}
