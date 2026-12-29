#include "Generated/Scripts.hpp"
#include "Compress.hpp"

#include <QDesktopServices>
#include <QSaveFile>
#include <QTemporaryDir>
#include <QTextStream>
#include <QUrl>

#define ZIP_STATIC
#include <zip.h>
#include <memory>

namespace CppProject
{
	RealType lib_open_url(StringType url)
	{
		if (!url.StartsWith("http"))
			url = "file:///" + url;
		
		return QDesktopServices::openUrl((QString)url);
	}

	RealType lib_execute(StringType file, StringType param, RealType wait)
	{
		return 0.0;
	}

	static QString ZipEntryPath(const QDir& root, QString name)
	{
		name.replace('\\', '/');
		if (name.isEmpty() || QDir::isAbsolutePath(name) || name.contains(':'))
			return QString();

		if (name.endsWith('/'))
			name.chop(1);

		QString path = root.absolutePath();
		for (const QString& part : name.split('/'))
		{
			if (part.isEmpty() || part == "." || part == ".." || part.endsWith('.') || part.endsWith(' '))
				return QString();

			path = QDir(path).filePath(part);
			if (QFileInfo(path).isSymLink())
				return QString();
		}

		return path;
	}

	RealType lib_unzip(StringType src, StringType dst)
	{
		int err;
		std::string srcStd = src.ToStdString();
		std::unique_ptr<zip_t, decltype(&zip_discard)> za(zip_open(srcStd.c_str(), ZIP_RDONLY, &err), zip_discard);
		if (!za)
		{
			WARNING("Could not open archive " + src);
			return false;
		}

		if (dst.IsEmpty() || !QDir().mkpath(dst.QStr()))
			return false;

		QString rootPath = QFileInfo(dst.QStr()).canonicalFilePath();
		if (rootPath.isEmpty())
			return false;

		QDir root(rootPath);
		zip_int64_t numEntries = zip_get_num_entries(za.get(), 0);
		if (numEntries < 0)
			return false;

		for (zip_int64_t i = 0; i < numEntries; i++)
		{
			struct zip_stat sb;
			if (zip_stat_index(za.get(), i, 0, &sb) ||
				!(sb.valid & ZIP_STAT_NAME) || !(sb.valid & ZIP_STAT_SIZE) ||
				ZipEntryPath(root, QString::fromUtf8(sb.name)).isEmpty())
			{
				WARNING("Invalid archive entry " + NumStr(i));
				return false;
			}
		}

		IntType files = 0;
		for (zip_int64_t i = 0; i < numEntries; i++)
		{
			struct zip_stat sb;
			if (zip_stat_index(za.get(), i, 0, &sb))
				return false;

			QString name = QString::fromUtf8(sb.name);
			QString fileName = ZipEntryPath(root, name);
			if (fileName.isEmpty())
				return false;

			if (name.endsWith('/') || name.endsWith('\\'))
			{
				if (!QDir().mkpath(fileName))
					return false;
				continue;
			}

			if (!QDir().mkpath(QFileInfo(fileName).path()))
				return false;

			QSaveFile file(fileName);
			if (!file.open(QIODevice::WriteOnly))
			{
				WARNING("Could not extract " + fileName + ": " + file.errorString());
				return false;
			}

			zip_file_t* zf = zip_fopen_index(za.get(), i, 0);
			if (!zf)
				return false;

			char buf[65536];
			zip_uint64_t remaining = sb.size;
			bool ok = true;
			while (true)
			{
				zip_int64_t n = zip_fread(zf, buf, sizeof(buf));
				if (n < 0 || zip_uint64_t(n) > remaining)
				{
					ok = false;
					break;
				}

				if (!n)
					break;

				if (file.write(buf, n) != n)
				{
					ok = false;
					break;
				}

				remaining -= n;
			}

			if (zip_fclose(zf))
				ok = false;

			if (!ok || remaining || !file.commit())
			{
				WARNING("Could not extract " + fileName);
				return false;
			}

			files++;
		}

		DEBUG("Extracted " + NumStr(files) + " files");
		return true;
	}

	RealType lib_gzunzip(StringType src, StringType dst)
	{
		return Gzip::Decompress(src, dst);
	}

