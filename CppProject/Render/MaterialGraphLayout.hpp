#pragma once

#include "Render/MaterialGraph.hpp"

namespace CppProject::MaterialGraph
{
	struct LayoutSlot
	{
		NodeId id;
		std::size_t column, row;
	};

	inline std::vector<LayoutSlot> ArrangeGraph(const Graph& graph)
	{
		if (graph.nodes.size() > MaxNodes)
			return {};
		std::vector<const Node*> nodes;
		nodes.reserve(graph.nodes.size());
		for (const auto& node : graph.nodes)
			nodes.push_back(&node);
		std::sort(nodes.begin(), nodes.end(),
			[](const Node* a, const Node* b) { return a->id < b->id; });
		for (std::size_t i = 0; i < nodes.size(); ++i)
			if (!nodes[i]->id || (i && nodes[i - 1]->id == nodes[i]->id))
				return {};

		const auto count = nodes.size();
		std::array<std::array<std::size_t, 3>, MaxNodes> inputs{};
		std::array<std::size_t, MaxNodes> indegree{}, rank{}, ready{};
		std::size_t end = 0;
		for (std::size_t i = 0; i < count; ++i)
		{
			inputs[i].fill(MaxNodes);
			for (std::size_t k = 0; k < 3; ++k)
			{
				const auto id = nodes[i]->inputs[k];
				const auto it = std::lower_bound(nodes.begin(), nodes.end(), id,
					[](const Node* node, NodeId value) { return node->id < value; });
				if (it != nodes.end() && (*it)->id == id)
				{
					inputs[i][k] = static_cast<std::size_t>(it - nodes.begin());
					++indegree[i];
				}
			}
			if (!indegree[i])
				ready[end++] = i;
		}
		std::size_t output = 0;
		for (std::size_t head = 0; head < end; ++head)
		{
			const auto source = ready[head];
			output = std::max(output, rank[source] + 1);
			for (std::size_t target = 0; target < count; ++target)
			{
				for (const auto input : inputs[target])
				{
					if (input != source)
						continue;
					rank[target] = std::max(rank[target], rank[source] + 1);
					if (!--indegree[target])
						ready[end++] = target;
				}
			}
		}
		const auto unresolved = output;
		if (end != count)
			++output;
		std::array<std::size_t, MaxNodes + 1> rows{};
		std::vector<LayoutSlot> result;
		result.reserve(count + 1);
		for (std::size_t i = 0; i < count; ++i)
		{
			const auto column = indegree[i] ? unresolved : rank[i];
			result.push_back({nodes[i]->id, column, rows[column]++});
		}
		result.push_back({0, output, 0});
		return result;
	}
}
