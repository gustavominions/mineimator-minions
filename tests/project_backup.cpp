#include "../CppProject/Library/ProjectBackup.hpp"

#include <QDir>
#include <QSaveFile>

#include <cstdlib>
#include <iostream>

using namespace CppProject;

static void check(bool ok, const char* message)
{
	if (!ok)
	{
		std::cerr << message << '\n';
		std::exit(1);
	}
}

static bool writeFile(const QString& path, const QByteArray& data)
{
	QSaveFile file(path);
	return file.open(QIODevice::WriteOnly) && file.write(data) == data.size() && file.commit();
}

static QByteArray readFile(const QString& path)
{
	QFile file(path);
	check(file.open(QIODevice::ReadOnly), "cannot read backup");
	return file.readAll();
}

static void modified(const QString& path, qint64 milliseconds)
{
	QFile file(path);
	check(file.open(QIODevice::ReadWrite), "open backup for timestamp");
	check(file.setFileTime(QDateTime::fromMSecsSinceEpoch(milliseconds), QFileDevice::FileModificationTime),
		"set backup timestamp");
}

int main()
{
	QTemporaryDir root;
	check(root.isValid(), "temporary directory");
	QString base = root.filePath("scene");
	check(ProjectBackupBase(base + ".miproject") == base, "normal project backup name");
	check(ProjectBackupBase(root.filePath("scene.variant.miproject")) == root.filePath("scene.variant"), "variant backup name");
	check(ProjectBackupBase(root.filePath("another.MIPROJECT")) == root.filePath("another"), "case insensitive project suffix");
	check(ProjectBackupBase("").isEmpty() && ProjectBackupBase(root.filePath("scene.backup")).isEmpty(), "no invalid backup base");
	check(LatestProjectBackup("").isEmpty(), "empty backup base");

	auto save = [](const QString& file) { return writeFile(file, "new"); };
	auto old = [&](const QString& suffix, const char* contents) {
		check(writeFile(base + suffix, contents), "set old backup");
	};
	auto restoreOld = [&]() {
		old(".backup1", "a");
		old(".backup2", "b");
		old(".backup3", "c");
	};
	auto checkOld = [&]() {
		check(readFile(base + ".backup1") == "a", "old first backup intact");
		check(readFile(base + ".backup2") == "b", "old second backup intact");
		check(readFile(base + ".backup3") == "c", "old last backup intact");
	};
	restoreOld();
	auto failSave = [](const QString& file) {
		check(writeFile(file, "partial"), "write staged partial backup");
		return false;
	};
	check(!SaveProjectBackup(base, 3, failSave).saved, "failed save");
	checkOld();

	for (int failAt = 1; failAt <= 6; ++failAt)
	{
		int calls = 0;
		auto failingRename = [&](const QString& from, const QString& to) {
			if (++calls == failAt)
				return false;
			return QFile::rename(from, to);
		};
		auto result = SaveProjectBackup(base, 3, save, failingRename);
		check(!result.saved && result.recoveryPath.isEmpty(), "rollback failure injection");
		checkOld();
	}

	check(SaveProjectBackup(base, 3, save).saved, "rotate backup");
	check(readFile(base + ".backup1") == "new", "new first backup");
	check(readFile(base + ".backup2") == "a", "rotated first backup");
	check(readFile(base + ".backup3") == "b", "rotated second backup");

	old(".backup", "prev");
	check(!SaveProjectBackup(base, 1, failSave).saved, "failed single backup");
	check(readFile(base + ".backup") == "prev", "single backup intact");
	check(SaveProjectBackup(base, 1, save).saved, "single backup success");
	check(readFile(base + ".backup") == "new", "single backup content");

	QString gaps = root.filePath("gaps");
	check(writeFile(gaps + ".backup2", "older"), "create sparse backups");
	check(SaveProjectBackup(gaps, 3, save).saved, "sparse rotate");
	check(readFile(gaps + ".backup1") == "new", "sparse new backup");
	check(!QFileInfo::exists(gaps + ".backup2"), "sparse gap remains");
	check(readFile(gaps + ".backup3") == "older", "sparse old backup moved");

	QString blocked = root.filePath("blocked");
	check(writeFile(blocked + ".backup1", "keep"), "setup blocked");
	check(QDir().mkdir(blocked + ".backup2"), "non-file destination");
	check(!SaveProjectBackup(blocked, 2, save).saved, "blocked path rejected");
	check(readFile(blocked + ".backup1") == "keep", "blocked path old backup intact");

	restoreOld();
	int calls = 0;
	auto failUndo = [&](const QString& from, const QString& to) {
		if (++calls == 4 || calls == 5)
			return false;
		return QFile::rename(from, to);
	};
	auto result = SaveProjectBackup(base, 3, save, failUndo);
	check(!result.saved && !result.recoveryPath.isEmpty(), "failed rollback retains recovery directory");
	check(QFileInfo(result.recoveryPath).isDir(), "recovery directory exists");
	check(readFile(QDir(result.recoveryPath).filePath("old-scene.backup1")) == "a", "recovery copy preserved");
	check(readFile(base + ".backup2") == "b" && readFile(base + ".backup3") == "c", "other copies restored");

	QString latest = root.filePath("latest");
	check(LatestProjectBackup(latest).isEmpty(), "no backup");
	check(writeFile(latest + ".backup", "single"), "create single");
	check(LatestProjectBackup(latest) == latest + ".backup", "single backup fallback");
	check(writeFile(latest + ".backup1", "numbered"), "create numbered");
	modified(latest + ".backup", 1700000100000);
	modified(latest + ".backup1", 1700000000000);
	check(LatestProjectBackup(latest) == latest + ".backup", "newer single backup");
	modified(latest + ".backup1", 1700000200000);
	check(LatestProjectBackup(latest) == latest + ".backup1", "newer numbered backup");
	modified(latest + ".backup", 1700000200000);
	check(LatestProjectBackup(latest) == latest + ".backup1", "same timestamp prefers numbered");
	check(QFile::remove(latest + ".backup"), "remove test single backup");
	check(LatestProjectBackup(latest) == latest + ".backup1", "numbered backup fallback");


	QString sparseRecovery = root.filePath("sparse-recovery");
	check(writeFile(sparseRecovery + ".backup3", "third"), "create sparse recovery backup");
	check(LatestProjectBackup(sparseRecovery) == sparseRecovery + ".backup3", "recover surviving third backup");
	check(writeFile(sparseRecovery + ".backup2", "second"), "create surviving second backup");
	check(LatestProjectBackup(sparseRecovery) == sparseRecovery + ".backup2", "earliest surviving numbered backup");
	check(writeFile(sparseRecovery + ".backup", "single"), "create sparse single fallback");
	modified(sparseRecovery + ".backup", 1700000100000);
	modified(sparseRecovery + ".backup2", 1700000000000);
	check(LatestProjectBackup(sparseRecovery) == sparseRecovery + ".backup", "newer single over sparse numbered");
	modified(sparseRecovery + ".backup2", 1700000100000);
	check(LatestProjectBackup(sparseRecovery) == sparseRecovery + ".backup2", "equal timestamp prefers numbered");
	check(QFile::remove(sparseRecovery + ".backup") && QFile::remove(sparseRecovery + ".backup2") &&
		QFile::remove(sparseRecovery + ".backup3"), "remove sparse recovery backups");
	check(writeFile(sparseRecovery + ".backup20", "last"), "create final numbered slot");
	check(LatestProjectBackup(sparseRecovery) == sparseRecovery + ".backup20", "recover final valid slot");
	std::cout << "native backup recovery selects surviving numbered slots\n";
	std::cout << "project backup rotation checks passed\n";
}
