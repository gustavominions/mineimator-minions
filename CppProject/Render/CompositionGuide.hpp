#pragma once

#include <array>
#include <cmath>
#include <cstddef>

namespace CppProject::CompositionGuide
{
	enum class Mode { Center, SafeArea, Cinema };
	struct Line { double x1, y1, x2, y2; };
	struct Lines
	{
		std::array<Line, 8> values{};
		std::size_t count = 0;
	};

	inline Lines Build(Mode mode, double x, double y, double w, double h)
	{
		Lines out;
		if (!std::isfinite(x) || !std::isfinite(y) || !std::isfinite(w) || !std::isfinite(h) ||
			!(w > 0) || !(h > 0) || !std::isfinite(x + w) || !std::isfinite(y + h))
			return out;
		const double cx = x + w * .5, cy = y + h * .5;
		auto add = [&](double x1, double y1, double x2, double y2) {
			out.values[out.count++] = {x1, y1, x2, y2};
		};
		auto box = [&](double width, double height) {
			const double left = cx - width * .5, right = cx + width * .5;
			const double top = cy - height * .5, bottom = cy + height * .5;
			add(left, top, right, top);
			add(right, top, right, bottom);
			add(right, bottom, left, bottom);
			add(left, bottom, left, top);
		};
		switch (mode)
		{
			case Mode::Center:
				add(cx, y, cx, y + h);
				add(x, cy, x + w, cy);
				break;
			case Mode::SafeArea:
				box(w * .9, h * .9);
				box(w * .8, h * .8);
				break;
			case Mode::Cinema:
			{
				constexpr double ratio = 2.39;
				if (w / h < ratio)
					box(w, w / ratio);
				else
					box(h * ratio, h);
				break;
			}
		}
		return out;
	}
}
