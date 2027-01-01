#pragma once

#include "Generated/Scripts.hpp"
#include "Asset/DataStructure.hpp"
#include <QHash>

namespace CppProject
{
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
			if (!name.IsString() || name.IsVariantRef())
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
			}
			if (!entry.indexed)
				return tl_part_find(self, name);
			return entry.names.value(name.Str().GetId(), VarType(null_));
		}

		QHash<IntType, Entry> lists;
	};

	VecType tl_update_transform_indexed(ScopeAny self, BoolType usepaths, BoolType updatepose, BoolType hasik, PosePartIndex* poseParts);
}
