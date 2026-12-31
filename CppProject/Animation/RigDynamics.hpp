#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <map>
#include <set>
#include <string>
#include <vector>

namespace CppProject::Animation
{
	struct Quat
	{
		double w = 1, x = 0, y = 0, z = 0;

		Quat Normalized() const
		{
			const double n = std::sqrt(w * w + x * x + y * y + z * z);
			return n > 1e-12 ? Quat{w / n, x / n, y / n, z / n} : Quat{1, 0, 0, 0};
		}
	};

	inline Quat EulerDegToQuat(double rxDeg, double ryDeg, double rzDeg)
	{
		constexpr double D2R = 3.14159265358979323846 / 180.0;
		const double hx = rxDeg * D2R * 0.5, hy = ryDeg * D2R * 0.5, hz = rzDeg * D2R * 0.5;
		const double cx = std::cos(hx), sx = std::sin(hx);
		const double cy = std::cos(hy), sy = std::sin(hy);
		const double cz = std::cos(hz), sz = std::sin(hz);
		// ZYX intrinsic / XYZ extrinsic convention
		return Quat{
			cx * cy * cz + sx * sy * sz,
			sx * cy * cz - cx * sy * sz,
			cx * sy * cz + sx * cy * sz,
			cx * cy * sz - sx * sy * cz
		}.Normalized();
	}

	inline std::array<double, 3> QuatToEulerDeg(const Quat& qIn)
	{
		constexpr double R2D = 180.0 / 3.14159265358979323846;
		const Quat q = qIn.Normalized();
		const double sinr = 2.0 * (q.w * q.x + q.y * q.z);
		const double cosr = 1.0 - 2.0 * (q.x * q.x + q.y * q.y);
		const double rx = std::atan2(sinr, cosr);

		const double sinp = std::clamp(2.0 * (q.w * q.y - q.z * q.x), -1.0, 1.0);
		const double ry = std::asin(sinp);

		const double siny = 2.0 * (q.w * q.z + q.x * q.y);
		const double cosy = 1.0 - 2.0 * (q.y * q.y + q.z * q.z);
		if (std::hypot(siny, cosy) <= 1e-12)
		{
			const double yaw = std::atan2(2.0 * (q.w * q.z - q.x * q.y),
				1.0 - 2.0 * (q.x * q.x + q.z * q.z));
			return {0.0, std::copysign(90.0, sinp), yaw * R2D};
		}
		const double rz = std::atan2(siny, cosy);
		return {rx * R2D, ry * R2D, rz * R2D};
	}

	inline Quat SlerpQuat(const Quat& aIn, const Quat& bIn, double t)
	{
		t = std::clamp(t, 0.0, 1.0);
		const Quat a = aIn.Normalized();
		Quat b = bIn.Normalized();
		double dot = a.w * b.w + a.x * b.x + a.y * b.y + a.z * b.z;
		if (dot < 0.0)
		{
			dot = -dot;
			b = {-b.w, -b.x, -b.y, -b.z};
		}
		if (dot > 0.9995)
		{
			return Quat{
				a.w + (b.w - a.w) * t,
				a.x + (b.x - a.x) * t,
				a.y + (b.y - a.y) * t,
				a.z + (b.z - a.z) * t
			}.Normalized();
		}
		const double theta = std::acos(std::clamp(dot, -1.0, 1.0));
		const double sinTheta = std::sin(theta);
		const double wa = std::sin((1.0 - t) * theta) / sinTheta;
		const double wb = std::sin(t * theta) / sinTheta;
		return Quat{
			a.w * wa + b.w * wb,
			a.x * wa + b.x * wb,
			a.y * wa + b.y * wb,
			a.z * wa + b.z * wb
		}.Normalized();
	}

	// Deterministic damped spring secondary motion solver (for capes, hair, accessories)
	struct SpringConfig
	{
		double stiffness = 40.0;
		double damping = 6.0;
		double gravity = -9.8;
		double dt = 1.0 / 24.0;
		int substeps = 4;
	};

	inline std::vector<std::array<double, 3>> SimulateSpringFollower(
		const std::vector<std::array<double, 3>>& targetPositions,
		const SpringConfig& cfg)
	{
		std::vector<std::array<double, 3>> out;
		if (targetPositions.empty()) return out;
		out.reserve(targetPositions.size());
		std::array<double, 3> pos = targetPositions[0];
		std::array<double, 3> vel{0, 0, 0};
		const int steps = std::max(1, cfg.substeps);
		const double h = cfg.dt / double(steps);
		out.push_back(pos);
		for (std::size_t f = 1; f < targetPositions.size(); ++f)
		{
			const auto& prevT = targetPositions[f - 1];
			const auto& nextT = targetPositions[f];
			for (int s = 1; s <= steps; ++s)
			{
				const double alpha = double(s) / double(steps);
				for (int k = 0; k < 3; ++k)
				{
					const double tgt = prevT[k] + (nextT[k] - prevT[k]) * alpha;
					const double gravity = k == 2 ? cfg.gravity * 0.05 : 0.0;
					if (h * (2.0 * cfg.damping + h * cfg.stiffness) >= 4.0)
					{
						vel[k] = (vel[k] + h * (cfg.stiffness * (tgt - pos[k]) + gravity)) /
							(1.0 + h * (cfg.damping + h * cfg.stiffness));
					}
					else
					{
						const double acc = cfg.stiffness * (tgt - pos[k]) - cfg.damping * vel[k] + gravity;
						vel[k] += acc * h;
					}
					pos[k] += vel[k] * h;
				}
			}
			out.push_back(pos);
		}
		return out;
	}

	// Constraint DAG cycle detection & topological sort
	struct DagCheckResult
	{
		bool valid = true;
		std::vector<std::string> order;
		std::vector<std::string> cycleNodes;
	};

	inline DagCheckResult ValidateConstraintDag(const std::map<std::string, std::vector<std::string>>& deps)
	{
		DagCheckResult res;
		std::map<std::string, int> color; // 0=unvisited, 1=visiting, 2=done
		std::vector<std::string> stack;
		auto dfs = [&](auto&& self, const std::string& node) -> bool {
			color[node] = 1;
			stack.push_back(node);
			auto it = deps.find(node);
			if (it != deps.end())
			{
				for (const auto& dep : it->second)
				{
					const int c = color[dep];
					if (c == 1)
					{
						res.valid = false;
						auto pos = std::find(stack.begin(), stack.end(), dep);
						res.cycleNodes.assign(pos, stack.end());
						res.cycleNodes.push_back(dep);
						return false;
					}
					if (c == 0 && !self(self, dep))
						return false;
				}
			}
			stack.pop_back();
			color[node] = 2;
			res.order.push_back(node);
			return true;
		};
		for (const auto& [node, _] : deps)
			if (color[node] == 0 && !dfs(dfs, node))
				break;
		return res;
	}
}
