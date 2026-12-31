#pragma once

#include "Render/MaterialGraph.hpp"

namespace CppProject::MaterialGraph
{
	enum class DuplicateError { None, Selection, Spatial, Capacity };

	struct DuplicateResult
	{
		DuplicateError error = DuplicateError::None;
		std::vector<std::pair<NodeId, NodeId>> ids;
		explicit operator bool() const { return error == DuplicateError::None; }
	};

	inline const char* DuplicateMessage(DuplicateError error)
	{
		switch (error)
		{
		case DuplicateError::Selection: return "Expected distinct existing node ids.";
		case DuplicateError::Spatial: return "The spatial node cannot be duplicated.";
		case DuplicateError::Capacity: return "Graph node limit reached.";
		default: return "";
		}
	}

	inline DuplicateResult DuplicateNodes(Graph& graph, std::vector<NodeId> selected, NodeId spatial)
	{
		if (selected.empty())
			return {DuplicateError::Selection, {}};
		if (graph.nodes.size() > MaxNodes || selected.size() > MaxNodes - graph.nodes.size())
			return {DuplicateError::Capacity, {}};
		std::sort(selected.begin(), selected.end());
		if (!selected.front() || std::adjacent_find(selected.begin(), selected.end()) != selected.end())
			return {DuplicateError::Selection, {}};

		std::vector<Node> copies;
		copies.reserve(selected.size());
		for (const auto id : selected)
		{
			const auto it = std::find_if(graph.nodes.begin(), graph.nodes.end(),
				[id](const Node& node) { return node.id == id; });
			if (it == graph.nodes.end())
				return {DuplicateError::Selection, {}};
			if (id == spatial || it->op == Op::Gradient)
				return {DuplicateError::Spatial, {}};
			copies.push_back(*it);
		}

		DuplicateResult result;
		result.ids.reserve(copies.size());
		NodeId next = 1;
		for (auto& copy : copies)
		{
			while (std::any_of(graph.nodes.begin(), graph.nodes.end(),
				[next](const Node& node) { return node.id == next; }))
				++next;
			result.ids.emplace_back(copy.id, next);
			copy.id = next++;
		}
		for (auto& copy : copies)
			for (auto& input : copy.inputs)
			{
				const auto it = std::lower_bound(result.ids.begin(), result.ids.end(), input,
					[](const auto& mapping, NodeId id) { return mapping.first < id; });
				if (it != result.ids.end() && it->first == input)
					input = it->second;
			}
		graph.nodes.insert(graph.nodes.end(), copies.begin(), copies.end());
		return result;
	}
}
