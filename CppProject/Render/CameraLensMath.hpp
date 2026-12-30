#pragma once
#include <cmath>
#include <optional>

namespace CppProject::CameraLens
{
	constexpr double Pi = 3.1415926535897932384626433832795;
	constexpr double DefaultSensorHeight = 24.0;

	inline bool ValidFov(double degrees)
	{
		return std::isfinite(degrees) && degrees >= 1.0 && degrees <= 170.0;
	}

	inline bool Positive(double value)
	{
		return std::isfinite(value) && value > 0.0;
	}

	inline std::optional<double> VerticalFov(double focal, double sensorHeight)
	{
		if (!Positive(focal) || !Positive(sensorHeight))
			return {};
		const double degrees = 2.0 * std::atan2(sensorHeight * 0.5, focal) * 180.0 / Pi;
		if (!ValidFov(degrees))
			return {};
		return std::round(degrees * 100000.0) / 100000.0;
	}

	inline std::optional<double> EquivalentFocal(double verticalFov, double sensorHeight)
	{
		if (!ValidFov(verticalFov) || !Positive(sensorHeight))
			return {};
		const double focal = (sensorHeight * 0.5) / std::tan(verticalFov * Pi / 360.0);
		return Positive(focal) ? std::optional<double>(focal) : std::nullopt;
	}

	inline std::optional<double> HorizontalFov(double verticalFov, double aspect)
	{
		if (!ValidFov(verticalFov) || !Positive(aspect))
			return {};
		const double degree = 2.0 * std::atan(std::tan(verticalFov * Pi / 360.0) * aspect) * 180.0 / Pi;
		return std::isfinite(degree) && degree > 0.0 && degree < 180.0 ?
			std::optional<double>(degree) : std::nullopt;
	}
}
