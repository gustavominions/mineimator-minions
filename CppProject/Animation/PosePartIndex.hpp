#pragma once

#include "Generated/Scripts.hpp"
#include "Asset/DataStructure.hpp"
#include <QHash>

namespace CppProject
{
	extern int PosePartStageCandidate;
	extern bool PosePartStageProfile, PosePartStageOracle;
	extern qint64 PosePartStageQueries, PosePartStageIndexed, PosePartStageBuilds;

	struct PosePartIndex
	{
		struct Entry
		{
			QHash<IntType, VarType> names;
			IntType queries = 0;
			bool checked = false;
			bool indexed = false;
		};

		VarType Find(ScopeAny self, VarType name)
		{
			if (PosePartStageProfile)
				++PosePartStageQueries;
			if (!PosePartStageCandidate || !name.IsString() || name.IsVariantRef())
				return tl_part_find(self, name);
			const auto* parent = ObjTypeOpt(obj_timeline, self->id);
			const List* list = parent ? FindList(parent->part_list) : nullptr;
			if (!list || list->vec.size() < 128)
				return tl_part_find(self, name);
			Entry& entry = lists[parent->part_list];
			if (!entry.checked && ++entry.queries >= 64)
			{
				entry.checked = true;
				entry.indexed = true;
				entry.names.reserve(list->vec.size());
				for (const auto& item : list->vec)
				{
					const VarType& value = item.value;
					if (!value.IsInt() || value.IsVariantRef())
					{
						entry.indexed = false;
						break;
					}
					const auto* part = ObjTypeOpt(obj_timeline, value.Int());
					if (!part || !part->model_part_name.IsString() || part->model_part_name.IsVariantRef())
					{
						entry.indexed = false;
						break;
					}
					const IntType key = part->model_part_name.Str().GetId();
					if (!entry.names.contains(key))
						entry.names.insert(key, value);
				}
				if (!entry.indexed)
					entry.names.clear();
				else if (PosePartStageProfile)
					++PosePartStageBuilds;
			}
			if (!entry.indexed)
				return tl_part_find(self, name);
			if (PosePartStageProfile)
				++PosePartStageIndexed;
			const VarType found = entry.names.value(name.Str().GetId(), VarType(null_));
			if (PosePartStageOracle && found != tl_part_find(self, name))
				qFatal("native pose part lookup changed first match");
			return found;
		}

		QHash<IntType, Entry> lists;
	};

	VecType tl_update_transform_indexed(ScopeAny self, BoolType usepaths, BoolType updatepose, BoolType hasik, PosePartIndex* poseParts);
}
