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

	// Writes a standard OpenEXR 2.0 scanline uncompressed FLOAT32 RGBA file (linear RGB + straight Alpha)
	inline std::vector<std::uint8_t> EncodeLinearRgbaExr(const std::uint8_t* rgba, int width, int height)
	{
		std::vector<std::uint8_t> out;
		if (!rgba || width <= 0 || height <= 0)
			return out;

		auto pushU32 = [&](std::uint32_t v) {
			for (int i = 0; i < 4; ++i) out.push_back(std::uint8_t((v >> (i * 8)) & 0xFF));
		};
		auto pushI32 = [&](std::int32_t v) { pushU32(static_cast<std::uint32_t>(v)); };
		auto pushU64 = [&](std::uint64_t v) {
			for (int i = 0; i < 8; ++i) out.push_back(std::uint8_t((v >> (i * 8)) & 0xFF));
		};
		auto pushF32 = [&](float f) {
			std::uint32_t u = 0;
			std::memcpy(&u, &f, 4);
			pushU32(u);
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

		// Magic number (0x762f3101) + version 2 (scanline, single-part)
		pushU32(20000630u);
		pushU32(2u);

		// channels attribute (alphabetical order required by OpenEXR spec: A, B, G, R)
		std::vector<std::uint8_t> chlist;
		for (const char* ch : {"A", "B", "G", "R"})
		{
			chlist.push_back(static_cast<std::uint8_t>(ch[0]));
			chlist.push_back(0);
			// pixelType = 2 (FLOAT32), pLinear = 0, reserved[3] = 0, xSampling = 1, ySampling = 1
			const std::uint8_t desc[16] = {2,0,0,0, 0,0,0,0, 1,0,0,0, 1,0,0,0};
			chlist.insert(chlist.end(), desc, desc + 16);
		}
		chlist.push_back(0); // end of chlist
		writeAttr("channels", "chlist", chlist);

		// compression = 0 (NO_COMPRESSION)
		writeAttr("compression", "compression", {0});

		// dataWindow & displayWindow (box2i: xMin, yMin, xMax, yMax)
		auto makeBox2i = [&](int x0, int y0, int x1, int y1) {
			std::vector<std::uint8_t> b(16);
			const std::int32_t vals[4] = {x0, y0, x1, y1};
			std::memcpy(b.data(), vals, 16);
			return b;
		};
		const auto box = makeBox2i(0, 0, width - 1, height - 1);
		writeAttr("dataWindow", "box2i", box);
		writeAttr("displayWindow", "box2i", box);

		// lineOrder = 0 (INCREASING_Y)
		writeAttr("lineOrder", "lineOrder", {0});

		// pixelAspectRatio = 1.0f
		std::vector<std::uint8_t> f1(4);
		float one = 1.0f;
		std::memcpy(f1.data(), &one, 4);
		writeAttr("pixelAspectRatio", "float", f1);

		// screenWindowCenter = (0.0f, 0.0f)
		std::vector<std::uint8_t> v2(8, 0);
		writeAttr("screenWindowCenter", "v2f", v2);
		writeAttr("screenWindowWidth", "float", f1);

		// End of header
		out.push_back(0);

		// Scanline offset table (height * uint64)
		const std::size_t tableOffset = out.size();
		const std::uint64_t scanlineDataBytes = static_cast<std::uint64_t>(width) * 4u * 4u;
		const std::uint64_t scanlineRecordBytes = 8u + scanlineDataBytes;
		const std::uint64_t firstScanlineOffset = static_cast<std::uint64_t>(tableOffset) + static_cast<std::uint64_t>(height) * 8u;
		for (int y = 0; y < height; ++y)
			pushU64(firstScanlineOffset + static_cast<std::uint64_t>(y) * scanlineRecordBytes);

		// Scanline pixel blocks: y (int32), pixelDataSize (int32), planar A, B, G, R float32
		for (int y = 0; y < height; ++y)
		{
			pushI32(y);
			pushI32(static_cast<std::int32_t>(scanlineDataBytes));
			const std::uint8_t* row = rgba + static_cast<std::size_t>(y) * width * 4;
			// A channel
			for (int x = 0; x < width; ++x) pushF32(float(row[x * 4 + 3]) / 255.0f);
			// B channel (linear)
			for (int x = 0; x < width; ++x) pushF32(SrgbByteToLinear(row[x * 4 + 2]));
			// G channel (linear)
			for (int x = 0; x < width; ++x) pushF32(SrgbByteToLinear(row[x * 4 + 1]));
			// R channel (linear)
			for (int x = 0; x < width; ++x) pushF32(SrgbByteToLinear(row[x * 4 + 0]));
		}
		return out;
	}
}
