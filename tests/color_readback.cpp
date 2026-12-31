#include "Render/ColorReadback.hpp"
#include <algorithm>
#include <cassert>
#include <cmath>
#include <cstring>
#include <limits>

using CppProject::ColorReadback::ToByte;

int main()
{
	assert(ToByte(std::numeric_limits<float>::quiet_NaN()) == 0);
	assert(ToByte(-std::numeric_limits<float>::quiet_NaN()) == 0);
	assert(ToByte(std::numeric_limits<float>::infinity()) == 255);
	assert(ToByte(-std::numeric_limits<float>::infinity()) == 0);
	assert(ToByte(-0.f) == 0);
	assert(ToByte(0.5f) == 127);
	assert(ToByte(1.f) == 255);
	for (int i = 0; i <= 255; ++i)
	{
		float boundary = i / 255.f;
		for (float value : {std::nextafter(boundary, -1.f), boundary, std::nextafter(boundary, 2.f)})
			assert(ToByte(value) == static_cast<std::uint8_t>(std::clamp(value, 0.f, 1.f) * 255.f));
	}
	std::uint32_t bits = 1;
	for (int i = 0; i < 1000000; ++i)
	{
		bits = bits * 1664525u + 1013904223u;
		float value;
		std::memcpy(&value, &bits, sizeof(value));
		if (std::isnan(value))
			assert(ToByte(value) == 0);
		else
			assert(ToByte(value) == static_cast<std::uint8_t>(std::clamp(value, 0.f, 1.f) * 255.f));
	}
}
