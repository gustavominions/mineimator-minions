#include "Animation/RigDynamics.hpp"

#include <cassert>
#include <cmath>
#include <cstdio>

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

	const auto equivalent = [](const Quat& a, const Quat& b)
	{
		const double dot = std::abs(a.w*b.w + a.x*b.x + a.y*b.y + a.z*b.z);
		return std::abs(dot - 1.0) < 1e-12;
	};
	const auto witness = EulerDegToQuat(30.0,90.0,70.0);
	const auto witnessEuler = QuatToEulerDeg(witness);
	const auto witnessRoundtrip = EulerDegToQuat(witnessEuler[0],witnessEuler[1],witnessEuler[2]);
	std::printf("quaternion singular witness: %.17g\n",std::abs(witness.w*witnessRoundtrip.w +
		witness.x*witnessRoundtrip.x + witness.y*witnessRoundtrip.y + witness.z*witnessRoundtrip.z));
	std::fflush(stdout);
	assert(equivalent(witness,witnessRoundtrip));
	for (double pitch : {-90.0, 90.0})
		for (double roll : {-170.0, -45.0, 0.0, 30.0, 70.0, 170.0})
			for (double yaw : {-170.0, -20.0, 0.0, 45.0, 70.0, 170.0})
			{
				const auto q = EulerDegToQuat(roll, pitch, yaw);
				const auto e = QuatToEulerDeg(q);
				const auto neg = QuatToEulerDeg(Quat{-q.w,-q.x,-q.y,-q.z});
				assert(e[0] == 0.0 && e[1] == pitch);
				assert(equivalent(q, EulerDegToQuat(e[0], e[1], e[2])));
				assert(equivalent(q, EulerDegToQuat(neg[0], neg[1], neg[2])));
			}
	const auto north = QuatToEulerDeg(EulerDegToQuat(30.0,90.0,70.0));
	const auto south = QuatToEulerDeg(EulerDegToQuat(70.0,-90.0,-20.0));
	assert(std::abs(north[2]-40.0)<1e-10 && std::abs(south[2]-50.0)<1e-10);
	const auto oldNonsingular = [](const Quat& input)
	{
		const auto q = input.Normalized();
		constexpr double R2D = 180.0 / 3.14159265358979323846;
		return std::array<double,3>{
			std::atan2(2.0*(q.w*q.x+q.y*q.z),1.0-2.0*(q.x*q.x+q.y*q.y))*R2D,
			std::asin(std::clamp(2.0*(q.w*q.y-q.z*q.x),-1.0,1.0))*R2D,
			std::atan2(2.0*(q.w*q.z+q.x*q.y),1.0-2.0*(q.y*q.y+q.z*q.z))*R2D};
	};
	for (double pitch : {-89.999999, -89.999, -45.0, 0.0, 45.0, 89.999, 89.999999})
	{
		const auto q = EulerDegToQuat(30.0,pitch,70.0);
		const auto e = QuatToEulerDeg(q);
		assert(e == oldNonsingular(q));
		assert(equivalent(q, EulerDegToQuat(e[0],e[1],e[2])));
	}
	const auto zero = QuatToEulerDeg(Quat{0,0,0,0});
	assert(zero[0]==0 && zero[1]==0 && zero[2]==0);
	const auto scaled = EulerDegToQuat(30.0,90.0,70.0);
	const auto scaledEuler = QuatToEulerDeg(Quat{scaled.w*2,scaled.x*2,scaled.y*2,scaled.z*2});
	assert(equivalent(scaled,EulerDegToQuat(scaledEuler[0],scaledEuler[1],scaledEuler[2])));
	const auto locked = SlerpQuat(EulerDegToQuat(20.0,90.0,60.0), EulerDegToQuat(40.0,90.0,80.0),0.5);
	const auto lockedEuler = QuatToEulerDeg(locked);
	assert(equivalent(locked,EulerDegToQuat(lockedEuler[0],lockedEuler[1],lockedEuler[2])));

	std::puts("quaternion singular orientations and nonsingular parity passed");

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
