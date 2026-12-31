#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <string>
#include <vector>

namespace CppProject::Render
{
	inline float SrgbByteToLinear(std::uint8_t c)
	{
		const float s = float(c) / 255.0f;
		return s <= 0.04045f ? (s / 12.92f) : std::pow((s + 0.055f) / 1.055f, 2.4f);
	}

	inline float DecodeHalfToFloat(std::uint16_t h)
	{
		const std::uint32_t sign = (std::uint32_t(h & 0x8000u) << 16);
		const std::uint32_t exp = (h >> 10) & 0x1Fu;
		const std::uint32_t mant = h & 0x03FFu;
		std::uint32_t bits = 0;
		if (exp == 0)
		{
			if (mant == 0)
				bits = sign;
			else
			{
				float v = std::ldexp(float(mant), -24);
				return (h & 0x8000u) ? -v : v;
			}
		}
		else if (exp == 31)
			bits = sign | 0x7F800000u | (mant << 13);
		else
			bits = sign | ((exp + 112u) << 23) | (mant << 13);
		float out = 0.0f;
		std::memcpy(&out, &bits, 4);
		return out;
	}

	// Writes a standard OpenEXR 2.0 scanline uncompressed FLOAT32 RGBA file from linear RGBA32F pixels (preserving HDR > 1.0)
	template <typename ReadPixel>
	inline std::vector<std::uint8_t> EncodeExrPixels(int width, int height, ReadPixel readPixel)
	{
		std::vector<std::uint8_t> out;
		if (width <= 0 || width > 0x7FFFFFFF / 16 || height <= 0)
			return out;

		auto pushU32 = [&](std::uint32_t v) {
			for (int i = 0; i < 4; ++i) out.push_back(std::uint8_t((v >> (i * 8)) & 0xFF));
		};
		auto pushI32 = [&](std::int32_t v) { pushU32(static_cast<std::uint32_t>(v)); };
		auto pushU64 = [&](std::uint64_t v) {
			for (int i = 0; i < 8; ++i) out.push_back(std::uint8_t((v >> (i * 8)) & 0xFF));
		};
		auto pushStr = [&](const char* s) {
			while (*s) out.push_back(static_cast<std::uint8_t>(*s++));
			out.push_back(0);
		};
		auto writeAttr = [&](const char* name, const char* type, const std::vector<std::uint8_t>& payload) {
			pushStr(name);
			pushStr(type);
			pushI32(static_cast<std::int32_t>(payload.size()));
			out.insert(out.end(), payload.begin(), payload.end());
		};

		pushU32(20000630u);
		pushU32(2u);

		std::vector<std::uint8_t> chlist;
		for (const char* ch : {"A", "B", "G", "R"})
		{
			chlist.push_back(static_cast<std::uint8_t>(ch[0]));
			chlist.push_back(0);
			const std::uint8_t desc[16] = {2,0,0,0, 0,0,0,0, 1,0,0,0, 1,0,0,0};
			chlist.insert(chlist.end(), desc, desc + 16);
		}
		chlist.push_back(0);
		writeAttr("channels", "chlist", chlist);
		writeAttr("compression", "compression", {0});

		auto makeBox2i = [&](int x0, int y0, int x1, int y1) {
			std::vector<std::uint8_t> b(16);
			const std::int32_t vals[4] = {x0, y0, x1, y1};
			std::memcpy(b.data(), vals, 16);
			return b;
		};
		const auto box = makeBox2i(0, 0, width - 1, height - 1);
		writeAttr("dataWindow", "box2i", box);
		writeAttr("displayWindow", "box2i", box);
		writeAttr("lineOrder", "lineOrder", {0});

		std::vector<std::uint8_t> f1(4);
		float one = 1.0f;
		std::memcpy(f1.data(), &one, 4);
		writeAttr("pixelAspectRatio", "float", f1);
		std::vector<std::uint8_t> v2(8, 0);
		writeAttr("screenWindowCenter", "v2f", v2);
		writeAttr("screenWindowWidth", "float", f1);
		out.push_back(0);

		const std::size_t tableOffset = out.size();
		const std::uint64_t scanlineDataBytes = static_cast<std::uint64_t>(width) * 4u * 4u;
		const std::uint64_t scanlineRecordBytes = 8u + scanlineDataBytes;
		const std::uint64_t firstScanlineOffset = static_cast<std::uint64_t>(tableOffset) + static_cast<std::uint64_t>(height) * 8u;
		const std::uint64_t totalBytes = firstScanlineOffset + static_cast<std::uint64_t>(height) * scanlineRecordBytes;
		if (totalBytes > out.max_size()) return {};
		out.reserve(static_cast<std::size_t>(totalBytes));
		for (int y = 0; y < height; ++y)
			pushU64(firstScanlineOffset + static_cast<std::uint64_t>(y) * scanlineRecordBytes);

		out.resize(static_cast<std::size_t>(totalBytes));
		auto* dst = out.data() + static_cast<std::size_t>(firstScanlineOffset);
		auto writeU32 = [&](std::uint32_t v) {
			for (int i = 0; i < 4; ++i) *dst++ = std::uint8_t((v >> (i * 8)) & 0xFF);
		};
		for (int y = 0; y < height; ++y)
		{
			writeU32(static_cast<std::uint32_t>(y));
			writeU32(static_cast<std::uint32_t>(scanlineDataBytes));
			const std::size_t row = static_cast<std::size_t>(y) * width * 4;
			for (int c = 3; c >= 0; --c)
				for (int x = 0; x < width; ++x)
				{
					float f = readPixel(row + static_cast<std::size_t>(x) * 4 + c, c);
					if (!std::isfinite(f)) f = 0.0f;
					std::uint32_t u = 0;
					std::memcpy(&u, &f, 4);
					writeU32(u);
				}
		}
		return out;
	}

	inline std::vector<std::uint8_t> EncodeLinearFloatRgbaExr(const float* rgbaFloat, int width, int height)
	{
		if (!rgbaFloat) return {};
		return EncodeExrPixels(width, height, [&](std::size_t i, int) { return rgbaFloat[i]; });
	}

	inline std::vector<std::uint8_t> EncodeLinearHalfRgbaExr(const std::uint16_t* rgbaHalf, int width, int height)
	{
		if (!rgbaHalf) return {};
		return EncodeExrPixels(width, height, [&](std::size_t i, int) { return DecodeHalfToFloat(rgbaHalf[i]); });
	}

	// Writes a standard OpenEXR 2.0 scanline uncompressed FLOAT32 RGBA file (linear RGB + straight Alpha)
	inline std::vector<std::uint8_t> EncodeLinearRgbaExr(const std::uint8_t* rgba, int width, int height)
	{
		if (!rgba || width <= 0 || height <= 0)
			return {};
		float linear[256];
		for (unsigned i = 0; i < 256; ++i)
			linear[i] = SrgbByteToLinear(static_cast<std::uint8_t>(i));
		return EncodeExrPixels(width, height, [&](std::size_t i, int c) {
			return c == 3 ? float(rgba[i]) / 255.0f : linear[rgba[i]];
		});
	}
}
