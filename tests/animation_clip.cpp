#include "Animation/AnimationClip.hpp"
#include <cassert>
#include <cstring>
#include <limits>

using namespace CppProject;

int main()
{
	const LayerPose base{1, 2, 3, 350, 0, -0.0, 1, 1, 1};
	const LayerPose initial{11, 22, 33, 350, 0, 0, 2, 2, 2};
	const LayerPose final{21, 32, 43, 10, 20, 30, 4, 4, 4};
	const auto clip = std::make_shared<const AnimationClip>(AnimationClip{30, {{0, initial}, {10, final}}});
	AnimationClipInstance first{clip, 4, 1, 0.5, LayerPosition, true};
	AnimationClipInstance second{clip, 4, 1, 1, LayerRotation, true};
	assert(ValidateAnimationClipInstance(first));
	assert(ValidateAnimationClipInstance(second));
	std::vector<AnimationClipInstance> layers{first, second};
	LayerPose output;
	assert(EvaluateAnimationClipInstances(base, layers, 3, 60, output));
	assert(std::memcmp(output.data(), base.data(), sizeof(base)) == 0);
	assert(EvaluateAnimationClipInstances(base, layers, 4, 60, output));
	assert(output[0] == 6 && output[3] == 350 && output[6] == 1);
	assert(EvaluateAnimationClipInstances(base, layers, 14, 60, output));
	assert(output[0] == 8.5 && output[1] == 14.5 && output[2] == 20.5);
	assert(output[3] == 180 && output[4] == 10 && output[5] == 15);
	assert(EvaluateAnimationClipInstances(base, layers, 24, 60, output));
	assert(output[0] == 11 && output[3] == 10 && output[6] == 1);
	assert(EvaluateAnimationClipInstances(base, layers, 24.1, 60, output));
	assert(std::memcmp(output.data(), base.data(), sizeof(base)) == 0);

	first.speed = 2;
	first.weight = 1;
	layers = {first};
	assert(EvaluateAnimationClipInstances(base, layers, 4.5, 60, output));
	assert(output[0] == 11.5 && output[1] == 22.5 && output[2] == 33.5);
	for (int i = 0; i < 10000; ++i)
	{
		assert(EvaluateAnimationClipInstances(base, layers, 14, 60, output));
		assert(output[0] == 21 && output[3] == 350);
		assert(EvaluateAnimationClipInstances(base, layers, 4, 60, output));
		assert(output[0] == 11 && output[3] == 350);
		assert(EvaluateAnimationClipInstances(base, layers, 3, 60, output));
		assert(std::memcmp(output.data(), base.data(), sizeof(base)) == 0);
	}

	AnimationClip bad = *clip;
	bad.keys[1].frame = 0;
	assert(!ValidateAnimationClip(bad));
	bad = *clip;
	bad.keys[0].pose[0] = std::numeric_limits<double>::infinity();
	assert(!ValidateAnimationClip(bad));
	first.speed = 0;
	assert(!ValidateAnimationClipInstance(first));
	first.speed = 1;
	first.weight = 2;
	assert(!ValidateAnimationClipInstance(first));
	first.weight = 0;
	layers = {first};
	assert(EvaluateAnimationClipInstances(base, layers, 14, 60, output));
	assert(std::memcmp(output.data(), base.data(), sizeof(base)) == 0);

	first.weight = 1;
	layers = {first};
	output = initial;
	assert(!EvaluateAnimationClipInstances(base, layers, 14, 0, output));
	assert(std::memcmp(output.data(), initial.data(), sizeof(initial)) == 0);
}
