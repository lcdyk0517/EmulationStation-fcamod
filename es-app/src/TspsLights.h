#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <string>

namespace TspsLights
{
// One RGB logo followed by two GRB rings.
constexpr int ringSize = 8;
constexpr int frameSlots = 1 + 2 * ringSize;
using Frame = std::array<uint8_t, frameSlots * 3>;
constexpr unsigned maxLevel = 20;

// User RGB is 0..255. Presets and the wire format use the lower LED limit.
inline unsigned scaleRgb(unsigned rgb, unsigned from, unsigned to)
{
	unsigned result = 0;
	for (int shift : {16, 8, 0})
		result |= ((((rgb >> shift) & 255) * to + from / 2) / from) << shift;
	return result;
}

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
	std::array<unsigned, frameSlots> colors{};
	Effect ringEffect = Effect::Fixed;
	int periodMs = 3200;
	int brightness = 100;
	bool reversed = false;

	bool animated() const
	{
		for (int i = 1; i < frameSlots; ++i)
			if (colors[i] && ringEffect != Effect::Fixed)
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
	constexpr int width = ringSize;
	for (int i = 0; i < frameSlots; ++i)
	{
		unsigned rgb = config.colors[i];
		if (!rgb)
			continue;
		const int index = i ? (i - 1) % ringSize : 0;
		const int x = config.reversed ? width - index - 1 : index;
		const double position = x / static_cast<double>(width);
		double gain = 1.0;
		switch (i ? config.ringEffect : Effect::Fixed)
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
			const double tail = cycle(t - position) * width;
			gain = std::max(std::exp(-tail * 0.85), std::max(0.0, 1.0 - (width - tail) * 1.6));
			break;
		}
		case Effect::Scanner:
			gain = std::max(0.0, 1.0 - std::abs(x - (width - 1) * (1.0 - pulse(t))) / 2.2);
			break;
		case Effect::Ripple:
			gain = 0.06 + 0.94 * pulse(t - std::abs(x - (width - 1) * 0.5) / (width * 0.5));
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

		// An all-zero frame blanks the strip. Keep one step at
		// the dimmest point, even if only one animated pixel is enabled.
		const auto peak = std::max({rgb >> 16, (rgb >> 8) & 255, rgb & 255});
		const auto scale = std::max(1.0 / peak, gain * config.brightness / 100);
		const bool grb = i != 0;
		auto level = [&](int shift) {
			return static_cast<uint8_t>(std::lround(((rgb >> shift) & 255) * scale));
		};
		frame[3 * i] = level(grb ? 8 : 16);
		frame[3 * i + 1] = level(grb ? 16 : 8);
		frame[3 * i + 2] = level(0);
	}
	return frame;
}
}
