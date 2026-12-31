#pragma once
#include <chrono>
#include <cstdio>
#include <cstdlib>

namespace CppProject::ReadbackSplitStage
{
	using Clock = std::chrono::steady_clock;
	using Time = Clock::time_point;
	inline thread_local bool pending = false, active = false;
	inline thread_local Time prepared;
	inline thread_local unsigned emitted = 0;
	inline thread_local double glCopy = 0.0, glRead = 0.0, glFlip = 0.0;

	inline double Ms(Time start, Time end)
	{
		return std::chrono::duration<double, std::milli>(end - start).count();
	}

	inline void Prepare(int width, int height)
	{
		static const bool enabled = std::getenv("MINEIMATOR_READBACK_SPLIT_STAGE") != nullptr;
		pending = enabled && emitted < 64 && width == 1920 && height == 1080;
		if (pending)
			prepared = Clock::now();
	}

	inline bool BeginImage(int width, int height)
	{
		active = pending && width == 1920 && height == 1080;
		pending = false;
		glCopy = glRead = glFlip = 0.0;
		return active;
	}

	inline Time Stamp()
	{
		return active ? Clock::now() : Time{};
	}

	inline void Finish(int width, int height, long long format, Time imageStart, Time allocated, Time copied)
	{
		if (!active)
			return;
		active = false;
		const double color = Ms(allocated, copied);
		std::fprintf(stderr,
			"READBACK_SPLIT %u %d %d %lld %.9f %.9f %.9f %.9f %.9f %.9f %.9f\n",
			++emitted, width, height, format, Ms(prepared, imageStart),
			Ms(imageStart, allocated), color, glCopy, glRead, glFlip, Ms(prepared, copied));
		std::fflush(stderr);
	}
}
