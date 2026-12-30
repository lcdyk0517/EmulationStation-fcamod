// Run on a host with: c++ -std=c++17 -O2 BrickLightsTest.cpp -o /tmp/brick-lights-test
#include "../src/BrickLights.h"
#include <cassert>
#include <set>

using namespace BrickLights;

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
	Config c;
	assert(!c.animated() && render(c, 0) == Frame{});
	c.colors.fill(0x140608);
	auto frame = render(c, 0);
	for (int i = 0; i < ledCount; ++i)
	{
		assert(frame[3 * i] == (i < 10 ? 6 : 20));
		assert(frame[3 * i + 1] == (i < 10 ? 20 : 6));
		assert(frame[3 * i + 2] == 8);
	}
	for (auto id : {"fixed", "breathe", "wave", "comet", "scanner", "ripple", "rainbow", "aurora", "sunset"})
	for (int period : {1600, 3200, 6400})
	for (int brightness : {25, 50, 75, 100})
	{
		c.top = effect(id);
		c.periodMs = period;
		c.brightness = brightness;
		assert(c.animated() == (c.top != Effect::Fixed));
		assert(render(c, 0) == render(c, period));
		std::set<Frame> frames;
		for (int ms = 0; ms < period; ms += 40)
		{
			auto f = render(c, ms);
			frames.insert(f);
			assert(*std::max_element(f.begin(), f.end()) <= maxLevel * brightness / 100);
			assert(std::all_of(f.begin() + 3 * ledCount, f.end(), [](int v) { return !v; }));
			c.reversed = true;
			auto mirror = render(c, ms);
			c.reversed = false;
			for (int i = 0; i < barSize; ++i)
				for (int channel = 0; channel < 3; ++channel)
					assert(f[3*i+channel] == mirror[3*(barSize-1-i)+channel]);
			Config one = c;
			one.colors.fill(0);
			one.colors[2] = 0x0a0a0a;
			auto pixel = render(one, ms);
			assert(pixel != Frame{});
			std::fill(pixel.begin() + 6, pixel.begin() + 9, 0);
			assert(pixel == Frame{});
		}
		assert((frames.size() > 1) == c.animated());
	}
	c.colors.fill(0);
	c.buttons = Effect::Aurora;
	assert(!c.animated() && render(c, 0) == Frame{});
	c.colors[9] = 0x140000;
	assert(c.animated() && render(c, 0) != render(c, 1200));

	static_assert(1 + 2 * ringSize == frameSlots);
	Config tsp;
	tsp.rings = true;
	tsp.colors[0] = 0x140608;
	tsp.top = Effect::Rainbow;
	assert(!tsp.animated());
	frame = render(tsp, 0);
	assert(frame[0] == 20 && frame[1] == 6 && frame[2] == 8);
	assert(std::all_of(frame.begin() + 3, frame.end(), [](int v) { return !v; }));

	tsp.colors.fill(0x140608);
	tsp.top = Effect::Fixed;
	frame = render(tsp, 0);
	for (int i = 1; i < frameSlots; ++i)
		assert(frame[3*i] == 6 && frame[3*i+1] == 20 && frame[3*i+2] == 8);
	for (auto id : {"breathe", "wave", "comet", "scanner", "ripple", "rainbow", "aurora", "sunset"})
	{
		tsp.top = effect(id);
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
