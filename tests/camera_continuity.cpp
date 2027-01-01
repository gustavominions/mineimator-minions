#include "Render/CameraContinuity.hpp"

#include <cassert>
#include <cmath>
#include <cstdio>
#include <vector>

using namespace CppProject::Render;

int main()
{
	// Occlusion positive and negative controls
	const Vec3d cam{0, -50, 10};
	const Box3D subject{"hero", {-4, 46, 0}, {4, 54, 20}};
	const Box3D wallInFront{"wall", {-20, 0, 0}, {20, 4, 30}};
	const Box3D wallBehind{"back_wall", {-20, 80, 0}, {20, 84, 30}};

	const auto clearRes = CheckBoxOcclusion(cam, subject, {wallBehind});
	assert(!clearRes.occluded && clearRes.visibilityFraction == 1.0 && clearRes.occluderIds.empty());

	const auto blockedRes = CheckBoxOcclusion(cam, subject, {wallInFront, wallBehind});
	assert(blockedRes.occluded && blockedRes.visibilityFraction == 0.0);
	assert(blockedRes.occluderIds.size() == 1 && blockedRes.occluderIds[0] == "wall");

	const Box3D sideSubject{"side_hero", {46, -4, 0}, {54, 4, 20}};
	const Box3D sidePillar{"pillar", {0, -0.5, -10}, {4, 0.5, 30}};
	const auto sideBlocked = CheckBoxOcclusion({-50, 0, 10}, sideSubject, {sidePillar});
	assert(!sideBlocked.occluded && sideBlocked.visibilityFraction == 0.8);
	assert(sideBlocked.occluderIds.size() == 1 && sideBlocked.occluderIds[0] == "pillar");

	const Box3D overheadSubject{"overhead_hero", {-4, -4, 46}, {4, 4, 54}};
	const Box3D overheadPillar{"overhead_pillar", {-20, -0.5, 0}, {20, 0.5, 4}};
	const auto overheadBlocked = CheckBoxOcclusion({0, 0, -50}, overheadSubject, {overheadPillar});
	assert(!overheadBlocked.occluded && overheadBlocked.visibilityFraction == 0.8);
	assert(overheadBlocked.occluderIds.size() == 1 && overheadBlocked.occluderIds[0] == "overhead_pillar");

	const Box3D enclosed{"enclosed", {-0.1, 48, 9.9}, {0.1, 49, 10.1}};
	const auto enclosedClear = CheckBoxOcclusion(cam, subject, {enclosed});
	assert(!enclosedClear.occluded && enclosedClear.visibilityFraction == 1.0 && enclosedClear.occluderIds.empty());
	const Box3D touches{"touches", {-1, 46, 9}, {1, 49, 11}};
	const auto touchesClear = CheckBoxOcclusion(cam, subject, {touches});
	assert(touchesClear.visibilityFraction == 1.0 && touchesClear.occluderIds.empty());
	const Box3D straddles{"straddles", {-0.1, 45, 9.9}, {0.1, 49, 10.1}};
	const auto straddlesBlocked = CheckBoxOcclusion(cam, subject, {enclosed, straddles});
	assert(!straddlesBlocked.occluded && straddlesBlocked.visibilityFraction == 0.8);
	assert(straddlesBlocked.occluderIds.size() == 1 && straddlesBlocked.occluderIds[0] == "straddles");
	const Box3D enclosedSide{"enclosed_side", {48, -0.1, 9.9}, {49, 0.1, 10.1}};
	const auto enclosedSideClear = CheckBoxOcclusion({-50, 0, 10}, sideSubject, {enclosedSide});
	assert(enclosedSideClear.visibilityFraction == 1.0 && enclosedSideClear.occluderIds.empty());
	const Box3D enclosedTop{"enclosed_top", {-0.1, -0.1, 48}, {0.1, 0.1, 49}};
	const auto enclosedTopClear = CheckBoxOcclusion({0, 0, -50}, overheadSubject, {enclosedTop});
	assert(enclosedTopClear.visibilityFraction == 1.0 && enclosedTopClear.occluderIds.empty());
	for (const Vec3d inside : {Vec3d{0, 47, 10}, Vec3d{0, 46, 10}})
	{
		const auto insideBlocked = CheckBoxOcclusion(inside, subject, {enclosed});
		assert(!insideBlocked.occluded && insideBlocked.visibilityFraction == 0.8);
		assert(insideBlocked.occluderIds.size() == 1 && insideBlocked.occluderIds[0] == "enclosed");
	}
	const Box3D flat{"flat", {-4, 46, 0}, {4, 46, 20}};
	const auto flatBlocked = CheckBoxOcclusion(cam, flat, {wallInFront});
	assert(flatBlocked.occluded && flatBlocked.visibilityFraction == 0.0);
	assert(flatBlocked.occluderIds.size() == 1 && flatBlocked.occluderIds[0] == "wall");

	// 180-degree rule continuity positive and negative controls
	const Vec3d charA{-20, 0, 0}, charB{20, 0, 0};
	const Vec3d cam1{-10, -40, 15}, cam2{10, -40, 15}, camCrossed{10, 40, 15};
	const auto okCut = Check180DegreeRule(charA, charB, cam1, cam2);
	assert(!okCut.crossed180Axis);
	const auto badCut = Check180DegreeRule(charA, charB, cam1, camCrossed);
	assert(badCut.crossed180Axis && badCut.cameraAngleChangeDeg > 90.0);
	const Vec3d miniatureA{-0.01, 0, 0}, miniatureB{0.01, 0, 0};
	const Vec3d miniatureCamA{-0.005, -0.02, 0.015}, miniatureCamB{0.005, 0.02, 0.015};
	const auto miniatureCut = Check180DegreeRule(miniatureA, miniatureB, miniatureCamA, miniatureCamB);
	assert(miniatureCut.sideShotA < 0 && miniatureCut.sideShotB > 0);
	assert(std::abs(miniatureCut.cameraAngleChangeDeg - 180.0) < 1e-5);
	assert(!Check180DegreeRule(miniatureA, miniatureB, miniatureCamA, {0.005, -0.02, 0.015}).crossed180Axis);
	assert(!Check180DegreeRule(miniatureA, miniatureB, miniatureCamA, {0.005, 0, 0.015}).crossed180Axis);
	assert(!Check180DegreeRule(miniatureA, miniatureA, miniatureCamA, miniatureCamB).crossed180Axis);
	assert(miniatureCut.crossed180Axis);
	assert(Check180DegreeRule(miniatureB, miniatureA, miniatureCamA, miniatureCamB).crossed180Axis);
	assert(Check180DegreeRule(miniatureA, miniatureB, miniatureCamB, miniatureCamA).crossed180Axis);
	assert(!Check180DegreeRule(miniatureA, miniatureB, miniatureCamA, {0.005, 0.0000005, 0.015}).crossed180Axis);
	std::puts("native shot continuity detects opposite-side miniature cameras");
	return 0;
}
