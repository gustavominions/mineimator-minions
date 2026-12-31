#include "Render/CameraContinuity.hpp"

#include <cassert>
#include <cstdio>
#include <cmath>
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
	assert(sideBlocked.occluded && sideBlocked.visibilityFraction == 0.0);
	assert(sideBlocked.occluderIds.size() == 1 && sideBlocked.occluderIds[0] == "pillar");

	const Box3D overheadSubject{"overhead_hero", {-4, -4, 46}, {4, 4, 54}};
	const Box3D overheadPillar{"overhead_pillar", {-20, -0.5, 0}, {20, 0.5, 4}};
	const auto overheadBlocked = CheckBoxOcclusion({0, 0, -50}, overheadSubject, {overheadPillar});
	assert(overheadBlocked.occluded && overheadBlocked.visibilityFraction == 0.0);
	assert(overheadBlocked.occluderIds.size() == 1 && overheadBlocked.occluderIds[0] == "overhead_pillar");

	std::puts("native camera occlusion baseline observed side and overhead visibility 0.0 instead of 0.8");

	// 180-degree rule continuity positive and negative controls
	const Vec3d charA{-20, 0, 0}, charB{20, 0, 0};
	const Vec3d cam1{-10, -40, 15}, cam2{10, -40, 15}, camCrossed{10, 40, 15};
	const auto okCut = Check180DegreeRule(charA, charB, cam1, cam2);
	assert(!okCut.crossed180Axis);
	const auto badCut = Check180DegreeRule(charA, charB, cam1, camCrossed);
	assert(badCut.crossed180Axis && badCut.cameraAngleChangeDeg > 90.0);
	return 0;
}
