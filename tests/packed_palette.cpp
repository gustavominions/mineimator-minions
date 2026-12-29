#include "../CppProject/World/PackedPalette.hpp"
#include <cassert>
#include <random>
#include <vector>

using namespace CppProject;

static std::vector<int64_t> Encode(const std::vector<uint16_t>& input, unsigned bits, bool padded)
{
	size_t count = input.size();
	unsigned perWord = 64 / bits;
	std::vector<uint64_t> data(padded ? (count + perWord - 1) / perWord : (count * bits + 63) / 64);
	for (size_t i = 0; i < count; i++)
	{
		size_t bit = padded ? i / perWord * 64 + (i % perWord) * bits : i * bits;
		for (unsigned n = 0; n < bits; n++)
			if (input[i] & (uint64_t(1) << n))
				data[(bit + n) / 64] |= uint64_t(1) << ((bit + n) % 64);
	}

	return std::vector<int64_t>(data.begin(), data.end());
}

int main()
{
	std::mt19937 random(123456);
	for (bool padded : { false, true })
	for (auto count : { size_t(64), size_t(4096) })
	for (unsigned bits = 1; bits <= 16; bits++)
	{
		const unsigned minBits = count == 64 ? 1 : 4;
		if (bits < minBits)
			continue;

		std::vector<uint16_t> input(count), decoded(count);
		for (unsigned paletteSize : { 1u << bits, (1u << (bits - 1)) + 1u })
		{
			for (unsigned i = 0; i < 8; i++)
			{
				for (auto& value : input)
					value = uint16_t(random() % paletteSize);

				const auto data = Encode(input, bits, padded);
				assert(DecodePaletteIndices(data.data(), data.size(), decoded.data(), count, paletteSize, minBits, padded));
				assert(input == decoded);
				assert(!DecodePaletteIndices(data.data(), data.size() - 1, decoded.data(), count, paletteSize, minBits, padded));
				assert(!DecodePaletteIndices(data.data(), data.size() + 1, decoded.data(), count, paletteSize, minBits, padded));
			}
		}
	}

	// indices in unused padding bits must not be read
	std::vector<uint16_t> input(64, 2), decoded(64);
	auto data = Encode(input, 5, true);
	data[0] |= int64_t(uint64_t(15) << 60);
	assert(DecodePaletteIndices(data.data(), data.size(), decoded.data(), 64, 17, 1, true));
	assert(input == decoded);
	input[0] = 31;
	data = Encode(input, 5, true);
	assert(!DecodePaletteIndices(data.data(), data.size(), decoded.data(), 64, 17, 1, true));
	assert(!DecodePaletteIndices(data.data(), data.size(), decoded.data(), 64, 0, 1, true));
	assert(!DecodePaletteIndices(data.data(), data.size(), decoded.data(), 64, 65537, 1, true));

	for (unsigned y = 0; y < 16; y++)
	for (unsigned z = 0; z < 16; z++)
	for (unsigned x = 0; x < 16; x++)
		assert(SectionBiomeIndex(x, y, z) == (y / 4) * 16 + (z / 4) * 4 + x / 4);
}
