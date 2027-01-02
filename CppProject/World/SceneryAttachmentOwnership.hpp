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

	inline bool SupportedItem(const QString& name)
	{
		return name=="apple" || name=="diamond" || name=="emerald";
	}

	inline obj_template* LinkedItem(const obj_template* scenery,const QString& name)
	{
		if (!scenery || scenery->type!=e_temp_type_SCENERY || !SupportedItem(name))
			return nullptr;
		const auto id=scenery->generated_frame_templates.value(name);
		if (!ValidOwnerId(id)) return nullptr;
		auto* item=ObjTypeOpt(obj_template,save_id_find(StringType(id)).ToInt());
		return item && item->type==e_temp_type_ITEM ? item : nullptr;
	}

	inline IntType ItemSlot(const QString& name)
	{
		const auto* assets=ObjTypeOpt(obj_minecraft_assets,global::mc_assets);
		if (!assets || !SupportedItem(name))
			return -1;
		const auto path=StringType(QString("item/")+name);
		const auto slot=minecraft_assets_texture_picker_slot_find(path,assets->item_texture_list);
		if (slot<0)
			return -1;
		const auto decoded=minecraft_assets_texture_picker_slot_decode(slot,assets->item_texture_list);
		if (decoded.Value(0)<0 || DsList(assets->item_texture_list.Value(decoded.Value(0))).Value(decoded.Value(1))!=path)
			return -1;
		return slot;
	}

	inline obj_template* ItemForGeneration(obj_timeline* scenery,const QString& name)
	{
		if (!scenery || scenery->type!=e_tl_type_SCENERY)
			return nullptr;
		auto* item=LinkedItem(ObjTypeOpt(obj_template,scenery->temp.ToInt()),name);
		const auto slot=ItemSlot(name);
		return item && slot>=0 && item->item_slot==slot && item->item_tex==project_pack_res &&
			item->item_tex_material==project_pack_res && item->item_tex_normal==project_pack_res &&
			item->item_3d>0 && !(item->item_bounce>0) && !(item->item_spin>0) && !(item->item_face_camera>0) &&
			item->item_vbuffer!=null_ ? item : nullptr;
	}

	inline bool Recorded(const obj_history* history,const VarType& id)
	{
		for (IntType i=0;i<history->loaded_amount;++i)
			if (history->loaded_save_id.Value(i)==id)
				return true;
		return false;
	}

	inline void CreateImportItems(obj_template* scenery,obj_resource* res,obj_history* history,bool deferred)
	{
		if (!scenery || !res || !history || res->source_frame_items.isEmpty() ||
			scenery->type!=e_temp_type_SCENERY || scenery->scenery!=res->id ||
			!scenery->generated_frame_templates.isEmpty() || history->script!=ID_action_lib_scenery_load ||
			global::_app->history_pos<0 || global::_app->history_pos>=global::_app->history_amount ||
			global::_app->history.Value(global::_app->history_pos)!=history->id)
			return;
		if (deferred)
		{
			if (!Recorded(history,scenery->save_id) || !Recorded(history,res->save_id))
				return;
			bool rootRecorded=false;
			for (IntType id:Object::GetAll(ID_obj_timeline))
				if (const auto* root=ObjTypeOpt(obj_timeline,id);root && root->type==e_tl_type_SCENERY &&
					root->temp==scenery->id && Recorded(history,root->save_id))
					rootRecorded=true;
			if (!rootRecorded)
				return;
		}
		else if (!scenery->loaded || !res->loaded)
			return;
		for (const auto& name:res->source_frame_items)
		{
			const auto slot=ItemSlot(name);
			if (slot<0)
				continue;
			auto* item=new obj_template;
			item->creator=global::_app->id;
			item->type=e_temp_type_ITEM;
			item->name=StringType(name);
			item->item_tex=project_pack_res;
			item->item_tex_material=project_pack_res;
			item->item_tex_normal=project_pack_res;
			item->item_slot=slot;
			item->item_3d=true;
			item->item_bounce=false;
			item->item_spin=false;
			item->item_face_camera=false;
			temp_update(ScopeAny(item->id));
			if (item->item_vbuffer==null_)
			{
				instance_destroy(ScopeAny(item->id));
				continue;
			}
			temp_add_lists(ScopeAny(item->id));
			if (deferred)
			{
				ArrType ids=ArrType::From({item->save_id});
				for (IntType i=0;i<history->loaded_amount;++i)
					ids.Append(history->loaded_save_id.Value(i));
				history->loaded_save_id=ids;
				history->loaded_amount++;
			}
			else
				item->loaded=true;
			scenery->generated_frame_templates.insert(name,item->save_id.ToStr().QStr());
		}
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
		if (root->type!=e_tl_type_SPECIAL_BLOCK || root->model_name!=StringType("item_frame") ||
			state_vars_get_value(root->model_state,StringType("variant"))!=StringType("item_frame") ||
			root->save_id.ToStr().QStr()!=child->generated_attachment_owner)
			return nullptr;
		const auto* scenery=ObjTypeOpt(obj_timeline,root->part_of.ToInt());
		if (!scenery || scenery->type!=e_tl_type_SCENERY || root->parent!=scenery->id ||
			!ds_list_valid(scenery->part_list) || ds_list_find_index(scenery->part_list,root->id)<0)
			return nullptr;
		const auto* owner=ObjTypeOpt(obj_template,scenery->temp.ToInt());
		const auto* resource=owner?ObjTypeOpt(obj_resource,owner->scenery.ToInt()):nullptr;
		if (!owner || !resource || (resource->type!=e_res_type_SCHEMATIC && resource->type!=e_res_type_FROM_WORLD))
			return nullptr;
		int matches=0;
		for (auto it=owner->generated_frame_templates.cbegin();it!=owner->generated_frame_templates.cend();++it)
			if (LinkedItem(owner,it.key())==item) ++matches;
		return matches==1 ? root : nullptr;
	}
}
