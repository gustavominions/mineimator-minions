#pragma once

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QString>
#include <QSet>

namespace CppProject::Mcp
{
	inline bool ValidateProductionManifest(const QJsonObject& manifest, QString& error)
	{
		if (manifest["version"].toInt(0) != 1)
		{
			error = "production manifest requires version: 1";
			return false;
		}
		if (manifest["title"].toString().trimmed().isEmpty())
		{
			error = "production manifest requires non-empty title";
			return false;
		}
		if (!manifest["shots"].isArray())
		{
			error = "production manifest requires shots array";
			return false;
		}
		QSet<QString> shotIds;
		for (const auto& sv : manifest["shots"].toArray())
		{
			if (!sv.isObject()) { error = "each shot must be an object"; return false; }
			const QJsonObject s = sv.toObject();
			const QString id = s["id"].toString();
			if (id != id.trimmed())
			{
				error = "shot id must not have surrounding whitespace";
				return false;
			}
			if (id.isEmpty() || shotIds.contains(id))
			{
				error = "each shot requires a unique non-empty id";
				return false;
			}
			shotIds.insert(id);
			const double sf = s["frame_start"].toDouble(-1.0);
			const double ef = s["frame_end"].toDouble(-1.0);
			if (sf < 0.0 || ef <= sf)
			{
				error = "shot " + id + " requires 0 <= frame_start < frame_end";
				return false;
			}
		}
		error.clear();
		return true;
	}
}
