#include "Animation/AnimationLayerMixer.hpp"
#include <cassert>
#include <cstring>
#include <limits>

using namespace CppProject;

static bool exact(const LayerPose& a, const LayerPose& b)
{
	return std::memcmp(a.data(), b.data(), a.size() * sizeof(double)) == 0;
}

int main()
{
	const LayerPose base = {-0.0, 2, 4, 0, 90, 350, 1, 2, 3};
	LayerPose output = {};
	assert(ComposeAnimationLayers(base, nullptr, 0, output));
	assert(exact(base, output));

	const LayerPose a = {10, 12, 14, 180, -90, 10, 3, 4, 5};
	const LayerPose b = {30, 32, 34, 20, 30, 40, 5, 6, 7};
	const double nan = std::numeric_limits<double>::quiet_NaN();
	const LayerPose invalid = {nan, nan, nan, nan, nan, nan, nan, nan, nan};
	const LayerSample neutral[] = {{invalid, LayerAll, 0, true}, {invalid, LayerAll, 1, false}, {invalid, 0, 1, true}};
	assert(ComposeAnimationLayers(base, neutral, 3, output));
	assert(exact(base, output));

	const LayerSample all = {a, LayerAll, 1, true};
	assert(ComposeAnimationLayers(base, &all, 1, output));
	assert(exact(a, output));

	const LayerSample half = {a, LayerAll, .5, true};
	const LayerPose expectedHalf = {5, 7, 9, 90, 0, 180, 2, 3, 4};
	assert(ComposeAnimationLayers(base, &half, 1, output));
	assert(exact(expectedHalf, output));

	const LayerSample masked[] = {{a, LayerPosition, .5, true}, {b, LayerRotation | LayerScale, 1, true}};
	const LayerPose expectedMasked = {5, 7, 9, 20, 30, 40, 5, 6, 7};
	assert(ComposeAnimationLayers(base, masked, 2, output));
	assert(exact(expectedMasked, output));

	const LayerSample ordered[] = {{a, LayerPosition, .5, true}, {b, LayerPosition, .5, true}};
	const LayerSample reversed[] = {ordered[1], ordered[0]};
	const LayerPose expectedOrdered = {17.5, 19.5, 21.5, 0, 90, 350, 1, 2, 3};
	const LayerPose expectedReversed = {12.5, 14.5, 16.5, 0, 90, 350, 1, 2, 3};
	for (unsigned iteration = 0; iteration < 10000; ++iteration)
	{
		assert(ComposeAnimationLayers(base, ordered, 2, output));
		assert(exact(expectedOrdered, output));
		assert(ComposeAnimationLayers(base, reversed, 2, output));
		assert(exact(expectedReversed, output));
		assert(ComposeAnimationLayers(base, nullptr, 0, output));
		assert(exact(base, output));
	}
	const LayerSample signedZero = {{-0.0, 1, 2, 3, 4, 5, 6, 7, 8}, LayerPosition, 1, true};
	assert(ComposeAnimationLayers(a, &signedZero, 1, output));
	assert(std::signbit(output[0]));
	assert(output[3] == a[3]);

	const LayerSample badWeight[] = {half, {b, LayerAll, 1.1, true}};
	const LayerSample badMask = {b, uint16_t(1 << 10), .5, true};
	const LayerSample badValue = {invalid, LayerPosition, .5, true};
	const LayerPose old = output;
	assert(!ComposeAnimationLayers(base, badWeight, 2, output) && exact(old, output));
	assert(!ComposeAnimationLayers(base, &badMask, 1, output) && exact(old, output));
	assert(!ComposeAnimationLayers(base, &badValue, 1, output) && exact(old, output));
}
