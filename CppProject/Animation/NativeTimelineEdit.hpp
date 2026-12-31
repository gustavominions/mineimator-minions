#pragma once

#include "Generated/Scripts.hpp"
#include "Asset/DataStructure.hpp"
#include "Mcp/KeyframeBatch.hpp"
#include <QList>
#include <QPair>

namespace CppProject::NativeTimelineEdit
{
	inline obj_keyframe* FindKeyframe(obj_timeline* tl, RealType frame)
	{
		if (List* kfs = FindList(tl->keyframe_list))
			for (IntType i = 0; i < kfs->vec.size(); i++)
			{
				obj_keyframe* kf = ObjTypeOpt(obj_keyframe, kfs->vec[i].value.ToInt());
				if (kf && kf->position.ToReal() == frame)
					return kf;
			}
		return nullptr;
	}

	inline bool ReadFrame(const QJsonObject& args, RealType& frame, bool required = false)
	{
		if (!args.contains("frame"))
		{
			if (required)
				return false;
			frame = std::round(global::_app->timeline_marker.ToReal());
		}
		else
		{
			if (!args["frame"].isDouble())
				return false;
			frame = args["frame"].toDouble();
		}
		return ValidKeyframeFrame(frame);
	}

	inline bool IsNumericPoint(const QJsonValue& value, int size)
	{
		if (!value.isArray() || value.toArray().size() != size)
			return false;
		for (const QJsonValue& element : value.toArray())
			if (!element.isDouble())
				return false;
		return true;
	}

	inline void PrepareTimelineEdit(obj_timeline* tl, RealType frame)
	{
		action_tl_play_break(ScopeAny(global::_app->id));
		global::_app->timeline_marker = frame;
		tl_deselect_all();
		tl_select(ScopeAny(tl->id));
		tl_update_values(ScopeAny(tl->id));
		app_update_tl_edit(ScopeAny(global::_app->id));
	}

	inline obj_keyframe* EnsureKeyframe(obj_timeline* tl, RealType frame)
	{
		if (obj_keyframe* kf = FindKeyframe(tl, frame))
		{
			if (!tl->animated)
			{
				tl->animated = true;
				tl_update_values(ScopeAny(tl->id));
				global::_app->project_changed = true;
			}
			return kf;
		}
		action_tl_keyframes_create(ScopeAny(global::_app->id));
		return FindKeyframe(tl, frame);
	}

	inline bool ApplyTimelineEdits(obj_timeline* tl, RealType frame, bool keyframe, const QList<QPair<IntType, VarType>>& edits)
	{
		PrepareTimelineEdit(tl, frame);
		if (keyframe)
		{
			obj_keyframe* kf = EnsureKeyframe(tl, frame);
			if (!kf)
				return false;
			tl->keyframe_current = kf->id;
		}
		if (edits.isEmpty())
			return true;

		tl_value_set_start(ScopeAny(global::_app->id), null_, false);
		for (const auto& edit : edits)
			tl_value_set(ScopeAny(global::_app->id), edit.first, edit.second, false);
		VarType record = global::_app->timeline_record_keyframes;
		global::_app->timeline_record_keyframes = false;
		tl_value_set_done();
		global::_app->timeline_record_keyframes = record;
		tl_update_values(ScopeAny(tl->id));
		tl_update_matrix(ScopeAny(tl->id));
		tl_update_length();
		return true;
	}
}
