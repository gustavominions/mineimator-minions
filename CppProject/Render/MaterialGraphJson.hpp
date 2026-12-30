#pragma once

#include "Render/MaterialGraphGradient.hpp"

#include <QJsonArray>
#include <QJsonObject>
#include <QString>

namespace CppProject::MaterialGraph
{
	inline constexpr std::array<const char*, 35> OpNames{
		"scalar", "color", "add", "subtract", "multiply", "mix", "clamp01", "scale_color",
		"divide", "minimum", "maximum", "absolute", "one_minus", "uv_gradient",
		"red", "green", "blue", "combine_rgb", "rgb_luma",
		"remap01", "smoothstep", "step", "hue_shift", "hsv_saturation", "color_temperature",
		"power", "sqrt", "sin", "cos", "fract", "floor", "blend_screen", "blend_overlay", "value_noise", "fbm_noise"
	};
	inline constexpr std::array<const char*, SocketCount> SocketNames{
		"tint", "roughness", "metallic", "emissive"
	};

	inline const char* ErrorName(Error error)
	{
		switch (error)
		{
		case Error::None: return "none";
		case Error::VersionMismatch: return "unsupported version";
		case Error::TooManyNodes: return "too many nodes";
		case Error::InvalidId: return "invalid node id";
		case Error::DuplicateId: return "duplicate node id";
		case Error::InvalidOp: return "unknown operation";
		case Error::InvalidArity: return "invalid input count";
		case Error::InvalidConstant: return "invalid constant";
		case Error::MissingInput: return "missing input node";
		case Error::Cycle: return "cycle";
		case Error::TypeMismatch: return "socket type mismatch";
		case Error::NumericRange: return "numeric value out of range";
		case Error::InvalidOutput: return "missing output node";
		case Error::DivisionByZero: return "division by zero";
		case Error::InvalidRange: return "range bounds must differ";
		case Error::InvalidHsv: return "HSV adjustment requires RGB in [0,1] and a nonnegative saturation factor";
		case Error::InvalidTemperature: return "color temperature must be 1000 to 20000 kelvin";
		}
		return "unknown error";
	}

	inline bool ReadId(const QJsonValue& value, NodeId& id)
	{
		if (!value.isDouble())
			return false;
		const double n = value.toDouble();
		if (!std::isfinite(n) || n < 1 || n > std::numeric_limits<NodeId>::max() || n != std::floor(n))
			return false;
		id = static_cast<NodeId>(n);
		return true;
	}

	inline bool CompileDocumentGraph(Graph graph, NodeId mask, NodeId cells, Compiled& output, QString& error,
		NodeId gradientNode = 0, GradientAxis axis = GradientAxis::U, NodeId steps = 0,
		GradientPattern pattern = GradientPattern::Ramp)
	{
		auto fail = [&](const QString& reason) {
			error = reason;
			return false;
		};
		Compiled candidate;
		if (gradientNode)
		{
			if (mask)
				return fail("only one spatial node is supported");
			auto gradient = CompileGradient({std::move(graph), gradientNode, axis, steps, pattern});
			if (!gradient)
			{
				if (gradient.error == GradientError::BranchError)
					return fail(QString("node %1: %2").arg(gradient.errorNode).arg(ErrorName(gradient.graphError)));
				if (gradient.error == GradientError::UnsupportedUse)
					return fail("UV gradient must connect directly to tint as the sole spatial node");
				return fail("invalid UV gradient");
			}
			candidate.graph = std::move(gradient.source.graph);
			candidate.outputs = gradient.outputs;
			candidate.gradient = GradientTintBinding{gradientNode, axis, steps, gradient.tint, gradient.spatialTint, pattern};
		}
		else if (mask)
		{
			auto checker = CompileChecker({std::move(graph), mask, cells});
			if (!checker)
			{
				if (checker.error == CheckerError::SpatialScalar)
					return fail(QString("spatial %1 is not supported").arg(SocketNames[static_cast<std::size_t>(*checker.errorSocket)]));
				if (checker.error == CheckerError::BranchError)
					return fail(QString("node %1: %2").arg(checker.errorNode).arg(ErrorName(checker.graphError)));
				return fail("invalid UV checker");
			}
			candidate.graph = std::move(checker.source.graph);
			candidate.outputs = checker.outputs;
			candidate.checker = CheckerTintBinding{mask, cells, checker.tint, checker.spatialTint};
		}
		else
			candidate = Compile(std::move(graph));
		if (!candidate)
			return fail(QString("node %1: %2").arg(candidate.errorNode).arg(ErrorName(candidate.error)));
		output = std::move(candidate);
		error.clear();
		return true;
	}

