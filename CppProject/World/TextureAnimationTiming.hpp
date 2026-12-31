#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <limits>
#include <vector>

namespace CppProject
{
	struct TextureAnimationTiming
	{
		static double Duration(double value, double fallback)
		{
			return std::isfinite(value) && value > 0 && value <= std::numeric_limits<int32_t>::max() &&
				std::floor(value) == value ? value : fallback;
		}

		void Add(double duration, double fallback)
		{
			changed |= duration != fallback;
			ends.push_back(Total() + duration);
		}

		bool Changed() const { return changed; }
		double Total() const { return ends.empty() ? 0 : ends.back(); }

		double Position(double phase) const
		{
			if (!std::isfinite(phase) || ends.empty() || !std::isfinite(Total()) || Total() <= 0)
				return 0;
			phase -= std::floor(phase);
			const double time = phase * Total();
			const auto next = std::upper_bound(ends.begin(), ends.end(), time);
			if (next == ends.end())
				return 0;
			const size_t frame = size_t(next - ends.begin());
			const double begin = frame ? ends[frame - 1] : 0;
			return double(frame) + (time - begin) / (*next - begin);
		}

	private:
		std::vector<double> ends;
		bool changed = false;
	};
}
