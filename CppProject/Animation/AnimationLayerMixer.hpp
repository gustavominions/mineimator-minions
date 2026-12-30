#pragma once
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>

namespace CppProject
{
	using LayerPose = std::array<double, 9>;

	enum LayerChannel : uint16_t
	{
		LayerPosition = 0x007,
		LayerRotation = 0x038,
		LayerScale = 0x1c0,
		LayerAll = LayerPosition | LayerRotation | LayerScale
	};

	struct LayerSample
	{
		LayerPose pose;
		uint16_t mask = LayerAll;
		double weight = 1.0;
		bool enabled = true;
	};

	inline bool ComposeAnimationLayers(const LayerPose& base, const LayerSample* layers, size_t count, LayerPose& output)
	{
		LayerPose pose = base;
		for (size_t i = 0; i < count; ++i)
		{
			const LayerSample& layer = layers[i];
			if (!layer.enabled)
				continue;
			if ((layer.mask & ~LayerAll) || !std::isfinite(layer.weight) || layer.weight < 0 || layer.weight > 1)
				return false;
			if (!layer.mask || layer.weight == 0)
				continue;

			for (size_t channel = 0; channel < pose.size(); ++channel)
			{
				if (!(layer.mask & (uint16_t(1) << channel)))
					continue;
				const double a = pose[channel], b = layer.pose[channel];
				if (!std::isfinite(a) || !std::isfinite(b))
					return false;
				if (layer.weight == 1)
					pose[channel] = b;
				else if (a != b)
					pose[channel] = a + layer.weight * (b - a);
				if (!std::isfinite(pose[channel]))
					return false;
			}
		}
		output = pose;
		return true;
	}
}
