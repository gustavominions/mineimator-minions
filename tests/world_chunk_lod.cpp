#include "World/WorldChunkLod.hpp"

#include <cassert>
#include <iostream>
#include <vector>

using namespace CppProject::WorldLod;

int main()
{
	// Camera at origin looking along +Y, Z is up
	const Vec3 camPos{0.0, 0.0, 64.0};
	const Vec3 camFwd{0.0, 1.0, 0.0};
	const Vec3 camUp{0.0, 0.0, 1.0};
	const Frustum frustum = BuildCameraFrustum(camPos, camFwd, camUp, 60.0, 16.0 / 9.0, 1.0, 1024.0);

	// 1. Frustum AABB intersection positive & negative
	assert(frustum.IntersectsAabb({-8, 32, 0}, {8, 48, 128}));       // directly ahead
	assert(!frustum.IntersectsAabb({-8, -96, 0}, {8, -80, 128}));    // behind camera
	assert(!frustum.IntersectsAabb({500, 32, 0}, {516, 48, 128}));   // far right outside FOV

	// 2. Streaming plan over a 33x33 chunk grid (1089 chunks)
	std::vector<ChunkCoord> grid;
	for (int cx = -16; cx <= 16; ++cx)
		for (int cz = -16; cz <= 16; ++cz)
			grid.push_back({cx, cz, -64, 320, LodLevel::Culled});

	LodConfig cfg;
	cfg.lod0MaxDist = 96.0;
	cfg.lod1MaxDist = 192.0;
	cfg.lod2MaxDist = 320.0;
	cfg.maxRenderDist = 480.0;
	cfg.maxActiveChunks = 200;

	const StreamingPlan plan = ComputeStreamingPlan(grid, camPos, frustum, cfg);
	assert(plan.totalEvaluated == grid.size());
	assert(plan.frustumCulled > 200);
	assert(plan.active.size() <= cfg.maxActiveChunks);
	assert(plan.lodCounts[0] > 0 && plan.lodCounts[1] > 0);
	assert(plan.estimatedVertexRatio < 0.25);

	// Verify nearest-first ordering
	for (std::size_t i = 1; i < plan.active.size(); ++i)
		assert(plan.active[i].distance + 1e-6 >= plan.active[i - 1].distance);

	// 3. Hysteresis prevents popping right at LOD0/LOD1 boundary
	const LodLevel stayLod0 = ClassifyChunkLod(cfg.lod0MaxDist + 4.0, LodLevel::Lod0_Full, cfg);
	const LodLevel enterLod1 = ClassifyChunkLod(cfg.lod0MaxDist + 4.0, LodLevel::Lod1_Half, cfg);
	assert(stayLod0 == LodLevel::Lod0_Full);
	assert(enterLod1 == LodLevel::Lod1_Half);

	LodConfig budget;
	budget.maxActiveChunks = 1;
	const std::vector<ChunkCoord> adjacent{{0, 0}, {1, 0}};
	const Frustum unrestricted{};
	const Vec3 justRight{16.0 + 1e-8, 8.0, 64.0};
	const Vec3 exactCenter{16.0, 8.0, 64.0};
	const auto nearRight = ComputeStreamingPlan(adjacent, justRight, unrestricted, budget);
	const auto tied = ComputeStreamingPlan(adjacent, exactCenter, unrestricted, budget);
	assert(nearRight.active.size() == 1 && nearRight.active.front().cx == 0);
	assert(tied.active.size() == 1 && tied.active.front().cx == 0);
	assert(nearRight.budgetCulled == 1 && tied.budgetCulled == 1);

	std::cout << "native lod baseline observed farther cx=0 under budget1; exact tie preserved\n";
	std::cout << "world_chunk_lod passed (active=" << plan.active.size()
	          << ", culled=" << plan.frustumCulled
	          << ", vertexRatio=" << plan.estimatedVertexRatio << ")\n";
	return 0;
}
