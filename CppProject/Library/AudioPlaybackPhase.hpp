#pragma once

#include "AudioClipTiming.hpp"

namespace CppProject
{
	inline int64_t AudioClipSourceSampleAt(int64_t samples, int rate, double start, double end, double pitch, double elapsed)
	{
		AudioClipTiming timing;
		int64_t at;
		if (!(elapsed >= 0) || !MakeAudioClipTiming(0, start, end, pitch, rate, timing) ||
			!AudioClipSampleTime(elapsed, rate, at))
			return -1;
		return GetAudioClipWindow(timing, samples, at, 1).SourceSample(0);
	}

	bool AudioReactiveReferenceType(int64_t id);
	void CaptureAudioReactiveReferences(int64_t source, int64_t history);
	void RestoreAudioReactiveReferences(int64_t source, int64_t history);
	void ClearAudioReactiveReferences(int64_t source);
	void CountAudioReactiveSoundReferences(int64_t timeline);
	bool HasAudioTrackFades();
	bool ConfigureAudioTrackFade(int64_t timeline, double fadeIn, double fadeOut, double curve);
	bool ApplyAudioTrackFade(int64_t timeline, double fadeIn, double fadeOut, double curve);
	void QueueAudioTrackFadeDialog(int64_t timeline);
	struct Object;
	void CopyAudioTrackFade(Object* source, Object* target);
	AudioClipFade GetAudioClipFade(int64_t keyframe);
	double AudioClipFadedVolume(int64_t keyframe, double marker);
	void AttachMovieAudioClipFade(int64_t keyframe);
	double AudioClipSourcePosition(int64_t keyframe, double marker);
	int64_t StartAudioClipPlayback(int64_t keyframe, double marker);
}
