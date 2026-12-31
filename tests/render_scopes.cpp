#include "Render/RenderScopes.hpp"

#include <cassert>
#include <cmath>
#include <vector>

using namespace CppProject::Render;

int main()
{
	// 4x2 RGBA image: left half black opaque, right half white opaque
	std::vector<std::uint8_t> img(4 * 2 * 4, 0);
	for (int y = 0; y < 2; ++y)
	{
		for (int x = 0; x < 4; ++x)
		{
			auto* p = &img[(y * 4 + x) * 4];
			if (x < 2)
			{
				p[0] = 0; p[1] = 0; p[2] = 0; p[3] = 255;
			}
			else
			{
				p[0] = 255; p[1] = 255; p[2] = 255; p[3] = 255;
			}
		}
	}
	const auto scopes = AnalyzeRgbaScopes(img.data(), 4, 2, 2);
	assert(scopes.waveform.size() == 2);
	assert(scopes.waveform[0].visiblePixels == 4 && std::abs(scopes.waveform[0].meanLuma - 0.0) < 1e-9);
	assert(scopes.waveform[1].visiblePixels == 4 && std::abs(scopes.waveform[1].meanLuma - 1.0) < 1e-9);
	assert(scopes.vectorscope.visiblePixels == 8);
	assert(std::abs(scopes.vectorscope.meanChroma) < 1e-9);

	// Saturated red pixel + transparent pixel (transparent excluded)
	std::vector<std::uint8_t> redImg = { 255, 0, 0, 255, 0, 255, 0, 0 };
	const auto redScopes = AnalyzeRgbaScopes(redImg.data(), 2, 1, 2);
	assert(redScopes.vectorscope.visiblePixels == 1);
	assert(redScopes.vectorscope.meanCr > 0.45 && redScopes.vectorscope.maxChroma > 0.45);
	assert(redScopes.waveform[1].visiblePixels == 0);
	assert(redScopes.density.empty() && !redScopes.densitySide);
	const std::uint8_t swatches[]{255,0,0,255, 0,0,255,127, 128,128,128,255, 0,255,0,0};
	const auto vector = AnalyzeRgbaScopes(swatches,4,1,4,9);
	assert(vector.densitySide == 9 && vector.density.size() == 81);
	assert(vector.density[0 * 9 + 3] == 1);
	assert(vector.density[4 * 9 + 8] == 1);
	assert(vector.density[4 * 9 + 4] == 1);
	int total = 0;
	for (auto count : vector.density) total += int(count);
	assert(total == vector.vectorscope.visiblePixels && total == 3);
	assert(vector.rgbRange.empty());
	const auto parade = AnalyzeRgbaScopes(swatches,4,1,2,0,true);
	assert(parade.rgbRange.size() == 2);
	assert((parade.rgbRange[0].minimum == std::array<double,3>{0,0,0}));
	assert((parade.rgbRange[0].maximum == std::array<double,3>{1,0,1}));
	assert(std::abs(parade.waveform[0].meanR - 0.5) < 1e-9 && std::abs(parade.waveform[0].meanB - 0.5) < 1e-9);
	assert(parade.waveform[1].visiblePixels == 1);
	for (int c = 0; c < 3; ++c)
		assert(parade.rgbRange[1].minimum[c] == 128.0/255 && parade.rgbRange[1].maximum[c] == 128.0/255);
	assert(parade.histogram.empty());
	const auto histogram = AnalyzeRgbaScopes(swatches,4,1,2,0,false,true);
	assert(histogram.histogram.size()==4);
	assert(histogram.histogram[0][255]==1 && histogram.histogram[0][0]==1 && histogram.histogram[0][128]==1);
	assert(histogram.histogram[1][0]==2 && histogram.histogram[1][128]==1);
	assert(histogram.histogram[2][255]==1 && histogram.histogram[2][0]==1 && histogram.histogram[2][128]==1);
	assert(histogram.histogram[3][54]==1 && histogram.histogram[3][18]==1 && histogram.histogram[3][128]==1);
	for (const auto& channel : histogram.histogram)
	{
		int total=0;
		for (auto count : channel) total+=int(count);
		assert(total==3);
	}
	return 0;
}
