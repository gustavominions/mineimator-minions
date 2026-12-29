#include "../CppProject/World/Lz4Block.hpp"
#include "../CppProject/World/RegionFile.hpp"
#include <algorithm>
#include <cassert>
#include <string>
#include <vector>

using namespace CppProject;

static std::vector<char> FromHex(const char* hex)
{
	std::vector<char> bytes;
	auto digit = [](char c) { return c <= '9' ? c - '0' : c - 'a' + 10; };
	while (*hex)
	{
		assert(hex[1]);
		bytes.push_back(char((digit(hex[0]) << 4) | digit(hex[1])));
		hex += 2;
	}
	return bytes;
}

int main()
{
	const char* samples[] = {
		"4c5a34426c6f636b150b0000000b0000009503920268656c6c6f20776f726c64"
		"4c5a34426c6f636b252200000000080000b61dd601ff014d696e656372616674206368756e6b201000ffffffffffffffdf5068756e6b20"
		"4c5a34426c6f636b15000000000000000000000000",
		"4c5a34426c6f636b150b0000000b0000009503923268656c6c6f20776f726c64"
		"4c5a34426c6f636b252200000000080000b61dd6a1ff014d696e656372616674206368756e6b201000ffffffffffffffdf5068756e6b20"
		"4c5a34426c6f636b15000000000000000000000000"
	};
	std::string expected = "hello world";
	for (int i = 0; i < 128; ++i)
		expected += "Minecraft chunk ";

	for (const auto* sample : samples)
	{
		auto bytes = FromHex(sample);
		std::vector<char> region(12288);
		region[2] = 2;
		region[3] = 1;
		region[8195] = char(bytes.size() + 1);
		region[8196] = 4;
		std::copy(bytes.begin(), bytes.end(), region.begin() + 8197);
		RegionRecord record;
		assert(ReadRegionRecord(region.data(), region.size(), 0, record) == RegionRecord::VALID);
		std::string decoded;
		assert(ReadLz4BlockStream(record.data, record.size, decoded, 64 * 1024 * 1024));
		assert(decoded == expected);

		region[8195] = 1;
		region[8196] = char(128 | 4);
		assert(ReadRegionRecord(region.data(), region.size(), 0, record) == RegionRecord::VALID);
		assert(record.external && record.compression == 4);
		assert(ReadLz4BlockStream(bytes.data(), bytes.size(), decoded, 64 * 1024 * 1024));
		assert(decoded == expected);
	}
}
