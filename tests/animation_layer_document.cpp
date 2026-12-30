#include "Animation/AnimationLayerDocument.hpp"
#include <QJsonDocument>
#include <cassert>

using namespace CppProject;
using namespace CppProject::AnimationLayerJson;

int main()
{
	const LayerPose first{11, 22, 33, 350, 0, 0, 1, 1, 1};
	const LayerPose last{21, 32, 43, 10, 20, 30, 2, 2, 2};
	const auto clip = std::make_shared<const AnimationClip>(AnimationClip{30, {{0, first}, {10, last}}});
	AnimationLayerDocument source;
	source.clips.insert("walk", {"walk cycle", clip});
	source.clips.insert("unused", {"unscheduled clip", clip});
	source.tracks.insert("cube_a", std::make_shared<const StoredAnimationTrack>(StoredAnimationTrack{
		{"first", "walk", {clip, 4, 1, 0.5, LayerPosition, true}},
		{"second", "walk", {clip, 8, 2, 1, LayerRotation, false}}
	}));
	source.tracks.insert("cube_b", std::make_shared<const StoredAnimationTrack>(StoredAnimationTrack{
		{"first", "walk", {clip, 0, 1, 1, LayerAll, true}}
	}));

	const QSet<QString> targets{"cube_a", "cube_b"};
	const QJsonObject json = Encode(source);
	const QByteArray bytes = QJsonDocument(json).toJson(QJsonDocument::Compact);
	AnimationLayerDocument decoded;
	assert(Decode(QJsonDocument::fromJson(bytes).object(), targets, 60, decoded));
	assert(Encode(decoded) == json);
	assert(QJsonDocument(Encode(decoded)).toJson(QJsonDocument::Compact) == bytes);
	assert(decoded.clips.contains("unused"));
	const auto a = decoded.tracks.value("cube_a"), b = decoded.tracks.value("cube_b");
	assert(a->size() == 2 && b->size() == 1);
	assert((*a)[0].id == "first" && (*a)[1].id == "second");
	assert((*a)[0].sample.clip == decoded.clips.value("walk").clip);
	assert((*b)[0].sample.clip == decoded.clips.value("walk").clip);
	assert(!(*a)[1].sample.enabled);
	LayerSample sample;
	assert(SampleAnimationClip((*a)[0].sample, 14, 60, sample) == AnimationClipSample::Active);
	assert(sample.pose[0] == 16 && sample.pose[3] == 180);

	QJsonObject future = json;
	future["version"] = 2;
	assert(!Decode(future, targets, 60, decoded));
	assert(Encode(decoded) == json);
	assert(!Decode(json, QSet<QString>{"cube_b"}, 60, decoded));
	assert(Encode(decoded) == json);
	QJsonObject missingClip = json;
	QJsonArray tracks = missingClip["tracks"].toArray();
	QJsonObject track = tracks[0].toObject();
	QJsonArray layers = track["layers"].toArray();
	QJsonObject layer = layers[0].toObject();
	layer["clip"] = "deleted";
	layers[0] = layer;
	track["layers"] = layers;
	tracks[0] = track;
	missingClip["tracks"] = tracks;
	assert(!Decode(missingClip, targets, 60, decoded));
	assert(Encode(decoded) == json);
}
