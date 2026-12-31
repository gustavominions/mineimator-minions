#include "Render/MaterialGraph.hpp"
#include "Render/MaterialGraphLayout.hpp"
#include "Render/MaterialGraphEdit.hpp"

#include <cassert>
#include <limits>

using namespace CppProject::MaterialGraph;

static std::size_t Slot(Socket socket)
{
	return static_cast<std::size_t>(socket);
}

static Graph Example()
{
	Graph graph;
	graph.nodes = {
		{40, Op::Mix, {10, 20, 30}, {}},
		{70, Op::Clamp01, {60, 0, 0}, {}},
		{20, Op::Color, {}, {0, 0, 1}},
		{60, Op::Scalar, {}, {1.5, 0, 0}},
		{10, Op::Color, {}, {1, 0, 0}},
		{30, Op::Scalar, {}, {0.25, 0, 0}},
		{50, Op::Add, {30, 30, 0}, {}},
		{80, Op::Scalar, {}, {-3, 0, 0}},
		{90, Op::ScaleColor, {40, 30, 0}, {}}
	};
	graph.outputs = {40, 50, 70, 80};
	return graph;
}

static void Reject(Graph graph, Error error)
{
	const auto result = Compile(std::move(graph));
	assert(!result && result.error == error);
	for (const auto& slot : result.outputs)
		assert(!slot);
}

