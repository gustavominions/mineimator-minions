#pragma once

#include "Render/MaterialGraph.hpp"

#include <iomanip>
#include <sstream>
#include <string>

namespace CppProject::MaterialGraph
{
	enum class ShaderTarget { Glsl330, HlslSm5 };

	// Compiles a validated MaterialGraph::Compiled into a safe, typed GPU shader function (GLSL 330 or HLSL SM5)
	inline std::string CompileGraphToShader(const Compiled& compiled, ShaderTarget target)
	{
		if (!compiled)
			return {};
		const bool glsl = target == ShaderTarget::Glsl330;
		const char* vec3Type = glsl ? "vec3" : "float3";
		const char* vec2Type = glsl ? "vec2" : "float2";
		const char* mixFn = glsl ? "mix" : "lerp";
		const char* fractFn = glsl ? "fract" : "frac";
		std::ostringstream os;
		os << std::fixed << std::setprecision(6);

		if (glsl)
		{
			os << "// Generated Mine-imator Minions MaterialGraph IR (GLSL 330)\n";
			os << "void eval_material_graph(vec2 vUv, out vec3 outTint, out float outRoughness, out float outMetallic, out float outEmissive) {\n";
		}
		else
		{
			os << "// Generated Mine-imator Minions MaterialGraph IR (HLSL SM5)\n";
			os << "void eval_material_graph(float2 vUv, out float3 outTint, out float outRoughness, out float outMetallic, out float outEmissive) {\n";
		}

		// Emit evaluated output constants + spatial UV bindings cleanly
		if (compiled.outputs[std::size_t(Socket::Tint)])
		{
			const auto& d = compiled.outputs[std::size_t(Socket::Tint)]->data;
			if (compiled.checker && compiled.checker->spatial)
			{
				const auto& c = *compiled.checker;
				os << "    " << vec2Type << " cell = floor(" << fractFn << "(vUv) * " << float(c.cells) << ");\n";
				os << "    float chk = " << fractFn << "((cell.x + cell.y) * 0.5) * 2.0;\n";
				os << "    outTint = " << mixFn << "(" << vec3Type << "("
				   << c.tint[0][0] / 255.0 << ", " << c.tint[0][1] / 255.0 << ", " << c.tint[0][2] / 255.0 << "), "
				   << vec3Type << "("
				   << c.tint[1][0] / 255.0 << ", " << c.tint[1][1] / 255.0 << ", " << c.tint[1][2] / 255.0 << "), chk);\n";
			}
			else if (compiled.gradient && compiled.gradient->spatial)
			{
				const auto& g = *compiled.gradient;
				const char* coord = g.axis == GradientAxis::U ? "vUv.x" : "vUv.y";
				os << "    float local = " << fractFn << "(" << coord << ");\n";
				if (g.pattern == GradientPattern::Stripes)
				{
					const float bands = float(g.steps * 2);
					os << "    float bin = min(" << bands - 1.0f << ", floor(local * " << bands << "));\n";
					os << "    float pat = " << fractFn << "(bin * 0.5) * 2.0;\n";
					os << "    outTint = " << mixFn << "(" << vec3Type << "("
					   << g.tint[0][0] / 255.0 << ", " << g.tint[0][1] / 255.0 << ", " << g.tint[0][2] / 255.0 << "), "
					   << vec3Type << "("
					   << g.tint[1][0] / 255.0 << ", " << g.tint[1][1] / 255.0 << ", " << g.tint[1][2] / 255.0 << "), pat);\n";
				}
				else
				{
					const float denominator = float(g.steps - 1);
					os << "    float bin = min(" << denominator << ", floor(local * " << float(g.steps) << "));\n";
					os << "    " << vec3Type << " numerator = " << vec3Type << "("
					   << float(g.tint[0][0]) << ", " << float(g.tint[0][1]) << ", " << float(g.tint[0][2]) << ") * (" << denominator << " - bin) + "
					   << vec3Type << "(" << float(g.tint[1][0]) << ", " << float(g.tint[1][1]) << ", " << float(g.tint[1][2]) << ") * bin;\n";
					os << "    outTint = floor((numerator + " << float((g.steps - 1) / 2) << ") / " << denominator << ") / 255.0;\n";
				}
			}
			else
				os << "    outTint = " << vec3Type << "(" << d[0] << ", " << d[1] << ", " << d[2] << ");\n";
		}
		else
			os << "    outTint = " << vec3Type << "(1.0, 1.0, 1.0);\n";

		auto emitScalar = [&](const char* name, Socket s, double fallback) {
			if (compiled.outputs[std::size_t(s)])
				os << "    " << name << " = " << compiled.outputs[std::size_t(s)]->data[0] << ";\n";
			else
				os << "    " << name << " = " << fallback << ";\n";
		};
		emitScalar("outRoughness", Socket::Roughness, 1.0);
		emitScalar("outMetallic", Socket::Metallic, 0.0);
		emitScalar("outEmissive", Socket::Emissive, 0.0);
		os << "}\n";
		return os.str();
	}
}
