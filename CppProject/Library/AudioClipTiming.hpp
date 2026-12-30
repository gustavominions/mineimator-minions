#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>

namespace CppProject
{
	inline bool NativeAudioWrapLegacy = false, NativeAudioWrapMeasure = false;
	inline uint64_t NativeAudioWrapInteger = 0, NativeAudioWrapFloat = 0;
	struct AudioClipTiming
	{
		int64_t first = 0, start = 0, end = 0;
		double pitch = 1;
	};

	inline bool AudioClipSampleTime(double seconds, int rate, int64_t& result)
	{
		const double rounded = std::round(seconds * rate);
		if (!std::isfinite(rounded) || rounded < -0x1p63 || rounded >= 0x1p63)
			return false;
		result = static_cast<int64_t>(rounded);
		return true;
	}

	inline bool MakeAudioClipTiming(double time, double start, double end, double pitch, int rate, AudioClipTiming& result)
	{
		AudioClipTiming timing{};
		if (rate <= 0 || !(pitch > 0) || !std::isfinite(pitch) || !(time >= 0) || !(start >= 0) ||
			!AudioClipSampleTime(time, rate, timing.first) ||
			!AudioClipSampleTime(start, rate, timing.start) ||
			!AudioClipSampleTime(end, rate, timing.end))
			return false;
		timing.pitch = pitch;
		result = timing;
		return true;
	}

	struct AudioClipWindow
	{
		int64_t first = 0, last = 0, samples = 0;
		double progress = 0, pitch = 1;

		int64_t SourceSample(int64_t offset) const
		{
			if (offset < first || offset >= last)
				return -1;
			double source = (progress + double(offset)) * pitch;
			if (source >= double(samples))
			{
				if (!NativeAudioWrapLegacy && samples > 0 && samples <= (int64_t(1) << 53) && source < 0x1p63)
				{
					if (NativeAudioWrapMeasure) ++NativeAudioWrapInteger;
					return static_cast<int64_t>(source) % samples;
				}
				if (NativeAudioWrapMeasure) ++NativeAudioWrapFloat;
				source = std::fmod(source, double(samples));
			}
			if (!(source >= 0 && source < double(samples)))
				return -1;
			return static_cast<int64_t>(source);
		}
	};

	inline AudioClipWindow GetAudioClipWindow(const AudioClipTiming& timing, int64_t samples, int64_t begin, int64_t count)
	{
		if (samples <= 0 || count <= 0 || begin < 0 || timing.first < 0 || timing.start < 0 ||
			!(timing.pitch > 0) || !std::isfinite(timing.pitch))
			return {};
		const double period = double(samples) / timing.pitch;
		const double duration = period + double(timing.end) - double(timing.start);
		if (!(period >= 1 && period < 0x1p63) || !(duration > 0))
			return {};
		const double first = double(timing.first - begin);
		const double last = std::ceil(first + duration);
		if (first >= double(count) || last <= 0)
			return {};
		AudioClipWindow window;
		window.first = static_cast<int64_t>(std::max(0.0, first));
		window.last = static_cast<int64_t>(std::min(double(count), last));
		if (window.first >= window.last)
			return {};
		window.samples = samples;
		window.progress = double(begin - timing.first) + double(timing.start);
		window.pitch = timing.pitch;
		return window;
	}
}
