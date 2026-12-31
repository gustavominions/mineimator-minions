#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <vector>

namespace CppProject::Render
{
	struct WaveformColumn
	{
		double minLuma = 0.0;
		double meanLuma = 0.0;
		double maxLuma = 0.0;
		double meanR = 0.0;
		double meanG = 0.0;
		double meanB = 0.0;
		std::int64_t visiblePixels = 0;
	};

	struct RgbRange
	{
		std::array<double,3> minimum{1,1,1};
		std::array<double,3> maximum{};
	};

	struct VectorscopeSummary
	{
		std::int64_t visiblePixels = 0;
		double meanCb = 0.0;
		double meanCr = 0.0;
		double meanChroma = 0.0;
		double maxChroma = 0.0;
		double skinToneAlignedRatio = 0.0;
		std::array<std::int64_t, 12> hueSectors{};
	};

	struct RenderScopes
	{
		std::vector<WaveformColumn> waveform;
		VectorscopeSummary vectorscope;
		int densitySide = 0;
		std::vector<std::int64_t> density;
		std::vector<RgbRange> rgbRange;
		std::vector<std::array<std::int64_t,256>> histogram;
	};

	template<bool CacheRgb>
	inline RenderScopes AnalyzeRgbaScopesImpl(const std::uint8_t* rgba, int width, int height, int waveformColumns, int densitySide, bool rgbParade, bool toneHistogram)
	{
		RenderScopes scopes;
		if (!rgba || width <= 0 || height <= 0)
			return scopes;
		const int cols = std::clamp(waveformColumns, 1, std::min(width, 256));
		scopes.waveform.resize(static_cast<std::size_t>(cols));
		if (rgbParade)
			scopes.rgbRange.resize(std::size_t(cols));
		if (toneHistogram)
			scopes.histogram.resize(4);
		if (densitySide > 0)
		{
			scopes.densitySide = std::clamp(densitySide, 3, 257);
			scopes.density.resize(std::size_t(scopes.densitySide) * scopes.densitySide);
		}
		for (auto& c : scopes.waveform)
			c.minLuma = 1.0;

		double sumCb = 0.0, sumCr = 0.0, sumChroma = 0.0, maxChroma = 0.0;
		std::uint32_t previousRgb = 0xffffffffu;
		double prevLuma = 0.0, prevCb = 0.0, prevCr = 0.0, prevChroma = 0.0;
		int prevSector = 0;
		bool prevSkin = false;
		std::int64_t skinAligned = 0;
		std::int64_t totalVisible = 0;
		constexpr double Pi = 3.14159265358979323846;

		for (int y = 0; y < height; ++y)
		{
			const std::uint8_t* row = rgba + static_cast<std::size_t>(y) * width * 4;
			for (int x = 0; x < width; ++x, row += 4)
			{
				const std::uint8_t alpha = row[3];
				if (!alpha)
					continue;
				const double r = row[0] / 255.0;
				const double g = row[1] / 255.0;
				const double b = row[2] / 255.0;
				double luma, cb, cr, chroma;
				if constexpr (CacheRgb)
				{
					const std::uint32_t rgb = std::uint32_t(row[0]) | (std::uint32_t(row[1]) << 8) | (std::uint32_t(row[2]) << 16);
					if (rgb != previousRgb)
					{
						previousRgb = rgb;
						prevLuma = 0.2126 * r + 0.7152 * g + 0.0722 * b;
						prevCb = -0.1146 * r - 0.3854 * g + 0.5000 * b;
						prevCr =  0.5000 * r - 0.4542 * g - 0.0458 * b;
						prevChroma = std::hypot(prevCb, prevCr);
						if (prevChroma > 0.02)
						{
							double angle = std::atan2(prevCr, prevCb) * (180.0 / Pi);
							if (angle < 0.0) angle += 360.0;
							prevSector = std::clamp(static_cast<int>(angle / 30.0), 0, 11);
							prevSkin = angle >= 108.0 && angle <= 138.0;
						}
					}
					luma = prevLuma; cb = prevCb; cr = prevCr; chroma = prevChroma;
				}
				else
				{
					luma = 0.2126 * r + 0.7152 * g + 0.0722 * b;
					cb = -0.1146 * r - 0.3854 * g + 0.5000 * b;
					cr =  0.5000 * r - 0.4542 * g - 0.0458 * b;
					chroma = std::hypot(cb, cr);
				}

				const int col = std::min(cols - 1, (x * cols) / width);
				auto& wc = scopes.waveform[static_cast<std::size_t>(col)];
				wc.minLuma = std::min(wc.minLuma, luma);
				wc.maxLuma = std::max(wc.maxLuma, luma);
				wc.meanLuma += luma;
				wc.meanR += r;
				wc.meanG += g;
				wc.meanB += b;
				++wc.visiblePixels;
				if (toneHistogram)
				{
					++scopes.histogram[0][row[0]];
					++scopes.histogram[1][row[1]];
					++scopes.histogram[2][row[2]];
					++scopes.histogram[3][(2126*row[0]+7152*row[1]+722*row[2]+5000)/10000];
				}
				if (rgbParade)
				{
					auto& range = scopes.rgbRange[std::size_t(col)];
					const double channels[]{r,g,b};
					for (int c = 0; c < 3; ++c)
					{
						range.minimum[c] = std::min(range.minimum[c], channels[c]);
						range.maximum[c] = std::max(range.maximum[c], channels[c]);
					}
				}

				if (scopes.densitySide)
				{
					const int scale = scopes.densitySide - 1;
					const int cbCode = -1146 * row[0] - 3854 * row[1] + 5000 * row[2];
					const int crCode = 5000 * row[0] - 4542 * row[1] - 458 * row[2];
					const int dx = int((std::int64_t(cbCode + 1275000) * scale + 1275000) / 2550000);
					const int dy = int((std::int64_t(1275000 - crCode) * scale + 1275000) / 2550000);
					++scopes.density[std::size_t(dy) * scopes.densitySide + dx];
				}
				++totalVisible;
				sumCb += cb;
				sumCr += cr;
				sumChroma += chroma;
				maxChroma = std::max(maxChroma, chroma);
				if (chroma > 0.02)
				{
					if constexpr (CacheRgb)
					{
						++scopes.vectorscope.hueSectors[static_cast<std::size_t>(prevSector)];
						if (prevSkin) ++skinAligned;
					}
					else
					{
						double angle = std::atan2(cr, cb) * (180.0 / Pi);
						if (angle < 0.0)
							angle += 360.0;
						const int sector = std::clamp(static_cast<int>(angle / 30.0), 0, 11);
						++scopes.vectorscope.hueSectors[static_cast<std::size_t>(sector)];
						// Standard Rec.709 skin-tone I-line sits near ~123 degrees (+/- 15 deg)
						if (angle >= 108.0 && angle <= 138.0)
							++skinAligned;
					}
				}
			}
		}

		for (auto& wc : scopes.waveform)
		{
			if (wc.visiblePixels > 0)
			{
				const double inv = 1.0 / static_cast<double>(wc.visiblePixels);
				wc.meanLuma *= inv;
				wc.meanR *= inv;
				wc.meanG *= inv;
				wc.meanB *= inv;
			}
			else
				wc.minLuma = 0.0;
		}

		scopes.vectorscope.visiblePixels = totalVisible;
		if (totalVisible > 0)
		{
			const double inv = 1.0 / static_cast<double>(totalVisible);
			scopes.vectorscope.meanCb = sumCb * inv;
			scopes.vectorscope.meanCr = sumCr * inv;
			scopes.vectorscope.meanChroma = sumChroma * inv;
			scopes.vectorscope.maxChroma = maxChroma;
			scopes.vectorscope.skinToneAlignedRatio = skinAligned * inv;
		}
		return scopes;
	}

