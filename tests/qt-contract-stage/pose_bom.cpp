#include "Animation/PoseFile.hpp"
#include <QCoreApplication>
#include <QCryptographicHash>
#include <QTemporaryDir>
#include <cassert>
#include <cstdio>

int main(int argc, char** argv)
{
	QCoreApplication app(argc, argv);
	using namespace CppProject;
	QTemporaryDir dir;
	assert(dir.isValid());
	const QString name = QString::fromUtf8("pose \xc3\xa9");
	const QJsonObject pose{{"version", 1}, {"model", "rig"},
		{"parts", QJsonObject{{"head", QJsonObject{{"parent", ""}, {"rotation", QJsonArray{17, -23.5, 4}}}}}}};
	assert(PoseLibraryJson::Recipe(pose));
	const QString original = dir.filePath("plain.mipose"), repeat = dir.filePath("repeat.mipose");
	QString written, error;
	assert(PoseFile::Write(original, name, pose, written, error) && error.isEmpty());
	assert(PoseFile::Write(repeat, name, pose, written, error) && error.isEmpty());
	auto readBytes = [](const QString& path) {
		QFile file(path);
		assert(file.open(QIODevice::ReadOnly));
		return file.readAll();
	};
	const QByteArray bytes = readBytes(original);
	const QByteArray bom("\xef\xbb\xbf", 3);
	assert(!bytes.startsWith(bom) && bytes == readBytes(repeat));
	assert(QString::fromUtf8(bom + bytes).toUtf8() == bytes);
	auto verify = [&](const QString& filename, const QByteArray& data, bool accepted) {
		const QString path = dir.filePath(filename);
		QFile file(path);
		assert(file.open(QIODevice::WriteOnly) && file.write(data) == data.size());
		file.close();
		QString foundName = "untouched", failure;
		QJsonObject foundPose{{"sentinel", 1}};
		assert(PoseFile::Read(path, foundName, foundPose, failure) == accepted);
		if (accepted)
			assert(failure.isEmpty() && foundName == name && foundPose == pose);
		else
			assert((!failure.isEmpty() && foundName == "untouched" && foundPose == QJsonObject{{"sentinel", 1}}));
		assert(readBytes(path) == data);
	};
	verify("plain-copy.mipose", bytes, true);
	verify("bom.mipose", bom + bytes, false);
	QByteArray full = bom + bytes;
	full.append(QByteArray(PoseFile::MaxBytes - full.size(), ' '));
	verify("bom-max.mipose", full, false);
	verify("bom-over.mipose", full + ' ', false);
	verify("double.mipose", bom + bom + bytes, false);
	verify("bom-only.mipose", bom, false);
	QByteArray bad = bytes;
	const int offset = bad.indexOf("\xc3\xa9");
	assert(offset >= 0);
	bad[offset] = char(0xff);
	verify("bad-utf8.mipose", bom + bad, false);
	verify("bad-json.mipose", bom + QByteArray("{"), false);
	assert(readBytes(original) == bytes && readBytes(repeat) == bytes);
	std::printf("pose BOM baseline rejects optional UTF-8 prefix; canonical SHA256 %s\n",
		QCryptographicHash::hash(bytes, QCryptographicHash::Sha256).toHex().constData());
}
