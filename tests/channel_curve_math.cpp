#include "Animation/ChannelCurveMath.hpp"
#include <cassert>
#include <cmath>
#include <cstdio>
#include <initializer_list>

using CppProject::EvaluateIndependentCurve;

int main()
{
	int calls = 0;
	auto legacy = [&] { ++calls; return 0.314159; };
	for (const double t : {0.0, 0.0001, 0.0017, 0.1234, 0.5, 0.9999, 1.0})
	{
		assert(EvaluateIndependentCurve(.1, .1, .9, .9, t, legacy) == t);
		assert(EvaluateIndependentCurve(1, 1, 0, 0, t, legacy) == t);
	}
	assert(calls == 0);
	assert(EvaluateIndependentCurve(.1, .2, .9, .9, .01, legacy) == 0.314159);
	assert(EvaluateIndependentCurve(.1, .1, .9, .8, .99, legacy) == 0.314159);
	assert(EvaluateIndependentCurve(.1, .1, .9, .9, -0.01, legacy) == 0.314159);
	assert(EvaluateIndependentCurve(.1, .1, .9, .9, 1.01, legacy) == 0.314159);
	assert(calls == 4);
	std::puts("native independent linear curve evaluates exact progress and preserves nonlinear fallback");
}
