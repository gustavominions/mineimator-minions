#include "../CppProject/World/TextureAnimationTiming.hpp"
#include <cassert>
#include <cstdio>
#include <limits>

using CppProject::TextureAnimationTiming;

int main()
{
	TextureAnimationTiming equal;
	for (int i = 0; i < 2; ++i)
		equal.Add(4, 4);
	assert(!equal.Changed() && equal.Total() == 8);
	for (int i = 0; i < 8; ++i)
		assert(equal.Position(double(i) / 8) == double(i) / 4);

	TextureAnimationTiming weighted;
	weighted.Add(TextureAnimationTiming::Duration(2, 6), 6);
	weighted.Add(6, 6);
	assert(weighted.Changed() && weighted.Total() == 8);
	assert(weighted.Position(0) == 0);
	assert(weighted.Position(0.125) == 0.5);
	assert(weighted.Position(0.25) == 1);
	assert(weighted.Position(0.625) == 1.5);
	assert(weighted.Position(1) == 0);
	assert(weighted.Position(1.125) == 0.5);
	for (int i = 0; i < 8; ++i)
		assert(int(weighted.Position(double(i)/8)) == (i < 2 ? 0 : 1));
	for (double invalid : {0., -1., 1.5, std::numeric_limits<double>::infinity(), std::numeric_limits<double>::quiet_NaN(), 1e30})
		assert(TextureAnimationTiming::Duration(invalid, 6) == 6);
	TextureAnimationTiming uniformOverride;
	uniformOverride.Add(2, 1);
	uniformOverride.Add(2, 1);
	assert(uniformOverride.Changed() && uniformOverride.Total() == 4);
	for (int i = 0; i < 8; ++i)
		assert(uniformOverride.Position(double(i)/8) == double(i)/4);
	TextureAnimationTiming fractionalDefault;
	fractionalDefault.Add(TextureAnimationTiming::Duration(2, 1.5), 1.5);
	fractionalDefault.Add(TextureAnimationTiming::Duration(-1, 1.5), 1.5);
	assert(fractionalDefault.Changed() && fractionalDefault.Total() == 3.5);
	assert(fractionalDefault.Position(0.5) == 0.875);
	assert(weighted.Position(std::numeric_limits<double>::quiet_NaN()) == 0);
	std::puts("texture animation weighted timing passed");
}
