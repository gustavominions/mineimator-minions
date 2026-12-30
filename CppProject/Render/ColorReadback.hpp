#pragma once
#include <cstdint>

namespace CppProject::ColorReadback
{
	inline std::uint8_t ToByte(float value)
	{
		if (!(value > 0.f))
			return 0;
		if (value >= 1.f)
			return 255;
		return static_cast<std::uint8_t>(value * 255.f);
	}
}
