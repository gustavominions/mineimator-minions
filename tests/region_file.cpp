#include "../CppProject/World/RegionFile.hpp"
#include <cassert>
#include <random>
#include <vector>

using namespace CppProject;

static void Put32(std::vector<char>& data, size_t offset, uint32_t value)
{
	for (int i = 3; i >= 0; i--)
	{
		data[offset + i] = char(value & 255);
		value >>= 8;
	}
}

int main()
{
	std::vector<char> data(12288);
	RegionRecord record;
	auto read = [&](int slot = 0) { return ReadRegionRecord(data.data(), data.size(), slot, record); };

	assert(ReadRegionRecord(data.data(), 8191, 0, record) == RegionRecord::INVALID);
	assert(read(-1) == RegionRecord::INVALID);
	assert(read(1024) == RegionRecord::INVALID);
	assert(read() == RegionRecord::EMPTY);

	Put32(data, 0, 0x201);
	Put32(data, 8192, 5);
	for (int compression = 1; compression <= 4; compression++)
	{
		data[8196] = char(compression);
		assert(read() == RegionRecord::VALID);
		assert(record.data == data.data() + 8197 && record.size == 4 && record.slot == 0 && record.compression == compression && !record.external);
	}

	data[8196] = 5;
	assert(read() == RegionRecord::INVALID);
	data[8196] = char(0x82);
	assert(read() == RegionRecord::INVALID);

	Put32(data, 8192, 1);
	for (int compression = 1; compression <= 4; compression++)
	{
		data[8196] = char(128 | compression);
		assert(read() == RegionRecord::VALID);
		assert(record.external && !record.data && !record.size && record.slot == 0 && record.compression == compression);
	}
	data[8196] = char(0x85);
	assert(read() == RegionRecord::INVALID);
	data[8196] = 2;

	for (uint32_t length : { uint32_t(0), uint32_t(1), uint32_t(4093), uint32_t(0x80000000), uint32_t(0xffffffff) })
	{
		Put32(data, 8192, length);
		assert(read() == RegionRecord::INVALID);
	}
	Put32(data, 8192, 4092);
	assert(read() == RegionRecord::VALID);
	assert(ReadRegionRecord(data.data(), data.size() - 1, 0, record) == RegionRecord::INVALID);

	for (uint32_t location : { uint32_t(1), uint32_t(0x101), uint32_t(0x200), uint32_t(0x301), uint32_t(0xffffff01) })
	{
		Put32(data, 0, location);
		assert(read() == RegionRecord::INVALID);
	}

	Put32(data, 4092, 0x201);
	assert(read(1023) == RegionRecord::VALID && record.slot == 1023);

	std::mt19937 random(123456);
	for (int i = 0; i < 100000; i++)
	{
		Put32(data, 0, random());
		Put32(data, 8192, random());
		ReadRegionRecord(data.data(), random() % (data.size() + 1), random() % 1024, record);
	}
}
