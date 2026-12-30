#pragma once
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QString>
#include <array>
#include <cmath>
#include <optional>

namespace CppProject
{
	namespace ChannelCurves
	{
		inline constexpr int ProjectFormat = 40;
		inline constexpr int ChannelCount = 9;
		inline constexpr const char* StorageName = "CHANNEL_CURVES";
		inline constexpr const char* Names[ChannelCount]{
			"POS_X", "POS_Y", "POS_Z", "ROT_X", "ROT_Y", "ROT_Z", "SCA_X", "SCA_Y", "SCA_Z"
		};

		struct Bezier
		{
			double inX, inY, outX, outY;
		};
		using Set = std::array<std::optional<Bezier>, ChannelCount>;

		inline int Index(const QString& channel)
		{
			for (int i = 0; i < ChannelCount; ++i)
				if (channel == QLatin1String(Names[i]))
					return i;
			return -1;
		}

		inline bool Point(const QJsonValue& value, double& x, double& y)
		{
			if (!value.isArray())
				return false;
			const auto p = value.toArray();
			if (p.size() != 2 || !p[0].isDouble() || !p[1].isDouble())
				return false;
			x = p[0].toDouble();
			y = p[1].toDouble();
			return std::isfinite(x) && std::isfinite(y) && x >= 0.0 && x <= 1.0 && std::abs(y) <= 1000000.0;
		}

		inline bool ReadBezier(const QJsonValue& in, const QJsonValue& out, Bezier& curve)
		{
			return Point(in, curve.inX, curve.inY) && Point(out, curve.outX, curve.outY);
		}

		inline QJsonObject EncodeObject(const Set& set)
		{
			QJsonObject result;
			for (int i = 0; i < ChannelCount; ++i)
				if (set[i])
				{
					const auto& c = *set[i];
					result.insert(QLatin1String(Names[i]), QJsonArray{
						QJsonArray{c.inX, c.inY}, QJsonArray{c.outX, c.outY}});
				}
			return result;
		}

		inline QString Encode(const Set& set)
		{
			const auto object = EncodeObject(set);
			return object.isEmpty() ? QString() : QString::fromUtf8(QJsonDocument(object).toJson(QJsonDocument::Compact));
		}

		inline bool Decode(const QString& text, Set& output)
		{
			if (text.isEmpty())
			{
				output = {};
				return true;
			}
			if (text.size() > 4096)
				return false;
			QJsonParseError error;
			const auto doc = QJsonDocument::fromJson(text.toUtf8(), &error);
			if (error.error != QJsonParseError::NoError || !doc.isObject())
				return false;
			Set parsed{};
			const auto object = doc.object();
			if (object.isEmpty() || object.size() > ChannelCount)
				return false;
			for (auto it = object.constBegin(); it != object.constEnd(); ++it)
			{
				const int index = Index(it.key());
				if (index < 0 || !it.value().isArray())
					return false;
				const auto pair = it.value().toArray();
				Bezier curve{};
				if (pair.size() != 2 || !ReadBezier(pair[0], pair[1], curve))
					return false;
				parsed[index] = curve;
			}
			if (Encode(parsed) != text)
				return false;
			output = parsed;
			return true;
		}
	}
}
