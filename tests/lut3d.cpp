#include "Render/Lut3D.hpp"

#include <cassert>
#include <cmath>
#include <string>

using namespace CppProject::Render;

int main()
{
	// 1D LUT identity + invert test
	const std::string lut1dText = R"(
# Test 1D LUT
TITLE "Invert 1D"
DOMAIN_MIN 0.0 0.0 0.0
DOMAIN_MAX 1.0 1.0 1.0
LUT_1D_SIZE 3
1.0 1.0 1.0
0.5 0.5 0.5
0.0 0.0 0.0
)";
	Lut3D lut1d;
	std::string err;
	assert(Lut3D::ParseCube(lut1dText, lut1d, err));
	assert(lut1d.type == Lut3D::Type::Lut1D && lut1d.size == 3 && lut1d.title == "Invert 1D");
	const auto s1 = lut1d.Sample(0.25, 0.5, 0.75);
	assert(std::abs(s1[0] - 0.75) < 1e-9);
	assert(std::abs(s1[1] - 0.5) < 1e-9);
	assert(std::abs(s1[2] - 0.25) < 1e-9);

	// 3D LUT 2x2x2 identity + warm shift test
	const std::string lut3dText = R"(
TITLE "Warm Shift 3D"
LUT_3D_SIZE 2
0.0 0.0 0.0
1.0 0.0 0.0
0.0 1.0 0.0
1.0 1.0 0.0
0.0 0.0 0.8
1.0 0.0 0.8
0.0 1.0 0.8
1.0 1.0 0.8
)";
	Lut3D lut3d;
	assert(Lut3D::ParseCube(lut3dText, lut3d, err));
	assert(lut3d.type == Lut3D::Type::Lut3D && lut3d.size == 2);
	const auto s3 = lut3d.Sample(0.5, 0.25, 1.0);
	assert(std::abs(s3[0] - 0.5) < 1e-9);
	assert(std::abs(s3[1] - 0.25) < 1e-9);
	assert(std::abs(s3[2] - 0.8) < 1e-9);

	Lut3D baseline;
	assert(!Lut3D::ParseCube("\xef\xbb\xbf" "TITLE \"Swap #1\"\nLUT_1D_SIZE 2\n1 1 1\n0 0 0\n", baseline, err));
	assert(err == "invalid LUT entry at line 1");
	assert(Lut3D::ParseCube("TITLE \"Swap #1\"\nLUT_1D_SIZE 2\n1 1 1\n0 0 0\n", baseline, err));
	assert(baseline.title == "\"Swap");

	// Invalid LUT rejection
	Lut3D bad;
	assert(!Lut3D::ParseCube("LUT_3D_SIZE 2\n0 0 0\n", bad, err) && !err.empty());
	assert(!Lut3D::ParseCube("LUT_3D_SIZE 1\n0 0 0\n", bad, err) && !err.empty());
	assert(!Lut3D::ParseCube("DOMAIN_MIN 1 1 1\nDOMAIN_MAX 0 0 0\nLUT_1D_SIZE 2\n0 0 0\n1 1 1\n", bad, err) && !err.empty());
	return 0;
}
