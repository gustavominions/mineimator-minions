#pragma once

#include "Render/MaterialGraphChecker.hpp"

namespace CppProject::MaterialGraph
{
	struct GradientGraph
	{
		Graph graph;
		NodeId node = 0;
		GradientAxis axis = GradientAxis::U;
		std::uint32_t steps = MaxGradientSteps;
		GradientPattern pattern = GradientPattern::Ramp;
	};

	enum class GradientError { None, InvalidSettings, MissingNode, InvalidNode, UnsupportedUse, BranchError };

	struct GradientCompiled
	{
		GradientGraph source;
		std::array<std::optional<Value>, SocketCount> outputs{};
		std::array<std::array<std::uint8_t, 3>, 2> tint{};
		bool spatialTint = false;
		GradientError error = GradientError::None;
		Error graphError = Error::None;
		NodeId errorNode = 0;
		explicit operator bool() const { return error == GradientError::None; }
	};

	inline bool ValidGradient(GradientAxis axis, std::uint32_t steps, GradientPattern pattern = GradientPattern::Ramp)
	{
		if (axis != GradientAxis::U && axis != GradientAxis::V)
			return false;
		if (pattern == GradientPattern::Stripes)
			return steps >= 1 && steps <= MaxStripeCells;
		return pattern == GradientPattern::Ramp && steps >= 2 && steps <= MaxGradientSteps;
	}

	inline int GradientMode(GradientAxis axis, std::uint32_t steps, GradientPattern pattern = GradientPattern::Ramp)
	{
		if (!ValidGradient(axis, steps, pattern))
			return 0;
		if (pattern == GradientPattern::Stripes)
			return -int(2 * MaxGradientSteps + steps + (axis == GradientAxis::V ? MaxStripeCells : 0));
		return -int(steps + (axis == GradientAxis::V ? MaxGradientSteps : 0));
	}

	inline GradientCompiled CompileGradient(GradientGraph input)
	{
		GradientCompiled result;
		auto fail = [&](GradientError error, NodeId id = 0) {
			result.error = error;
			result.errorNode = id;
			return result;
		};
		if (!ValidGradient(input.axis, input.steps, input.pattern))
			return fail(GradientError::InvalidSettings);
		if (!input.node)
			return fail(GradientError::MissingNode);
		if (input.graph.version != Version || input.graph.nodes.size() > MaxNodes)
		{
			result.graphError = input.graph.version != Version ? Error::VersionMismatch : Error::TooManyNodes;
			return fail(GradientError::BranchError);
		}

		std::optional<Node> gradient;
		Graph uniform;
		uniform.outputs = input.graph.outputs;
		uniform.nodes.reserve(input.graph.nodes.size());
		for (const Node& node : input.graph.nodes)
		{
			if (node.id == input.node)
			{
				if (gradient || node.op != Op::Gradient || !node.inputs[0] || !node.inputs[1] ||
					node.inputs[2] || node.inputs[0] == node.id || node.inputs[1] == node.id ||
					node.constant != std::array<double, 3>{})
					return fail(GradientError::InvalidNode, node.id);
				gradient = node;
				continue;
			}
			if (node.op == Op::Gradient)
				return fail(GradientError::UnsupportedUse, node.id);
			if (std::find(node.inputs.begin(), node.inputs.end(), input.node) != node.inputs.end())
				return fail(GradientError::UnsupportedUse, node.id);
			uniform.nodes.push_back(node);
		}
		if (!gradient)
			return fail(GradientError::MissingNode, input.node);

		const auto tintSlot = std::size_t(Socket::Tint);
		if (uniform.outputs[tintSlot] != input.node)
			return fail(GradientError::UnsupportedUse, input.node);
		for (std::size_t slot = 0; slot < SocketCount; ++slot)
			if (slot != tintSlot && uniform.outputs[slot] == input.node)
				return fail(GradientError::UnsupportedUse, input.node);

		uniform.outputs[tintSlot] = gradient->inputs[0];
		const auto low = Compile(uniform);
		if (!low)
		{
			result.graphError = low.error;
			return fail(GradientError::BranchError, low.errorNode);
		}
		uniform = low.graph;
		uniform.outputs[tintSlot] = gradient->inputs[1];
		const auto high = Compile(std::move(uniform));
		if (!high)
		{
			result.graphError = high.error;
			return fail(GradientError::BranchError, high.errorNode);
		}

		input.graph.nodes = low.graph.nodes;
		input.graph.nodes.push_back(*gradient);
		std::sort(input.graph.nodes.begin(), input.graph.nodes.end(),
			[](const Node& a, const Node& b) { return a.id < b.id; });
		result.source = std::move(input);
		result.outputs = low.outputs;
		result.tint[0] = CheckerTint(*low.outputs[tintSlot]);
		result.tint[1] = CheckerTint(*high.outputs[tintSlot]);
		result.spatialTint = result.tint[0] != result.tint[1];
		return result;
	}

	inline std::uint32_t GradientBin(float u, float v, GradientAxis axis, std::uint32_t steps)
	{
		const float value = axis == GradientAxis::U ? u : v;
		if (!ValidGradient(axis, steps) || !std::isfinite(value))
			return 0;
		const float local = value - std::floor(value);
		return std::min(steps - 1, static_cast<std::uint32_t>(std::floor(local * float(steps))));
	}

	inline std::array<std::uint8_t, 3> GradientSample(const GradientCompiled& compiled, float u, float v)
	{
		if (!compiled || !ValidGradient(compiled.source.axis, compiled.source.steps, compiled.source.pattern))
			return {};
		const auto steps = compiled.source.steps;
		if (compiled.source.pattern == GradientPattern::Stripes)
		{
			const float value = compiled.source.axis == GradientAxis::U ? u : v;
			if (!std::isfinite(value))
				return compiled.tint[0];
			const float local = value - std::floor(value);
			const auto bin = std::min(steps * 2 - 1, static_cast<std::uint32_t>(std::floor(local * float(steps * 2))));
			return compiled.tint[bin & 1];
		}
		const auto bin = GradientBin(u, v, compiled.source.axis, steps);
		const auto denominator = steps - 1;
		std::array<std::uint8_t, 3> color{};
		for (std::size_t i = 0; i < color.size(); ++i)
		{
			const auto numerator = std::uint32_t(compiled.tint[0][i]) * (denominator - bin) +
				std::uint32_t(compiled.tint[1][i]) * bin;
			color[i] = static_cast<std::uint8_t>((numerator + denominator / 2) / denominator);
		}
		return color;
	}
}
