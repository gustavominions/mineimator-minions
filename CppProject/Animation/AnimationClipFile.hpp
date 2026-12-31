#pragma once

#include "AnimationLayerDocument.hpp"
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QTemporaryFile>

namespace CppProject::AnimationClipFile
{
	inline constexpr int MaxBytes = 131072;

	inline bool ValidPath(const QFileInfo& info)
	{
		return info.isAbsolute() && !info.fileName().isEmpty() &&
			info.suffix().compare("miclip", Qt::CaseInsensitive) == 0;
	}

	inline bool Read(const QString& path, NamedAnimationClip& clip, QString& error)
	{
		const QFileInfo info(path);
		if (!ValidPath(info) || !info.isFile() || info.isSymLink())
		{
			error = "Expected an existing absolute .miclip file.";
			return false;
		}
		QFile file(info.absoluteFilePath());
		if (!file.open(QIODevice::ReadOnly))
		{
			error = "Could not open animation clip.";
			return false;
		}
		auto bytes = file.read(MaxBytes + 1);
		const bool validLength = !bytes.isEmpty() && bytes.size() <= MaxBytes;
		if (bytes.startsWith("\xef\xbb\xbf"))
			bytes.remove(0, 3);
		if (file.error() != QFileDevice::NoError || !validLength || bytes.isEmpty() ||
			QString::fromUtf8(bytes).toUtf8() != bytes)
		{
			error = "Animation clip must be UTF-8 and at most 128 KiB.";
			return false;
		}
		QJsonParseError parse{};
		const auto doc = QJsonDocument::fromJson(bytes, &parse);
		const auto root = doc.object();
		auto content = root["clip"].toObject();
		QString id;
		NamedAnimationClip decoded;
		if (parse.error != QJsonParseError::NoError || !doc.isObject() ||
			!AnimationLayerJson::Fields(root, {"format", "version", "clip"}) ||
			root["format"].toString() != "mineimator-layer-clip" || root["version"].toDouble(-1) != 1 ||
			!root["clip"].isObject() || !AnimationLayerJson::Fields(content, {"name", "tempo", "keys"}))
		{
			error = "Invalid version 1 animation clip file.";
			return false;
		}
		content["id"] = "asset";
		if (!AnimationLayerJson::DecodeClip(content, id, decoded))
		{
			error = "Invalid animation clip poses, source tempo or duration.";
			return false;
		}
		clip = std::move(decoded);
		error.clear();
		return true;
	}

	inline bool Write(const QString& path, const NamedAnimationClip& clip, QString& written, QString& error)
	{
		if (!clip.clip || !ValidateAnimationClip(*clip.clip))
		{
			error = "Invalid animation clip.";
			return false;
		}
		AnimationLayerDocument document;
		document.clips.insert("asset", clip);
		auto content = AnimationLayerJson::Encode(document)["clips"].toArray().first().toObject();
		content.remove("id");
		const auto bytes = QJsonDocument(QJsonObject{{"format", "mineimator-layer-clip"},
			{"version", 1}, {"clip", content}}).toJson(QJsonDocument::Compact);
		if (bytes.size() > MaxBytes)
		{
			error = "Animation clip file is too large.";
			return false;
		}
		const QFileInfo info(path);
		const QString parent = info.absoluteDir().canonicalPath();
		if (!ValidPath(info) || parent.isEmpty() || info.exists() || info.isSymLink())
		{
			error = "Expected a new absolute .miclip file in an existing directory.";
			return false;
		}
		const QString target = QDir(parent).filePath(info.fileName());
		QTemporaryFile temporary(QDir(parent).filePath(".miclip-XXXXXX"));
		if (!temporary.open() || temporary.write(bytes) != bytes.size() || !temporary.flush())
		{
			error = "Could not write animation clip.";
			return false;
		}
		temporary.close();
		const QFileInfo finalInfo(target);
		if (finalInfo.exists() || finalInfo.isSymLink() || !temporary.rename(target))
		{
			error = "Could not publish animation clip; existing files are not replaced.";
			return false;
		}
		temporary.setAutoRemove(false);
		written = target;
		error.clear();
		return true;
	}
}
