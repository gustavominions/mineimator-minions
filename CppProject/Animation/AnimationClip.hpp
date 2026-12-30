#pragma once
#include "AnimationLayerMixer.hpp"
#include <algorithm>
#include <memory>
#include <optional>
#include <vector>

namespace CppProject
{
	struct AnimationClipKey
	{
		double frame;
		LayerPose pose;
	};

	struct AnimationClip
	{
		double tempo;
		std::vector<AnimationClipKey> keys;
	};

	inline bool ValidateAnimationClip(const AnimationClip& clip)
	{
		if (!std::isfinite(clip.tempo) || clip.tempo <= 0 || clip.keys.empty() || clip.keys.size() > 256 || clip.keys.front().frame != 0)
			return false;
		double previous = -1;
		for (const auto& key : clip.keys)
		{
			if (!std::isfinite(key.frame) || key.frame <= previous || key.frame > 1000000)
				return false;
			previous = key.frame;
			for (double value : key.pose)
				if (!std::isfinite(value))
					return false;
		}
		return true;
	}

	enum class AnimationClipSample
	{
		Inactive,
		Active,
		Invalid
	};

	struct AnimationClipInstance
	{
		std::shared_ptr<const AnimationClip> clip;
		double start = 0;
		double speed = 1;
		double weight = 1;
		uint16_t mask = LayerAll;
		bool enabled = true;
		uint16_t cycles = 1;
	};

	inline bool ValidateAnimationClipInstance(const AnimationClipInstance& instance)
	{
		return instance.clip && ValidateAnimationClip(*instance.clip) &&
			std::isfinite(instance.start) && instance.start >= 0 &&
			std::isfinite(instance.speed) && instance.speed > 0 &&
			std::isfinite(instance.weight) && instance.weight >= 0 && instance.weight <= 1 &&
			!(instance.mask & ~LayerAll) && instance.cycles >= 1 && instance.cycles <= 256 &&
			(instance.cycles == 1 || instance.clip->keys.back().frame > 0);
	}

	inline std::optional<double> AnimationClipEnd(const AnimationClipInstance& instance, double projectTempo)
	{
		if (!instance.clip || instance.clip->keys.empty() || !std::isfinite(projectTempo) || projectTempo <= 0 ||
			!std::isfinite(instance.clip->tempo) || instance.clip->tempo <= 0 ||
			!std::isfinite(instance.start) || instance.start < 0 || !std::isfinite(instance.speed) || instance.speed <= 0 ||
			instance.cycles < 1 || instance.cycles > 256)
			return std::nullopt;
		const double span = (instance.clip->keys.back().frame * projectTempo /
			instance.clip->tempo) / instance.speed;
		const double end = instance.start + span * instance.cycles;
		if (!std::isfinite(span) || span < 0 || !std::isfinite(end) || end > 1000000 ||
			(instance.cycles > 1 && (!(instance.start + span > instance.start) ||
				!(end > instance.start + span * (instance.cycles - 1)))))
			return std::nullopt;
		return end;
	}

	inline AnimationClipSample SampleAnimationClip(const AnimationClipInstance& instance, double marker, double projectTempo, LayerSample& output)
	{
		if (!instance.enabled || instance.weight == 0 || !instance.mask)
			return AnimationClipSample::Inactive;
		if (!instance.clip || instance.clip->keys.empty() || !std::isfinite(marker) ||
			!std::isfinite(projectTempo) || projectTempo <= 0)
			return AnimationClipSample::Invalid;

		const auto& keys = instance.clip->keys;
		double frame = ((marker - instance.start) * instance.clip->tempo / projectTempo) * instance.speed;
		if (!std::isfinite(frame) || instance.cycles < 1 || instance.cycles > 256)
			return AnimationClipSample::Invalid;
		if (instance.cycles == 1)
		{
			if (frame < 0 || frame > keys.back().frame)
				return AnimationClipSample::Inactive;
		}
		else
		{
			const auto end = AnimationClipEnd(instance, projectTempo);
			if (!end)
				return AnimationClipSample::Invalid;
			if (marker < instance.start || marker > *end)
				return AnimationClipSample::Inactive;
			if (marker == *end)
				frame = keys.back().frame;
			else
			{
				const double span = (keys.back().frame * projectTempo / instance.clip->tempo) / instance.speed;
				int cycle = int(std::clamp(std::floor((marker - instance.start) / span),
					0.0, double(instance.cycles - 1)));
				if (cycle > 0 && marker < instance.start + span * cycle)
					--cycle;
				if (cycle + 1 < instance.cycles && marker >= instance.start + span * (cycle + 1))
					++cycle;
				const double cycleStart = instance.start + span * cycle;
				frame = ((marker - cycleStart) * instance.clip->tempo / projectTempo) * instance.speed;
				if (!std::isfinite(frame))
					return AnimationClipSample::Invalid;
				frame = std::clamp(frame, 0.0, keys.back().frame);
			}
		}
		const auto next = std::lower_bound(keys.begin(), keys.end(), frame,
			[](const AnimationClipKey& key, double value) { return key.frame < value; });
		LayerSample sample;
		sample.mask = instance.mask;
		sample.weight = instance.weight;
		if (next == keys.end())
			return AnimationClipSample::Invalid;
		if (next == keys.begin() || next->frame == frame)
			sample.pose = next->pose;
		else
		{
			const auto& previous = *(next - 1);
			const double p = (frame - previous.frame) / (next->frame - previous.frame);
			for (size_t i = 0; i < sample.pose.size(); ++i)
			{
				const double a = previous.pose[i], b = next->pose[i];
				sample.pose[i] = a == b ? a : a + p * (b - a);
				if (!std::isfinite(sample.pose[i]))
					return AnimationClipSample::Invalid;
			}
		}
		output = sample;
		return AnimationClipSample::Active;
	}

	inline bool EvaluateAnimationClipInstances(const LayerPose& base, const std::vector<AnimationClipInstance>& instances,
		double marker, double projectTempo, LayerPose& output)
	{
		LayerPose pose = base;
		for (const auto& instance : instances)
		{
			LayerSample sample;
			const auto status = SampleAnimationClip(instance, marker, projectTempo, sample);
			if (status == AnimationClipSample::Invalid)
				return false;
			if (status == AnimationClipSample::Active && !ComposeAnimationLayers(pose, &sample, 1, pose))
				return false;
		}
		output = pose;
		return true;
	}

}