int main()
{
	Graph duplicates;
	duplicates.nodes = {{9, Op::Scalar, {}, {.25,0,0}}, {1, Op::Scalar, {}, {1,0,0}},
		{4, Op::Multiply, {9,1,0}, {}}, {7, Op::Add, {4,4,0}, {}}};
	duplicates.outputs = {0,7,4,0};
	const auto beforeDuplication = Compile(duplicates);
	assert(beforeDuplication);
	const auto duplicated = DuplicateNodes(duplicates, {7,4}, 0);
	assert(duplicated && (duplicated.ids == std::vector<std::pair<NodeId, NodeId>>{{4,2},{7,3}}));
	assert(duplicates.nodes.size() == 6 && duplicates.nodes[4].id == 2 && duplicates.nodes[5].id == 3);
	assert((duplicates.nodes[4].inputs == std::array<NodeId,3>{9,1,0}));
	assert((duplicates.nodes[5].inputs == std::array<NodeId,3>{2,2,0}));
	assert((duplicates.outputs == std::array<NodeId,SocketCount>{0,7,4,0}));
	const auto afterDuplication = Compile(duplicates);
	assert(afterDuplication);
	for (std::size_t i = 0; i < SocketCount; ++i)
	{
		assert(bool(beforeDuplication.outputs[i]) == bool(afterDuplication.outputs[i]));
		if (beforeDuplication.outputs[i])
			assert(beforeDuplication.outputs[i]->data == afterDuplication.outputs[i]->data);
	}
	const auto verifyRejected = [&](std::vector<NodeId> nodes, NodeId spatial, DuplicateError error) {
		const auto unchanged = duplicates.nodes.size();
		const auto failed = DuplicateNodes(duplicates, std::move(nodes), spatial);
		assert(!failed && failed.error == error && failed.ids.empty() && duplicates.nodes.size() == unchanged);
	};
	verifyRejected({},0,DuplicateError::Selection);
	verifyRejected({4,4},0,DuplicateError::Selection);
	verifyRejected({4,0},0,DuplicateError::Selection);
	verifyRejected({4,999},0,DuplicateError::Selection);
	verifyRejected({4,7},7,DuplicateError::Spatial);
	while (duplicates.nodes.size() < MaxNodes)
		duplicates.nodes.push_back({NodeId(100 + duplicates.nodes.size()), Op::Scalar, {}, {}});
	verifyRejected({1},0,DuplicateError::Capacity);
	Graph sparseIds;
	sparseIds.nodes = {{std::numeric_limits<NodeId>::max(), Op::Scalar, {}, {.5,0,0}}};
	assert((DuplicateNodes(sparseIds,{std::numeric_limits<NodeId>::max()},0).ids ==
		std::vector<std::pair<NodeId,NodeId>>{{std::numeric_limits<NodeId>::max(),1}}));
	Graph layoutGraph;
	layoutGraph.nodes = {
		{4, Op::Add, {5,1,0}, {}},
		{2, Op::Add, {1,1,0}, {}},
		{6, Op::Clamp01, {4,0,0}, {}},
		{1, Op::Scalar, {}, {.25,0,0}},
		{3, Op::Clamp01, {999,0,0}, {}},
		{5, Op::Clamp01, {4,0,0}, {}}
	};
	const auto layout = ArrangeGraph(layoutGraph);
	assert(layout.size() == 7);
	const std::array<LayoutSlot,7> expected{{
		{1,0,0},{2,1,0},{3,0,1},{4,2,0},{5,2,1},{6,2,2},{0,3,0}
	}};
	auto checkLayout = [&](const std::vector<LayoutSlot>& actual) {
		assert(actual.size() == expected.size());
		for (std::size_t i = 0; i < actual.size(); ++i)
			assert(actual[i].id == expected[i].id && actual[i].column == expected[i].column &&
				actual[i].row == expected[i].row);
	};
	checkLayout(layout);
	std::reverse(layoutGraph.nodes.begin(), layoutGraph.nodes.end());
	checkLayout(ArrangeGraph(layoutGraph));
	layoutGraph.nodes.clear();
	for (NodeId id = 1; id <= MaxNodes; ++id)
		layoutGraph.nodes.push_back(id == 1 ? Node{id, Op::Scalar, {}, {.25,0,0}} :
			Node{id, Op::Clamp01, {id - 1, 0, 0}, {}});
	const auto chain = ArrangeGraph(layoutGraph);
	assert(chain.size() == MaxNodes + 1);
	for (std::size_t i = 0; i < chain.size(); ++i)
		assert(chain[i].column == i && chain[i].row == 0);
	layoutGraph.nodes.push_back({NodeId(MaxNodes + 1), Op::Scalar, {}, {}});
	assert(ArrangeGraph(layoutGraph).empty());
	const auto emptyLayout = ArrangeGraph(Graph{});
	assert(emptyLayout.size() == 1 && emptyLayout[0].id == 0 && emptyLayout[0].column == 0);
	const auto empty = Compile({});
	assert(empty && empty.graph.nodes.empty());
	for (const auto& slot : empty.outputs)
		assert(!slot);

	auto graph = Example();
	const auto result = Compile(graph);
	assert(result);
	assert((result.outputs[Slot(Socket::Tint)]->data == std::array<double, 3>{0.75, 0, 0.25}));
	assert(result.outputs[Slot(Socket::Tint)]->type == Type::Color);
	assert(result.outputs[Slot(Socket::Roughness)]->data[0] == 0.5);
	assert(result.outputs[Slot(Socket::Metallic)]->data[0] == 1.0);
	assert(result.outputs[Slot(Socket::Emissive)]->data[0] == 0.0);
	for (std::size_t i = 1; i < result.graph.nodes.size(); ++i)
		assert(result.graph.nodes[i - 1].id < result.graph.nodes[i].id);

	std::reverse(graph.nodes.begin(), graph.nodes.end());
	const auto reversed = Compile(graph);
	assert(reversed);
	for (std::size_t i = 0; i < SocketCount; ++i)
		assert(reversed.outputs[i]->data == result.outputs[i]->data);
	graph.outputs[Slot(Socket::Tint)] = 90;
	const auto scaled = Compile(graph);
	assert(scaled);
	assert((scaled.outputs[Slot(Socket::Tint)]->data == std::array<double, 3>{0.1875, 0, 0.0625}));

	graph = Example();
	graph.outputs[Slot(Socket::Tint)] = 0;
	const auto partial = Compile(graph);
	assert(partial && !partial.outputs[Slot(Socket::Tint)]);
	assert(partial.outputs[Slot(Socket::Roughness)]->data[0] == 0.5);

	graph = Example(); graph.version = 2; Reject(graph, Error::VersionMismatch);
	graph = Example(); graph.nodes[0].id = 0; Reject(graph, Error::InvalidId);
	graph = Example(); graph.nodes.push_back(graph.nodes[0]); Reject(graph, Error::DuplicateId);
	graph = Example(); graph.nodes[0].op = static_cast<Op>(999); Reject(graph, Error::InvalidOp);
	graph = Example(); graph.nodes[0].inputs[2] = 0; Reject(graph, Error::InvalidArity);
	graph = Example(); graph.nodes[0].inputs[0] = 1; Reject(graph, Error::MissingInput);
	graph = Example(); graph.nodes[0].inputs[2] = 10; Reject(graph, Error::TypeMismatch);
	graph = Example(); graph.outputs[Slot(Socket::Metallic)] = 10; Reject(graph, Error::TypeMismatch);
	graph = Example(); graph.outputs[Slot(Socket::Tint)] = 30; Reject(graph, Error::TypeMismatch);
	graph = Example(); graph.outputs[Slot(Socket::Tint)] = 999; Reject(graph, Error::InvalidOutput);
	graph = Example(); graph.nodes[0].inputs[0] = 40; Reject(graph, Error::Cycle);
	graph = Example(); graph.nodes.push_back({100, Op::Clamp01, {110, 0, 0}, {}});
	graph.nodes.push_back({110, Op::Clamp01, {100, 0, 0}, {}}); Reject(graph, Error::Cycle);
	graph = Example(); graph.nodes[0].constant[0] = 1.0; Reject(graph, Error::InvalidConstant);
	graph = Example(); graph.nodes[3].constant[0] = std::numeric_limits<double>::infinity();
	Reject(graph, Error::InvalidConstant);
	graph = Example(); graph.nodes[3].constant[0] = std::numeric_limits<double>::quiet_NaN();
	Reject(graph, Error::InvalidConstant);

	graph.nodes = {{1, Op::Scalar, {}, {MaxMagnitude, 0, 0}},
		{2, Op::Multiply, {1, 1, 0}, {}}};
	graph.outputs = {};
	Reject(graph, Error::NumericRange);

	graph.nodes.clear();
	graph.outputs = {};
	for (NodeId id = 1; id <= MaxNodes; ++id)
		graph.nodes.push_back(id == 1 ? Node{id, Op::Scalar, {}, {0.2, 0, 0}} :
			Node{id, Op::Clamp01, {id - 1, 0, 0}, {}});
	graph.outputs[Slot(Socket::Roughness)] = MaxNodes;
	const auto max = Compile(graph);
	assert(max && max.outputs[Slot(Socket::Roughness)]->data[0] == 0.2);
	graph.nodes.push_back({NodeId(MaxNodes + 1), Op::Scalar, {}, {}});
	Reject(graph, Error::TooManyNodes);

	Graph channels;
	channels.nodes = {
		{1, Op::Color, {}, {.25,.5,.75}},
		{2, Op::Red, {1,0,0}, {}},
		{3, Op::Green, {1,0,0}, {}},
		{4, Op::Blue, {1,0,0}, {}},
		{5, Op::CombineRgb, {4,2,3}, {}},
		{6, Op::RgbLuma, {1,0,0}, {}}
	};
	channels.outputs = {5,3,2,6};
	const auto extracted = Compile(channels);
	assert(extracted);
	assert((extracted.outputs[Slot(Socket::Tint)]->data == std::array<double,3>{.75,.25,.5}));
	assert(extracted.outputs[Slot(Socket::Roughness)]->data[0] == .5);
	assert(extracted.outputs[Slot(Socket::Metallic)]->data[0] == .25);
	assert(std::abs(extracted.outputs[Slot(Socket::Emissive)]->data[0] - .4649) < 1e-12);
	graph = channels; graph.nodes[1].inputs[0] = 3; Reject(graph, Error::TypeMismatch);
	graph = channels; graph.nodes[4].inputs[2] = 1; Reject(graph, Error::TypeMismatch);
	graph = channels; graph.nodes[5].inputs[0] = 2; Reject(graph, Error::TypeMismatch);
	graph = channels; graph.nodes[4].inputs[2] = 0; Reject(graph, Error::InvalidArity);
	graph = channels; graph.nodes[1].inputs[0] = 5; Reject(graph, Error::Cycle);
	graph = channels; graph.outputs[Slot(Socket::Tint)] = 2; Reject(graph, Error::TypeMismatch);
	Graph ranges;
	ranges.nodes = {
		{1, Op::Scalar, {}, {.25,0,0}},
		{2, Op::Scalar, {}, {0,0,0}},
		{3, Op::Scalar, {}, {1,0,0}},
		{4, Op::Remap01, {1,2,3}, {}},
		{5, Op::Smoothstep, {1,2,3}, {}},
		{6, Op::Step, {1,1,0}, {}},
		{7, Op::Remap01, {1,3,2}, {}},
		{8, Op::CombineRgb, {4,5,7}, {}}
	};
	ranges.outputs = {8,4,5,6};
	const auto mapped = Compile(ranges);
	assert(mapped);
	assert((mapped.outputs[0]->data == std::array<double,3>{.25,.15625,.75}));
	assert(mapped.outputs[1]->data[0] == .25 && mapped.outputs[2]->data[0] == .15625 && mapped.outputs[3]->data[0] == 1);
	graph = ranges; graph.nodes[0].constant[0] = -MaxMagnitude;
	auto below = Compile(graph); assert(below && (below.outputs[0]->data == std::array<double,3>{0,0,1}));
	graph = ranges; graph.nodes[0].constant[0] = MaxMagnitude;
	auto above = Compile(graph); assert(above && (above.outputs[0]->data == std::array<double,3>{1,1,0}));
	graph = ranges; graph.nodes[3].inputs[2] = 2; Reject(graph, Error::InvalidRange);
	graph = ranges; graph.nodes[4].inputs[2] = 2; Reject(graph, Error::InvalidRange);
	graph = ranges; graph.nodes[0].op = Op::Color; Reject(graph, Error::TypeMismatch);
	graph = ranges; graph.nodes[3].inputs[1] = 0; Reject(graph, Error::InvalidArity);
	graph = ranges; graph.nodes[3].inputs[1] = 8; Reject(graph, Error::Cycle);
	graph = ranges; graph.nodes[5].inputs[1] = 3;
	auto stepped = Compile(graph); assert(stepped && stepped.outputs[3]->data[0] == 0);
	Graph hsv;
	hsv.nodes = {{1, Op::Color, {}, {1,0,0}}, {2, Op::Scalar, {}, {.25,0,0}},
		{3, Op::HueShift, {1,2,0}, {}}, {4, Op::Scalar, {}, {.5,0,0}},
		{5, Op::HsvSaturation, {3,4,0}, {}}};
	hsv.outputs = {5,0,0,0};
	const auto adjusted = Compile(hsv);
	assert(adjusted && (adjusted.outputs[0]->data == std::array<double,3>{.75,1,.5}));
	graph = hsv; graph.nodes[0].constant[0] = 1.1; Reject(graph, Error::InvalidHsv);
	graph = hsv; graph.nodes[0].constant[1] = -.1; Reject(graph, Error::InvalidHsv);
	graph = hsv; graph.nodes[3].constant[0] = -.5; Reject(graph, Error::InvalidHsv);
	graph = hsv; graph.nodes[2].inputs[0] = 2; Reject(graph, Error::TypeMismatch);
	graph = hsv; graph.nodes[4].inputs[1] = 1; Reject(graph, Error::TypeMismatch);
	const std::array<double,3> red{1,0,0}, cyan{0,1,1}, gray{.25,.25,.25}, pink{1,.5,.5};
	assert(AdjustHsv(Op::HueShift, red, .5) == cyan);
	assert(AdjustHsv(Op::HueShift, red, -.5) == cyan);
	assert(AdjustHsv(Op::HueShift, pink, -2.0) == pink);
	assert(AdjustHsv(Op::HueShift, gray, .125) == gray);
	assert(AdjustHsv(Op::HsvSaturation, pink, 2) == red);
	assert(AdjustHsv(Op::HsvSaturation, pink, 1) == pink);
	assert((AdjustHsv(Op::HsvSaturation, pink, 0) == std::array<double,3>{1,1,1}));
	const std::array<std::array<double,3>,6> rainbow{{{1,0,0},{1,1,0},{0,1,0},{0,1,1},{0,0,1},{1,0,1}}};
	for (std::size_t i = 0; i < rainbow.size(); ++i)
	{
		const auto shifted = AdjustHsv(Op::HueShift, red, double(i)/6.0);
		for (std::size_t channel = 0; channel < 3; ++channel)
			assert(std::abs(shifted[channel] - rainbow[i][channel]) < 1e-12);
	}
	const auto tiny = AdjustHsv(Op::HueShift, {1,0,std::numeric_limits<double>::denorm_min()}, 0.5);
	assert(std::all_of(tiny.begin(), tiny.end(), [](double x) { return x >= 0 && x <= 1; }));
	const std::array<std::pair<double,std::array<int,3>>,10> temperatureSamples{{
		{1000,{255,8,0}}, {2000,{255,72,2}}, {2700,{255,114,26}}, {3200,{255,141,50}},
		{5600,{255,233,200}}, {6500,{255,255,255}}, {8000,{194,215,255}},
		{10000,{155,186,255}}, {20000,{103,144,255}}, {4123.5,{255,183,105}}}};
	Graph temperature;
	temperature.nodes = {{1, Op::Scalar, {}, {6500,0,0}}, {2, Op::ColorTemperature, {1,0,0}, {}}};
	temperature.outputs = {2,0,0,0};
	for (const auto& sample : temperatureSamples)
	{
		std::array<int,3> native{};
		assert(CppProject::ColorTemperature::Rgb(sample.first, native) && native == sample.second);
		temperature.nodes[0].constant[0] = sample.first;
		const auto compiled = Compile(temperature);
		assert(compiled);
		for (int k = 0; k < 3; ++k)
			assert(compiled.outputs[0]->data[k] == double(sample.second[k])/255.0);
	}
	graph=temperature; graph.nodes[0].constant[0]=999; Reject(graph,Error::InvalidTemperature);
	graph=temperature; graph.nodes[0].constant[0]=20001; Reject(graph,Error::InvalidTemperature);
	graph=temperature; graph.nodes[0].op=Op::Color; Reject(graph,Error::TypeMismatch);
	graph=temperature; graph.nodes[1].inputs[0]=2; Reject(graph,Error::Cycle);
	graph=temperature; graph.outputs={0,2,0,0}; Reject(graph,Error::TypeMismatch);

	// V10 procedural noise, advanced math, and color blend ops
	Graph v10;
	v10.nodes = {
		{1, Op::Scalar, {}, {4.0, 0, 0}},
		{2, Op::Scalar, {}, {0.5, 0, 0}},
		{3, Op::Power, {1, 2, 0}, {}},
		{4, Op::Sqrt, {1, 0, 0}, {}},
		{5, Op::Scalar, {}, {1.25, 0, 0}},
		{6, Op::Fract, {5, 0, 0}, {}},
		{7, Op::Floor, {5, 0, 0}, {}},
		{8, Op::Scalar, {}, {0.0, 0, 0}},
		{9, Op::Sin, {8, 0, 0}, {}},
		{10, Op::Cos, {8, 0, 0}, {}},
		{11, Op::ValueNoise, {1, 5, 2}, {}},
		{12, Op::FbmNoise, {1, 5, 1}, {}},
		{13, Op::Color, {}, {0.2, 0.5, 0.8}},
		{14, Op::Color, {}, {0.6, 0.4, 0.2}},
		{15, Op::BlendScreen, {13, 14, 0}, {}},
		{16, Op::BlendOverlay, {13, 14, 0}, {}}
	};
	v10.outputs = {15, 11, 12, 3};
	const auto v10Compiled = Compile(v10);
	assert(v10Compiled);
	assert(std::abs(v10Compiled.outputs[3]->data[0] - 2.0) < 1e-12);
	assert(v10Compiled.outputs[1]->data[0] >= 0.0 && v10Compiled.outputs[1]->data[0] <= 1.0);
	assert(v10Compiled.outputs[2]->data[0] >= 0.0 && v10Compiled.outputs[2]->data[0] <= 1.0);
	assert(std::abs(v10Compiled.outputs[0]->data[0] - (1.0 - 0.8 * 0.4)) < 1e-12);
	assert(std::abs(v10Compiled.outputs[0]->data[1] - (1.0 - 0.5 * 0.6)) < 1e-12);
	assert(std::abs(v10Compiled.outputs[0]->data[2] - (1.0 - 0.2 * 0.8)) < 1e-12);
	// Deterministic noise check
	const auto v10Again = Compile(v10);
	assert(v10Again && v10Again.outputs[1]->data[0] == v10Compiled.outputs[1]->data[0]);
	assert(v10Again.outputs[2]->data[0] == v10Compiled.outputs[2]->data[0]);
	// Error checks
	Graph badSqrt; badSqrt.nodes = {{1, Op::Scalar, {}, {-1.0, 0, 0}}, {2, Op::Sqrt, {1, 0, 0}, {}}};
	badSqrt.outputs = {0, 2, 0, 0}; Reject(badSqrt, Error::NumericRange);
	Graph badFbm; badFbm.nodes = {{1, Op::Scalar, {}, {1.0, 0, 0}}, {2, Op::Scalar, {}, {0.0, 0, 0}}, {3, Op::FbmNoise, {1, 1, 2}, {}}};
	badFbm.outputs = {0, 3, 0, 0}; Reject(badFbm, Error::NumericRange);
	Graph badBlend; badBlend.nodes = {{1, Op::Color, {}, {1.5, 0, 0}}, {2, Op::Color, {}, {0.5, 0.5, 0.5}}, {3, Op::BlendOverlay, {1, 2, 0}, {}}};
	badBlend.outputs = {3, 0, 0, 0}; Reject(badBlend, Error::NumericRange);
}
