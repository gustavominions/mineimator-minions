#pragma once

#include "PoseLibraryDocument.hpp"
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QTemporaryFile>

namespace CppProject::PoseFile
{
	inline constexpr int MaxBytes = 1048576;

	inline bool Valid(const QFileInfo& info)
	{
		return info.isAbsolute() && !info.fileName().isEmpty() &&
			info.suffix().compare("mipose", Qt::CaseInsensitive) == 0;
	}

	inline bool Decode(const QJsonObject& file, QString& name, QJsonObject& pose)
	{
		if (file.size() != 4 || file["format"].toString() != "mineimator-pose" ||
			!file["version"].isDouble() || file["version"].toDouble() != 1 ||
			!file["name"].isString() || !PoseLibraryJson::Name(file["name"].toString(), 128) ||
			!file["pose"].isObject() || !PoseLibraryJson::Recipe(file["pose"].toObject()))
			return false;
		name = file["name"].toString();
		pose = file["pose"].toObject();
		return true;
	}

	inline bool Read(const QString& path, QString& name, QJsonObject& pose, QString& error)
	{
		const QFileInfo info(path);
		if (!Valid(info) || !info.isFile() || info.isSymLink())
		{
			error = "Expected an existing absolute .mipose file.";
			return false;
		}
		QFile file(info.absoluteFilePath());
		if (!file.open(QIODevice::ReadOnly))
		{
			error = "Could not open pose file.";
			return false;
		}
		auto bytes = file.read(MaxBytes + 1);
		const bool validLength = !bytes.isEmpty() && bytes.size() <= MaxBytes;
		if (bytes.startsWith("\xef\xbb\xbf"))
			bytes.remove(0, 3);
		if (file.error() != QFileDevice::NoError || !validLength || bytes.isEmpty() ||
			QString::fromUtf8(bytes).toUtf8() != bytes)
		{
			error = "Pose file must be UTF-8 and at most 1 MiB.";
			return false;
		}
		QJsonParseError parse{};
		const auto doc = QJsonDocument::fromJson(bytes, &parse);
		if (parse.error != QJsonParseError::NoError || !doc.isObject() || !Decode(doc.object(), name, pose))
		{
			error = "Invalid version 1 pose file.";
			return false;
		}
		error.clear();
		return true;
	}

	inline bool Write(const QString& path, const QString& name, const QJsonObject& pose, QString& written, QString& error)
	{
		const auto bytes = QJsonDocument(QJsonObject{{"format", "mineimator-pose"}, {"version", 1},
			{"name", name}, {"pose", pose}}).toJson(QJsonDocument::Compact);
		if (!PoseLibraryJson::Name(name, 128) || !PoseLibraryJson::Recipe(pose) || bytes.size() > MaxBytes)
		{
			error = "Invalid or oversized pose recipe.";
			return false;
		}
		const QFileInfo info(path);
		const QString parent = info.absoluteDir().canonicalPath();
		if (!Valid(info) || parent.isEmpty() || info.exists() || info.isSymLink())
		{
			error = "Expected a new absolute .mipose file in an existing directory.";
			return false;
		}
		const QString target = QDir(parent).filePath(info.fileName());
		QTemporaryFile temporary(QDir(parent).filePath(".mipose-XXXXXX"));
		if (!temporary.open() || temporary.write(bytes) != bytes.size() || !temporary.flush())
		{
			error = "Could not write pose file.";
			return false;
		}
		temporary.close();
		const QFileInfo finalInfo(target);
		if (finalInfo.exists() || finalInfo.isSymLink() || !temporary.rename(target))
		{
			error = "Could not publish pose file; existing files are not replaced.";
			return false;
		}
		temporary.setAutoRemove(false);
		written = target;
		error.clear();
		return true;
	}
}
