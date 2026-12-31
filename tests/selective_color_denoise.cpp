#include "Render/SelectiveColorGrade.hpp"

#include <cassert>
#include <cmath>
#include <vector>

using namespace CppProject::Render;

int main()
{
	// RGB <-> HSL roundtrip
	const auto hsl = RgbToHsl(1.0, 0.0, 0.0);
	assert(std::abs(hsl[0] - 0.0) < 1e-6 && std::abs(hsl[1] - 1.0) < 1e-6 && std::abs(hsl[2] - 0.5) < 1e-6);
	const auto rgb = HslToRgb(hsl[0], hsl[1], hsl[2]);
	assert(std::abs(rgb[0] - 1.0) < 1e-6 && std::abs(rgb[1]) < 1e-6 && std::abs(rgb[2]) < 1e-6);

	// Selective HSL shifts red -> green, leaves pure blue untouched
	SelectiveHslParams p;
	p.targetHueDeg = 0.0;
	p.hueWidthDeg = 20.0;
	p.featherDeg = 10.0;
	p.hueShiftDeg = 120.0;
	const auto shiftedRed = ApplySelectiveHsl(1.0, 0.0, 0.0, p);
	assert(shiftedRed[1] > 0.99 && shiftedRed[0] < 0.01);
	const auto untouchedBlue = ApplySelectiveHsl(0.0, 0.0, 1.0, p);
	assert(std::abs(untouchedBlue[2] - 1.0) < 1e-9 && std::abs(untouchedBlue[0]) < 1e-9);

	// Bilateral denoiser smooths small noise while preserving strong edges
	std::vector<std::uint8_t> img(6 * 6 * 4, 255);
	for (int y = 0; y < 6; ++y)
		for (int x = 0; x < 6; ++x)
		{
			auto* px = &img[(y * 6 + x) * 4];
			const std::uint8_t v = x < 3 ? (x == 1 && y == 3 ? 35 : 20) : 230;
			px[0] = px[1] = px[2] = v;
			px[3] = 255;
		}
	DenoiseRgbaBilateral(img.data(), 6, 6, 1.0, 1, 0.15);
	// Noisy pixel at (1,3) moves toward 20, while sharp edge at (3,3) stays near 230
	assert(img[(3 * 6 + 1) * 4] < 32);
	assert(img[(3 * 6 + 3) * 4] > 220);
	return 0;
}
