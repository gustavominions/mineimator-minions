#pragma once

namespace CppProject
{
	template<class Evaluate>
	inline double EvaluateIndependentCurve(double inX, double inY, double outX, double outY, double t, Evaluate evaluate)
	{
		if (inX == inY && outX == outY && t >= 0.0 && t <= 1.0)
			return t;
		return evaluate();
	}
}
