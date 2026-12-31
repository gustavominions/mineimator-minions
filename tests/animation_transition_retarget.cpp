#include "Animation/AnimationClipTransition.hpp"

#include <cassert>
#include <cmath>
#include <cstdio>
#include <vector>

using namespace CppProject::Animation;

int main()
{
	const TrsSample a{{0, 0, 0}, {0, 0, 0}, {1, 1, 1}};
	const TrsSample b{{10, 20, 30}, {90, 0, 0}, {2, 2, 2}};

	const auto mid = CrossfadeTrs(a, b, 0.5, TransitionCurve::Smoothstep);
	assert(std::abs(mid.pos[0] - 5.0) < 1e-9);
	assert(std::abs(mid.rot[0] - 45.0) < 1e-9);
	assert(std::abs(mid.scale[0] - 1.5) < 1e-9);

	const auto add = AdditiveBlendTrs(b, TrsSample{{2, -4, 6}, {10, 0, 0}, {1.5, 1, 1}}, 0.5);
	assert(std::abs(add.pos[0] - 11.0) < 1e-9 && std::abs(add.pos[1] - 18.0) < 1e-9);
	assert(std::abs(add.rot[0] - 95.0) < 1e-9);
	assert(std::abs(add.scale[0] - 2.5) < 1e-9);

	const auto retarget = MatchRigBones(
		{"Head", "Left_Arm", "Right_Arm", "Body", "Left_Leg"},
		{"head", "left arm", "right-arm", "Cape"});
	assert(retarget.matched.size() == 3);
	assert(retarget.matched.at("head") == "Head");
	assert(retarget.matched.at("left arm") == "Left_Arm");
	assert(retarget.matched.at("right-arm") == "Right_Arm");
	assert(retarget.unmatchedTargets.size() == 1 && retarget.unmatchedTargets[0] == "Cape");
	const auto ambiguousSource = MatchRigBones({"Arm A", "Arm-A", "Head"}, {"arm_a", "head"});
	const auto ambiguousTarget = MatchRigBones({"Left_Arm", "Head"}, {"left arm", "left-arm", "head"});
	assert(ambiguousSource.matched.size() == 1 && ambiguousSource.matched.at("head") == "Head");
	assert(ambiguousSource.unmatchedTargets == std::vector<std::string>{"arm_a"});
	assert(ambiguousTarget.matched.size() == 1 && ambiguousTarget.matched.at("head") == "Head");
	assert((ambiguousTarget.unmatchedTargets == std::vector<std::string>{"left arm", "left-arm"}));
	const auto duplicates = MatchRigBones({"Arm", "Arm", "!!!", "Head"}, {"arm", "???", "head", "head"});
	assert(duplicates.matched.empty());
	assert((duplicates.unmatchedTargets == std::vector<std::string>{"arm", "???", "head", "head"}));
	const auto reversed = MatchRigBones({"Arm-A", "Head", "Arm A"}, {"head", "arm_a"});
	assert(reversed.matched == ambiguousSource.matched && reversed.unmatchedTargets == ambiguousSource.unmatchedTargets);
	std::puts("native retarget skips ambiguous normalized source and target bones");
	return 0;
}
