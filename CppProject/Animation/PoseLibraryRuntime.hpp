#pragma once

#include "Generated/Scripts.hpp"
#include "Animation/PoseLibraryDocument.hpp"
#include <QFile>
#include <QJsonDocument>
#include <QElapsedTimer>
#include <cstdio>

namespace CppProject
{
#ifdef MINEIMATOR_WORLD_LIFECYCLE_TEST
	inline bool DecodePoseLibraryTrial(const QJsonObject& document, PoseCatalog& output, const char* operation)
	{
		QFile control(qEnvironmentVariable("MINEIMATOR_POSE_RECIPE_CONTROL"));
		if (!control.open(QIODevice::ReadOnly))
			return PoseLibraryJson::Decode(document, output);
		const QByteArray mode = control.read(3).trimmed();
		if (mode != "A" && mode != "B")
			return PoseLibraryJson::Decode(document, output);
		struct Restore
		{
			bool old = PoseLibraryJson::linearRecipeTrial;
			~Restore() { PoseLibraryJson::linearRecipeTrial = old; }
		} restore;
		PoseLibraryJson::linearRecipeTrial = mode == "B";
		QElapsedTimer timer;
		timer.start();
		const bool success = PoseLibraryJson::Decode(document, output);
		std::fprintf(stderr, "POSE_RECIPE %s %c valid=%d decode_ns=%lld\n", operation, mode.at(0),
			int(success), static_cast<long long>(timer.nsecsElapsed()));
		return success;
	}
#endif

	inline bool LoadPoseLibrary(const QString& filename, PoseCatalog& output, IntType format = PoseLibraryProjectFormat)
	{
		QFile file(filename);
		if (!file.open(QIODevice::ReadOnly))
			return false;
		const QJsonDocument json = QJsonDocument::fromJson(file.readAll());
		const QJsonObject root = json.object();
		return json.isObject() && root["format"].toDouble(-1) == format &&
#ifdef MINEIMATOR_WORLD_LIFECYCLE_TEST
			DecodePoseLibraryTrial(root["pose_library"].toObject(), output, "load");
#else
			PoseLibraryJson::Decode(root["pose_library"].toObject(), output);
#endif
	}

	inline void SavePoseLibrary(const PoseCatalog& poses)
	{
		if (global::json_add_comma)
			buffer_write_byte(e_json_char_COMMA);
		buffer_write_byte(e_json_char_RETURN);
		buffer_write_byte(e_json_char_NEW_LINE);
		json_save_indent();
		buffer_write_string(StringType("\"pose_library\": "));
		buffer_write_string(StringType(QString::fromUtf8(QJsonDocument(PoseLibraryJson::Encode(poses)).toJson(QJsonDocument::Compact))));
		global::json_add_comma = true;
	}

	inline void CommitPoseLibrary(PoseCatalog poses)
	{
		std::shared_ptr<const PoseCatalog> after;
		if (!poses.isEmpty())
			after = std::make_shared<const PoseCatalog>(std::move(poses));
		auto history = std::make_shared<const PoseLibraryHistory>(PoseLibraryHistory{global::_app->pose_library, after});
		auto* entry = static_cast<obj_history*>(Obj(history_set(ScopeAny(global::_app->id), null_)));
		entry->pose_library_history = history;
		global::_app->pose_library = after;
		global::_app->project_changed = true;
	}
}
