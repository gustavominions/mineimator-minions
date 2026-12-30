#pragma once

#include "Render/MaterialGraph.hpp"

namespace CppProject::MaterialGraph
{
	constexpr std::uint32_t MaxCheckerCells = 64;

	struct CheckerGraph
	{
		Graph graph;
		NodeId mask = 0;
		std::uint32_t cells = 1;
	};

	enum class CheckerError { None, InvalidCells, MissingMask, InvalidMask, BranchError, SpatialScalar };

	struct CheckerCompiled
	{
		CheckerGraph source;
		std::array<std::optional<Value>, SocketCount> outputs{};
		std::array<std::array<std::uint8_t, 3>, 2> tint{};
		bool spatialTint = false;
		CheckerError error = CheckerError::None;
		Error graphError = Error::None;
		NodeId errorNode = 0;
		std::optional<Socket> errorSocket;
		explicit operator bool() const { return error == CheckerError::None; }
	};

	inline std::array<std::uint8_t, 3> CheckerTint(const Value& value)
	{
		std::array<std::uint8_t, 3> result{};
		for (std::size_t i = 0; i < result.size(); ++i)
			result[i] = static_cast<std::uint8_t>(std::lround(std::clamp(value.data[i], 0.0, 1.0) * 255.0));
		return result;
	}

	inline CheckerCompiled CompileChecker(CheckerGraph input)
	{
		CheckerCompiled result;
		if (!input.cells || input.cells > MaxCheckerCells)
		{
			result.error = CheckerError::InvalidCells;
			return result;
		}
		if (!input.mask)
		{
			result.error = CheckerError::MissingMask;
			return result;
		}
		const auto mask = std::find_if(input.graph.nodes.begin(), input.graph.nodes.end(),
			[&](const Node& node) { return node.id == input.mask; });
		if (mask == input.graph.nodes.end())
		{
			result.error = CheckerError::MissingMask;
			return result;
		}
		if (mask->op != Op::Scalar || mask->inputs != std::array<NodeId, 3>{} ||
			mask->constant != std::array<double, 3>{})
		{
			result.error = CheckerError::InvalidMask;
			result.errorNode = input.mask;
			return result;
		}

		const auto low = Compile(input.graph);
		if (!low)
		{
			result.error = CheckerError::BranchError;
			result.graphError = low.error;
			result.errorNode = low.errorNode;
			return result;
		}
		Graph alternate = low.graph;
		for (Node& node : alternate.nodes)
			if (node.id == input.mask)
				node.constant[0] = 1.0;
		const auto high = Compile(std::move(alternate));
		if (!high)
		{
			result.error = CheckerError::BranchError;
			result.graphError = high.error;
			result.errorNode = high.errorNode;
			return result;
		}

		const auto tintSlot = static_cast<std::size_t>(Socket::Tint);
		for (std::size_t i = 0; i < SocketCount; ++i)
		{
			if (i == tintSlot)
				continue;
			const auto& a = low.outputs[i];
			const auto& b = high.outputs[i];
			if (bool(a) != bool(b) || (a && (a->type != b->type || a->data != b->data)))
			{
				result.error = CheckerError::SpatialScalar;
				result.errorSocket = static_cast<Socket>(i);
				return result;
			}
		}

		input.graph = low.graph;
		result.source = std::move(input);
		result.outputs = low.outputs;
		if (low.outputs[tintSlot] && high.outputs[tintSlot])
		{
			result.tint[0] = CheckerTint(*low.outputs[tintSlot]);
			result.tint[1] = CheckerTint(*high.outputs[tintSlot]);
			result.spatialTint = result.tint[0] != result.tint[1];
		}
		return result;
	}

	inline bool CheckerHigh(float u, float v, std::uint32_t cells)
	{
		if (!std::isfinite(u) || !std::isfinite(v) || !cells || cells > MaxCheckerCells)
			return false;
		const float fu = u - std::floor(u);
		const float fv = v - std::floor(v);
		const float cell = std::floor(fu * float(cells)) + std::floor(fv * float(cells));
		return cell - 2.0f * std::floor(cell * 0.5f) >= 1.0f;
	}

	inline std::array<std::uint8_t, 3> CheckerSample(const CheckerCompiled& compiled, float u, float v)
	{
		return compiled.tint[CheckerHigh(u, v, compiled.source.cells) ? 1 : 0];
	}
}
