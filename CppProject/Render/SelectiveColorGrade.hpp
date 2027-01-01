#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <vector>

namespace CppProject::Render
{
	struct SelectiveHslParams
	{
		double targetHueDeg = 0.0;      // [0, 360)
		double hueWidthDeg = 30.0;      // half-width of hue selection
		double featherDeg = 15.0;       // soft falloff beyond width
		double minSaturation = 0.05;
		double minLuma = 0.0;
		double maxLuma = 1.0;
		double hueShiftDeg = 0.0;       // [-180, 180]
		double saturationMul = 1.0;     // [0, 3]
		double lightnessAdd = 0.0;      // [-1, 1]
	};

	inline std::array<double, 3> RgbToHsl(double r, double g, double b)
	{
		const double hi = std::max({r, g, b});
		const double lo = std::min({r, g, b});
		const double l = 0.5 * (hi + lo);
		const double d = hi - lo;
		if (d < 1e-9)
			return {0.0, 0.0, l};
		const double s = d / (1.0 - std::abs(2.0 * l - 1.0));
		double h = 0.0;
		if (hi == r) h = 60.0 * std::fmod((g - b) / d + 6.0, 6.0);
		else if (hi == g) h = 60.0 * ((b - r) / d + 2.0);
		else h = 60.0 * ((r - g) / d + 4.0);
		if (h < 0.0) h += 360.0;
		return {h, std::clamp(s, 0.0, 1.0), std::clamp(l, 0.0, 1.0)};
	}

	inline std::array<double, 3> HslToRgb(double h, double s, double l)
	{
		h = std::fmod(h, 360.0);
		if (h < 0.0) h += 360.0;
		s = std::clamp(s, 0.0, 1.0);
		l = std::clamp(l, 0.0, 1.0);
		const double c = (1.0 - std::abs(2.0 * l - 1.0)) * s;
		const double x = c * (1.0 - std::abs(std::fmod(h / 60.0, 2.0) - 1.0));
		const double m = l - 0.5 * c;
		double r = 0, g = 0, b = 0;
		if (h < 60.0) { r = c; g = x; }
		else if (h < 120.0) { r = x; g = c; }
		else if (h < 180.0) { g = c; b = x; }
		else if (h < 240.0) { g = x; b = c; }
		else if (h < 300.0) { r = x; b = c; }
		else { r = c; b = x; }
		return {std::clamp(r + m, 0.0, 1.0), std::clamp(g + m, 0.0, 1.0), std::clamp(b + m, 0.0, 1.0)};
	}

	inline std::array<double, 3> ApplySelectiveHsl(double r, double g, double b, const SelectiveHslParams& p)
	{
		const auto hsl = RgbToHsl(r, g, b);
		if (hsl[1] < p.minSaturation || hsl[2] < p.minLuma || hsl[2] > p.maxLuma)
			return {r, g, b};
		double diff = std::abs(hsl[0] - p.targetHueDeg);
		if (diff > 180.0) diff = 360.0 - diff;
		double mask = 0.0;
		if (diff <= p.hueWidthDeg)
			mask = 1.0;
		else if (p.featherDeg > 0.0 && diff < p.hueWidthDeg + p.featherDeg)
		{
			const double t = 1.0 - (diff - p.hueWidthDeg) / p.featherDeg;
			mask = t * t * (3.0 - 2.0 * t);
		}
		if (mask <= 0.0)
			return {r, g, b};
		const auto shifted = HslToRgb(
			hsl[0] + p.hueShiftDeg * mask,
			std::clamp(hsl[1] * (1.0 + (p.saturationMul - 1.0) * mask), 0.0, 1.0),
			std::clamp(hsl[2] + p.lightnessAdd * mask, 0.0, 1.0));
		return shifted;
	}

	inline void DenoiseRgbaBilateral(std::uint8_t* rgba, int width, int height, double strength = 0.5, int radius = 2, double colorSigma = 0.12)
	{
		if (!rgba || width <= 0 || height <= 0 || !(strength > 0.0) || radius <= 0)
			return;
		const double blend = std::clamp(strength, 0.0, 1.0);
		const int rad = std::clamp(radius, 1, 4);
		const double invTwoSpatial = 1.0 / (2.0 * double(rad) * double(rad));
		const double cSig = std::max(0.01, colorSigma) * 255.0;
		const double invTwoColor = 1.0 / (2.0 * cSig * cSig);

		std::vector<std::uint8_t> src(rgba, rgba + static_cast<std::size_t>(width) * height * 4);
		for (int y = 0; y < height; ++y)
		{
			for (int x = 0; x < width; ++x)
			{
				const std::size_t idx = (static_cast<std::size_t>(y) * width + x) * 4;
				if (!src[idx + 3])
					continue;
				const double cr = src[idx], cg = src[idx + 1], cb = src[idx + 2];
				double sumR = 0, sumG = 0, sumB = 0, sumW = 0;
				const int y0 = std::max(0, y - rad), y1 = std::min(height - 1, y + rad);
				const int x0 = std::max(0, x - rad), x1 = std::min(width - 1, x + rad);
				for (int ny = y0; ny <= y1; ++ny)
				{
					const double dy2 = double((ny - y) * (ny - y));
					for (int nx = x0; nx <= x1; ++nx)
					{
						const std::size_t nIdx = (static_cast<std::size_t>(ny) * width + nx) * 4;
						if (!src[nIdx + 3]) continue;
						const double nr = src[nIdx], ng = src[nIdx + 1], nb = src[nIdx + 2];
						const double dist2 = double((nx - x) * (nx - x)) + dy2;
						const double colorDist2 = (nr - cr) * (nr - cr) + (ng - cg) * (ng - cg) + (nb - cb) * (nb - cb);
						const double w = std::exp(-dist2 * invTwoSpatial - colorDist2 * invTwoColor);
						sumR += nr * w;
						sumG += ng * w;
						sumB += nb * w;
						sumW += w;
					}
				}
				if (sumW > 0.0)
				{
					const double dr = sumR / sumW, dg = sumG / sumW, db = sumB / sumW;
					rgba[idx]     = static_cast<std::uint8_t>(std::clamp(std::lround(cr * (1.0 - blend) + dr * blend), 0L, 255L));
					rgba[idx + 1] = static_cast<std::uint8_t>(std::clamp(std::lround(cg * (1.0 - blend) + dg * blend), 0L, 255L));
					rgba[idx + 2] = static_cast<std::uint8_t>(std::clamp(std::lround(cb * (1.0 - blend) + db * blend), 0L, 255L));
				}
			}
		}
	}
}
