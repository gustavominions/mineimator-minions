#pragma once

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <map>
#include <string>
#include <vector>

namespace CppProject::Animation
{
	enum class TransitionCurve { Linear, Smoothstep, EaseInOutCubic };

	inline double EvaluateTransitionWeight(double t, TransitionCurve curve)
	{
		t = std::clamp(t, 0.0, 1.0);
		switch (curve)
		{
		case TransitionCurve::Linear: return t;
		case TransitionCurve::Smoothstep: return t * t * (3.0 - 2.0 * t);
		case TransitionCurve::EaseInOutCubic:
			return t < 0.5 ? 4.0 * t * t * t : 1.0 - std::pow(-2.0 * t + 2.0, 3.0) / 2.0;
		}
		return t;
	}

	struct TrsSample
	{
		std::array<double, 3> pos{0, 0, 0};
		std::array<double, 3> rot{0, 0, 0};
		std::array<double, 3> scale{1, 1, 1};
	};

	inline TrsSample CrossfadeTrs(const TrsSample& a, const TrsSample& b, double alpha, TransitionCurve curve = TransitionCurve::Smoothstep)
	{
		const double w = EvaluateTransitionWeight(alpha, curve);
		TrsSample out;
		for (int i = 0; i < 3; ++i)
		{
			out.pos[i] = a.pos[i] + (b.pos[i] - a.pos[i]) * w;
			out.rot[i] = a.rot[i] + (b.rot[i] - a.rot[i]) * w;
			out.scale[i] = a.scale[i] + (b.scale[i] - a.scale[i]) * w;
		}
		return out;
	}

	inline TrsSample AdditiveBlendTrs(const TrsSample& base, const TrsSample& additive, double weight)
	{
		const double w = std::clamp(weight, 0.0, 2.0);
		TrsSample out = base;
		for (int i = 0; i < 3; ++i)
		{
			out.pos[i] += additive.pos[i] * w;
			out.rot[i] += additive.rot[i] * w;
			out.scale[i] *= (1.0 + (additive.scale[i] - 1.0) * w);
		}
		return out;
	}

	inline std::string NormalizeBoneKey(const std::string& name)
	{
		std::string out;
		out.reserve(name.size());
		for (unsigned char ch : name)
		{
			if (std::isalnum(ch))
				out.push_back(static_cast<char>(std::tolower(ch)));
		}
		return out;
	}

	struct RetargetResult
	{
		std::map<std::string, std::string> matched; // targetBone -> sourceBone
		std::vector<std::string> unmatchedTargets;
	};

	inline RetargetResult MatchRigBones(const std::vector<std::string>& sourceBones, const std::vector<std::string>& targetBones)
	{
		struct Source
		{
			std::string name;
			std::size_t count = 0;
		};
		std::map<std::string, Source> byNorm;
		for (const auto& s : sourceBones)
		{
			const std::string key = NormalizeBoneKey(s);
			if (key.empty())
				continue;
			auto& entry = byNorm[key];
			if (++entry.count == 1)
				entry.name = s;
		}
		std::map<std::string, std::size_t> targetCounts;
		for (const auto& t : targetBones)
			++targetCounts[NormalizeBoneKey(t)];
		RetargetResult result;
		for (const auto& t : targetBones)
		{
			const std::string key = NormalizeBoneKey(t);
			const auto it = byNorm.find(key);
			if (it != byNorm.end() && it->second.count == 1 && targetCounts.at(key) == 1)
				result.matched[t] = it->second.name;
			else
				result.unmatchedTargets.push_back(t);
		}
		return result;
	}
}
