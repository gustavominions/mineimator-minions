#include "Animation/AnimationClipFile.hpp"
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
	const QString name = QString::fromUtf8("walk \xc3\xa9");
	LayerPose first{}, second{};
	second[0] = 17;
	second[1] = -23.5;
	const auto clip = std::make_shared<const AnimationClip>(AnimationClip{30, {{0, first}, {8, second}}});
	const NamedAnimationClip source{name, clip};
	assert(ValidateAnimationClip(*clip));
	const QString original = dir.filePath("plain.miclip"), repeat = dir.filePath("repeat.miclip");
	QString written, error;
	assert(AnimationClipFile::Write(original, source, written, error) && error.isEmpty());
	assert(AnimationClipFile::Write(repeat, source, written, error) && error.isEmpty());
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
		NamedAnimationClip found{"untouched", clip};
		QString failure;
		assert(AnimationClipFile::Read(path, found, failure) == accepted);
		if (accepted)
		{
			assert(failure.isEmpty() && found.name == name && found.clip &&
				found.clip->tempo == clip->tempo && found.clip->keys.size() == clip->keys.size());
			for (size_t i = 0; i < clip->keys.size(); ++i)
				assert(found.clip->keys[i].frame == clip->keys[i].frame && found.clip->keys[i].pose == clip->keys[i].pose);
		}
		else
			assert(!failure.isEmpty() && found.name == "untouched" && found.clip == clip);
		assert(readBytes(path) == data);
	};
	verify("plain-copy.miclip", bytes, true);
	verify("bom.miclip", bom + bytes, false);
	QByteArray full = bom + bytes;
	full.append(QByteArray(AnimationClipFile::MaxBytes - full.size(), ' '));
	verify("bom-max.miclip", full, false);
	verify("bom-over.miclip", full + ' ', false);
	verify("double.miclip", bom + bom + bytes, false);
	verify("bom-only.miclip", bom, false);
	QByteArray bad = bytes;
	const int offset = bad.indexOf("\xc3\xa9");
	assert(offset >= 0);
	bad[offset] = char(0xff);
	verify("bad-utf8.miclip", bom + bad, false);
	verify("bad-json.miclip", bom + QByteArray("{"), false);
	assert(readBytes(original) == bytes && readBytes(repeat) == bytes);
	std::printf("animation clip BOM baseline rejects optional UTF-8 prefix; canonical SHA256 %s\n",
		QCryptographicHash::hash(bytes, QCryptographicHash::Sha256).toHex().constData());
}
