#pragma once

#include <QJsonArray>
#include <QJsonObject>
#include <QSet>
#include <QHash>
#include <QVector>
#include <QUuid>
#include <cmath>
#include <memory>

namespace CppProject
{
	inline constexpr int PoseLibraryProjectFormat = 41;
	using PoseCatalog = QJsonArray;
	struct PoseLibraryHistory
	{
		std::shared_ptr<const PoseCatalog> before;
		std::shared_ptr<const PoseCatalog> after;
	};

	namespace PoseLibraryJson
	{
#ifdef MINEIMATOR_WORLD_LIFECYCLE_TEST
		inline thread_local bool linearRecipeTrial = false;
#endif
		inline bool Name(const QString& name, int limit)
		{
			if (name.isEmpty() || name.size() > limit || name.trimmed() != name)
				return false;
			for (QChar c : name)
				if (c.unicode() < 32)
					return false;
			return true;
		}

		inline bool Recipe(const QJsonObject& pose)
		{
			if (pose.size() != 3 || pose["version"].toDouble(-1) != 1 ||
				!pose["model"].isString() || !Name(pose["model"].toString(), 256) || !pose["parts"].isObject())
				return false;
			const QJsonObject parts = pose["parts"].toObject();
			if (parts.isEmpty() || parts.size() > 256)
				return false;
			for (auto it = parts.constBegin(); it != parts.constEnd(); ++it)
			{
				const QJsonObject part = it.value().toObject();
				const QJsonValue parent = part["parent"];
				const QJsonArray rotation = part["rotation"].toArray();
				if (!Name(it.key(), 256) || part.size() != 2 || !parent.isString() ||
					!part["rotation"].isArray() || rotation.size() != 3)
					return false;
				const QString name = parent.toString();
				if (!name.isEmpty() && (!parts.contains(name) || name == it.key()))
					return false;
				for (const QJsonValue& value : rotation)
					if (!value.isDouble() || !std::isfinite(value.toDouble()))
						return false;
			}
#ifdef MINEIMATOR_WORLD_LIFECYCLE_TEST
			if (linearRecipeTrial)
			{
				QHash<QString, int> indices;
				indices.reserve(parts.size());
				int i = 0;
				for (auto it = parts.constBegin(); it != parts.constEnd(); ++it)
					indices.insert(it.key(), i++);
				QVector<int> parents;
				parents.reserve(parts.size());
				for (auto it = parts.constBegin(); it != parts.constEnd(); ++it)
				{
					const QString parent = it.value().toObject()["parent"].toString();
					const int index = parent.isEmpty() ? -1 : indices.value(parent, -1);
					if (!parent.isEmpty() && index < 0)
						return false;
					parents.append(index);
				}
				QVector<quint8> states(parts.size(), 0);
				for (int start = 0; start < parents.size(); ++start)
				{
					int part = start;
					while (part >= 0 && states[part] == 0)
					{
						states[part] = 1;
						part = parents[part];
					}
					if (part >= 0 && states[part] == 1)
						return false;
					part = start;
					while (part >= 0 && states[part] == 1)
					{
						states[part] = 2;
						part = parents[part];
					}
				}
				return true;
			}
#endif
			for (auto it = parts.constBegin(); it != parts.constEnd(); ++it)
			{
				QString part = it.key();
				for (int depth = 0; !part.isEmpty(); ++depth)
				{
					if (depth >= parts.size())
						return false;
					part = parts[part].toObject()["parent"].toString();
				}
			}
			return true;
		}

		inline bool Decode(const QJsonObject& document, PoseCatalog& output)
		{
			if (document.size() != 2 || document["version"].toDouble(-1) != 1 || !document["poses"].isArray())
				return false;
			const QJsonArray entries = document["poses"].toArray();
			if (entries.isEmpty() || entries.size() > 64)
				return false;
			QSet<QString> ids, names;
			int parts = 0;
			for (const QJsonValue& value : entries)
			{
				const QJsonObject entry = value.toObject();
				const QString id = entry["id"].toString(), name = entry["name"].toString();
				const QJsonObject recipe = entry["pose"].toObject();
				if (entry.size() != 3 || QUuid(id).isNull() || QUuid(id).toString(QUuid::WithoutBraces) != id ||
					ids.contains(id) || !Name(name, 128) || names.contains(name.toCaseFolded()) || !Recipe(recipe))
					return false;
				ids.insert(id);
				names.insert(name.toCaseFolded());
				parts += recipe["parts"].toObject().size();
				if (parts > 4096)
					return false;
			}
			output = entries;
			return true;
		}

		inline QJsonObject Encode(const PoseCatalog& poses)
		{
			return QJsonObject{{"version", 1}, {"poses", poses}};
		}
	}
}
