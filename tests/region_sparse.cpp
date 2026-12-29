#include "../CppProject/World/RegionFile.hpp"
#include <cassert>
#include <cstring>
#include <vector>

using namespace CppProject;

static void Put32(std::vector<char>& data, size_t offset, uint32_t value)
{
	for (int i = 3; i >= 0; --i)
	{
		data[offset + i] = char(value & 255);
		value >>= 8;
	}
}

int main()
{
	std::vector<char> data(7 * 4096);
	for (int i = 0; i < 5; ++i)
	{
		int slot = i * 32 + i;
		size_t offset = size_t(i + 2) * 4096;
		Put32(data, size_t(slot) * 4, uint32_t((i + 2) << 8) | 1);
		if (i == 4)
		{
			Put32(data, offset, 1);
			data[offset + 4] = char(128 | 4);
		}
		else
		{
			Put32(data, offset, 17);
			data[offset + 4] = char(i + 1);
			for (int b = 0; b < 16; ++b)
				data[offset + 5 + b] = char(b + i);
		}
	}

	size_t bytes = 8192;
	auto readAt = [&](size_t offset, char* dst, size_t length) {
		assert(offset + length <= data.size());
		std::memcpy(dst, data.data() + offset, length);
		bytes += length;
		return true;
	};

	for (int slot : {0, 33, 66, 99, 132, 1023})
	{
		std::vector<char> payload;
		RegionRecord dense, sparse;
		auto expected = ReadRegionRecord(data.data(), data.size(), slot, dense);
		assert(ReadSparseRegionRecord(data.data(), data.size(), slot, sparse, payload, readAt) == expected);
		if (expected != RegionRecord::VALID)
			continue;
		assert(dense.slot == sparse.slot && dense.compression == sparse.compression &&
			dense.external == sparse.external && dense.size == sparse.size);
		if (!dense.external)
			assert(std::memcmp(dense.data, sparse.data, dense.size) == 0);
		else
			assert(!sparse.data && payload.empty());
	}
	assert(bytes == 8192 + 5 * 5 + 4 * 16);
}
