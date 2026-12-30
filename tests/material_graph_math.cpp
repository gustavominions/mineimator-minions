#include "Render/MaterialGraphChecker.hpp"

#include <cassert>

using namespace CppProject::MaterialGraph;

static Graph Binary(Op op, double a, double b)
{
	Graph graph;
	graph.nodes = {{1, Op::Scalar, {}, {a, 0, 0}}, {2, Op::Scalar, {}, {b, 0, 0}},
		{3, op, {1, 2, 0}, {}}};
	graph.outputs[std::size_t(Socket::Emissive)] = 3;
	return graph;
}

static void Reject(Graph graph, Error error)
{
	const auto result = Compile(std::move(graph));
	assert(!result && result.error == error);
	for (const auto& value : result.outputs)
		assert(!value);
}

int main()
{
	constexpr std::array<double, 9> values{-8, -2, -.5, 0, .25, .5, 1, 2, 8};
	constexpr auto slot = std::size_t(Socket::Emissive);
	for (double a : values)
	{
		for (double b : values)
		{
			const auto minimum = Compile(Binary(Op::Minimum, a, b));
			const auto maximum = Compile(Binary(Op::Maximum, a, b));
			assert(minimum && maximum);
			assert(minimum.outputs[slot]->data[0] == (a < 0 || b < 0 ? 0 : a < b ? a : b));
			assert(maximum.outputs[slot]->data[0] == (a < 0 && b < 0 ? 0 : a > b ? a : b));
			if (b == 0)
				Reject(Binary(Op::Divide, a, b), Error::DivisionByZero);
			else
			{
				const auto quotient = Compile(Binary(Op::Divide, a, b));
				assert(quotient && quotient.outputs[slot]->data[0] == (a * b < 0 ? 0 : a / b));
			}
		}
		Graph unary;
		unary.nodes = {{1, Op::Scalar, {}, {a, 0, 0}},
			{2, Op::Absolute, {1, 0, 0}, {}}, {3, Op::OneMinus, {1, 0, 0}, {}}};
		unary.outputs = {0, 2, 0, 3};
		const auto result = Compile(unary);
		assert(result && result.outputs[std::size_t(Socket::Roughness)]->data[0] ==
			(a < -1 || a > 1 ? 1 : a < 0 ? -a : a));
		assert(result.outputs[slot]->data[0] == (a > 1 ? 0 : 1 - a));
	}

	Graph rgb;
	rgb.nodes = {{1, Op::Color, {}, {.5, .25, .75}},
		{2, Op::Color, {}, {1, .5, 1.5}}, {3, Op::Divide, {1, 2, 0}, {}},
		{4, Op::Color, {}, {-.25, .75, -1.5}},
		{5, Op::Absolute, {4, 0, 0}, {}},
		{6, Op::Minimum, {1, 5, 0}, {}},
		{7, Op::Maximum, {1, 5, 0}, {}},
		{8, Op::OneMinus, {1, 0, 0}, {}}};
	const std::array<std::array<double, 3>, 5> expected{{{.5, .5, .5}, {.25, .75, 1},
		{.25, .25, .75}, {.5, .75, 1}, {.5, .75, .25}}};
	const std::array<NodeId, 5> ids{3, 5, 6, 7, 8};
	for (std::size_t i = 0; i < ids.size(); ++i)
	{
		rgb.outputs[std::size_t(Socket::Tint)] = ids[i];
		const auto result = Compile(rgb);
		assert(result && result.outputs[std::size_t(Socket::Tint)]->data == expected[i]);
	}
	rgb.nodes[1].op = Op::Scalar;
	rgb.nodes[1].constant = {1, 0, 0};
	Reject(rgb, Error::TypeMismatch);
	rgb.nodes[1].op = Op::Color;
	rgb.nodes[1].constant = {1, 0, 1};
	rgb.outputs = {};
	Reject(rgb, Error::DivisionByZero);
	Reject(Binary(Op::Divide, MaxMagnitude, .25), Error::NumericRange);
	Graph arity;
	arity.nodes = {{1, Op::Scalar, {}, {1, 0, 0}}, {2, Op::Absolute, {1, 1, 0}, {}}};
	Reject(arity, Error::InvalidArity);

	CheckerGraph checker;
	checker.mask = 1; checker.cells = 5;
	checker.graph.nodes = {{1, Op::Scalar, {}, {}}, {2, Op::OneMinus, {1, 0, 0}, {}},
		{3, Op::Color, {}, {1, 0, 0}}, {4, Op::Color, {}, {0, 0, 1}},
		{5, Op::Mix, {3, 4, 2}, {}}, {6, Op::Scalar, {}, {}},
		{7, Op::Minimum, {1, 6, 0}, {}}, {8, Op::Scalar, {}, {.5, 0, 0}},
		{9, Op::Maximum, {7, 8, 0}, {}}};
	checker.graph.outputs = {5, 9, 0, 0};
	const auto spatial = CompileChecker(checker);
	assert(spatial && spatial.spatialTint);
	assert((spatial.tint[0] == std::array<std::uint8_t, 3>{0, 0, 255}));
	assert((spatial.tint[1] == std::array<std::uint8_t, 3>{255, 0, 0}));
	assert(spatial.outputs[std::size_t(Socket::Roughness)]->data[0] == .5);
	for (int y = 0; y < 5; ++y)
		for (int x = 0; x < 5; ++x)
			assert(CheckerSample(spatial, (float(x) + .5f) / 5, (float(y) + .5f) / 5) ==
				spatial.tint[(x + y) % 2]);

	checker.graph.nodes.push_back({10, Op::Divide, {8, 1, 0}, {}});
	auto invalid = CompileChecker(checker);
	assert(!invalid && invalid.graphError == Error::DivisionByZero && invalid.errorNode == 10);
	checker.graph.nodes.back().inputs[1] = 2;
	invalid = CompileChecker(checker);
	assert(!invalid && invalid.graphError == Error::DivisionByZero && invalid.errorNode == 10);
}
