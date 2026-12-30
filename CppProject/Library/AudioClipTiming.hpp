#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>

namespace CppProject
{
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
				if (samples > 0 && samples <= (int64_t(1) << 53) && source < 0x1p63)
					return static_cast<int64_t>(source) % samples;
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

	enum class AudioFadeCurve { Linear, EqualPower, SCurve };

	inline bool ValidAudioTrackFade(double fadeIn, double fadeOut, double curve)
	{
		return std::isfinite(fadeIn) && std::isfinite(fadeOut) && fadeIn >= 0 && fadeOut >= 0 &&
			fadeIn <= 86400 && fadeOut <= 86400 && std::round(fadeIn * 1000) / 1000 == fadeIn &&
			std::round(fadeOut * 1000) / 1000 == fadeOut && std::isfinite(curve) && curve >= 0 && curve <= 2 && curve == std::floor(curve);
	}

	struct AudioFadeEnvelope
	{
		double fadeInSeconds = 0.0;
		double fadeOutSeconds = 0.0;
		AudioFadeCurve curve = AudioFadeCurve::EqualPower;

		static double Shape(double t, AudioFadeCurve c)
		{
			t = std::clamp(t, 0.0, 1.0);
			switch (c)
			{
			case AudioFadeCurve::Linear: return t;
			case AudioFadeCurve::EqualPower: return std::sin(t * 1.5707963267948966);
			case AudioFadeCurve::SCurve: return t * t * (3.0 - 2.0 * t);
			}
			return t;
		}

		double GainAt(double localSeconds, double totalDurationSeconds) const
		{
			if (!(totalDurationSeconds > 0.0) || localSeconds < 0.0 || localSeconds > totalDurationSeconds)
				return 0.0;
			double g = 1.0;
			if (fadeInSeconds > 0.0 && localSeconds < fadeInSeconds)
				g *= Shape(localSeconds / fadeInSeconds, curve);
			if (fadeOutSeconds > 0.0 && (totalDurationSeconds - localSeconds) < fadeOutSeconds)
				g *= Shape((totalDurationSeconds - localSeconds) / fadeOutSeconds, curve);
			return std::clamp(g, 0.0, 1.0);
		}
	};

	struct AudioClipFade
	{
		AudioFadeEnvelope envelope;
		double first = 0, duration = 0;

		bool Enabled() const { return envelope.fadeInSeconds > 0 || envelope.fadeOutSeconds > 0; }
		double GainAt(double seconds) const { return Enabled() ? envelope.GainAt(seconds - first, duration) : 1.0; }
	};

	struct StereoPanGains
	{
		double left = 0.7071067811865476;
		double right = 0.7071067811865476;
	};

	inline StereoPanGains AudioStereoPanGain(double pan)
	{
		// Constant-power pan law: pan in [-1 (full left), +1 (full right)]
		const double clamped = std::clamp(pan, -1.0, 1.0);
		const double angle = (clamped + 1.0) * 0.7853981633974483; // [0, pi/2]
		return { std::cos(angle), std::sin(angle) };
	}

	struct AudioAutomationPoint
	{
		double timeSeconds = 0.0;
		double value = 1.0;
	};

	template<class Container>
	inline double EvaluateAudioAutomation(const Container& points, double timeSeconds, double fallback = 1.0)
	{
		if (points.empty())
			return fallback;
		if (timeSeconds <= points.front().timeSeconds)
			return points.front().value;
		if (timeSeconds >= points.back().timeSeconds)
			return points.back().value;
		for (std::size_t i = 1; i < points.size(); ++i)
		{
			if (timeSeconds <= points[i].timeSeconds)
			{
				const double span = points[i].timeSeconds - points[i - 1].timeSeconds;
				if (!(span > 0.0))
					return points[i].value;
				const double t = (timeSeconds - points[i - 1].timeSeconds) / span;
				return points[i - 1].value + (points[i].value - points[i - 1].value) * t;
			}
		}
		return points.back().value;
	}
}
