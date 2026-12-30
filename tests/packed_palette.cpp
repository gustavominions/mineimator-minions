#include "../CppProject/World/PackedPalette.hpp"
#include "../CppProject/World/LegacyChunk.hpp"
#include <algorithm>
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
				std::vector<uint16_t> mapped(count);
				std::vector<uint8_t> states(count);
				size_t seen = 0;
				bool transparent = false;
				assert(ForEachPaletteIndex(data.data(), data.size(), count, paletteSize, minBits, padded,
					[&](size_t b, uint16_t index) {
						assert(b == seen++);
						mapped[b] = uint16_t(index * 97u + 31u);
						states[b] = uint8_t(((index & 7) << 4) | std::min(size_t(15), b % 31));
						transparent |= bool(index & 1);
					}));
				assert(seen == count);
				bool expectedTransparent = false;
				for (size_t b = 0; b < count; ++b)
				{
					assert(mapped[b] == uint16_t(input[b] * 97u + 31u));
					assert(states[b] == uint8_t(((input[b] & 7) << 4) | std::min(size_t(15), b % 31)));
					expectedTransparent |= bool(input[b] & 1);
				}
				assert(transparent == expectedTransparent);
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
	assert(LegacyBiomeCount(256, false) == 256);
	assert(LegacyBiomeCount(256, true) == 256);
	assert(LegacyBiomeCount(1024, true) == 1024);
	assert(LegacyBiomeCount(1024, false) == 256);
	for (size_t length : { size_t(0), size_t(255), size_t(257), size_t(1023), size_t(1025) })
		assert(!LegacyBiomeCount(length, true));

	std::vector<uint16_t> columns(256), cells(1024);
	for (size_t i = 0; i < columns.size(); i++)
		columns[i] = uint16_t(i + 17);
	for (size_t i = 0; i < cells.size(); i++)
		cells[i] = uint16_t(i + 31);

	for (int sectionY = 0; sectionY < 16; sectionY++)
	{
		auto columnRange = LegacySectionBiomes(columns.size(), sectionY);
		auto cellRange = LegacySectionBiomes(cells.size(), sectionY);
		assert(columnRange.offset == 0 && columnRange.count == 256);
		assert(cellRange.offset == size_t(sectionY) * 64 && cellRange.count == 64);

		for (unsigned y = 0; y < 16; y++)
		for (unsigned z = 0; z < 16; z++)
		for (unsigned x = 0; x < 16; x++)
		{
			assert(columns[columnRange.offset + BiomeSampleIndex(columnRange.count, x, y, z)] ==
				columns[z * 16 + x]);
			unsigned height = unsigned(sectionY) * 16 + y;
			assert(cells[cellRange.offset + BiomeSampleIndex(cellRange.count, x, y, z)] ==
				cells[(height / 4) * 16 + (z / 4) * 4 + x / 4]);
		}
	}

	assert(!LegacySectionBiomes(1024, -1).count);
	assert(!LegacySectionBiomes(1024, 16).count);
	assert(!LegacySectionBiomes(255, 0).count);

	for (unsigned low = 0; low < 256; low++)
	for (unsigned high = 0; high < 256; high++)
	{
		assert(LegacyBlockId(low, high, false) == low + (high % 16) * 256);
		assert(LegacyBlockId(low, high, true) == low + (high / 16) * 256);
	}

}
