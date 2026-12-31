#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <vector>

namespace CppProject::Animation
{
	struct MotionSample
	{
		double frame = 0.0;
		std::array<double, 3> worldPos{0.0, 0.0, 0.0};
		std::array<double, 3> rot{0.0, 0.0, 0.0};
	};

	struct MotionQualityConfig
	{
		double fps = 24.0;
		double speedSpikeThreshold = 200.0; // world units / second
		double jerkSpikeThreshold = 5000.0; // world units / second^3
		bool checkFootSlide = false;
		double groundZ = 0.0;
		double contactTolerance = 0.5;      // world units above groundZ
		double footSlideThreshold = 0.25;   // horizontal XY displacement per sample while in contact
	};

	struct MotionAnomaly
	{
		double frame = 0.0;
		double value = 0.0;
		double threshold = 0.0;
	};

	struct MotionReport
	{
		double arcLength = 0.0;
		double maxSpeed = 0.0;
		double maxAcceleration = 0.0;
		double maxJerk = 0.0;
		std::vector<double> speeds;
		std::vector<MotionAnomaly> speedSpikes;
		std::vector<MotionAnomaly> jerkSpikes;
		std::vector<MotionAnomaly> footSlides;
	};

	inline double Vec3Norm(const std::array<double, 3>& v)
	{
		return std::sqrt(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]);
	}

	inline MotionReport AnalyzeMotion(const std::vector<MotionSample>& samples, const MotionQualityConfig& cfg)
	{
		MotionReport report;
		if (samples.size() < 2 || !(cfg.fps > 0.0))
			return report;

		const std::size_t n = samples.size();
		std::vector<std::array<double, 3>> vel(n - 1);
		std::vector<double> dt(n - 1);
		report.speeds.reserve(n - 1);

		for (std::size_t i = 0; i + 1 < n; ++i)
		{
			const double dFrames = samples[i + 1].frame - samples[i].frame;
			if (!(dFrames > 0.0))
			{
				dt[i] = 0.0;
				vel[i] = {0.0, 0.0, 0.0};
				report.speeds.push_back(0.0);
				continue;
			}
			dt[i] = dFrames / cfg.fps;
			const std::array<double, 3> disp{
				samples[i + 1].worldPos[0] - samples[i].worldPos[0],
				samples[i + 1].worldPos[1] - samples[i].worldPos[1],
				samples[i + 1].worldPos[2] - samples[i].worldPos[2]
			};
			const double dist = Vec3Norm(disp);
			report.arcLength += dist;
			vel[i] = { disp[0] / dt[i], disp[1] / dt[i], disp[2] / dt[i] };
			const double spd = dist / dt[i];
			report.speeds.push_back(spd);
			report.maxSpeed = std::max(report.maxSpeed, spd);
			if (cfg.speedSpikeThreshold > 0.0 && spd > cfg.speedSpikeThreshold)
				report.speedSpikes.push_back({ samples[i + 1].frame, spd, cfg.speedSpikeThreshold });

			if (cfg.checkFootSlide)
			{
				const bool inContactA = std::abs(samples[i].worldPos[2] - cfg.groundZ) <= cfg.contactTolerance;
				const bool inContactB = std::abs(samples[i + 1].worldPos[2] - cfg.groundZ) <= cfg.contactTolerance;
				if (inContactA && inContactB)
				{
					const double xySlide = std::hypot(disp[0], disp[1]);
					if (xySlide > cfg.footSlideThreshold)
						report.footSlides.push_back({ samples[i + 1].frame, xySlide, cfg.footSlideThreshold });
				}
			}
		}

		std::vector<std::array<double, 3>> acc;
		if (vel.size() >= 2)
		{
			acc.resize(vel.size() - 1);
			for (std::size_t i = 0; i + 1 < vel.size(); ++i)
			{
				const double span = 0.5 * (dt[i] + dt[i + 1]);
				if (!(span > 0.0)) continue;
				acc[i] = {
					(vel[i + 1][0] - vel[i][0]) / span,
					(vel[i + 1][1] - vel[i][1]) / span,
					(vel[i + 1][2] - vel[i][2]) / span
				};
				report.maxAcceleration = std::max(report.maxAcceleration, Vec3Norm(acc[i]));
			}
		}

		if (acc.size() >= 2)
		{
			for (std::size_t i = 0; i + 1 < acc.size(); ++i)
			{
				const double span = (dt[i] + dt[i + 1] + dt[i + 2]) / 3.0;
				if (!(span > 0.0)) continue;
				const std::array<double, 3> j{
					(acc[i + 1][0] - acc[i][0]) / span,
					(acc[i + 1][1] - acc[i][1]) / span,
					(acc[i + 1][2] - acc[i][2]) / span
				};
				const double jMag = Vec3Norm(j);
				report.maxJerk = std::max(report.maxJerk, jMag);
				if (cfg.jerkSpikeThreshold > 0.0 && jMag > cfg.jerkSpikeThreshold)
					report.jerkSpikes.push_back({ samples[i + 2].frame, jMag, cfg.jerkSpikeThreshold });
			}
		}
		return report;
	}

	struct Aabb3D
	{
		std::array<double, 3> min{0.0, 0.0, 0.0};
		std::array<double, 3> max{0.0, 0.0, 0.0};

		bool Intersects(const Aabb3D& other) const
		{
			return min[0] <= other.max[0] && max[0] >= other.min[0] &&
				min[1] <= other.max[1] && max[1] >= other.min[1] &&
				min[2] <= other.max[2] && max[2] >= other.min[2];
		}

		double PenetrationDepth(const Aabb3D& other) const
		{
			if (!Intersects(other))
				return 0.0;
			const double ox = std::min(max[0], other.max[0]) - std::max(min[0], other.min[0]);
			const double oy = std::min(max[1], other.max[1]) - std::max(min[1], other.min[1]);
			const double oz = std::min(max[2], other.max[2]) - std::max(min[2], other.min[2]);
			return std::max(0.0, std::min({ox, oy, oz}));
		}
	};
}
