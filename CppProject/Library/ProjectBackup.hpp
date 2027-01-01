#pragma once

#include <QDateTime>
#include <QFile>
#include <QFileInfo>
#include <QTemporaryDir>
#include <QVector>

namespace CppProject
{
	inline QString ProjectBackupBase(const QString& projectFile)
	{
		QFileInfo info(projectFile);
		const QString stem = info.completeBaseName();
		if (projectFile.isEmpty() || info.suffix().compare("miproject", Qt::CaseInsensitive) != 0 || stem.isEmpty())
			return {};
		return info.absolutePath() + "/" + stem;
	}

	inline QString LatestProjectBackup(const QString& base)
	{
		if (base.isEmpty())
			return {};
		QFileInfo single(base + ".backup");
		QFileInfo numbered(base + ".backup1");
		for (int i = 2; !numbered.isFile() && i <= 20; ++i)
			numbered.setFile(base + ".backup" + QString::number(i));
		if (!single.isFile())
			return numbered.isFile() ? numbered.filePath() : QString();
		if (!numbered.isFile())
			return single.filePath();
		return single.lastModified() > numbered.lastModified() ? single.filePath() : numbered.filePath();
	}

	struct ProjectBackupResult
	{
		bool saved = false;
		QString recoveryPath;
	};

	struct BackupRename
	{
		bool operator()(const QString& from, const QString& to) const
		{
			return QFile::rename(from, to);
		}
	};

	template<class Save, class Rename = BackupRename>
	ProjectBackupResult SaveProjectBackup(const QString& base, int count, Save save, Rename rename = {})
	{
		if (base.isEmpty() || count < 1 || count > 20)
			return {};

		QTemporaryDir transaction(QFileInfo(base).absolutePath() + "/.backup-XXXXXX");
		if (!transaction.isValid())
			return {};

		struct Entry
		{
			QString original;
			QString staged;
			QString location;
		};
		QVector<Entry> entries;
		for (int i = 0; i < count; ++i)
		{
			QString path = base + ".backup" + (count > 1 ? QString::number(i + 1) : QString());
			QFileInfo info(path);
			if (info.isSymLink() || (info.exists() && !info.isFile()))
				return {};
			entries.append({path, transaction.filePath("old-" + info.fileName()), QString()});
		}
		QString fresh = transaction.filePath("new.backup");
		if (!save(fresh) || !QFileInfo(fresh).isFile())
			return {};

		transaction.setAutoRemove(false);
		auto rollback = [&]() -> ProjectBackupResult {
			bool restored = true;
			for (Entry& entry : entries)
			{
				if (entry.location.isEmpty() || entry.location == entry.staged)
					continue;
				if (rename(entry.location, entry.staged))
					entry.location = entry.staged;
				else
					restored = false;
			}
			for (Entry& entry : entries)
			{
				if (entry.location != entry.staged)
					continue;
				if (!rename(entry.staged, entry.original))
					restored = false;
			}
			if (!restored)
				return {false, transaction.path()};
			transaction.setAutoRemove(true);
			return {};
		};

		for (Entry& entry : entries)
		{
			if (!QFileInfo::exists(entry.original))
				continue;
			if (!rename(entry.original, entry.staged))
				return rollback();
			entry.location = entry.staged;
		}

		for (int i = 0; i + 1 < count; ++i)
		{
			Entry& entry = entries[i];
			if (entry.location.isEmpty())
				continue;
			if (!rename(entry.staged, entries[i + 1].original))
				return rollback();
			entry.location = entries[i + 1].original;
		}
		if (!rename(fresh, entries[0].original))
			return rollback();
		transaction.setAutoRemove(true);
		return {true, QString()};
	}
}
