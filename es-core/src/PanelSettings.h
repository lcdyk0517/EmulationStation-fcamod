#pragma once

#include "Settings.h"
#include "darsos_color.h"
#include <array>

namespace PanelSettings
{
	struct Control
	{
		const char* key;
		const char* label;
		int low, high, step, standard;
		const char* unit;
	};

	// Percent gives the 0.01 precision of the RK3562 fine adjustment.
	constexpr Control controls[] = {
		{ "PanelKelvin", "COLOR TEMPERATURE", 3000, 9000, 100, 6500, "K" },
		{ "PanelGammaR", "GAMMA R", 60, 150, 1, 100, "%" },
		{ "PanelGammaG", "GAMMA G", 60, 150, 1, 100, "%" },
		{ "PanelGammaB", "GAMMA B", 60, 150, 1, 100, "%" },
		{ "PanelContrast", "PANEL CONTRAST", 0, 100, 1, 50, "%" },
		{ "PanelBlack", "PANEL BLACK LEVEL", 0, 100, 1, 50, "%" },
		{ "PanelSaturation", "PANEL SATURATION", 0, 100, 1, 50, "%" },
		{ "PanelHue", "PANEL HUE", 0, 100, 1, 50, "%" }
	};

	using Values = std::array<int, sizeof(controls) / sizeof(controls[0])>;

	inline Values read(bool defaults = false)
	{
		Values v;
		for (size_t i = 0; i < v.size(); ++i)
		{
			const auto& c = controls[i];
			int n = defaults ? c.standard : Settings::getInstance()->getInt(c.key);
			v[i] = n < c.low || n > c.high || (n - c.low) % c.step ? c.standard : n;
		}
		return v;
	}

	inline bool apply(const Values& v)
	{
		return DarsosColor::apply(v[1], v[2], v[3], v[0], v[4], v[5], v[6], v[7]);
	}
}
