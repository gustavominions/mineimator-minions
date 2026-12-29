#pragma once
#include "PackedPalette.hpp"
#include <cstddef>
#include <cstdint>

namespace CppProject
{
	inline size_t LegacyBiomeCount(size_t count, bool intArray)
	{
		if (intArray)
			return count == 256 || count == 1024 ? count : 0;

		return count >= 256 ? 256 : 0;
	}

	struct LegacyBiomeRange
	{
		size_t offset, count;
	};

	inline LegacyBiomeRange LegacySectionBiomes(size_t count, int64_t sectionY)
	{
		if (count == 256)
			return { 0, 256 };

		if (count == 1024 && sectionY >= 0 && sectionY < 16)
			return { size_t(sectionY) * 64, 64 };

		return { 0, 0 };
	}

	inline unsigned BiomeSampleIndex(size_t count, unsigned x, unsigned y, unsigned z)
	{
		return count == 64 ? SectionBiomeIndex(x, y, z) : z * 16 + x;
	}

	inline uint16_t LegacyBlockId(uint8_t low, uint8_t high, bool odd)
	{
		return uint16_t(low) | (uint16_t((high >> (odd ? 4 : 0)) & 15) << 8);
	}
}
