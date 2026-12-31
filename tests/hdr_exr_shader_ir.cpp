#include "Render/HdrExrWriter.hpp"
#include "Render/ShaderIrCompiler.hpp"
#include "Render/MaterialGraphGradient.hpp"
#include <cstdio>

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
	Compiled spatial = compiled;
	CheckerTintBinding checker;
	checker.cells = 3;
	checker.tint = {{{0, 0, 0}, {255, 255, 255}}};
	checker.spatial = true;
	spatial.checker = checker;
	assert(!CheckerHigh(0.1f, 0.1f, 3));
	assert(!CheckerHigh(1.1f, 0.1f, 3));
	assert(CheckerHigh(-0.5f, 0.1f, 3));
	assert(CompileGraphToShader(spatial, ShaderTarget::Glsl330).find("floor(vUv * 3.000000)") != std::string::npos);
	assert(CompileGraphToShader(spatial, ShaderTarget::HlslSm5).find("floor(vUv * 3.000000)") != std::string::npos);
	spatial.checker.reset();

	GradientTintBinding gradient;
	gradient.axis = GradientAxis::U;
	gradient.steps = 3;
	gradient.tint = {{{0, 1, 2}, {255, 254, 3}}};
	gradient.spatial = true;
	spatial.gradient = gradient;
	GradientCompiled reference;
	reference.source.axis = gradient.axis;
	reference.source.steps = gradient.steps;
	reference.tint = gradient.tint;
	const std::array<std::uint8_t, 3> middle = {128, 128, 3};
	assert(GradientSample(reference, 0.5f, 0.0f) == middle);
	assert(GradientSample(reference, 1.5f, 0.0f) == middle);
	assert(GradientSample(reference, -0.5f, 0.0f) == middle);
	for (const auto target : {ShaderTarget::Glsl330, ShaderTarget::HlslSm5})
	{
		const auto code = CompileGraphToShader(spatial, target);
		assert(code.find("floor(clamp(vUv.x, 0.0, 0.999999) * 3.000000) / 2.000000") != std::string::npos);
		assert(code.find(target == ShaderTarget::Glsl330 ? "outTint = mix(" : "outTint = lerp(") != std::string::npos);
	}
	spatial.gradient->pattern = GradientPattern::Stripes;
	spatial.gradient->steps = 3;
	const auto stripes = CompileGraphToShader(spatial, ShaderTarget::Glsl330);
	assert(stripes.find("step(0.5, fract(vUv.x * 3.000000))") != std::string::npos);
	std::puts("shader IR baseline generated absolute checker UV, clamped unrounded ramp and unbounded stripe source against wrapped byte reference");
	return 0;
}
