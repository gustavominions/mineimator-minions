#include "Animation/MotionQuality.hpp"

#include <cassert>
#include <cstdio>
#include <cmath>
#include <vector>

using namespace CppProject::Animation;

int main()
{
	MotionQualityConfig cfg;
	cfg.fps = 24.0;
	cfg.speedSpikeThreshold = 100.0;
	cfg.jerkSpikeThreshold = 1000.0;
	cfg.checkFootSlide = true;
	cfg.groundZ = 0.0;
	cfg.contactTolerance = 0.5;
	cfg.footSlideThreshold = 0.2;

	// Negative control: smooth constant-velocity aerial motion (no spikes, no foot slide)
	std::vector<MotionSample> smooth;
	for (int f = 0; f <= 10; ++f)
		smooth.push_back({ double(f), { double(f) * 1.0, 0.0, 5.0 }, {0, 0, 0} });
	const auto cleanReport = AnalyzeMotion(smooth, cfg);
	assert(std::abs(cleanReport.arcLength - 10.0) < 1e-9);
	assert(std::abs(cleanReport.maxSpeed - 24.0) < 1e-9);
	assert(cleanReport.maxAcceleration < 1e-9);
	assert(cleanReport.maxJerk < 1e-9);
	assert(cleanReport.speedSpikes.empty() && cleanReport.jerkSpikes.empty() && cleanReport.footSlides.empty());

	// Positive control 1: sudden teleport/pop at frame 5 triggers both speed and jerk spikes
	auto popped = smooth;
	popped[5].worldPos[0] += 50.0;
	const auto popReport = AnalyzeMotion(popped, cfg);
	assert(!popReport.speedSpikes.empty() && popReport.speedSpikes[0].frame == 5.0);
	assert(!popReport.jerkSpikes.empty());

	// Positive control 2: foot sliding along Z=0 ground plane
	std::vector<MotionSample> sliding;
	for (int f = 0; f <= 5; ++f)
		sliding.push_back({ double(f), { double(f) * 0.5, 0.0, 0.1 }, {0, 0, 0} });
	const auto slideReport = AnalyzeMotion(sliding, cfg);
	assert(slideReport.footSlides.size() == 5);

	// Negative control 2: planted foot at Z=0 (zero XY slide)
	std::vector<MotionSample> planted;
	for (int f = 0; f <= 5; ++f)
		planted.push_back({ double(f), { 2.0, 3.0, 0.0 }, {0, 0, 0} });
	const auto plantedReport = AnalyzeMotion(planted, cfg);
	assert(plantedReport.footSlides.empty());

	MotionQualityConfig cubicCfg;
	cubicCfg.fps = 1.0;
	cubicCfg.jerkSpikeThreshold = 5.0;
	const std::vector<std::vector<double>> cubicFrames{{0, 1, 3, 6}, {0, 3, 5, 6}, {0, 2, 4, 6}};
	const double oldJerk[]{4.8, 8.0, 6.0};
	for (std::size_t caseIndex = 0; caseIndex < cubicFrames.size(); ++caseIndex)
	{
		std::vector<MotionSample> cubic;
		for (double t : cubicFrames[caseIndex])
			cubic.push_back({t, {t * t * t, 0, 0}, {0, 0, 0}});
		const auto rep = AnalyzeMotion(cubic, cubicCfg);
		assert(std::abs(rep.maxJerk - oldJerk[caseIndex]) < 1e-9);
		if (caseIndex == 0) assert(rep.jerkSpikes.empty());
		else assert(rep.jerkSpikes.size() == 1 && std::abs(rep.jerkSpikes[0].value - oldJerk[caseIndex]) < 1e-9);
	}

	std::puts("native motion jerk baseline observed 4.8 and 8.0 instead of 6.0, threshold miss verified");

	// AABB clearance & penetration depth
	const Aabb3D boxA{{0, 0, 0}, {2, 2, 2}};
	const Aabb3D boxB{{1.5, 0, 0}, {3.5, 2, 2}};
	const Aabb3D boxC{{5, 0, 0}, {6, 2, 2}};
	assert(boxA.Intersects(boxB) && std::abs(boxA.PenetrationDepth(boxB) - 0.5) < 1e-9);
	assert(!boxA.Intersects(boxC) && boxA.PenetrationDepth(boxC) == 0.0);
	return 0;
}