	inline bool ReadGraph(const QJsonValue& input, Compiled& output, QString& error)
	{
		auto fail = [&](const QString& reason) {
			error = reason;
			return false;
		};
		if (!input.isObject())
			return fail("graph must be an object");
		const QJsonObject object = input.toObject();
		if (object.size() != 3 || !object["version"].isDouble() || !object["nodes"].isArray() ||
			!object["outputs"].isObject())
			return fail("expected version, nodes, and outputs");
		Graph graph;
		NodeId version;
		if (!ReadId(object["version"], version) || (version != Version && version != 2 && version != 3 && version != 4 && version != 5 && version != 6 && version != 7 && version != 8 && version != 9 && version != 10))
			return fail("unsupported graph version");
		NodeId mask = 0;
		NodeId cells = 0;
		NodeId gradientNode = 0, steps = 0;
		GradientAxis axis = GradientAxis::U;
		GradientPattern pattern = GradientPattern::Ramp;
		bool extended = false;
		bool channels = false;
		bool ranges = false;
		bool hsv = false;
		bool temperature = false;
		bool procedural = false;
		const QJsonArray nodes = object["nodes"].toArray();
		if (nodes.size() > int(MaxNodes))
			return fail("too many nodes");
		graph.nodes.reserve(nodes.size());
		for (int i = 0; i < nodes.size(); ++i)
		{
			const QString prefix = QString("nodes[%1]: ").arg(i);
			if (!nodes[i].isObject())
				return fail(prefix + "expected node object");
			const QJsonObject entry = nodes[i].toObject();
			Node node;
			if (!ReadId(entry["id"], node.id) || !entry["op"].isString())
				return fail(prefix + "expected positive integer id and operation");
			const QString name = entry["op"].toString();
			if (name == "uv_checker")
			{
				if ((version != 2 && version != 3 && version != 5 && version != 6 && version != 7 && version != 9 && version != 10) || mask || entry.size() != 3 ||
					!ReadId(entry["cells"], cells) || cells > MaxCheckerCells)
					return fail(prefix + "expected one UV checker with integer cells from 1 to 64 in version 2, 3, 5, 6, 7, 9 or 10");
				mask = node.id;
				node.op = Op::Scalar;
				graph.nodes.push_back(node);
				continue;
			}
			if (name == "uv_gradient" || name == "uv_stripes")
			{
				const bool stripes = name == "uv_stripes";
				const QString gradientAxis = entry["axis"].toString();
				if ((stripes ? (version != 8 && version != 9 && version != 10) : (version != 4 && version != 5 && version != 6 && version != 7 && version != 9 && version != 10)) ||
					gradientNode || entry.size() != 5 || (gradientAxis != "u" && gradientAxis != "v") ||
					!ReadId(entry[stripes ? "cells" : "steps"], steps) ||
					(stripes ? steps > MaxStripeCells : steps < 2 || steps > MaxGradientSteps) ||
					!entry["inputs"].isArray() || entry["inputs"].toArray().size() != 2)
					return fail(prefix + (stripes ? "expected one UV stripes node with axis u or v, 1 to 64 cells and two RGB inputs in version 8, 9 or 10" :
						"expected one UV gradient with axis u or v, 2 to 256 steps and two RGB inputs in version 4, 5, 6, 7, 9 or 10"));
				pattern = stripes ? GradientPattern::Stripes : GradientPattern::Ramp;
				const QJsonArray inputs = entry["inputs"].toArray();
				for (int k = 0; k < 2; ++k)
					if (!ReadId(inputs[k], node.inputs[k]))
						return fail(prefix + "expected positive input node id");
				gradientNode = node.id;
				axis = gradientAxis == "u" ? GradientAxis::U : GradientAxis::V;
				node.op = Op::Gradient;
				graph.nodes.push_back(node);
				continue;
			}
			auto op = std::find(OpNames.begin(), OpNames.end(), name.toStdString());
			if (op == OpNames.end())
				return fail(prefix + "unknown operation");
			node.op = static_cast<Op>(op - OpNames.begin());
			if (ExtendedMath(node.op))
			{
				if (version < 3 || version > 10)
					return fail(prefix + "extended math requires version 3 through 10");
				extended = true;
			}
			if (ChannelMath(node.op))
			{
				if (version < 5 || version > 10)
					return fail(prefix + "RGB channel math requires version 5 through 10");
				channels = true;
			}
			if (RangeMath(node.op))
			{
				if (version < 6 || version > 10)
					return fail(prefix + "scalar range math requires version 6 through 10");
				ranges = true;
			}
			if (HsvMath(node.op))
			{
				if (version < 7 || version > 10)
					return fail(prefix + "HSV color math requires version 7 through 10");
				hsv = true;
			}
			if (node.op == Op::ColorTemperature)
			{
				if (version != 9 && version != 10)
					return fail(prefix + "color temperature requires version 9 or 10");
				temperature = true;
			}
			if (ProceduralMath(node.op))
			{
				if (version != 10)
					return fail(prefix + "procedural/blend math requires version 10");
				procedural = true;
			}
			if (entry.size() != 3)
				return fail(prefix + "unexpected node fields");
			if (node.op == Op::Scalar)
			{
				if (!entry["value"].isDouble())
					return fail(prefix + "expected scalar value");
				node.constant[0] = entry["value"].toDouble();
			}
			else if (node.op == Op::Color)
			{
				if (!entry["value"].isArray() || entry["value"].toArray().size() != 3)
					return fail(prefix + "expected RGB value");
				const QJsonArray rgb = entry["value"].toArray();
				for (int k = 0; k < 3; ++k)
				{
					if (!rgb[k].isDouble())
						return fail(prefix + "expected numeric RGB component");
					node.constant[k] = rgb[k].toDouble();
				}
			}
			else
			{
				if (!entry["inputs"].isArray() || entry["inputs"].toArray().size() != Arity(node.op))
					return fail(prefix + "invalid input count");
				const QJsonArray inputs = entry["inputs"].toArray();
				for (int k = 0; k < inputs.size(); ++k)
					if (!ReadId(inputs[k], node.inputs[k]))
						return fail(prefix + "expected positive input node id");
			}
			graph.nodes.push_back(node);
		}

		const QJsonObject outputs = object["outputs"].toObject();
		for (auto it = outputs.begin(); it != outputs.end(); ++it)
		{
			auto slot = std::find(SocketNames.begin(), SocketNames.end(), it.key().toStdString());
			if (slot == SocketNames.end())
				return fail("unknown output socket");
			if (!ReadId(it.value(), graph.outputs[slot - SocketNames.begin()]))
				return fail("expected positive output node id");
		}

		if (version == 2 && !mask)
			return fail("version 2 requires one UV checker node");
		if (version == 3 && !extended)
			return fail("version 3 requires an extended math node");
		if (version == 4 && !gradientNode)
			return fail("version 4 requires one UV gradient node");
		if (version == 5 && !channels)
			return fail("version 5 requires an RGB channel math node");
		if (version == 6 && !ranges)
			return fail("version 6 requires a scalar range math node");
		if (version == 7 && !hsv)
			return fail("version 7 requires an HSV color math node");
		if (version == 8 && (!gradientNode || pattern != GradientPattern::Stripes))
			return fail("version 8 requires a UV stripes node");
		if (version == 9 && !temperature)
			return fail("version 9 requires a color temperature node");
		if (version == 10 && !procedural)
			return fail("version 10 requires a procedural/blend math node");
		return CompileDocumentGraph(std::move(graph), mask, cells, output, error, gradientNode, axis, steps, pattern);
	}

