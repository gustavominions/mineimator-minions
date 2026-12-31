#pragma once
#include "Animation/ChannelCurves.hpp"
#include "Animation/ChannelCurveMath.hpp"
#include "Generated/Scripts.hpp"
#include <QCache>

namespace CppProject
{
	inline const ChannelCurves::Set* CachedChannelCurves(const VarType& encoded)
	{
		if (!encoded.IsString() || encoded == STR(0))
			return nullptr;
		const QString text = encoded.ToStr().QStr();
		thread_local QCache<QString, ChannelCurves::Set> cache(256);
		if (auto* cached = cache.object(text))
			return cached;
		auto parsed = std::make_unique<ChannelCurves::Set>();
		if (!ChannelCurves::Decode(text, *parsed))
			return nullptr;
		auto* value = parsed.release();
		cache.insert(text, value);
		return value;
	}

	inline RealType EvaluateChannelBezier(const ChannelCurves::Bezier& curve, RealType t)
	{
		return EvaluateIndependentCurve(curve.inX, curve.inY, curve.outX, curve.outY, t, [&] {
			return ease_bezier_curve(VecType(0.0, 0.0), VecType(curve.inX, curve.inY),
				VecType(curve.outX, curve.outY), VecType(1.0, 1.0), t);
		});
	}

	inline VarType ChannelCurveProgress(const VarType& encoded, IntType channel, RealType t, const VarType& shared)
	{
		if (channel < e_value_POS_X || channel > e_value_SCA_Z)
			return shared;
		const auto* curves = CachedChannelCurves(encoded);
		if (!curves)
			return shared;
		const auto& override = (*curves)[channel - e_value_POS_X];
		if (!override)
			return shared;
		return EvaluateChannelBezier(*override, t);
	}

	inline bool CommitChannelCurveValue(obj_timeline* tl, obj_keyframe* key, const StringType& encoded)
	{
		if (!tl || !key || !tl->animated || global::_app->timeline_playing || global::frame_inline_target != null_ ||
			global::tl_edit != tl->id || global::tl_edit_amount != IntType(1) || !tl->selected ||
			key->timeline != tl->id || key->position != global::_app->timeline_marker ||
			tl->keyframe_select_amount > IntType(1) ||
			(tl->keyframe_select_amount == IntType(1) && tl->keyframe_select != key->id))
			return false;
		if (key->value.Value(e_value_CHANNEL_CURVES) == encoded)
			return true;
		tl->keyframe_current = key->id;
		ScopeAny app(global::_app->id);
		tl_value_set_start(app, null_, false);
		tl_value_set(app, e_value_CHANNEL_CURVES, encoded, false);
		const VarType record = global::_app->timeline_record_keyframes;
		global::_app->timeline_record_keyframes = false;
		tl_value_set_done();
		global::_app->timeline_record_keyframes = record;
		tl_update_values(ScopeAny(tl->id));
		tl_update_matrix(ScopeAny(tl->id));
		tl_update_length();
		return key->value.Value(e_value_CHANNEL_CURVES) == encoded;
	}

	inline bool HasChannelCurves()
	{
		withAll (obj_keyframe, noone)
			if (self->value.Value(e_value_CHANNEL_CURVES).IsString() && self->value.Value(e_value_CHANNEL_CURVES) != STR(0))
				return true;
		return false;
	}
}
