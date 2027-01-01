#pragma once
#include "Generated/Scripts.hpp"

namespace CppProject::SceneryAttachment
{
	inline bool ValidOwnerId(const QString& id)
	{
		if (id.size()!=16)
			return false;
		for (QChar c:id)
		{
			const auto code=c.unicode();
			if (!((code>='0' && code<='9') || (code>='A' && code<='Z')))
				return false;
		}
		return true;
	}

	inline obj_timeline* Owner(obj_timeline* child)
	{
		if (!child || child->type!=e_tl_type_ITEM || !child->has_temp || child->part_of!=null_ ||
			!ValidOwnerId(child->generated_attachment_owner))
			return nullptr;
		const auto* item=ObjTypeOpt(obj_template,child->temp.ToInt());
		auto* parent=ObjTypeOpt(obj_timeline,child->parent.ToInt());
		if (!item || item->type!=e_temp_type_ITEM || !parent)
			return nullptr;
		auto* root=parent;
		if (parent->type==e_tl_type_MODEL_PART)
		{
			root=ObjTypeOpt(obj_timeline,parent->part_of.ToInt());
			if (!root || !ds_list_valid(root->part_list) || ds_list_find_index(root->part_list,parent->id)<0)
				return nullptr;
		}
		if (root->type!=e_tl_type_SPECIAL_BLOCK || root->save_id.ToStr().QStr()!=child->generated_attachment_owner)
			return nullptr;
		const auto* scenery=ObjTypeOpt(obj_timeline,root->part_of.ToInt());
		if (!scenery || scenery->type!=e_tl_type_SCENERY || root->parent!=scenery->id ||
			!ds_list_valid(scenery->part_list) || ds_list_find_index(scenery->part_list,root->id)<0)
			return nullptr;
		const auto* owner=ObjTypeOpt(obj_template,scenery->temp.ToInt());
		const auto* resource=owner?ObjTypeOpt(obj_resource,owner->scenery.ToInt()):nullptr;
		return owner && owner->type==e_temp_type_SCENERY && resource &&
			(resource->type==e_res_type_SCHEMATIC || resource->type==e_res_type_FROM_WORLD) ? root : nullptr;
	}
}
