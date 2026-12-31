#include "Render/PhysicalLighting.hpp"

#include <cassert>
#include <cstdio>
#include <cmath>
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

	// Area light irradiance & penumbra angle
	const double eNear = AreaEmitterIrradiance(10.0, 2.0, 5.0, 1.0);
	const double eFar = AreaEmitterIrradiance(10.0, 2.0, 20.0, 1.0);
	assert(eNear > eFar && AreaPenumbraHalfAngleRad(2.0, 5.0) > AreaPenumbraHalfAngleRad(2.0, 20.0));

	// Equirectangular IBL irradiance: uniform white env -> (1, 1, 1)
	std::vector<std::array<double, 3>> whiteEnv(32 * 16, {1.0, 1.0, 1.0});
	const auto irr = SampleEquirectangularIrradiance(whiteEnv, 32, 16, {0, 0, 1}, 0.0, 1.0);
	assert(std::abs(irr[0] - 1.0) < 1e-6 && std::abs(irr[1] - 1.0) < 1e-6 && std::abs(irr[2] - 1.0) < 1e-6);
	LocalVolumeBox thin;
	thin.min = {-1.0, 40.1, -1.0};
	thin.max = {1.0, 40.2, 1.0};
	thin.sigmaA = 0.2; thin.sigmaS = 0.8; thin.anisotropyG = 0.0;
	const auto rThin = IntegrateLocalVolumeRay({0,0,0}, {0,1,0}, 120.0, thin, {0,1,0}, {2,2,2}, 4);
	if (rThin.transmittance == 1.0 && rThin.inScattered == std::array<double, 3>{0,0,0} && rThin.stepsTaken == 4)
	{
		std::puts("physical lighting independent thin slab midpoint miss reproduced");
		return 1;
	}
	if (std::abs(rThin.transmittance - std::exp(-0.1)) > 1e-12 ||
		std::abs(rThin.inScattered[0] - (1.6 / (4.0 * Pi)) * -std::expm1(-0.1)) > 1e-12)
		return 2;
	return 0;
}
