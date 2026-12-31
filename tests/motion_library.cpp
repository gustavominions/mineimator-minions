#include "Animation/MotionLibrary.hpp"
#include <QDir>
#include <QFile>
#include <QJsonDocument>
#include <cassert>
#include <cstdio>

using namespace CppProject::Animation;

static const MotionKey* keyAt(const MotionPreset& preset, double frame, const QString& part)
{
	const MotionKey* found = nullptr;
	for (const auto& key : preset.keys)
		if (key.frame == frame && QString::fromLatin1(key.part) == part)
		{
			assert(!found);
			found = &key;
		}
	return found;
}

static void checkAsset(const MotionPreset& preset, const QString& folder, const QString& file, double length)
{
	QFile f(QDir(folder).filePath(file));
	assert(f.open(QIODevice::ReadOnly));
	const auto asset = QJsonDocument::fromJson(f.readAll()).object();
	assert(asset["length"].toDouble() == length && asset["tempo"].toDouble() == preset.tempo);
	const auto frames = asset["keyframes"].toArray();
	assert(!frames.isEmpty());
	for (const auto& v : frames)
	{
		const auto k = v.toObject();
		const auto* ref = keyAt(preset, k["position"].toDouble(), k["part_name"].toString());
		assert(ref);
		const auto expected = k["values"].toObject();
		for (const char* channel : {"POS_Y", "POS_Z", "ROT_X"})
			assert(ref->values[QString::fromLatin1(channel)].toDouble() == expected[QString::fromLatin1(channel)].toDouble());
	}
}

int main(int argc, char** argv)
{
	assert(argc == 2);
	const auto* walk = FindMotionPreset("walk");
	const auto* run = FindMotionPreset("run");
	assert(walk && run);
	checkAsset(*walk, QString::fromLocal8Bit(argv[1]), "Walk.miframes", 15);
	checkAsset(*run, QString::fromLocal8Bit(argv[1]), "Run.miframes", 16);
	assert(walk->defaultStridePerCycle == 16 && run->defaultStridePerCycle == 32);
	for (const auto* preset : {walk, run, FindMotionPreset("idle")})
	{
		assert(preset);
		for (const auto& key : preset->keys)
		{
			assert(key.frame >= 0 && key.frame <= preset->lengthFrames);
			if (key.frame != 0) continue;
			const auto* last = keyAt(*preset, preset->lengthFrames, QString::fromLatin1(key.part));
			assert(last && last->values == key.values);
		}
	}
	assert(walk->lengthFrames == 20 && run->lengthFrames == 20);
	assert(FindMotionPreset("idle")->lengthFrames == 48);
	assert(FindMotionPreset("turn")->lengthFrames == 20);
	assert(FindMotionPreset("reach")->lengthFrames == 24);
	assert(FindMotionPreset("jump")->lengthFrames == 24);
	std::puts("native walk and run reference keys preserved and exact first pose closes each cycle");
}
