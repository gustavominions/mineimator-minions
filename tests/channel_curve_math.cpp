#include "Animation/ChannelCurveMath.hpp"
#include <array>
#include <cassert>
#include <cmath>
#include <cstdio>
#include <limits>

using CppProject::EvaluateIndependentCurve;

static long double cubic(long double a, long double b, long double u)
{
	const long double v = 1 - u;
	return 3 * v * v * u * a + 3 * v * u * u * b + u * u * u;
}

static long double inverse(double a, double b, double t)
{
	if (a == 0 && b == 0)
		return std::cbrt(static_cast<long double>(t));
	if (a == 1 && b == 1)
		return -std::expm1(std::log1p(-static_cast<long double>(t)) / 3);
	if (a == 1 && b == 0)
		return 0.5L + std::cbrt((static_cast<long double>(t) - 0.5L) / 4);
	const bool reflect = t > 0.5;
	const long double x = reflect ? 1 - static_cast<long double>(b) : a;
	const long double y = reflect ? 1 - static_cast<long double>(a) : b;
	const long double target = reflect ? 1 - static_cast<long double>(t) : t;
	long double lo = 0, hi = 1;
	for (int i = 0; i < 80; ++i)
	{
		const long double mid = (lo + hi) / 2;
		if (cubic(x, y, mid) < target)
			lo = mid;
		else
			hi = mid;
	}
	const long double u = (lo + hi) / 2;
	return reflect ? 1 - u : u;
}

int main()
{
	int calls = 0;
	auto legacy = [&] { ++calls; return 0.314159; };
	auto eval = [&](double a, double b, double c, double d, double t) {
		return EvaluateIndependentCurve(a, b, c, d, t, legacy);
	};
	for (const double t : {0.0, 0.0001, 0.0017, 0.1234, 0.5, 0.9999, 1.0})
	{
		assert(eval(.1, .1, .9, .9, t) == t);
		assert(eval(1, 1, 0, 0, t) == t);
	}
	const double tiny = std::numeric_limits<double>::denorm_min();
	const std::array<double, 11> edges{tiny, 1e-300, 1e-18, 1e-12, 0.00001,
		std::nextafter(0.5, 0.0), 0.5, std::nextafter(0.5, 1.0), 0.99999,
		1 - 1e-12, std::nextafter(1.0, 0.0)};
	auto verify = [&](double a, double c, double t) {
		const long double u = inverse(a, c, t);
		const double y = eval(a, 0.1, c, 0.9, t);
		assert(std::abs(y - cubic(.1, .9, u)) < 2e-12);
		const double overshoot = eval(a, 1000000, c, -1000000, t);
		assert(std::abs(overshoot - cubic(1000000, -1000000, u)) < 2e-7);
		return y;
	};
	for (const double a : {0.0, .1, .25, .5, .9, 1.0})
		for (const double c : {0.0, .1, .25, .5, .9, 1.0})
		{
			assert(eval(a, 1000000, c, -1000000, 0) == 0);
			assert(eval(a, 1000000, c, -1000000, 1) == 1);
			double previous = 0;
			for (int i = 1; i < 1000; ++i)
			{
				const double y = verify(a, c, double(i) / 1000);
				assert(y > previous && y < 1);
				previous = y;
			}
			for (double t : edges)
				verify(a, c, t);
		}

	const double nearFlat = std::nextafter(1.0, 0.0);
	const double nearFlatOther = 1.0 - nearFlat;
	auto symmetricInverse = [&](double t) {
		const long double d = 0.75L * (2 * static_cast<long double>(nearFlatOther));
		const long double a = 1 + 3 * (static_cast<long double>(nearFlat) - nearFlatOther);
		long double lo = -0.5L, hi = 0.5L;
		for (int i = 0; i < 80; ++i)
		{
			const long double r = (lo + hi) / 2;
			if (r * (d + a * r * r) < static_cast<long double>(t) - 0.5L)
				lo = r;
			else
				hi = r;
		}
		return 0.5L + (lo + hi) / 2;
	};
	for (double t : {std::nextafter(0.5, 0.0), 0.5, std::nextafter(0.5, 1.0), 0.499999, 0.500001})
	{
		const long double u = symmetricInverse(t);
		assert(std::abs(eval(nearFlat, .1, nearFlatOther, .9, t) - cubic(.1, .9, u)) < 2e-12);
	}
	assert(eval(.25, 2, .75, 2, .5) == 1.625);
	assert(eval(.25, -2, .75, -2, .5) == -1.375);
	assert(calls == 0);
	assert(eval(.1, .1, .9, .9, -0.01) == 0.314159);
	assert(eval(.1, .1, .9, .9, 1.01) == 0.314159);
	assert(eval(-0.1, .1, .9, .9, .5) == 0.314159);
	assert(eval(.1, std::numeric_limits<double>::infinity(), .9, .9, .5) == 0.314159);
	assert(eval(.1, .1, .9, .9, std::numeric_limits<double>::quiet_NaN()) == 0.314159);
	assert(calls == 5);
	std::puts("native independent curves preserve exact endpoints and linear progress, invert nonlinear timing and retain overshoot");
}
