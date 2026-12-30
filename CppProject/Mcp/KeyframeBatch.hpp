#pragma once

#include <QJsonArray>
#include <QJsonObject>
#include <QSet>
#include <QVector>

#include <cmath>
#include <utility>

namespace CppProject
{
	inline constexpr int MaxKeyframeBatch = 256;

	inline bool ValidKeyframeFrame(double frame)
	{
		return std::isfinite(frame) && frame >= 0 && frame < 9007199254740992.0 && frame == std::floor(frame);
	}

	struct KeyframeInput
	{
		double frame;
		QJsonObject values;
	};

	inline QString ReadKeyframeBatch(const QJsonValue& input, QVector<KeyframeInput>& out)
	{
		if (!input.isArray() || input.toArray().isEmpty() || input.toArray().size() > MaxKeyframeBatch)
			return QString("keyframes must contain 1 to %1 entries.").arg(MaxKeyframeBatch);

		QVector<KeyframeInput> plan;
		QSet<qint64> frames;
		for (const QJsonValue& value : input.toArray())
		{
			QString prefix = QString("keyframes[%1]: ").arg(plan.size());
			if (!value.isObject())
				return prefix + "expected an object.";
			QJsonObject entry = value.toObject();
			if (!entry["frame"].isDouble() || !ValidKeyframeFrame(entry["frame"].toDouble()))
				return prefix + "frame must be a nonnegative integer.";
			double frame = entry["frame"].toDouble();
			if (frames.contains(qint64(frame)))
				return prefix + "duplicate frame.";
			frames.insert(qint64(frame));

			for (auto it = entry.begin(); it != entry.end(); ++it)
				if (it.key() != "frame" && it.key() != "values")
					return prefix + "unknown field: " + it.key();
			if (entry.contains("values") && !entry["values"].isObject())
				return prefix + "values must be an object.";
			QJsonObject values = entry["values"].toObject();
			QSet<QString> names;
			for (auto it = values.begin(); it != values.end(); ++it)
			{
				QString name = it.key().toCaseFolded();
				if (names.contains(name))
					return prefix + "duplicate value name: " + it.key();
				names.insert(name);
			}
			plan.append({frame, values});
		}

		out = std::move(plan);
		return {};
	}

	inline QString ReadKeyframeDeleteBatch(const QJsonValue& input, QVector<double>& out)
	{
		if (!input.isArray() || input.toArray().size() > MaxKeyframeBatch)
			return QString("frames must contain 0 to %1 entries.").arg(MaxKeyframeBatch);

		QVector<double> plan;
		QSet<qint64> seen;
		const QJsonArray values = input.toArray();
		plan.reserve(values.size());
		for (const QJsonValue& value : values)
		{
			const QString prefix = QString("frames[%1]: ").arg(plan.size());
			if (!value.isDouble() || !ValidKeyframeFrame(value.toDouble()))
				return prefix + "frame must be a nonnegative integer.";
			const double frame = value.toDouble();
			if (seen.contains(qint64(frame)))
				return prefix + "duplicate frame.";
			seen.insert(qint64(frame));
			plan.append(frame);
		}
		out = std::move(plan);
		return {};
	}
}
