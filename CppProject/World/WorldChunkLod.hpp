#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <vector>

namespace CppProject::WorldLod
{
	struct Vec3
	{
		double x = 0.0, y = 0.0, z = 0.0;
	};

	struct Plane
	{
		double a = 0.0, b = 0.0, c = 0.0, d = 0.0;

		void Normalize()
		{
			const double len = std::sqrt(a * a + b * b + c * c);
			if (len > 1e-12)
			{
				a /= len; b /= len; c /= len; d /= len;
			}
		}

		double SignedDistance(const Vec3& p) const
		{
			return a * p.x + b * p.y + c * p.z + d;
		}
	};

	struct Frustum
	{
		// Order: Left, Right, Bottom, Top, Near, Far (inward-facing normals)
		std::array<Plane, 6> planes{};

		bool IntersectsAabb(const Vec3& bmin, const Vec3& bmax) const
		{
			for (const auto& p : planes)
			{
				// Positive vertex along plane normal
				const Vec3 pv{
					p.a >= 0.0 ? bmax.x : bmin.x,
					p.b >= 0.0 ? bmax.y : bmin.y,
					p.c >= 0.0 ? bmax.z : bmin.z
				};
				if (p.SignedDistance(pv) < 0.0)
					return false;
			}
			return true;
		}
	};

	// Builds a camera frustum from position, forward, up, vertical FOV (degrees), aspect, near, far
	inline Frustum BuildCameraFrustum(
		const Vec3& pos, const Vec3& forwardIn, const Vec3& upIn,
		double vfovDeg, double aspect, double zNear, double zFar)
	{
		auto norm = [](const Vec3& v) -> Vec3 {
			const double l = std::sqrt(v.x * v.x + v.y * v.y + v.z * v.z);
			return l > 1e-12 ? Vec3{v.x / l, v.y / l, v.z / l} : Vec3{0, 1, 0};
		};
		auto cross = [](const Vec3& a, const Vec3& b) -> Vec3 {
			return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x};
		};
		auto dot = [](const Vec3& a, const Vec3& b) -> double {
			return a.x * b.x + a.y * b.y + a.z * b.z;
		};
		auto makePlane = [&](const Vec3& nIn, const Vec3& pt) -> Plane {
			const Vec3 n = norm(nIn);
			return {n.x, n.y, n.z, -dot(n, pt)};
		};

		const Vec3 fwd = norm(forwardIn);
		const Vec3 right = norm(cross(fwd, upIn));
		const Vec3 up = norm(cross(right, fwd));

		const double halfV = std::tan(std::clamp(vfovDeg, 5.0, 170.0) * 0.5 * 3.14159265358979323846 / 180.0);
		const double halfH = halfV * std::max(0.1, aspect);

		const Vec3 nearC{pos.x + fwd.x * zNear, pos.y + fwd.y * zNear, pos.z + fwd.z * zNear};
		const Vec3 farC{pos.x + fwd.x * zFar, pos.y + fwd.y * zFar, pos.z + fwd.z * zFar};

		// Side plane inward normals
		const Vec3 leftN{fwd.x * halfH + right.x, fwd.y * halfH + right.y, fwd.z * halfH + right.z};
		const Vec3 rightN{fwd.x * halfH - right.x, fwd.y * halfH - right.y, fwd.z * halfH - right.z};
		const Vec3 bottomN{fwd.x * halfV + up.x, fwd.y * halfV + up.y, fwd.z * halfV + up.z};
		const Vec3 topN{fwd.x * halfV - up.x, fwd.y * halfV - up.y, fwd.z * halfV - up.z};

