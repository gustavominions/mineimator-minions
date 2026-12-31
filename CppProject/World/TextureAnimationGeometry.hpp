#pragma once
#include <cmath>
#include <cstdint>
#include <limits>
#include <optional>
#include <utility>

namespace CppProject
{
	struct TextureAnimationGeometry
	{
		int64_t width, height, columns, rows;

		static std::optional<TextureAnimationGeometry> Create(int64_t imageWidth, int64_t imageHeight,
			double frameWidth, double frameHeight)
		{
			if (imageWidth <= 0 || imageHeight <= 0 ||
				imageWidth > std::numeric_limits<int32_t>::max() || imageHeight > std::numeric_limits<int32_t>::max() ||
				!std::isfinite(frameWidth) || !std::isfinite(frameHeight) ||
				frameWidth < 1 || frameHeight < 1 || frameWidth > imageWidth || frameHeight > imageHeight ||
				std::floor(frameWidth) != frameWidth || std::floor(frameHeight) != frameHeight)
				return std::nullopt;
			const auto w = int64_t(frameWidth), h = int64_t(frameHeight);
			if (imageWidth % w || imageHeight % h)
				return std::nullopt;
			const auto columns = imageWidth / w, rows = imageHeight / h;
			if (columns * rows > std::numeric_limits<int32_t>::max())
				return std::nullopt;
			return TextureAnimationGeometry{w, h, columns, rows};
		}

		int64_t Count() const { return columns * rows; }

		std::pair<int64_t, int64_t> Origin(int64_t index) const
		{
			index %= Count();
			if (index < 0)
				index += Count();
			return {(index % columns) * width, (index / columns) * height};
		}
	};
}
