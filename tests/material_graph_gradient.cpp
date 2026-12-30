#include "Render/MaterialGraphGradient.hpp"

#include <cassert>
#include <limits>

using namespace CppProject::MaterialGraph;

static GradientGraph Example(std::uint32_t steps, GradientAxis axis)
{
	GradientGraph g;
	g.node = 5; g.axis = axis; g.steps = steps;
	g.graph.nodes = {{5, Op::Gradient, {1, 3, 0}, {}},
		{1, Op::Color, {}, {0, 17.0 / 255.0, 1}},
		{2, Op::Color, {}, {-1, -201.0 / 255.0, 0}},
		{3, Op::Absolute, {2, 0, 0}, {}},
		{4, Op::Scalar, {}, {.25, 0, 0}}};
	g.graph.outputs = {5, 4, 0, 0};
	return g;
}

int main()
{
	constexpr std::array<std::uint8_t, 3> low{0, 17, 255}, high{255, 201, 0};
	for (const auto axis : {GradientAxis::U, GradientAxis::V})
		for (std::uint32_t steps = 2; steps <= MaxGradientSteps; ++steps)
		{
			const auto compiled = CompileGradient(Example(steps, axis));
			assert(compiled && compiled.spatialTint && compiled.tint[0] == low && compiled.tint[1] == high);
			assert(compiled.outputs[std::size_t(Socket::Roughness)]->data[0] == .25);
			const int mode = GradientMode(axis, steps);
			assert(mode < 0 && (-mode > 256) == (axis == GradientAxis::V));
			assert(std::uint32_t(-mode - (axis == GradientAxis::V ? 256 : 0)) == steps);
			for (std::uint32_t bin = 0; bin < steps; ++bin)
			{
				const float center = (float(bin) + .5f) / float(steps);
				std::array<std::uint8_t, 3> expected{};
				for (int k = 0; k < 3; ++k)
					expected[k] = std::uint8_t(std::lround((double(low[k]) * (steps - 1 - bin) +
						double(high[k]) * bin) / (steps - 1)));
				for (float offset : {-2.0f, 0.0f, 3.0f})
				{
					const float u = axis == GradientAxis::U ? center + offset : .123f;
					const float v = axis == GradientAxis::V ? center + offset : .789f;
					assert(GradientBin(u, v, axis, steps) == bin);
					assert(GradientSample(compiled, u, v) == expected);
				}
			}
		}
	assert(GradientMode(GradientAxis::U, 1) == 0 && GradientMode(GradientAxis::V, 257) == 0);
	assert(GradientMode(static_cast<GradientAxis>(9), 2) == 0);
	assert(GradientBin(std::numeric_limits<float>::quiet_NaN(), 0, GradientAxis::U, 8) == 0);

	auto g = Example(8, GradientAxis::U);
	g.graph.nodes[0].inputs[1] = 1;
	const auto constant = CompileGradient(g);
	assert(constant && !constant.spatialTint && constant.tint[0] == constant.tint[1]);

	g = Example(8, GradientAxis::V); g.steps = 1;
	assert(CompileGradient(g).error == GradientError::InvalidSettings);
	g = Example(8, GradientAxis::V); g.node = 0;
	assert(CompileGradient(g).error == GradientError::MissingNode);
	g = Example(8, GradientAxis::V); g.graph.nodes[0].inputs[0] = 5;
	assert(CompileGradient(g).error == GradientError::InvalidNode);
	g = Example(8, GradientAxis::V); g.graph.nodes.push_back(g.graph.nodes[0]);
	assert(CompileGradient(g).error == GradientError::InvalidNode);
	g = Example(8, GradientAxis::V); g.graph.nodes.push_back({6, Op::Gradient, {1, 3, 0}, {}});
	assert(CompileGradient(g).error == GradientError::UnsupportedUse);
	g = Example(8, GradientAxis::V); g.graph.nodes.push_back({6, Op::OneMinus, {5, 0, 0}, {}});
	assert(CompileGradient(g).error == GradientError::UnsupportedUse);
	g = Example(8, GradientAxis::V); g.graph.outputs[std::size_t(Socket::Tint)] = 1;
	assert(CompileGradient(g).error == GradientError::UnsupportedUse);
	g = Example(8, GradientAxis::V); g.graph.outputs[std::size_t(Socket::Roughness)] = 5;
	assert(CompileGradient(g).error == GradientError::UnsupportedUse);
	g = Example(8, GradientAxis::V); g.graph.nodes[0].inputs[0] = 4;
	auto failed = CompileGradient(g);
	assert(!failed && failed.graphError == Error::TypeMismatch);
	g = Example(8, GradientAxis::V); g.graph.nodes[0].inputs[1] = 999;
	failed = CompileGradient(g);
	assert(!failed && failed.graphError == Error::InvalidOutput);
	g = Example(8, GradientAxis::V); g.graph.nodes[3].inputs[0] = 3;
	failed = CompileGradient(g);
	assert(!failed && failed.graphError == Error::Cycle);
}
