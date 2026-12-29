#pragma once
#include <cstddef>
#include <cstdint>
#include <limits>

namespace CppProject
{
	template<typename Emit>
	inline bool ForEachPaletteIndex(const int64_t* data, size_t words, size_t count, size_t paletteSize, unsigned minBits, bool padded, Emit writeIndex)
	{
		if (!data || !count || !paletteSize || paletteSize > 65536 ||
			minBits > 16 || count > (std::numeric_limits<size_t>::max() - 63) / 16)
			return false;

		unsigned bits = 0;
		for (size_t n = paletteSize - 1; n; n >>= 1)
			bits++;

		if (bits < minBits)
			bits = minBits;
		if (!bits)
			bits = 1;

		unsigned perWord = 64 / bits;
		size_t expected = padded ? (count + perWord - 1) / perWord : (count * bits + 63) / 64;
		if (words != expected)
			return false;

		uint64_t mask = (uint64_t(1) << bits) - 1;
		if (padded)
		{
			size_t i = 0;
			for (size_t w = 0; w < words; w++)
			{
				uint64_t value = uint64_t(data[w]);
				for (unsigned n = 0; n < perWord && i < count; n++, i++, value >>= bits)
				{
					uint64_t index = value & mask;
					if (index >= paletteSize)
						return false;

					writeIndex(i, uint16_t(index));
				}
			}
		}
		else
		{
			size_t i = 0;
			unsigned remaining = 0;
			uint64_t carry = 0;
			for (size_t w = 0; w < words; w++)
			{
				uint64_t value = uint64_t(data[w]);
				unsigned left = 64;
				if (remaining)
				{
					uint64_t index = ((value << remaining) | carry) & mask;
					if (index >= paletteSize)
						return false;

					writeIndex(i++, uint16_t(index));
					value >>= bits - remaining;
					left -= bits - remaining;
				}

				while (left >= bits && i < count)
				{
					uint64_t index = value & mask;
					if (index >= paletteSize)
						return false;

					writeIndex(i++, uint16_t(index));
					value >>= bits;
					left -= bits;
				}

				carry = value;
				remaining = left;
			}
		}
		return true;
	}

	inline bool DecodePaletteIndices(const int64_t* data, size_t words, uint16_t* indices, size_t count, size_t paletteSize, unsigned minBits, bool padded)
	{
		return indices && ForEachPaletteIndex(data, words, count, paletteSize, minBits, padded,
			[&](size_t index, uint16_t value) { indices[index] = value; });
	}

	inline unsigned SectionBiomeIndex(unsigned x, unsigned y, unsigned z)
	{
		return ((y >> 2) << 4) | ((z >> 2) << 2) | (x >> 2);
	}
}
