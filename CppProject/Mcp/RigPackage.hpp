#pragma once

#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSaveFile>
#include <QSet>

namespace CppProject::RigPackage
{
	inline constexpr const char* Manifest = "rig-package.json";

	inline bool FlatName(const QString& name)
	{
		if (name.isEmpty() || name != QFileInfo(name).fileName() || name == "." || name == ".." ||
			name.endsWith('.') || name.endsWith(' '))
			return false;
		for (const QChar& c : name)
			if (c.unicode() < 32 || QStringLiteral("<>:\"/\\|?*").contains(c))
				return false;
		const QString stem = name.section('.', 0, 0).trimmed().toUpper();
		if (stem == "CON" || stem == "PRN" || stem == "AUX" || stem == "NUL" ||
			stem == "CONIN$" || stem == "CONOUT$")
			return false;
		if (stem.size() == 4 && (stem.startsWith("COM") || stem.startsWith("LPT")) &&
			QStringLiteral("123456789\u00b9\u00b2\u00b3").contains(stem[3]))
			return false;
		return true;
	}

	inline bool ImageName(const QString& name)
	{
		const QString suffix = QFileInfo(name).suffix().toLower();
		return FlatName(name) && (suffix == "png" || suffix == "jpg" || suffix == "jpeg");
	}

	inline bool ModelImages(const QJsonValue& value, QSet<QString>& images, int depth = 0)
	{
		if (depth > 64)
			return false;
		if (value.isObject())
		{
			const QJsonObject object = value.toObject();
			for (auto it = object.constBegin(); it != object.constEnd(); ++it)
			{
				if (it.key() == "texture" || it.key() == "texture_material" || it.key() == "texture_normal")
				{
					if (!it.value().isString())
						return false;
					const QString name = it.value().toString();
					if (!name.isEmpty())
					{
						if (!ImageName(name) || (!images.contains(name) && images.size() >= 64))
							return false;
						images.insert(name);
					}
				}
				else if (!ModelImages(it.value(), images, depth + 1))
					return false;
			}
		}
		else if (value.isArray())
			for (const QJsonValue& item : value.toArray())
				if (!ModelImages(item, images, depth + 1))
					return false;
		return true;
	}

	inline bool Read(const QString& path, qint64 limit, QByteArray& bytes)
	{
		const QFileInfo info(path);
		if (!info.isFile() || info.isSymLink() || info.size() <= 0 || info.size() > limit)
			return false;
		QFile file(path);
		if (!file.open(QIODevice::ReadOnly))
			return false;
		bytes = file.read(limit + 1);
		return file.error() == QFile::NoError && file.atEnd() && bytes.size() == info.size();
	}

	inline QJsonObject FileInfo(const QByteArray& bytes)
	{
		return QJsonObject{{"size", bytes.size()}, {"sha256", QString::fromLatin1(QCryptographicHash::hash(bytes, QCryptographicHash::Sha256).toHex())}};
	}

	inline QString Describe(const QString& path, const QByteArray& native, QJsonObject& manifest)
	{
		const QFileInfo asset(path);
		const QDir dir(asset.absolutePath());
		const QString assetName = asset.fileName();
		const QJsonDocument document = QJsonDocument::fromJson(native);
		const QJsonObject data = document.object();
		if (!document.isObject() || data["rig_package"].toInt(-1) != 1 ||
			!data["resources"].isArray() || data["resources"].toArray().size() > 64 ||
			!data["timelines"].isArray() || data["timelines"].toArray().isEmpty() ||
			data["timelines"].toArray().size() > 256 || !FlatName(assetName))
			return "Invalid native rig package.";
		QJsonObject files{{assetName, FileInfo(native)}};
		QSet<QString> names{assetName.toCaseFolded(), QString(Manifest).toCaseFolded()};
		QSet<QString> ids;
		QJsonArray resources;
		qint64 total = 0;
		const auto read = [&](const QString& name, QByteArray* contents) -> bool {
			if (!FlatName(name))
				return false;
			if (files.contains(name))
			{
				if (name == assetName)
					return false;
				return !contents || (Read(dir.filePath(name), 16 * 1024 * 1024, *contents) &&
					FileInfo(*contents) == files[name].toObject());
			}
			const QString folded = name.toCaseFolded();
			if (names.contains(folded) || files.size() > 128)
				return false;
			QByteArray bytes;
			if (!Read(dir.filePath(name), 16 * 1024 * 1024, bytes) || bytes.size() > 64 * 1024 * 1024 - total)
				return false;
			total += bytes.size();
			names.insert(folded);
			files.insert(name, FileInfo(bytes));
			if (contents)
				*contents = bytes;
			return true;
		};
		for (const QJsonValue& raw : data["resources"].toArray())
		{
			const QJsonObject resource = raw.toObject();
			const QString id = resource["id"].toString(), type = resource["type"].toString(), name = resource["filename"].toString();
			if (id.isEmpty() || ids.contains(id))
				return "Invalid resource ID in rig package.";
			ids.insert(id);
			QJsonArray dependencies;
			if (type == "model")
			{
				QByteArray model;
				if (QFileInfo(name).suffix().compare("mimodel", Qt::CaseInsensitive) != 0 || !read(name, &model))
					return "Missing or unsupported rig model: " + name;
				const QJsonDocument modelDocument = QJsonDocument::fromJson(model);
				QSet<QString> images;
				if (!modelDocument.isObject() || !ModelImages(modelDocument.object(), images) || images.isEmpty())
					return "Invalid rig model texture declarations: " + name;
				QStringList sorted = images.values();
				sorted.sort();
				for (const QString& image : sorted)
				{
					if (!read(image, nullptr))
						return "Missing or conflicting rig model texture: " + image;
					dependencies.append(image);
				}
			}
			else if (type != "texture" && type != "skin" && type != "downloaded_skin")
				return "Unsupported rig package resource: " + type;
			else if (!ImageName(name) || !read(name, nullptr))
				return "Missing or unsupported rig image: " + name;

			resources.append(QJsonObject{{"id", id}, {"type", type}, {"file", name}, {"dependencies", dependencies}});
		}
		manifest = QJsonObject{{"version", 1}, {"asset", assetName}, {"files", files}, {"resources", resources}};
		return QString();
	}

