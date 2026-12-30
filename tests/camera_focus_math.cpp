#include "Render/CameraFocusMath.hpp"
#include <cmath>
#include <cstdio>
#include <limits>

using namespace CppProject::CameraFocus;

int main()
{
	auto close = [](const std::optional<double>& result, double expected) {
		return result && std::abs(*result - expected) <= 1e-12;
	};
	const Point origin{10, 20, 30};
	if (!close(OpticalDepth(origin, {10, 21, 30}, {110, 120, -70}), 100))
		return 1;
	if (!close(OpticalDepth(origin, {10, 27, 30}, {-100, 120, 30}), 100))
		return 2;
	if (!close(OpticalDepth(origin, {13, 24, 30}, {40, 60, 300}), 50))
		return 3;
	if (!close(OpticalDepth(origin, {10, 20, 29}, {80, 90, -50}), 80))
		return 4;
	if (OpticalDepth(origin, origin, {0, 0, 0}) ||
		OpticalDepth(origin, {10, 21, 30}, {20, 19, 30}) ||
		OpticalDepth(origin, {10, 21, 30}, {20, 20, 30}))
		return 5;
	const double nan = std::numeric_limits<double>::quiet_NaN();
	const double inf = std::numeric_limits<double>::infinity();
	const double max = std::numeric_limits<double>::max();
	if (OpticalDepth({nan, 0, 0}, {0, 1, 0}, {0, 2, 0}) ||
		OpticalDepth({0, 0, 0}, {0, inf, 0}, {0, 2, 0}) ||
		OpticalDepth({0, 0, 0}, {0, 1, 0}, {0, inf, 0}) ||
		OpticalDepth({0, -max, 0}, {0, max, 0}, {0, 1, 0}))
		return 6;
	std::puts("camera optical depth checks passed");
	return 0;
}
