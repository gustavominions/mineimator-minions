#pragma once
#include <cmath>
#include <cstdint>
#include <limits>
#include <optional>

namespace CppProject
{
	struct PackFormatVersion
	{
		int32_t major, minor;

		static std::optional<PackFormatVersion> Create(double major, std::optional<double> minor, bool upper)
		{
			const double limit = std::numeric_limits<int32_t>::max();
			const auto valid = [limit](double value) {
				return std::isfinite(value) && value >= 0 && value <= limit && std::floor(value) == value;
			};
			if (!valid(major) || (minor && !valid(*minor)))
				return std::nullopt;
			return PackFormatVersion{int32_t(major), minor ? int32_t(*minor) :
				(upper ? std::numeric_limits<int32_t>::max() : 0)};
		}
	};

	inline std::optional<int32_t> ModernPackFormat(const std::optional<PackFormatVersion>& min,
		const std::optional<PackFormatVersion>& max)
	{
		if (!min || !max || min->major < 65 || max->major < min->major ||
			(max->major == min->major && max->minor < min->minor))
			return std::nullopt;
		return min->major;
	}
}