	inline bool HasRepeatedScopePixels(const std::uint8_t* rgba, int width, int height)
	{
		if (!rgba || width < 2 || height <= 0 || std::int64_t(width) * height < 16384)
			return false;
		const int rows = std::min(height, 16), pairs = std::min(width - 1, 32);
		int compared = 0, repeated = 0;
		for (int j = 0; j < rows; ++j)
		{
			const int y = int((std::int64_t(2*j+1) * height) / (2*rows));
			const auto* row = rgba + static_cast<std::size_t>(y) * width * 4;
			for (int i = 0; i < pairs; ++i)
			{
				const int x = int(((std::int64_t(i) * 16 + (j * 11 + 5) % 16) * (width - 1)) / (pairs * 16));
				const auto* a = row + static_cast<std::size_t>(x) * 4;
				const auto* b = a + 4;
				if (!a[3] || !b[3]) continue;
				++compared;
				if (a[0] == b[0] && a[1] == b[1] && a[2] == b[2]) ++repeated;
			}
		}
		return compared >= 32 && repeated * 2 >= compared;
	}

	inline RenderScopes AnalyzeRgbaScopes(const std::uint8_t* rgba, int width, int height, int waveformColumns = 32, int densitySide = 0, bool rgbParade = false, bool toneHistogram = false)
	{
		if (HasRepeatedScopePixels(rgba, width, height))
			return AnalyzeRgbaScopesImpl<true>(rgba, width, height, waveformColumns, densitySide, rgbParade, toneHistogram);
		return AnalyzeRgbaScopesImpl<false>(rgba, width, height, waveformColumns, densitySide, rgbParade, toneHistogram);
	}
}
