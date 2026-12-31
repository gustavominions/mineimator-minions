#include "Render/PhysicalLighting.hpp"

#include <cassert>
#include <cmath>
#include <cstdio>
#include <vector>

using namespace CppProject::Render;

int main()
{
	// Henyey-Greenstein isotropic (g=0) == 1/(4*pi), forward scattering (g>0) peaks at cosTheta=1
	assert(std::abs(HenyeyGreenstein(0.5, 0.0) - 1.0 / (4.0 * Pi)) < 1e-9);
	assert(HenyeyGreenstein(1.0, 0.6) > HenyeyGreenstein(-1.0, 0.6));

	// Local volume raymarch: density=0 is neutral (T=1, L=0); positive density attenuates and scatters
	LocalVolumeBox emptyVol;
	emptyVol.sigmaA = 0.0; emptyVol.sigmaS = 0.0;
	const auto rEmpty = IntegrateLocalVolumeRay({0, -20, 0}, {0, 1, 0}, 40.0, emptyVol, {0, 1, 0}, {1, 1, 1}, 32);
	assert(std::abs(rEmpty.transmittance - 1.0) < 1e-9 && rEmpty.inScattered[0] == 0.0);

	LocalVolumeBox fogVol;
	const auto rFog = IntegrateLocalVolumeRay({0, -20, 0}, {0, 1, 0}, 40.0, fogVol, {0, 1, 0}, {2, 1, 0.5}, 64);
	assert(rFog.transmittance < 0.25 && rFog.inScattered[0] > rFog.inScattered[2] && rFog.inScattered[2] > 0.0);

	LocalVolumeBox thin;
	thin.min = {-1.0, 40.1, -1.0};
	thin.max = {1.0, 40.2, 1.0};
	thin.sigmaA = 0.2; thin.sigmaS = 0.8; thin.anisotropyG = 0.0;
	thin.emission = {0.4, 0.0, 0.0};
	const double slabT = std::exp(-0.1);
	const double sourceIntegral = -std::expm1(-0.1);
	const std::array<double, 3> light{2.0, 1.0, 0.5};
	for (int n : {1, 4, 64, 256})
	{
		const auto r = IntegrateLocalVolumeRay({0,0,0}, {0,1,0}, 120.0, thin, {0,1,0}, light, n);
		if (std::abs(r.transmittance - slabT) > 1e-12 ||
			std::abs(r.inScattered[0] - (0.4 + 1.6 / (4.0 * Pi)) * sourceIntegral) > 1e-12 ||
			std::abs(r.inScattered[1] - 0.8 / (4.0 * Pi) * sourceIntegral) > 1e-12)
			return 1;
	}
	const auto reverse = IntegrateLocalVolumeRay({0,100,0}, {0,-1,0}, 100.0, thin, {0,1,0}, light, 4);
	const auto clipped = IntegrateLocalVolumeRay({0,40.15,0}, {0,1,0}, 0.02, thin, {0,1,0}, light, 4);
	const auto miss = IntegrateLocalVolumeRay({2,0,0}, {0,1,0}, 120.0, thin, {0,1,0}, light, 4);
	if (std::abs(reverse.transmittance - slabT) > 1e-12 ||
		std::abs(clipped.transmittance - std::exp(-0.02)) > 1e-12 ||
		miss.transmittance != 1.0 || miss.inScattered[0] != 0.0 || miss.stepsTaken != 0)
		return 1;
	thin.sigmaA = thin.sigmaS = 0.0;
	const auto emissive = IntegrateLocalVolumeRay({0,0,0}, {0,1,0}, 120.0, thin, {0,1,0}, light, 4);
	if (emissive.transmittance != 1.0 || std::abs(emissive.inScattered[0] - 0.04) > 1e-12)
		return 1;

	// Area light irradiance & penumbra angle
	const double eNear = AreaEmitterIrradiance(10.0, 2.0, 5.0, 1.0);
	const double eFar = AreaEmitterIrradiance(10.0, 2.0, 20.0, 1.0);
	assert(eNear > eFar && AreaPenumbraHalfAngleRad(2.0, 5.0) > AreaPenumbraHalfAngleRad(2.0, 20.0));

	// Equirectangular IBL irradiance: uniform white env -> (1, 1, 1)
	std::vector<std::array<double, 3>> whiteEnv(32 * 16, {1.0, 1.0, 1.0});
	const auto irr = SampleEquirectangularIrradiance(whiteEnv, 32, 16, {0, 0, 1}, 0.0, 1.0);
	assert(std::abs(irr[0] - 1.0) < 1e-6 && std::abs(irr[1] - 1.0) < 1e-6 && std::abs(irr[2] - 1.0) < 1e-6);
	constexpr int width = 64, height = 32;
	std::vector<std::array<double, 3>> nightEnv(width * height, {0.0, 0.0, 0.0});
	const double hdr = 4096.0;
	const int sunY = 9, sunX = 1;
	nightEnv[sunY * width + sunX] = {hdr, hdr / 2.0, hdr / 4.0};
	double hemisphericWeight = 0.0;
	for (int y = 0; y < height / 2; ++y)
		hemisphericWeight += width * 0.5 * std::sin((y + 0.5) * 2.0 * Pi / height);
	const double sunWeight = 0.5 * std::sin((sunY + 0.5) * 2.0 * Pi / height);
	const double expected = hdr * sunWeight / hemisphericWeight;
	assert(expected > 1.0);
	const auto sunlight = SampleEquirectangularIrradiance(nightEnv, width, height, {0,0,1}, 0.0, 1.0);
	const auto lower = SampleEquirectangularIrradiance(nightEnv, width, height, {0,0,-1}, 0.0, 1.0);
	assert((lower == std::array<double,3>{0,0,0}));
	assert(std::abs(sunlight[0] - expected) < 1e-12);
	assert(std::abs(sunlight[1] - expected / 2.0) < 1e-12);
	assert(std::abs(sunlight[2] - expected / 4.0) < 1e-12);
	const auto brighter = SampleEquirectangularIrradiance(nightEnv, width, height, {0,0,1}, 0.0, 2.0);
	assert(std::abs(brighter[0] - 2.0 * expected) < 1e-12);
	nightEnv[sunY * width + sunX] = {0.0, 0.0, 0.0};
	nightEnv[sunY * width + sunX + 1] = {hdr, hdr / 2.0, hdr / 4.0};
	const auto movedSun = SampleEquirectangularIrradiance(nightEnv, width, height, {0,0,1}, 0.0, 1.0);
	assert(std::abs(movedSun[0] - sunlight[0]) < 1e-12);
	for (const auto dims : std::array<std::array<int, 2>, 5>{{{1,1}, {16,8}, {32,16}, {64,32}, {65,33}}})
	{
		const int w = dims[0], h = dims[1];
		std::vector<std::array<double, 3>> pixels(w * h);
		for (std::size_t i = 0; i < pixels.size(); ++i)
			pixels[i] = {double(i % 17), double((i * 7) % 13), double((i * 19) % 23)};
		const std::array<double, 3> normal{0.6, 0.0, 0.8};
		for (double angle : {0.0, 0.3, 2.1})
		{
			std::array<double, 3> reference{};
			double total = 0.0;
			for (int y = 0; y < h; ++y)
			{
				const double theta = ((double(y) + 0.5) / double(h)) * Pi;
				const double sinT = std::sin(theta), cosT = std::cos(theta);
				for (int x = 0; x < w; ++x)
				{
					const double phi = ((double(x) + 0.5) / double(w)) * 2.0 * Pi + angle;
					const double ndotl = (sinT * std::cos(phi)) * normal[0] + (sinT * std::sin(phi)) * normal[1] + cosT * normal[2];
					if (ndotl <= 0.0) continue;
					const double weight = ndotl * sinT;
					for (int c = 0; c < 3; ++c)
						reference[c] += pixels[y * w + x][c] * weight;
					total += weight;
				}
			}
			if (total > 0.0)
				for (double& v : reference) v /= total;
			const auto actual = SampleEquirectangularIrradiance(pixels, w, h, normal, angle, 1.0);
			assert(actual == reference);
		}
	}
	std::puts("native ibl includes off-stride high intensity texels");
	std::puts("native ibl cached longitude matches exact full integration");
	return 0;
}
