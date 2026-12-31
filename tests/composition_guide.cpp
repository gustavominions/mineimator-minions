#include "Render/CompositionGuide.hpp"
#include <cmath>
#include <limits>

using namespace CppProject::CompositionGuide;

static bool near(double a, double b)
{
	return std::abs(a - b) < 1e-9;
}

int main()
{
	const auto center = Build(Mode::Center, 10, 20, 1920, 1080);
	if (center.count != 2 || center.values[0].x1 != 970 || center.values[0].x2 != 970 ||
		center.values[0].y1 != 20 || center.values[0].y2 != 1100 ||
		center.values[1].x1 != 10 || center.values[1].x2 != 1930 || center.values[1].y1 != 560 ||
		center.values[1].y2 != 560)
		return 1;
	const auto safe = Build(Mode::SafeArea, 10, 20, 1000, 500);
	if (safe.count != 8 || !near(safe.values[0].x1, 60) || !near(safe.values[0].y1, 45) ||
		!near(safe.values[0].x2, 960) || !near(safe.values[2].y1, 495) ||
		!near(safe.values[4].x1, 110) || !near(safe.values[4].y1, 70) ||
		!near(safe.values[4].x2, 910) || !near(safe.values[6].y1, 470))
		return 2;
	for (const auto dims : std::array<std::array<double, 2>, 4>{{{1920, 1080}, {1080, 1920}, {3000, 1000}, {2390, 1000}}})
	{
		const auto cinema = Build(Mode::Cinema, 10, 20, dims[0], dims[1]);
		const double w = cinema.values[0].x2 - cinema.values[0].x1;
		const double h = cinema.values[1].y2 - cinema.values[1].y1;
		if (cinema.count != 4 || !near(w / h, 2.39) ||
			!(near(w, dims[0]) || near(h, dims[1])) ||
			!near((cinema.values[0].x1 + cinema.values[0].x2) * .5, 10 + dims[0] * .5) ||
			!near((cinema.values[1].y1 + cinema.values[1].y2) * .5, 20 + dims[1] * .5))
			return 3;
	}
	if (Build(Mode::Cinema, 0, 0, 0, 2).count ||
		Build(Mode::SafeArea, std::numeric_limits<double>::infinity(), 0, 2, 3).count ||
		Build(Mode::Center, 0, 0, 2, -3).count)
		return 4;
	return 0;
}
