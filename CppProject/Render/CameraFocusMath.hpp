#pragma once
#include <array>
#include <cmath>
#include <optional>

namespace CppProject::CameraFocus
{
	using Point = std::array<double, 3>;

	inline std::optional<double> OpticalDepth(const Point& origin, const Point& forwardPoint, const Point& target)
	{
		Point direction{}, displacement{};
		for (int i = 0; i < 3; ++i)
		{
			if (!std::isfinite(origin[i]) || !std::isfinite(forwardPoint[i]) || !std::isfinite(target[i]))
				return std::nullopt;
			direction[i] = forwardPoint[i] - origin[i];
			displacement[i] = target[i] - origin[i];
			if (!std::isfinite(direction[i]) || !std::isfinite(displacement[i]))
				return std::nullopt;
		}
		const double length = std::hypot(direction[0], direction[1], direction[2]);
		if (!std::isfinite(length) || !(length > 0))
			return std::nullopt;
		double depth = 0;
		for (int i = 0; i < 3; ++i)
			depth += displacement[i] * (direction[i] / length);
		if (!std::isfinite(depth) || !(depth > 0))
			return std::nullopt;
		return depth;
	}
}
