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
	assert(walk->lengthFrames == 15 && run->lengthFrames == 16);
	const auto* w0 = keyAt(*walk, 0, "left_leg");
	const auto* w15 = keyAt(*walk, 15, "left_leg");
	const auto* r0 = keyAt(*run, 0, "left_leg");
	const auto* r16 = keyAt(*run, 16, "left_leg");
	assert(w0 && w15 && r0 && r16);
	assert(w0->values["POS_Y"].toDouble() == 3 && w15->values["POS_Y"].toDouble() == 0);
	assert(r0->values["ROT_X"].toDouble() == 75 && r16->values["ROT_X"].toDouble() == 90);
	assert(w0->values != w15->values && r0->values != r16->values);
	std::puts("native reference walk and run terminal poses differ from first frame; repeat seam reproduced");
}
