#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <string>
#include <vector>

namespace CppProject::Render
{
	struct Vec3d
	{
		double x = 0, y = 0, z = 0;
		Vec3d operator+(const Vec3d& o) const { return {x + o.x, y + o.y, z + o.z}; }
		Vec3d operator-(const Vec3d& o) const { return {x - o.x, y - o.y, z - o.z}; }
		Vec3d operator*(double s) const { return {x * s, y * s, z * s}; }
	};

	inline double Dot(const Vec3d& a, const Vec3d& b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
	inline Vec3d Cross(const Vec3d& a, const Vec3d& b) { return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x}; }
	inline double Length(const Vec3d& v) { return std::sqrt(Dot(v, v)); }
	inline Vec3d Normalize(const Vec3d& v)
	{
		const double l = Length(v);
		return l > 1e-12 ? Vec3d{v.x / l, v.y / l, v.z / l} : Vec3d{0, 1, 0};
	}

	struct Box3D
	{
		std::string id;
		Vec3d min{0, 0, 0};
		Vec3d max{0, 0, 0};

		Vec3d Center() const { return {(min.x + max.x) * 0.5, (min.y + max.y) * 0.5, (min.z + max.z) * 0.5}; }

		std::array<Vec3d, 8> Corners() const
		{
			return {{
				{min.x, min.y, min.z}, {max.x, min.y, min.z},
				{min.x, max.y, min.z}, {max.x, max.y, min.z},
				{min.x, min.y, max.z}, {max.x, min.y, max.z},
				{min.x, max.y, max.z}, {max.x, max.y, max.z}
			}};
		}
	};

	// Slab test for ray-AABB intersection on segment t in (0, maxT)
	inline bool RayIntersectsBox(const Vec3d& origin, const Vec3d& dir, double maxT, const Box3D& box, double& hitT)
	{
		double tmin = 1e-5;
		double tmax = maxT - 1e-4;
		auto slab = [&](double o, double d, double bmin, double bmax) -> bool {
			if (std::abs(d) < 1e-12)
				return o >= bmin && o <= bmax;
			double inv = 1.0 / d;
			double t1 = (bmin - o) * inv;
			double t2 = (bmax - o) * inv;
			if (t1 > t2) std::swap(t1, t2);
			tmin = std::max(tmin, t1);
			tmax = std::min(tmax, t2);
			return tmax >= tmin;
		};
		if (!slab(origin.x, dir.x, box.min.x, box.max.x) ||
			!slab(origin.y, dir.y, box.min.y, box.max.y) ||
			!slab(origin.z, dir.z, box.min.z, box.max.z))
			return false;
		hitT = tmin;
		return true;
	}

	struct OcclusionResult
	{
		bool occluded = false;
		double visibilityFraction = 1.0;
		std::vector<std::string> occluderIds;
	};

	inline OcclusionResult CheckBoxOcclusion(const Vec3d& camPos, const Box3D& target, const std::vector<Box3D>& blockers)
	{
		const Vec3d c = target.Center();
		const Vec3d view = c - camPos;
		const double ax = std::abs(view.x), ay = std::abs(view.y), az = std::abs(view.z);
		std::array<Vec3d, 5> probes{};
		if (ax > ay && ax >= az)
			probes = {{c, {c.x, target.min.y, target.min.z}, {c.x, target.max.y, target.min.z},
				{c.x, target.min.y, target.max.z}, {c.x, target.max.y, target.max.z}}};
		else if (az > ay && az > ax)
			probes = {{c, {target.min.x, target.min.y, c.z}, {target.max.x, target.min.y, c.z},
				{target.min.x, target.max.y, c.z}, {target.max.x, target.max.y, c.z}}};
		else
			probes = {{c, {target.min.x, c.y, target.min.z}, {target.max.x, c.y, target.min.z},
				{target.min.x, c.y, target.max.z}, {target.max.x, c.y, target.max.z}}};
		const bool cameraInside = camPos.x >= target.min.x && camPos.x <= target.max.x &&
			camPos.y >= target.min.y && camPos.y <= target.max.y &&
			camPos.z >= target.min.z && camPos.z <= target.max.z;
		int visibleCount = 0;
		OcclusionResult res;
		for (const auto& pt : probes)
		{
			const Vec3d delta = pt - camPos;
			const double dist = Length(delta);
			if (dist < 1e-6) { ++visibleCount; continue; }
			const Vec3d dir = delta * (1.0 / dist);
			double maxT = dist;
			if (!cameraInside)
			{
				double entry = 0;
				if (RayIntersectsBox(camPos, dir, std::numeric_limits<double>::infinity(), target, entry))
					maxT = std::min(dist, entry);
			}
			bool blocked = false;
			for (const auto& b : blockers)
			{
				if (b.id == target.id) continue;
				double hitT = 0;
				if (RayIntersectsBox(camPos, dir, maxT, b, hitT))
				{
					blocked = true;
					if (std::find(res.occluderIds.begin(), res.occluderIds.end(), b.id) == res.occluderIds.end())
						res.occluderIds.push_back(b.id);
				}
			}
			if (!blocked) ++visibleCount;
		}
		res.visibilityFraction = double(visibleCount) / double(probes.size());
		res.occluded = visibleCount == 0;
		return res;
	}

	struct ContinuityCheck
	{
		bool crossed180Axis = false;
		double sideShotA = 0.0;
		double sideShotB = 0.0;
		double cameraAngleChangeDeg = 0.0;
	};

	// Checks the 180-degree line-of-action rule between two characters (charA -> charB) in XY ground plane
	inline ContinuityCheck Check180DegreeRule(const Vec3d& charA, const Vec3d& charB, const Vec3d& camShotA, const Vec3d& camShotB)
	{
		ContinuityCheck out;
		const double ax = charB.x - charA.x, ay = charB.y - charA.y;
		const double midX = 0.5 * (charA.x + charB.x), midY = 0.5 * (charA.y + charB.y);
		out.sideShotA = ax * (camShotA.y - charA.y) - ay * (camShotA.x - charA.x);
		out.sideShotB = ax * (camShotB.y - charA.y) - ay * (camShotB.x - charA.x);
		const double axisLength = std::hypot(ax, ay);
		if (axisLength > 0.0)
		{
			const double sideA = out.sideShotA / axisLength;
			const double sideB = out.sideShotB / axisLength;
			constexpr double epsilon = 1e-6;
			out.crossed180Axis = (sideA < -epsilon && sideB > epsilon) ||
				(sideB < -epsilon && sideA > epsilon);
		}
		const Vec3d vA = Normalize({camShotA.x - midX, camShotA.y - midY, 0.0});
		const Vec3d vB = Normalize({camShotB.x - midX, camShotB.y - midY, 0.0});
		const double cosAng = std::clamp(Dot(vA, vB), -1.0, 1.0);
		out.cameraAngleChangeDeg = std::acos(cosAng) * (180.0 / 3.14159265358979323846);
		return out;
	}
}
