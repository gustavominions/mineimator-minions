#pragma once
#include <cmath>
#include <limits>

namespace CppProject
{
	template<class Evaluate>
	inline double EvaluateIndependentCurve(double inX, double inY, double outX, double outY, double t, Evaluate evaluate)
	{
		if (!(t >= 0.0 && t <= 1.0) || !(inX >= 0.0 && inX <= 1.0) || !(outX >= 0.0 && outX <= 1.0) ||
			!(std::abs(inY) <= 1000000.0) || !(std::abs(outY) <= 1000000.0))
			return evaluate();
		if (t == 0.0 || t == 1.0 || (inX == inY && outX == outY))
			return t;

		auto bezier = [](double a, double b, double u)
		{
			const double v = 1.0 - u;
			return u * (3.0 * v * v * a + u * (3.0 * v * b + u));
		};

		const double x1 = 1.0 - inX;
		const double x2 = 1.0 - outX;
		// centered residual avoids cancellation near crossed flat handles
		const double center = std::fma(0.375, outX - x1, 0.5 - t);
		const double a = 1.0 + 3.0 * (inX - outX);
		const double b = 1.5 * (x1 - outX);
		const double c = 0.75 * (x1 + outX);
		auto residual = [&](double u)
		{
			if (u < 0.25)
				return bezier(inX, outX, u) - t;
			if (u > 0.75)
				return (1.0 - t) - bezier(x2, x1, 1.0 - u);
			const double r = u - 0.5;
			return std::fma(r, (a * r + b) * r + c, center);
		};

		// nonnegative corner derivatives keep the Newton step valid for crossed handles
		const double w00 = x1 * x2, w10 = inX * x2;
		const double w01 = x1 * outX, w11 = inX * outX;
		double lower = 0.0, upper = 1.0, u = t;
		for (int i = 0; i < 12; ++i)
		{
			const double error = residual(u);
			if (error == 0.0)
				return bezier(inY, outY, u);
			if (error < 0.0)
				lower = u;
			else
				upper = u;

			const double v = 1.0 - u, z = v - u;
			const double derivative = 3.0 * (w00 * u * u + w10 * z * z + 2.0 * w01 * u * v + w11 * v * v);
			if (derivative > 0.0)
			{
				const double step = error / derivative;
				if (std::abs(step) <= 2.0 * std::numeric_limits<double>::epsilon())
					return bezier(inY, outY, u);
				const double next = u - step;
				if (next > lower && next < upper)
				{
					u = next;
					continue;
				}
			}
			u = lower + (upper - lower) * 0.5;
		}

		for (int i = 0; i < 56; ++i)
		{
			u = lower + (upper - lower) * 0.5;
			if (u == lower || u == upper)
				break;
			const double error = residual(u);
			if (error == 0.0)
				break;
			if (error < 0.0)
				lower = u;
			else
				upper = u;
		}
		return bezier(inY, outY, u);
	}
}
