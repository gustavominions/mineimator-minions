#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <vector>

namespace CppProject::Render
{
	constexpr double Pi = 3.14159265358979323846;

	// Henyey-Greenstein phase function for anisotropic volumetric scattering (g in [-0.99, 0.99])
	inline double HenyeyGreenstein(double cosTheta, double g)
	{
		g = std::clamp(g, -0.99, 0.99);
		const double g2 = g * g;
		const double denom = std::max(1e-6, 1.0 + g2 - 2.0 * g * cosTheta);
		return (1.0 - g2) / (4.0 * Pi * denom * std::sqrt(denom));
	}

	struct LocalVolumeBox
	{
		std::array<double, 3> min{-10, -10, -10};
		std::array<double, 3> max{10, 10, 10};
		double sigmaA = 0.02;  // absorption coefficient
		double sigmaS = 0.08;  // scattering coefficient
		double anisotropyG = 0.4;
		std::array<double, 3> emission{0.0, 0.0, 0.0};
		std::array<double, 3> scatterAlbedo{1.0, 1.0, 1.0};

		bool Contains(const std::array<double, 3>& p) const
		{
			return p[0] >= min[0] && p[0] <= max[0] &&
				p[1] >= min[1] && p[1] <= max[1] &&
				p[2] >= min[2] && p[2] <= max[2];
		}
	};

	struct VolumeRayResult
	{
		double transmittance = 1.0;
		std::array<double, 3> inScattered{0.0, 0.0, 0.0};
		int stepsTaken = 0;
	};

	// Linear-space raymarch integrator: T(s) = exp(-integral sigma_t ds)
	inline VolumeRayResult IntegrateLocalVolumeRay(
		const std::array<double, 3>& origin,
		const std::array<double, 3>& dirUnit,
		double maxDist,
		const LocalVolumeBox& vol,
		const std::array<double, 3>& lightDirUnit,
		const std::array<double, 3>& lightRadiance,
		int maxSteps = 64)
	{
		VolumeRayResult res;
		if (!(maxDist > 0.0) || maxSteps <= 0)
			return res;
		const double sigmaT = std::max(0.0, vol.sigmaA) + std::max(0.0, vol.sigmaS);
		if (sigmaT <= 0.0 && vol.emission[0] == 0.0 && vol.emission[1] == 0.0 && vol.emission[2] == 0.0)
			return res;
		const double ds = maxDist / double(maxSteps);
		const double cosTheta = dirUnit[0] * lightDirUnit[0] + dirUnit[1] * lightDirUnit[1] + dirUnit[2] * lightDirUnit[2];
		const double phase = HenyeyGreenstein(cosTheta, vol.anisotropyG);

		for (int i = 0; i < maxSteps; ++i)
		{
			const double t = (double(i) + 0.5) * ds;
			const std::array<double, 3> p{origin[0] + dirUnit[0] * t, origin[1] + dirUnit[1] * t, origin[2] + dirUnit[2] * t};
			++res.stepsTaken;
			if (!vol.Contains(p))
				continue;
			const double stepTrans = std::exp(-sigmaT * ds);
			const double scatterFactor = vol.sigmaS * phase * ds;
			for (int c = 0; c < 3; ++c)
				res.inScattered[c] += res.transmittance * (vol.emission[c] * ds + scatterFactor * vol.scatterAlbedo[c] * lightRadiance[c]);
			res.transmittance *= stepTrans;
			if (res.transmittance < 1e-4)
				break; // early exit
		}
		return res;
	}

	// Physical spherical/disk area light irradiance approximation: E = L * pi * (r^2 / (d^2 + r^2)) * max(0, N.L)
	inline double AreaEmitterIrradiance(double radiance, double emitterRadius, double distance, double nDotL)
	{
		if (!(radiance > 0.0) || !(emitterRadius > 0.0) || !(nDotL > 0.0))
			return 0.0;
		const double r2 = emitterRadius * emitterRadius;
		const double d2 = std::max(0.0, distance) * std::max(0.0, distance);
		return radiance * Pi * (r2 / (d2 + r2)) * std::clamp(nDotL, 0.0, 1.0);
	}

	// Penumbra half-angle (radians) for soft shadows from an area emitter of radius R at distance d
	inline double AreaPenumbraHalfAngleRad(double emitterRadius, double distance)
	{
		if (!(emitterRadius > 0.0) || !(distance > 0.0))
			return 0.0;
		return std::atan2(emitterRadius, distance);
	}

	// Equirectangular HDRI IBL diffuse irradiance sample along surface normal (unit vector, Z-up)
	inline std::array<double, 3> SampleEquirectangularIrradiance(
		const std::vector<std::array<double, 3>>& envRgb,
		int width, int height,
		const std::array<double, 3>& normalUnit,
		double rotationRad = 0.0,
		double intensity = 1.0)
	{
		if (envRgb.size() != static_cast<std::size_t>(width) * height || width <= 0 || height <= 0 || !(intensity > 0.0))
			return {0.0, 0.0, 0.0};
		std::array<double, 3> accum{0.0, 0.0, 0.0};
		double weightSum = 0.0;
		const int stepY = std::max(1, height / 16);
		const int stepX = std::max(1, width / 32);
		for (int y = 0; y < height; y += stepY)
		{
			const double v = (double(y) + 0.5) / double(height);
			const double theta = v * Pi; // [0, pi] from +Z pole to -Z pole
			const double sinT = std::sin(theta);
			const double cosT = std::cos(theta);
			for (int x = 0; x < width; x += stepX)
			{
				const double u = (double(x) + 0.5) / double(width);
				const double phi = u * 2.0 * Pi + rotationRad;
				const std::array<double, 3> dir{sinT * std::cos(phi), sinT * std::sin(phi), cosT};
				const double ndotl = dir[0] * normalUnit[0] + dir[1] * normalUnit[1] + dir[2] * normalUnit[2];
				if (ndotl <= 0.0) continue;
				const double w = ndotl * sinT;
				const auto& px = envRgb[static_cast<std::size_t>(y) * width + x];
				for (int c = 0; c < 3; ++c)
					accum[c] += px[c] * w;
				weightSum += w;
			}
		}
		if (!(weightSum > 0.0))
			return {0.0, 0.0, 0.0};
		for (int c = 0; c < 3; ++c)
			accum[c] = (accum[c] / weightSum) * intensity;
		return accum;
	}
}
