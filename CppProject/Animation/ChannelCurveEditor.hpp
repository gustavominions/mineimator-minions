#pragma once
#include "Animation/ChannelCurveRuntime.hpp"
#include <algorithm>
#include <cstdio>

namespace CppProject
{
	struct ChannelCurveDrag
	{
		IntType timeline = null_, keyframe = null_, channel = -1, handle = -1;
		VarType original;
		ChannelCurves::Bezier initial{}, draft{};
		RealType x = 0, y = 0, w = 0, h = 0;
		RealType offsetX = 0, offsetY = 0, startX = 0, startY = 0;
	};

	inline ChannelCurveDrag& ActiveChannelCurveDrag()
	{
		static ChannelCurveDrag state;
		return state;
	}

	inline StringType ChannelCurveDragBusy()
	{
		return StringType("channel_curve_drag");
	}

	inline bool EditableChannelCurve(obj_timeline* tl, obj_keyframe* key, IntType channel)
	{
		if (!tl || !key || channel < 0 || channel >= ChannelCurves::ChannelCount ||
			global::_app->timeline_playing || global::frame_inline_target != null_ ||
			global::tl_edit != tl->id || global::tl_edit_amount != IntType(1) ||
			!tl->animated || !tl->selected || tl->lock || tl->hide || tl->parent != global::_app->id ||
			tl->keyframe_select_amount != IntType(1) || tl->keyframe_select != key->id || !key->selected ||
			key->timeline != tl->id || key->position != global::_app->timeline_marker)
			return false;
		if (ds_list_valid(tl->tree_list) && ds_list_size(tl->tree_list) != 0)
			return false;
		const IntType types[]{e_value_type_TRANSFORM_POS, e_value_type_TRANSFORM_ROT, e_value_type_TRANSFORM_SCA};
		if (!idArr(tl->id, value_type).IntValue(types[channel / 3]))
			return false;
		const IntType index = ds_list_find_index(tl->keyframe_list, key->id);
		return index >= 0 && index + 1 < ds_list_size(tl->keyframe_list);
	}

	inline bool StoreChannelCurve(obj_timeline* tl, obj_keyframe* key, IntType channel,
		const std::optional<ChannelCurves::Bezier>& value)
	{
		if (!EditableChannelCurve(tl, key, channel))
			return false;
		ChannelCurves::Set curves{};
		const VarType original = key->value.Value(e_value_CHANNEL_CURVES);
		if (!original.IsString() || !ChannelCurves::Decode(original.ToStr().QStr(), curves))
			return false;
		curves[channel] = value;
		return CommitChannelCurveValue(tl, key, StringType(ChannelCurves::Encode(curves)));
	}

	inline bool SameChannelBezier(const ChannelCurves::Bezier& a, const ChannelCurves::Bezier& b)
	{
		return a.inX == b.inX && a.inY == b.inY && a.outX == b.outX && a.outY == b.outY;
	}

	inline RealType EvaluateChannelBezier(const ChannelCurves::Bezier& curve, RealType t)
	{
		return ease_bezier_curve(VecType(0.0, 0.0), VecType(curve.inX, curve.inY),
			VecType(curve.outX, curve.outY), VecType(1.0, 1.0), t);
	}

	inline VarType PreviewChannelCurveProgress(const obj_keyframe* key, IntType channel, RealType t, const VarType& shared)
	{
		const auto& drag = ActiveChannelCurveDrag();
		if (drag.handle >= 0 && drag.keyframe == key->id && drag.channel == channel - e_value_POS_X)
			return EvaluateChannelBezier(drag.draft, t);
		return ChannelCurveProgress(key->value.Value(e_value_CHANNEL_CURVES), channel, t, shared);
	}

	inline void CancelChannelCurveDrag()
	{
		auto& drag = ActiveChannelCurveDrag();
		if (global::_app->window_busy == ChannelCurveDragBusy())
			global::_app->window_busy = STR(0);
		drag = ChannelCurveDrag{};
	}

	inline void UpdateChannelCurveDrag(bool mouseActive)
	{
		auto& drag = ActiveChannelCurveDrag();
		if (drag.handle < 0)
			return;
		auto* tl = ObjTypeOpt(obj_timeline, drag.timeline);
		auto* key = ObjTypeOpt(obj_keyframe, drag.keyframe);
		if (global::_app->window_busy != ChannelCurveDragBusy() || !mouseActive ||
			gmlGlobal::mouse_x < 0 || gmlGlobal::mouse_y < 0 ||
			keyboard_check_pressed(vk_escape) || !EditableChannelCurve(tl, key, drag.channel) ||
			key->value.Value(e_value_CHANNEL_CURVES) != drag.original)
		{
			if (qEnvironmentVariableIsSet("MINEIMATOR_CURVE_CARDS_QA") && drag.channel == 0)
			{
				std::fprintf(stderr, "V4_CANCEL\n");
				std::fflush(stderr);
			}
			CancelChannelCurveDrag();
			return;
		}

		const RealType mx = (RealType)gmlGlobal::mouse_x, my = (RealType)gmlGlobal::mouse_y;
		drag.draft = drag.initial;
		if (mx != drag.startX || my != drag.startY)
		{
			const RealType px = std::clamp(std::floor((mx - drag.offsetX - drag.x) / drag.w * 100.0) / 100.0, 0.0, 1.0);
			const RealType py = std::clamp(std::floor((drag.y + drag.h - my + drag.offsetY) / drag.h * 100.0) / 100.0,
				-1000000.0, 1000000.0);
			if (drag.handle == 0)
			{
				drag.draft.inX = px;
				drag.draft.inY = py;
			}
			else
			{
				drag.draft.outX = px;
				drag.draft.outY = py;
			}
		}
		if (qEnvironmentVariableIsSet("MINEIMATOR_CURVE_CARDS_QA") && drag.channel == 0 &&
			!SameChannelBezier(drag.initial, drag.draft))
		{
			std::fprintf(stderr, "V4_DRAFT in=%.17g,%.17g out=%.17g,%.17g\n",
				drag.draft.inX, drag.draft.inY, drag.draft.outX, drag.draft.outY);
			std::fflush(stderr);
		}
		if (!global::_app->mouse_left)
		{
			const auto finished = drag;
			CancelChannelCurveDrag();
			if (!SameChannelBezier(finished.initial, finished.draft))
			{
				const bool committed = StoreChannelCurve(tl, key, finished.channel, finished.draft);
				if (!committed)
					error(StringType("could not commit independent curve"));
				else if (qEnvironmentVariableIsSet("MINEIMATOR_CURVE_CARDS_QA") && finished.channel == 0)
				{
					std::fprintf(stderr, "V4_COMMIT\n");
					std::fflush(stderr);
				}
			}
		}
	}
}