		Frustum f;
		f.planes[0] = makePlane(leftN, pos);
		f.planes[1] = makePlane(rightN, pos);
		f.planes[2] = makePlane(bottomN, pos);
		f.planes[3] = makePlane(topN, pos);
		f.planes[4] = makePlane(fwd, nearC);
		f.planes[5] = makePlane({-fwd.x, -fwd.y, -fwd.z}, farC);
		return f;
	}

	enum class LodLevel : int
	{
		Lod0_Full = 0,
		Lod1_Half = 1,
		Lod2_Quarter = 2,
		Lod3_Impostor = 3,
		Culled = 4
	};

	struct LodConfig
	{
		double lod0MaxDist = 128.0;
		double lod1MaxDist = 256.0;
		double lod2MaxDist = 512.0;
		double maxRenderDist = 1024.0;
		double hysteresis = 8.0;
		std::size_t maxActiveChunks = 512;
	};

	struct ChunkCoord
	{
		int cx = 0;
		int cz = 0;
		int minY = -64;
		int maxY = 320;
		LodLevel previousLod = LodLevel::Culled;
	};

	struct ChunkDecision
	{
		int cx = 0;
		int cz = 0;
		double distance = 0.0;
		LodLevel lod = LodLevel::Culled;
		bool frustumVisible = false;
	};

	struct StreamingPlan
	{
		std::vector<ChunkDecision> active;
		std::size_t totalEvaluated = 0;
		std::size_t frustumCulled = 0;
		std::size_t distanceCulled = 0;
		std::size_t budgetCulled = 0;
		std::array<std::size_t, 4> lodCounts{0, 0, 0, 0};
		double estimatedVertexRatio = 1.0; // relative to rendering all evaluated chunks at LOD0
	};

	inline LodLevel ClassifyChunkLod(double dist, LodLevel prev, const LodConfig& cfg)
	{
		if (dist > cfg.maxRenderDist)
			return LodLevel::Culled;
		const double h = std::max(0.0, cfg.hysteresis);
		const double t0 = cfg.lod0MaxDist + (prev == LodLevel::Lod0_Full ? h : 0.0);
		const double t1 = cfg.lod1MaxDist + (prev == LodLevel::Lod1_Half ? h : 0.0);
		const double t2 = cfg.lod2MaxDist + (prev == LodLevel::Lod2_Quarter ? h : 0.0);
		if (dist <= t0) return LodLevel::Lod0_Full;
		if (dist <= t1) return LodLevel::Lod1_Half;
		if (dist <= t2) return LodLevel::Lod2_Quarter;
		return LodLevel::Lod3_Impostor;
	}

	inline StreamingPlan ComputeStreamingPlan(
		const std::vector<ChunkCoord>& chunks,
		const Vec3& cameraPos,
		const Frustum& frustum,
		const LodConfig& cfg)
	{
		StreamingPlan plan;
		plan.totalEvaluated = chunks.size();
		std::vector<ChunkDecision> visible;
		visible.reserve(chunks.size());

		for (const auto& c : chunks)
		{
			const Vec3 bmin{double(c.cx) * 16.0, double(c.cz) * 16.0, double(c.minY)};
			const Vec3 bmax{double(c.cx + 1) * 16.0, double(c.cz + 1) * 16.0, double(c.maxY)};
			const Vec3 center{(bmin.x + bmax.x) * 0.5, (bmin.y + bmax.y) * 0.5, std::clamp(cameraPos.z, bmin.z, bmax.z)};
			const double dx = center.x - cameraPos.x;
			const double dy = center.y - cameraPos.y;
			const double dz = center.z - cameraPos.z;
			const double dist = std::sqrt(dx * dx + dy * dy + dz * dz);

			if (dist > cfg.maxRenderDist)
			{
				++plan.distanceCulled;
				continue;
			}
			if (!frustum.IntersectsAabb(bmin, bmax))
			{
				++plan.frustumCulled;
				continue;
			}
			const LodLevel lod = ClassifyChunkLod(dist, c.previousLod, cfg);
			if (lod == LodLevel::Culled)
			{
				++plan.distanceCulled;
				continue;
			}
			visible.push_back({c.cx, c.cz, dist, lod, true});
		}

		// Deterministic nearest-first sort with coordinate tie-breaker
		std::sort(visible.begin(), visible.end(), [](const ChunkDecision& a, const ChunkDecision& b) {
			if (std::abs(a.distance - b.distance) > 1e-6)
				return a.distance < b.distance;
			if (a.cx != b.cx) return a.cx < b.cx;
			return a.cz < b.cz;
		});

		if (visible.size() > cfg.maxActiveChunks)
		{
			plan.budgetCulled = visible.size() - cfg.maxActiveChunks;
			visible.resize(cfg.maxActiveChunks);
		}

		static constexpr double kLodVertexWeight[4] = {1.0, 0.35, 0.12, 0.03};
		double weightedSum = 0.0;
		for (const auto& d : visible)
		{
			const int idx = static_cast<int>(d.lod);
			if (idx >= 0 && idx < 4)
			{
				++plan.lodCounts[idx];
				weightedSum += kLodVertexWeight[idx];
			}
		}
		plan.active = std::move(visible);
		plan.estimatedVertexRatio = plan.totalEvaluated > 0
			? weightedSum / double(plan.totalEvaluated)
			: 0.0;
		return plan;
	}
}