	inline QJsonObject GraphJson(const Compiled& compiled)
	{
		QJsonArray nodes;
		for (const Node& node : compiled.graph.nodes)
		{
			if (compiled.checker && node.id == compiled.checker->mask)
			{
				nodes.append(QJsonObject{{"id", double(node.id)}, {"op", "uv_checker"}, {"cells", int(compiled.checker->cells)}});
				continue;
			}
			if (compiled.gradient && node.id == compiled.gradient->node)
			{
				const bool stripes = compiled.gradient->pattern == GradientPattern::Stripes;
				nodes.append(QJsonObject{{"id", double(node.id)}, {"op", stripes ? "uv_stripes" : "uv_gradient"},
					{"axis", compiled.gradient->axis == GradientAxis::U ? "u" : "v"},
					{stripes ? "cells" : "steps", int(compiled.gradient->steps)}, {"inputs", QJsonArray{double(node.inputs[0]), double(node.inputs[1])}}});
				continue;
			}
			QJsonObject item{{"id", double(node.id)}, {"op", OpNames[static_cast<std::size_t>(node.op)]}};
			if (node.op == Op::Scalar)
				item["value"] = node.constant[0];
			else if (node.op == Op::Color)
				item["value"] = QJsonArray{node.constant[0], node.constant[1], node.constant[2]};
			else
			{
				QJsonArray inputs;
				for (int i = 0; i < Arity(node.op); ++i)
					inputs.append(double(node.inputs[i]));
				item["inputs"] = inputs;
			}
			nodes.append(item);
		}
		QJsonObject outputs;
		for (std::size_t i = 0; i < SocketCount; ++i)
			if (compiled.graph.outputs[i])
				outputs[SocketNames[i]] = double(compiled.graph.outputs[i]);
		const bool extended = std::any_of(compiled.graph.nodes.begin(), compiled.graph.nodes.end(),
			[](const Node& node) { return ExtendedMath(node.op); });
		const bool channels = std::any_of(compiled.graph.nodes.begin(), compiled.graph.nodes.end(),
			[](const Node& node) { return ChannelMath(node.op); });
		const bool ranges = std::any_of(compiled.graph.nodes.begin(), compiled.graph.nodes.end(),
			[](const Node& node) { return RangeMath(node.op); });
		const bool hsv = std::any_of(compiled.graph.nodes.begin(), compiled.graph.nodes.end(),
			[](const Node& node) { return HsvMath(node.op); });
		const bool temperature = std::any_of(compiled.graph.nodes.begin(), compiled.graph.nodes.end(),
			[](const Node& node) { return node.op == Op::ColorTemperature; });
		const bool procedural = std::any_of(compiled.graph.nodes.begin(), compiled.graph.nodes.end(),
			[](const Node& node) { return ProceduralMath(node.op); });
		return QJsonObject{{"version", procedural ? 10 : temperature ? 9 : compiled.gradient && compiled.gradient->pattern == GradientPattern::Stripes ? 8 : hsv ? 7 : ranges ? 6 : channels ? 5 : compiled.gradient ? 4 : extended ? 3 : compiled.checker ? 2 : int(compiled.graph.version)},
			{"nodes", nodes}, {"outputs", outputs}};
	}

