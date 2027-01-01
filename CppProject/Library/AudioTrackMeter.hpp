#pragma once

#include <cstdint>

namespace CppProject
{
	struct AudioTrackMeter
	{
		double peak[2]{}, rms[2]{};
		int64_t firstSample = 0;
		int activeClips = 0, unresolvedClips = 0, clippingEvents = 0;
	};

	bool MeasureAudioTrack(int64_t timeline, double frame, int count, AudioTrackMeter& result);
}
