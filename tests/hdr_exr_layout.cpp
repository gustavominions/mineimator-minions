#include "Render/HdrExrWriter.hpp"

#include <array>
#include <cassert>
#include <cmath>
#include <cstring>
#include <limits>
#include <map>
#include <string>
#include <vector>

using Bytes = std::vector<std::uint8_t>;

struct Reader
{
	const Bytes& bytes;
	std::size_t pos = 0;

	std::uint64_t read(unsigned count)
	{
		assert(count <= 8 && pos <= bytes.size() && count <= bytes.size() - pos);
		std::uint64_t value = 0;
		for (unsigned i = 0; i < count; ++i)
			value |= std::uint64_t(bytes[pos++]) << (8u * i);
		return value;
	}

	std::string string()
	{
		std::string value;
		while (auto byte = read(1))
			value.push_back(static_cast<char>(byte));
		return value;
	}

	float floating()
	{
		const auto bits = static_cast<std::uint32_t>(read(4));
		float value;
		std::memcpy(&value, &bits, sizeof(value));
		return value;
	}
};

struct Attribute
{
	std::string type;
	Bytes bytes;
};

static std::vector<float> decode(const Bytes& bytes, int width, int height)
{
	Reader in{bytes};
	assert(in.read(4) == 20000630);
	assert(in.read(4) == 2);
	std::map<std::string, Attribute> attrs;
	for (auto name = in.string(); !name.empty(); name = in.string())
	{
		auto type = in.string();
		auto size = in.read(4);
		assert(size <= bytes.size() - in.pos);
		Bytes payload(bytes.begin() + in.pos, bytes.begin() + in.pos + size);
		in.pos += size;
		assert(attrs.emplace(name, Attribute{type, payload}).second);
	}
	assert(attrs.size() == 8);
	auto attribute = [&](const char* name, const char* type, std::size_t size) {
		const auto& attr = attrs.at(name);
		assert(attr.type == type && attr.bytes.size() == size);
		return Reader{attr.bytes};
	};

	auto channels = attribute("channels", "chlist", 73);
	for (const auto* name : {"A", "B", "G", "R"})
	{
		assert(channels.string() == name);
		assert(channels.read(4) == 2); // FLOAT
		assert(channels.read(4) == 0); // pLinear and three reserved bytes
		assert(channels.read(4) == 1 && channels.read(4) == 1);
	}
	assert(channels.string().empty() && channels.pos == channels.bytes.size());
	assert(attribute("compression", "compression", 1).read(1) == 0);
	assert(attribute("lineOrder", "lineOrder", 1).read(1) == 0);
	for (const auto* name : {"dataWindow", "displayWindow"})
	{
		auto box = attribute(name, "box2i", 16);
		assert(box.read(4) == 0 && box.read(4) == 0);
		assert(box.read(4) == static_cast<unsigned>(width - 1));
		assert(box.read(4) == static_cast<unsigned>(height - 1));
	}
	assert(attribute("pixelAspectRatio", "float", 4).floating() == 1.0f);
	assert(attribute("screenWindowWidth", "float", 4).floating() == 1.0f);
	auto center = attribute("screenWindowCenter", "v2f", 8);
	assert(center.floating() == 0.0f && center.floating() == 0.0f);

	std::vector<std::uint64_t> offsets;
	const auto first = in.pos + std::size_t(height) * 8;
	for (int y = 0; y < height; ++y)
	{
		const auto offset = in.read(8);
		assert(offset == first + std::uint64_t(y) * (8 + 16 * width));
		offsets.push_back(offset);
	}
	std::vector<float> pixels(std::size_t(width) * height * 4);
	for (int y = 0; y < height; ++y)
	{
		assert(in.pos == offsets[y]);
		assert(in.read(4) == static_cast<unsigned>(y));
		assert(in.read(4) == static_cast<unsigned>(width * 16));
		for (unsigned channel : {3u, 2u, 1u, 0u})
			for (int x = 0; x < width; ++x)
				pixels[(std::size_t(y) * width + x) * 4 + channel] = in.floating();
	}
	assert(in.pos == bytes.size());
	return pixels;
}

int main()
{
	using namespace CppProject::Render;
	const std::array<float, 24> wide = {
		-0.5f, 2.0f, 0.125f, 0.125f,
		65504.0f, -16.0f, 123.0f, 0.5f,
		0.0f, 0.25f, 7.0f, 1.0f,
		8.0f, 32.0f, -1.0f, 0.75f,
		-7.0f, 99.0f, 0.375f, 0.25f,
		0.5f, -2.0f, 15.0f, -0.0f
	};
	const auto pixels = decode(EncodeLinearFloatRgbaExr(wide.data(), 3, 2), 3, 2);
	assert(std::equal(pixels.begin(), pixels.end(), wide.begin()));
	assert(std::signbit(pixels.back()));

	const std::array<std::uint16_t, 8> half = {
		0x3c00, 0xc000, 0x7bff, 0x3400,
		0x0001, 0x8001, 0x8000, 0x3800
	};
	const auto decoded = decode(EncodeLinearHalfRgbaExr(half.data(), 1, 2), 1, 2);
	const std::vector<float> expected = {
		1.0f, -2.0f, 65504.0f, 0.25f,
		0x1p-24f, -0x1p-24f, -0.0f, 0.5f
	};
	assert(decoded == expected && std::signbit(decoded[6]));

	const std::array<std::uint8_t, 8> srgb = {128, 64, 255, 128, 0, 255, 128, 0};
	const auto linear = decode(EncodeLinearRgbaExr(srgb.data(), 2, 1), 2, 1);
	const std::array<float, 8> reference = {0.2158605f, 0.0512695f, 1.0f, 128.0f / 255,
		0.0f, 1.0f, 0.2158605f, 0.0f};
	for (std::size_t i = 0; i < linear.size(); ++i)
		assert(std::abs(linear[i] - reference[i]) < 1e-6f);

	const std::array<float, 4> nonfinite = {
		std::numeric_limits<float>::infinity(), -std::numeric_limits<float>::infinity(),
		std::numeric_limits<float>::quiet_NaN(), 0.25f
	};
	assert(decode(EncodeLinearFloatRgbaExr(nonfinite.data(), 1, 1), 1, 1) ==
		(std::vector<float>{0.0f, 0.0f, 0.0f, 0.25f}));
	assert(EncodeLinearFloatRgbaExr(nullptr, 1, 1).empty());
	assert(EncodeLinearHalfRgbaExr(half.data(), 0, 1).empty());
	assert(EncodeLinearRgbaExr(srgb.data(), 1, -1).empty());
}