	inline QJsonObject OutputJson(const Compiled& compiled)
	{
		QJsonObject outputs;
		for (std::size_t i = 0; i < SocketCount; ++i)
		{
			if (!compiled.outputs[i])
				continue;
			if (i == static_cast<std::size_t>(Socket::Tint) && compiled.checker && compiled.checker->spatial)
			{
				const auto& checker = *compiled.checker;
				auto rgb = [](const std::array<std::uint8_t, 3>& c) {
					return QJsonArray{double(c[0]) / 255.0, double(c[1]) / 255.0, double(c[2]) / 255.0};
				};
				outputs[SocketNames[i]] = QJsonObject{{"type", "uv_checker"}, {"cells", int(checker.cells)},
					{"low", rgb(checker.tint[0])}, {"high", rgb(checker.tint[1])}};
				continue;
			}
			if (i == static_cast<std::size_t>(Socket::Tint) && compiled.gradient && compiled.gradient->spatial)
			{
				const auto& gradient = *compiled.gradient;
				auto rgb = [](const std::array<std::uint8_t, 3>& c) {
					return QJsonArray{double(c[0]) / 255.0, double(c[1]) / 255.0, double(c[2]) / 255.0};
				};
				const bool stripes = gradient.pattern == GradientPattern::Stripes;
				outputs[SocketNames[i]] = QJsonObject{{"type", stripes ? "uv_stripes" : "uv_gradient"},
					{"axis", gradient.axis == GradientAxis::U ? "u" : "v"}, {stripes ? "cells" : "steps", int(gradient.steps)},
					{"low", rgb(gradient.tint[0])}, {"high", rgb(gradient.tint[1])}};
				continue;
			}
			const Value& out = *compiled.outputs[i];
			if (out.type == Type::Color)
				outputs[SocketNames[i]] = QJsonArray{out.data[0], out.data[1], out.data[2]};
			else
				outputs[SocketNames[i]] = out.data[0];
		}
		return outputs;
	}
}