	static bool TransferFile(const QString& src, const QString& dst)
	{
		QFile input(src);
		if (QFileInfo(dst).isSymLink() || !input.open(QIODevice::ReadOnly))
			return false;

		QSaveFile output(dst);
		if (!output.open(QIODevice::WriteOnly))
			return false;

		char buffer[65536];
		qint64 n;
		while ((n = input.read(buffer, sizeof(buffer))) > 0)
			if (output.write(buffer, n) != n)
				return false;

		return n == 0 && output.commit();
	}

	static bool SamePath(const QFileInfo& src, const QFileInfo& dst)
	{
		const QString source = src.canonicalFilePath();
		const QString target = dst.canonicalFilePath();
	#if OS_WINDOWS
		return !source.isEmpty() && source.compare(target, Qt::CaseInsensitive) == 0;
	#else
		return !source.isEmpty() && source == target;
	#endif
	}

	RealType lib_file_rename(StringType src, StringType dst)
	{
		QFileInfo source(src.QStr()), target(dst.QStr());
		if (!source.exists() || target.isSymLink() || SamePath(source, target))
			return false;

		if (source.isDir())
		{
			if (!target.exists())
				return QDir().rename(source.absoluteFilePath(), target.absoluteFilePath());

			QString srcPath = source.canonicalFilePath();
			QString dstPath = target.canonicalFilePath();
		#if OS_WINDOWS
			srcPath = srcPath.toLower();
			dstPath = dstPath.toLower();
		#endif
			if (!target.isDir() || srcPath.startsWith(dstPath + "/") || dstPath.startsWith(srcPath + "/"))
				return false;

			QTemporaryDir backup(target.absolutePath() + "/.rename-XXXXXX");
			QString oldPath = backup.filePath("original");
			if (!backup.isValid() || !QDir().rename(target.absoluteFilePath(), oldPath))
				return false;

			if (QDir().rename(source.absoluteFilePath(), target.absoluteFilePath()))
				return true;

			if (!QDir().rename(oldPath, target.absoluteFilePath()))
			{
				backup.setAutoRemove(false);
				WARNING("Could not restore " + target.absoluteFilePath() + " from " + oldPath);
			}

			return false;
		}

		QFile srcFile(src.QStr());
		if (!target.exists())
			return srcFile.rename(dst.QStr());

		if (target.isDir() || !TransferFile(src.QStr(), dst.QStr()))
			return false;

		if (!srcFile.remove())
		{
			WARNING("Could not remove file " + src.QStr() + ": " + srcFile.errorString());
			return false;
		}

		return true;
	}

	RealType lib_file_copy(StringType src, StringType dst)
	{
		QFileInfo source(src.QStr()), target(dst.QStr());
		if (SamePath(source, target) || !source.isFile())
			return false;

		BoolType ok = TransferFile(src.QStr(), dst.QStr());
		if (!ok)
			WARNING("Could not copy file " + src.QStr() + " to " + dst.QStr());

		return ok;
	}

	RealType lib_file_delete(StringType fn)
	{
		QFile file(fn);
		if (!file.exists())
			return false;

		AddPerms(file);
		BoolType ok = file.remove();
		if (!ok)
			WARNING("Could not delete file " + fn.QStr() + ": " + file.errorString());
		
		return ok;
	}

	RealType lib_file_exists(StringType file)
	{
		return QFile::exists(file);
	}

	RealType lib_directory_create(StringType dir)
	{
		BoolType ok = QDir().mkpath(dir);
		if (!ok)
			WARNING("Could not create directory " + dir);
		
		return ok;
	}

	RealType lib_directory_delete(StringType dir)
	{
		if (dir.IsEmpty())
			return false;

		QDir target(dir.QStr());
		QString canonical = target.canonicalPath();
		if (target.isRoot() || QFileInfo(target.absolutePath()).isSymLink() ||
			(!canonical.isEmpty() && (QDir(canonical).isRoot() || canonical == QDir::current().canonicalPath())))
			return false;

		BoolType ok = target.removeRecursively();
		if (!ok)
			WARNING("Could not delete directory " + dir);
		
		return ok;
	}

	RealType lib_directory_exists(StringType dir)
	{
		return QDir(dir).exists();
	}

	RealType lib_json_file_convert_unicode(StringType src, StringType dst)
	{
		return lib_file_copy(src, dst);
	}
}
