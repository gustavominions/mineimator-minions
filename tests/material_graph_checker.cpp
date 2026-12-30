#include "Render/MaterialGraphChecker.hpp"
#include <cassert>
#include <limits>

using namespace CppProject::MaterialGraph;

static std::size_t Slot(Socket socket)
{
	return static_cast<std::size_t>(socket);
}

static CheckerGraph Example()
{
	CheckerGraph graph;
	graph.mask = 1;
	graph.cells = 2;
	graph.graph.nodes = {
		{5, Op::Mix, {2, 3, 1}, {}},
		{1, Op::Scalar, {}, {}},
		{3, Op::Color, {}, {0, 0, 1}},
		{2, Op::Color, {}, {1, 0, 0}},
		{4, Op::Scalar, {}, {.25, 0, 0}}
	};
	graph.graph.outputs = {5, 4, 0, 0};
	return graph;
}

static void Reject(CheckerGraph graph, CheckerError error)
{
	const auto result = CompileChecker(std::move(graph));
	assert(!result && result.error == error);
	for (const auto& value : result.outputs)
		assert(!value);
	assert(!result.spatialTint);
}

int main()
{
	auto graph = Example();
	const auto compiled = CompileChecker(graph);
	const std::array<std::uint8_t, 3> red{255, 0, 0}, blue{0, 0, 255};
	assert(compiled && compiled.spatialTint);
	assert(compiled.tint[0] == red && compiled.tint[1] == blue);
	assert(compiled.outputs[Slot(Socket::Roughness)]->data[0] == .25);
	assert(CheckerSample(compiled, .25f, .25f) == red);
	assert(CheckerSample(compiled, .75f, .25f) == blue);
	assert(CheckerSample(compiled, .25f, .75f) == blue);
	assert(CheckerSample(compiled, .75f, .75f) == red);
	assert(CheckerSample(compiled, -.25f, .25f) == blue);
	assert(CheckerSample(compiled, -.25f, -.25f) == red);
	assert(CheckerSample(compiled, 1.25f, -1.75f) == red);
	assert(CheckerSample(compiled, .5f, .25f) == blue);
	assert(!CheckerHigh(std::numeric_limits<float>::quiet_NaN(), 0, 2));
	assert(!CheckerHigh(0, std::numeric_limits<float>::infinity(), 2));

	std::reverse(graph.graph.nodes.begin(), graph.graph.nodes.end());
	const auto reordered = CompileChecker(graph);
	assert(reordered && reordered.tint == compiled.tint);
	assert(reordered.source.graph.nodes.front().id == 1);

	graph = Example();
	graph.cells = MaxCheckerCells;
	const auto max = CompileChecker(graph);
	assert(max && max.spatialTint);
	for (unsigned y = 0; y < MaxCheckerCells; ++y)
		for (unsigned x = 0; x < MaxCheckerCells; ++x)
			assert(CheckerHigh((float(x) + .5f) / MaxCheckerCells,
				(float(y) + .5f) / MaxCheckerCells, MaxCheckerCells) == bool((x + y) & 1));

	graph = Example(); graph.cells = 0; Reject(graph, CheckerError::InvalidCells);
	graph = Example(); graph.cells = MaxCheckerCells + 1; Reject(graph, CheckerError::InvalidCells);
	graph = Example(); graph.mask = 0; Reject(graph, CheckerError::MissingMask);
	graph = Example(); graph.mask = 999; Reject(graph, CheckerError::MissingMask);
	graph = Example(); graph.mask = 2; Reject(graph, CheckerError::InvalidMask);
	graph = Example(); graph.graph.nodes[1].constant[0] = 1; Reject(graph, CheckerError::InvalidMask);
	graph = Example(); graph.graph.nodes[0].inputs[0] = 999; Reject(graph, CheckerError::BranchError);

	graph = Example();
	graph.graph.outputs[Slot(Socket::Roughness)] = graph.mask;
	const auto scalar = CompileChecker(graph);
	assert(!scalar && scalar.error == CheckerError::SpatialScalar && scalar.errorSocket == Socket::Roughness);
	for (const auto& value : scalar.outputs)
		assert(!value);

	graph = Example();
	graph.graph.nodes.push_back({6, Op::Scalar, {}, {}});
	graph.graph.nodes.push_back({7, Op::Multiply, {1, 6, 0}, {}});
	graph.graph.outputs[Slot(Socket::Metallic)] = 7;
	const auto invariant = CompileChecker(graph);
	assert(invariant && invariant.outputs[Slot(Socket::Metallic)]->data[0] == 0);

	graph = Example();
	graph.graph.nodes[2].constant = {1, 0, .0001};
	const auto uniform = CompileChecker(graph);
	assert(uniform && !uniform.spatialTint && uniform.tint[0] == uniform.tint[1]);

	graph = Example();
	graph.graph.outputs[Slot(Socket::Tint)] = 0;
	const auto noTint = CompileChecker(graph);
	assert(noTint && !noTint.spatialTint && !noTint.outputs[Slot(Socket::Tint)]);

	graph = Example();
	graph.graph.nodes.push_back({8, Op::Scalar, {}, {MaxMagnitude, 0, 0}});
	graph.graph.nodes.push_back({9, Op::Multiply, {1, 8, 0}, {}});
	graph.graph.nodes.push_back({10, Op::Multiply, {9, 8, 0}, {}});
	const auto overflow = CompileChecker(graph);
	assert(!overflow && overflow.error == CheckerError::BranchError && overflow.graphError == Error::NumericRange);
	for (const auto& value : overflow.outputs)
		assert(!value);
}
