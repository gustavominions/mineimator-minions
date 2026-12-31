#include "Render/HdrExrWriter.hpp"
#include "Render/ShaderIrCompiler.hpp"

#include <cassert>
#include <cmath>
#include <vector>

using namespace CppProject::Render;
using namespace CppProject::MaterialGraph;

int main()
{
	// Real OpenEXR float32 RGBA header + scanline encoding test
	std::vector<std::uint8_t> rgba = {
		255, 0, 0, 255,   0, 255, 0, 128,
		0, 0, 255, 255,   255, 255, 255, 255
	};
	const auto exr = EncodeLinearRgbaExr(rgba.data(), 2, 2);
	assert(exr.size() > 100);
	// OpenEXR magic: 0x76, 0x2f, 0x31, 0x01
	assert(exr[0] == 0x76 && exr[1] == 0x2f && exr[2] == 0x31 && exr[3] == 0x01);
	assert(std::abs(SrgbByteToLinear(0) - 0.0f) < 1e-6f);
	assert(std::abs(SrgbByteToLinear(255) - 1.0f) < 1e-6f);
	assert(SrgbByteToLinear(128) < 0.25f && SrgbByteToLinear(128) > 0.20f);

	// Typed GPU Shader IR compilation to both GLSL 330 and HLSL SM5
	Graph g;
	g.nodes = {{1, Op::Color, {}, {0.8, 0.4, 0.2}}, {2, Op::Scalar, {}, {0.35, 0, 0}}};
	g.outputs = {1, 2, 0, 0};
	const auto compiled = Compile(g);
	assert(compiled);
	const auto glsl = CompileGraphToShader(compiled, ShaderTarget::Glsl330);
	const auto hlsl = CompileGraphToShader(compiled, ShaderTarget::HlslSm5);
	assert(glsl.find("vec3(0.800000, 0.400000, 0.200000)") != std::string::npos);
	assert(hlsl.find("float3(0.800000, 0.400000, 0.200000)") != std::string::npos);
	assert(glsl.find("outRoughness = 0.350000") != std::string::npos);
	assert(hlsl.find("outRoughness = 0.350000") != std::string::npos);
	return 0;
}
