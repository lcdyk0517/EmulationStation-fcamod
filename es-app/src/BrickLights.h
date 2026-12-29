#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <string>

namespace BrickLights
{
// Top bar, R3, L3, L1, L2, R2, R1. The final nine slots are unpopulated.
using Frame = std::array<uint8_t, 23 * 3>;
constexpr int barSize = 8;
constexpr int ledCount = 14;
constexpr unsigned maxLevel = 20;
enum class Effect { Fixed, Breathe, Wave, Comet, Scanner, Ripple, Rainbow, Aurora, Sunset };

inline Effect effect(const std::string& id)
{
	if (id == "breathe") return Effect::Breathe;
	if (id == "wave") return Effect::Wave;
	if (id == "comet") return Effect::Comet;
	if (id == "scanner") return Effect::Scanner;
	if (id == "ripple") return Effect::Ripple;
	if (id == "rainbow") return Effect::Rainbow;
	if (id == "aurora") return Effect::Aurora;
	if (id == "sunset") return Effect::Sunset;
	return Effect::Fixed;
}

struct Config
{
	std::array<unsigned, ledCount> colors{};
	Effect top = Effect::Fixed;
	Effect buttons = Effect::Fixed;
	int periodMs = 3200;
	int brightness = 100;
	bool reversed = false;

	bool animated() const
	{
		for (int i = 0; i < ledCount; ++i)
			if (colors[i] && (i < barSize ? top : buttons) != Effect::Fixed)
				return true;
		return false;
	}
};

inline double cycle(double x)
{
	return x - std::floor(x);
}

inline double pulse(double x)
{
	return 0.5 + 0.5 * std::cos(6.283185307179586 * x);
}

// A closed gradient keeps the first and last animation frames continuous.
inline unsigned gradient(double phase, const std::array<unsigned, 6>& palette)
{
	const double step = cycle(phase) * palette.size();
	const unsigned i = static_cast<unsigned>(step) % palette.size();
	const auto a = palette[i], b = palette[(i + 1) % palette.size()];
	unsigned rgb = 0;
	for (int shift : {16, 8, 0})
		rgb |= static_cast<unsigned>(std::lround(((a >> shift) & 255) * (1 - cycle(step)) +
			((b >> shift) & 255) * cycle(step))) << shift;
	return rgb;
}

inline Frame render(const Config& config, int64_t elapsedMs)
{
	Frame frame{};
	const double t = (elapsedMs % config.periodMs) / static_cast<double>(config.periodMs);
	for (int i = 0; i < ledCount; ++i)
	{
		unsigned rgb = config.colors[i];
		if (!rgb) // Explicitly disabled pixels stay dark even in a color effect.
			continue;
		const int x = i >= barSize ? 0 : (config.reversed ? barSize - i - 1 : i);
		const double position = x / static_cast<double>(barSize);
		double gain = 1.0;
		switch (i < barSize ? config.top : config.buttons)
		{
		case Effect::Fixed:
			break;
		case Effect::Breathe:
			gain = 0.10 + 0.90 * pulse(t);
			break;
		case Effect::Wave:
			gain = 0.06 + 0.94 * pulse(t - position);
			break;
		case Effect::Comet:
		{
			const double tail = cycle(t - position) * barSize;
			gain = std::max(std::exp(-tail * 0.85), std::max(0.0, 1.0 - (barSize - tail) * 1.6));
			break;
		}
		case Effect::Scanner:
			gain = std::max(0.0, 1.0 - std::abs(x - (barSize - 1) * (1.0 - pulse(t))) / 2.2);
			break;
		case Effect::Ripple:
			gain = 0.06 + 0.94 * pulse(t - std::abs(x - 3.5) / 4.0);
			break;
		case Effect::Rainbow:
			rgb = gradient(t - position, {0x140000, 0x141400, 0x001400, 0x001414, 0x000014, 0x140014});
			break;
		case Effect::Aurora:
			rgb = gradient(t - position * 0.48, {0x060014, 0x010914, 0x00140c, 0x001414, 0x000514, 0x0e0014});
			gain = 0.35 + 0.65 * pulse(2 * t + position);
			break;
		case Effect::Sunset:
			rgb = gradient(t - position * 0.65, {0x100012, 0x140008, 0x140300, 0x140d01, 0x140400, 0x13000b});
			break;
		}

		// An all-zero frame cuts power to the strip. Keep one step at
		// the dimmest point, even if only one animated pixel is enabled.
		const auto peak = std::max({rgb >> 16, (rgb >> 8) & 255, rgb & 255});
		const auto scale = std::max(1.0 / peak, gain * config.brightness / 100);
		// The bar and face buttons use GRB, the shoulders use RGB.
		auto level = [&](int shift) {
			return static_cast<uint8_t>(std::lround(((rgb >> shift) & 255) * scale));
		};
		frame[3 * i] = level(i < 10 ? 8 : 16);
		frame[3 * i + 1] = level(i < 10 ? 16 : 8);
		frame[3 * i + 2] = level(0);
	}
	return frame;
}
}
