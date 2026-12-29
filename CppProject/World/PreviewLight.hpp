#pragma once
#include <algorithm>
#include <cstddef>
#include <cstdint>

namespace CppProject
{
	template<typename State>
	inline bool KeepVaryingPreviewStates(State* states, size_t count, uint8_t first, uint8_t emission)
	{
		const uint8_t flags = first & 0xf0;
		auto compose = [&](uint8_t light) -> uint8_t { return flags | std::min(int(light) + emission, 15); };
		size_t i = count ? 1 : 0;
		while (i < count && compose(states[i].value) == first)
			++i;
		if (i == count)
			return false;

		for (size_t same = 0; same < i; ++same)
			states[same].value = first;
		for (; i < count; ++i)
			states[i].value = compose(states[i].value);
		return true;
	}
}
