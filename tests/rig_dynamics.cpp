#include "Animation/RigDynamics.hpp"

#include <cassert>
#include <cmath>

using namespace CppProject::Animation;

int main()
{
	// Quaternion Euler roundtrip + shortest-path SLERP across 170 -> -170 wrap
	const auto qA = EulerDegToQuat(0.0, 0.0, 170.0);
	const auto qB = EulerDegToQuat(0.0, 0.0, -170.0);
	const auto qMid = SlerpQuat(qA, qB, 0.5);
	const auto eMid = QuatToEulerDeg(qMid);
	// Shortest path midpoint between +170 and -170 is +/-180, NOT 0!
	assert(std::abs(std::abs(eMid[2]) - 180.0) < 1e-4);

	// Deterministic damped spring secondary motion
	std::vector<std::array<double, 3>> target;
	for (int f = 0; f < 24; ++f)
		target.push_back({f < 4 ? 0.0 : 10.0, 0.0, 0.0});
	const auto sim1 = SimulateSpringFollower(target, SpringConfig{});
	const auto sim2 = SimulateSpringFollower(target, SpringConfig{});
	assert(sim1 == sim2 && sim1.size() == target.size());
	// Spring lags behind step at frame 4 and converges toward 10 by frame 23
	assert(sim1[4][0] < 5.0 && sim1.back()[0] > 7.0);

	SpringConfig coarse;
	coarse.dt = 0.5;
	coarse.substeps = 1;
	coarse.gravity = 0.0;
	std::vector<std::array<double, 3>> stepTarget(24, {10.0, 0.0, 0.0});
	stepTarget.front()[0] = 0.0;
	const auto coarseSim = SimulateSpringFollower(stepTarget, coarse);
	assert(coarseSim.size() == stepTarget.size());
	assert(std::abs(coarseSim[1][0] - 100.0 / 14.0) < 1e-12);
	for (const auto& p : coarseSim)
		assert(std::isfinite(p[0]) && p[0] >= 0.0 && p[0] <= 12.0 && p[1] == 0.0 && p[2] == 0.0);
	assert(std::abs(coarseSim.back()[0] - 10.0) < 1e-8);
	assert(coarseSim == SimulateSpringFollower(stepTarget, coarse));

	// Constraint DAG valid vs cycle detection
	const auto okDag = ValidateConstraintDag({{"hand", {"arm"}}, {"arm", {"body"}}, {"body", {}}});
	assert(okDag.valid && okDag.order.size() == 3);
	const auto badDag = ValidateConstraintDag({{"a", {"b"}}, {"b", {"c"}}, {"c", {"a"}}});
	assert(!badDag.valid && badDag.cycleNodes.size() >= 3);
	return 0;
}
