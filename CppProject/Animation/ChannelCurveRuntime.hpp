#pragma once
#include "Animation/ChannelCurves.hpp"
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
		return ease_bezier_curve(VecType(0.0, 0.0), VecType(override->inX, override->inY),
			VecType(override->outX, override->outY), VecType(1.0, 1.0), t);
	}

	inline bool HasChannelCurves()
	{
		withAll (obj_keyframe, noone)
			if (self->value.Value(e_value_CHANNEL_CURVES).IsString() && self->value.Value(e_value_CHANNEL_CURVES) != STR(0))
				return true;
		return false;
	}
}