	inline QString Write(const QString& path)
	{
		QByteArray native;
		if (!Read(path, 32 * 1024 * 1024 - 32, native))
			return "Could not read native rig.";
		const int start = native.indexOf('{');
		if (start < 0 || !native.left(start).trimmed().isEmpty())
			return "Invalid native rig.";
		native.insert(start + 1, "\"rig_package\":1,");
		QJsonObject manifest;
		const QString error = Describe(path, native, manifest);
		if (!error.isEmpty())
			return error;
		const QString manifestPath = QFileInfo(path).absoluteDir().filePath(Manifest);
		if (QFileInfo::exists(manifestPath) || QFileInfo(manifestPath).isSymLink())
			return "Rig package manifest filename conflicts.";
		QSaveFile asset(path);
		if (!asset.open(QIODevice::WriteOnly) || asset.write(native) != native.size() || !asset.commit())
			return "Could not mark native rig package.";
		QFile file(manifestPath);
		const QByteArray bytes = QJsonDocument(manifest).toJson(QJsonDocument::Indented);
		if (!file.open(QIODevice::WriteOnly | QIODevice::NewOnly) || file.write(bytes) != bytes.size() || !file.flush())
			return "Could not write rig package manifest.";
		return QString();
	}

	inline QString Validate(const QString& path, const QString& destination)
	{
		const QFileInfo asset(path);
		if (asset.suffix().compare("miobject", Qt::CaseInsensitive) != 0)
			return QString();
		const QString manifestPath = asset.absoluteDir().filePath(Manifest);
		QByteArray manifestBytes, native;
		const bool manifestReadable = Read(manifestPath, 128 * 1024, manifestBytes);
		const QJsonDocument manifest = manifestReadable ? QJsonDocument::fromJson(manifestBytes) : QJsonDocument();
		const bool associated = manifest.isObject() && manifest.object()["asset"].toString() == asset.fileName();

		QFile probe(path);
		bool marked = false;
		if (probe.open(QIODevice::ReadOnly))
		{
			if (probe.size() > 32 * 1024 * 1024)
				marked = probe.read(128).contains("\"rig_package\"");
			else
			{
				native = probe.read(32 * 1024 * 1024 + 1);
				const QJsonDocument document = QJsonDocument::fromJson(native);
				marked = document.isObject() && document.object().contains("rig_package");
			}
		}
		probe.close();
		if (!marked && !associated)
			return QString();
		if (!manifestReadable || !associated)
			return "Rig package manifest is missing or does not name this asset.";
		if (!Read(path, 32 * 1024 * 1024, native))
			return "Rig package files are missing or exceed limits.";
		QJsonObject expected;
		const QString error = Describe(path, native, expected);
		if (!error.isEmpty())
			return error;
		if (manifest.object() != expected)
			return "Rig package manifest does not match its files or resources.";
		if (destination.isEmpty() || !QDir(destination).exists())
			return "Save the destination project before importing a rig package.";
		const QDir dir(destination);
		const QJsonObject files = expected["files"].toObject();
		const QStringList entries = dir.entryList(QDir::AllEntries | QDir::NoDotAndDotDot | QDir::Hidden | QDir::System);
		for (auto it = files.constBegin(); it != files.constEnd(); ++it)
		{
			if (it.key() == asset.fileName())
				continue;
			for (const QString& entry : entries)
			{
				if (entry.compare(it.key(), Qt::CaseInsensitive) != 0)
					continue;
				QByteArray existing;
				if (entry != it.key() || !Read(dir.filePath(entry), 16 * 1024 * 1024, existing) || FileInfo(existing) != it.value().toObject())
					return "Rig package would replace a different project file: " + entry;
			}
		}
		return QString();
	}
}
