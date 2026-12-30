#include "Library/AudioPlaybackPhase.hpp"

#include <cassert>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <vector>

using namespace CppProject;

struct Case
{
	int64_t first, start, end, samples, numerator, denominator;
};

static int64_t Reference(const Case& c, int64_t output)
{
	if (output < c.first)
		return -1;
	const int64_t progress = output - c.first + c.start;
	if ((progress - c.end) * c.numerator >= c.samples * c.denominator)
		return -1;
	return (progress * c.numerator / c.denominator) % c.samples;
}

static void Check(const Case& c)
{
	const AudioClipTiming timing{ c.first, c.start, c.end, double(c.numerator) / c.denominator };
	for (int64_t count : {1, 127, 777, 1024, 1152, 4096})
	{
		for (int64_t begin = 0; begin < 16000; begin += count)
		{
			const auto window = GetAudioClipWindow(timing, c.samples, begin, count);
			for (int64_t s = 0; s < count; ++s)
			{
				const int64_t expected = Reference(c, begin + s);
				const int64_t actual = window.SourceSample(s);
				assert(expected == actual);
				const int16_t expectedPcm = expected < 0 ? 0 : int16_t(expected % 2047 - 1023);
				const int16_t actualPcm = actual < 0 ? 0 : int16_t(actual % 2047 - 1023);
				assert(expectedPcm == actualPcm);
			}
		}
	}
	for (int64_t output = 0; output < 16000; ++output)
		assert(AudioClipSourceSampleAt(c.samples, 44100, double(c.start) / 44100, double(c.end) / 44100,
			double(c.numerator) / c.denominator, double(output - c.first) / 44100) == Reference(c, output));
}

static void Benchmark()
{
	constexpr int64_t frameSize = 1024, frames = 512, clips = 8, samples = frameSize * frames;
	const AudioClipTiming timing{ 0, 0, 0, 1 };
	volatile int64_t sink = 0;
	auto run = [&](bool exact)
	{
		const auto started = std::chrono::steady_clock::now();
		int64_t sum = 0;
		for (int repeat = 0; repeat < 16; ++repeat)
			for (int64_t f = 0; f < frames; ++f)
				for (int64_t c = 0; c < clips; ++c)
				{
					const int64_t offset = f * frameSize % samples;
					const auto window = GetAudioClipWindow(timing, samples, f * frameSize, frameSize);
					for (int64_t s = 0; s < frameSize; ++s)
					{
						const int64_t index = exact ? window.SourceSample(s) : offset + s;
						sum += (index + c) % 2047;
					}
				}
		sink = sum;
		return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - started).count();
	};
	run(false);
	const auto expected = sink;
	for (bool exact : {false, true, true, false})
	{
		const double elapsed = run(exact);
		assert(sink == expected);
		std::printf("%s %.3f ms checksum=%lld\n", exact ? "sample" : "block", elapsed, static_cast<long long>(sink));
	}
}

int main(int argc, char** argv)
{
	AudioClipTiming timing;
	assert(MakeAudioClipTiming(1.0 / 24, 0.004, -0.01, 1.5, 44100, timing));
	assert(timing.first == 1838 && timing.start == 176 && timing.end == -441 && timing.pitch == 1.5);
	for (const Case& c : std::vector<Case>{
		{0, 0, 0, 2048, 1, 1},
		{173, 111, -80, 2205, 1, 1},
		{1838, 176, 8820, 2205, 3, 2},
		{99, 320, 2222, 1001, 1, 2},
		{41, 2217, 16000, 2205, 2, 1},
		{1152, 71, -60, 777, 5, 4},
		{1023, 500, -500, 1000, 1, 1},
		{12001, 4, 0, 9, 3, 2}
	})
		Check(c);
	if (argc == 2 && std::strcmp(argv[1], "--bench") == 0)
		Benchmark();

	// Fade envelope, stereo pan law, and volume/pan automation tests
	AudioFadeEnvelope env{0.5, 1.0, AudioFadeCurve::EqualPower};
	assert(std::abs(env.GainAt(0.0, 4.0) - 0.0) < 1e-9);
	assert(std::abs(env.GainAt(0.25, 4.0) - std::sin(0.5 * 1.5707963267948966)) < 1e-9);
	assert(std::abs(env.GainAt(2.0, 4.0) - 1.0) < 1e-9);
	assert(std::abs(env.GainAt(3.5, 4.0) - std::sin(0.5 * 1.5707963267948966)) < 1e-9);
	assert(std::abs(env.GainAt(4.0, 4.0) - 0.0) < 1e-9);

	const auto panCenter = AudioStereoPanGain(0.0);
	assert(std::abs(panCenter.left * panCenter.left + panCenter.right * panCenter.right - 1.0) < 1e-9);
	const auto panLeft = AudioStereoPanGain(-1.0);
	assert(std::abs(panLeft.left - 1.0) < 1e-9 && std::abs(panLeft.right) < 1e-9);
	const auto panRight = AudioStereoPanGain(1.0);
	assert(std::abs(panRight.left) < 1e-9 && std::abs(panRight.right - 1.0) < 1e-9);

	const std::vector<AudioAutomationPoint> curve{{0.0, 0.2}, {2.0, 1.0}, {4.0, 0.0}};
	assert(std::abs(EvaluateAudioAutomation(curve, -1.0) - 0.2) < 1e-9);
	assert(std::abs(EvaluateAudioAutomation(curve, 1.0) - 0.6) < 1e-9);
	assert(std::abs(EvaluateAudioAutomation(curve, 3.0) - 0.5) < 1e-9);
	assert(std::abs(EvaluateAudioAutomation(curve, 9.0) - 0.0) < 1e-9);

	std::puts("audio clip sample boundaries, trims, pitch, within-packet loops, fades, pan and automation verified");
}
