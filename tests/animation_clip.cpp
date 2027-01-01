#include "Animation/AnimationClip.hpp"
#include <cassert>
#include <cstring>
#include <cstdio>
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
	first.cycles = 3;
	first.weight = .5;
	assert(ValidateAnimationClipInstance(first));
	assert(AnimationClipEnd(first, 60) == 64);
	layers = {first};
	for (const auto marker : {3.0, 64.00000001, 65.0})
	{
		assert(EvaluateAnimationClipInstances(base, layers, marker, 60, output));
		assert(std::memcmp(output.data(), base.data(), sizeof(base)) == 0);
	}
	for (const auto marker : {4.0, 24.0, 44.0})
	{
		assert(EvaluateAnimationClipInstances(base, layers, marker, 60, output));
		assert(output[0] == 6 && output[1] == 12 && output[2] == 18 && output[6] == 1);
	}
	for (const auto marker : {14.0, 34.0, 54.0})
	{
		assert(EvaluateAnimationClipInstances(base, layers, marker, 60, output));
		assert(output[0] == 8.5 && output[1] == 14.5 && output[2] == 20.5);
	}
	assert(EvaluateAnimationClipInstances(base, layers, std::nextafter(24.0, 0.0), 60, output));
	assert(std::abs(output[0] - 11) < 1e-12);
	assert(EvaluateAnimationClipInstances(base, layers, std::nextafter(44.0, 60.0), 60, output));
	assert(std::abs(output[0] - 6) < 1e-12);
	assert(EvaluateAnimationClipInstances(base, layers, 64, 60, output));
	assert(output[0] == 11 && output[1] == 17 && output[2] == 23);

	first.speed = 1.3;
	first.start = 17.5;
	const double span = (10.0 * 24 / 30) / first.speed;
	assert(AnimationClipEnd(first, 24) == first.start + span * 3);
	LayerSample sample;
	for (int cycle = 0; cycle < first.cycles; ++cycle)
	{
		const double seam = first.start + span * cycle;
		assert(SampleAnimationClip(first, seam, 24, sample) == AnimationClipSample::Active);
		assert(sample.pose == initial);
	}
	assert(SampleAnimationClip(first, *AnimationClipEnd(first, 24), 24, sample) == AnimationClipSample::Active);
	assert(sample.pose == final);
	assert(SampleAnimationClip(first, std::nextafter(*AnimationClipEnd(first, 24), 100.0), 24, sample) == AnimationClipSample::Inactive);
	first.cycles = 257;
	assert(!ValidateAnimationClipInstance(first) && !AnimationClipEnd(first, 24));
	first.cycles = 0;
	assert(!ValidateAnimationClipInstance(first) && !AnimationClipEnd(first, 24));
	first.cycles = 2;
	first.speed = 1e-8;
	assert(!AnimationClipEnd(first, 60));
	first.speed = 1e100;
	assert(!AnimationClipEnd(first, 60));
	first.speed = 1;
	first.clip = std::make_shared<const AnimationClip>(AnimationClip{30, {{0, initial}}});
	assert(!ValidateAnimationClipInstance(first) && !AnimationClipEnd(first, 60));
	first.cycles = 1;
	assert(ValidateAnimationClipInstance(first) && AnimationClipEnd(first, 60) == first.start);

	AnimationClipInstance fade{clip, 4, 1, .5, LayerPosition, true, 3};
	LayerPose neutral;
	assert(EvaluateAnimationClipInstances(base, {fade}, 11.5, 60, neutral));
	fade.fadeIn = .25;
	fade.fadeOut = .25;
	assert(ValidateAnimationClipInstance(fade));
	assert(AnimationClipEnd(fade, 60) == 64);
	assert(EvaluateAnimationClipInstances(base, {fade}, 4, 60, output));
	assert(std::memcmp(output.data(), base.data(), sizeof(base)) == 0);
	assert(EvaluateAnimationClipInstances(base, {fade}, 11.5, 60, output));
	assert(output[0] == base[0] + (neutral[0] - base[0]) * .5);
	assert(EvaluateAnimationClipInstances(base, {fade}, 64, 60, output));
	assert(std::memcmp(output.data(), base.data(), sizeof(base)) == 0);
	fade.fadeCurve = Animation::TransitionCurve::Linear;
	assert(SampleAnimationClip(fade, 11.5, 60, sample) == AnimationClipSample::Active && sample.weight == .25);
	fade.fadeIn = .8;
	assert(!ValidateAnimationClipInstance(fade));
	fade.fadeIn = 0;
	fade.fadeOut = 0;
	assert(EvaluateAnimationClipInstances(base, {fade}, 11.5, 60, output));
	assert(std::memcmp(output.data(), neutral.data(), sizeof(neutral)) == 0);

	const auto fastClip = std::make_shared<const AnimationClip>(AnimationClip{20, {{0, initial}, {7, final}}});
	AnimationClipInstance fast{fastClip, 10, 2.1, 1, LayerAll, true};
	assert(ValidateAnimationClipInstance(fast));
	assert(AnimationClipEnd(fast, 12) == 12);
	assert(SampleAnimationClip(fast, std::nextafter(10.0, 0.0), 12, sample) == AnimationClipSample::Inactive);
	assert(SampleAnimationClip(fast, 10, 12, sample) == AnimationClipSample::Active && sample.pose == initial);
	assert(SampleAnimationClip(fast, 11, 12, sample) == AnimationClipSample::Active);
	assert(std::abs(sample.pose[0] - 16) < 1e-12);
	assert(SampleAnimationClip(fast, std::nextafter(12.0, 10.0), 12, sample) == AnimationClipSample::Active);
	assert(std::abs(sample.pose[0] - final[0]) < 1e-12);
	assert(SampleAnimationClip(fast, std::nextafter(12.0, 13.0), 12, sample) == AnimationClipSample::Inactive);
	assert(SampleAnimationClip(fast, 12, 12, sample) == AnimationClipSample::Active && sample.pose == final);
	assert(EvaluateAnimationClipInstances(base, {fast}, 12, 12, output) && output == final);
	fast.fadeIn = .25;
	fast.fadeOut = .25;
	assert(ValidateAnimationClipInstance(fast));
	assert(SampleAnimationClip(fast, 10, 12, sample) == AnimationClipSample::Inactive);
	assert(SampleAnimationClip(fast, 12, 12, sample) == AnimationClipSample::Inactive);
	assert(SampleAnimationClip(fast, 10.25, 12, sample) == AnimationClipSample::Active && sample.weight == .5);
	fast.fadeIn = fast.fadeOut = 0;
	fast.speed = 1e100;
	assert(ValidateAnimationClipInstance(fast) && AnimationClipEnd(fast, 12) == 10);
	assert(SampleAnimationClip(fast, 10, 12, sample) == AnimationClipSample::Active && sample.pose == initial);
	assert(SampleAnimationClip(fast, std::nextafter(10.0, 11.0), 12, sample) == AnimationClipSample::Inactive);
	fast.clip = std::make_shared<const AnimationClip>(AnimationClip{20, {{0, initial}}});
	fast.speed = 2.1;
	assert(ValidateAnimationClipInstance(fast) && AnimationClipEnd(fast, 12) == 10);
	assert(SampleAnimationClip(fast, 10, 12, sample) == AnimationClipSample::Active && sample.pose == initial);
	assert(SampleAnimationClip(fast, std::nextafter(10.0, 11.0), 12, sample) == AnimationClipSample::Inactive);
	fast.speed = 0;
	assert(!ValidateAnimationClipInstance(fast));
	assert(SampleAnimationClip(fast, 10, 12, sample) == AnimationClipSample::Invalid);
	fast.speed = -1;
	assert(!ValidateAnimationClipInstance(fast));
	assert(SampleAnimationClip(fast, 10, 12, sample) == AnimationClipSample::Invalid);
	AnimationClipInstance retime{clip, 4, 1, .5, LayerPosition, true};
	retime.cycles = 3;
	retime.fadeIn = .25;
	retime.fadeOut = .25;
	const auto originalEnd = AnimationClipEnd(retime, 60);
	assert(originalEnd == 64);
	const auto sameFit = FitAnimationClipEnd(retime, *originalEnd, 60);
	assert(sameFit && sameFit->speed == retime.speed && sameFit->end == *originalEnd);
	const auto shorterFit = FitAnimationClipEnd(retime, 34, 60);
	assert(shorterFit && shorterFit->speed == 2 && shorterFit->end == 34);
	retime.speed = shorterFit->speed;
	assert(AnimationClipEnd(retime, 60) == shorterFit->end);
	assert(SampleAnimationClip(retime, 9, 60, sample) == AnimationClipSample::Active && sample.pose[0] == 16);
	assert(SampleAnimationClip(retime, 14, 60, sample) == AnimationClipSample::Active && sample.pose == initial);
	assert(SampleAnimationClip(retime, 34, 60, sample) == AnimationClipSample::Inactive);
	for (double invalid : {4.0, 3.0, 1000001.0, std::numeric_limits<double>::infinity(),
		std::numeric_limits<double>::quiet_NaN()})
		assert(!FitAnimationClipEnd(retime, invalid, 60));
	assert(!FitAnimationClipEnd(retime, 34, 0));
	retime.start = 0;
	const double quantizedRequest = 1.0 / 13.0;
	const auto quantized = FitAnimationClipEnd(retime, quantizedRequest, 24);
	assert(quantized && quantized->end != quantizedRequest);
	retime.speed = quantized->speed;
	assert(AnimationClipEnd(retime, 24) == quantized->end);
	retime.clip = std::make_shared<const AnimationClip>(AnimationClip{20, {{0, initial}}});
	retime.cycles = 1;
	retime.fadeIn = retime.fadeOut = 0;
	assert(!FitAnimationClipEnd(retime, 4, 60));
	std::puts("native single-cycle endpoint preserves terminal key and boundaries");
}
