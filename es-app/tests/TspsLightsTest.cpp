// Run on a host with: c++ -std=c++17 -O2 TspsLightsTest.cpp -o /tmp/tsps-lights-test
#include "../src/TspsLights.h"
#include <cassert>
#include <set>

using namespace TspsLights;

int main()
{
	for (unsigned shift : {0, 8, 16})
	{
		for (unsigned channel = 0; channel <= 255; ++channel)
			assert(scaleRgb(channel << shift, 255, maxLevel) ==
				static_cast<unsigned>(std::lround(channel * maxLevel / 255.0)) << shift);
		for (unsigned channel = 0; channel <= maxLevel; ++channel)
		{
			const auto preset = channel << shift;
			assert(scaleRgb(scaleRgb(preset, maxLevel, 255), 255, maxLevel) == preset);
		}
	}
	assert(scaleRgb(0xff8000, 255, maxLevel) == 0x140a00);
	assert(scaleRgb(0xffffff, 255, maxLevel) == 0x141414);
	static_assert(sizeof(Frame) == 51);
	Frame frame{};
	static_assert(1 + 2 * ringSize == frameSlots);
	Config tsp;
	tsp.colors[0] = 0x140608;
	tsp.ringEffect = Effect::Rainbow;
	assert(!tsp.animated());
	frame = render(tsp, 0);
	assert(frame[0] == 20 && frame[1] == 6 && frame[2] == 8);
	assert(std::all_of(frame.begin() + 3, frame.end(), [](int v) { return !v; }));

	tsp.colors.fill(0x140608);
	tsp.ringEffect = Effect::Fixed;
	frame = render(tsp, 0);
	for (int i = 1; i < frameSlots; ++i)
		assert(frame[3*i] == 6 && frame[3*i+1] == 20 && frame[3*i+2] == 8);
	for (auto id : {"breathe", "wave", "comet", "scanner", "ripple", "rainbow", "aurora", "sunset"})
	{
		tsp.ringEffect = effect(id);
		assert(tsp.animated() && render(tsp, 0) != render(tsp, 480));
		assert(render(tsp, 0) == render(tsp, tsp.periodMs));
		for (int ms = 0; ms < tsp.periodMs; ms += 40)
		{
			auto f = render(tsp, ms);
			assert(std::equal(f.begin(), f.begin() + 3, frame.begin()));
			auto right = f.begin() + 3 * (1 + ringSize);
			assert(std::equal(f.begin() + 3, right, right, f.end()));
		}
	}
}
