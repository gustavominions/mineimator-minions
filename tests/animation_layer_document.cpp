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
	auto repeated = *source.tracks.value("cube_a");
	repeated[0].sample.cycles = 3;
	source.tracks["cube_a"] = std::make_shared<const StoredAnimationTrack>(std::move(repeated));
	const QJsonObject repeatJson = Encode(source);
	assert(repeatJson["version"].toInt() == 2);
	assert(Decode(repeatJson, targets, 60, decoded));
	assert(Encode(decoded) == repeatJson && decoded.tracks.value("cube_a")->at(0).sample.cycles == 3 &&
		decoded.tracks.value("cube_a")->at(1).sample.cycles == 1);
	assert(SampleAnimationClip(decoded.tracks.value("cube_a")->at(0).sample, 24, 60, sample) == AnimationClipSample::Active && sample.pose == first);
	assert(SampleAnimationClip(decoded.tracks.value("cube_a")->at(0).sample, 64, 60, sample) == AnimationClipSample::Active && sample.pose == last);
	for (const QJsonValue invalid : {QJsonValue(0), QJsonValue(257), QJsonValue(1.5), QJsonValue("3"), QJsonValue()})
	{
		QJsonObject bad = repeatJson;
		QJsonArray tracks = bad["tracks"].toArray();
		QJsonObject track = tracks[0].toObject();
		QJsonArray layers = track["layers"].toArray();
		QJsonObject layer = layers[0].toObject();
		layer["cycles"] = invalid;
		layers[0] = layer;
		track["layers"] = layers;
		tracks[0] = track;
		bad["tracks"] = tracks;
		assert(!Decode(bad, targets, 60, decoded));
		assert(Encode(decoded) == repeatJson);
	}
	assert(!Decode(repeatJson, targets, 1000000, decoded));
	assert(Encode(decoded) == repeatJson);
	QJsonObject oldRoot{{"format", 39}, {"project", QJsonObject{{"tempo", 60}}},
		{"animation_layers", repeatJson}, {"timelines", QJsonArray{QJsonObject{{"id","cube_a"},{"type","cube"}}, QJsonObject{{"id","cube_b"},{"type","cube"}}}}};
	assert(!DecodeProject(oldRoot, decoded));
	assert(Encode(decoded) == repeatJson);
	oldRoot["animation_layers"] = json;
	assert(DecodeProject(oldRoot, decoded));
	assert(Encode(decoded) == json);

	oldRoot["format"] = AnimationLayerRepeatProjectFormat;
	assert(!DecodeProject(oldRoot, decoded));
	assert(Encode(decoded) == json);
	oldRoot["animation_layers"] = repeatJson;
	assert(DecodeProject(oldRoot, decoded));
	assert(Encode(decoded) == repeatJson);
	QJsonObject unrepeated = repeatJson;
	QJsonArray repeatTracks = unrepeated["tracks"].toArray();
	for (int t = 0; t < repeatTracks.size(); ++t)
	{
		auto track = repeatTracks[t].toObject();
		QJsonArray layers = track["layers"].toArray();
		for (int n = 0; n < layers.size(); ++n)
		{
			auto layer = layers[n].toObject();
			layer["cycles"] = 1;
			layers[n] = layer;
		}
		track["layers"] = layers;
		repeatTracks[t] = track;
	}
	unrepeated["tracks"] = repeatTracks;
	oldRoot["animation_layers"] = unrepeated;
	assert(!DecodeProject(oldRoot, decoded));
	assert(Encode(decoded) == repeatJson);

	auto fadeTrack = *source.tracks.value("cube_a");
	fadeTrack[0].sample.fadeIn = .25;
	fadeTrack[0].sample.fadeOut = .25;
	fadeTrack[0].sample.fadeCurve = Animation::TransitionCurve::EaseInOutCubic;
	source.tracks["cube_a"] = std::make_shared<const StoredAnimationTrack>(fadeTrack);
	const auto fadeJson = Encode(source);
	assert(fadeJson["version"].toInt() == 3 && HasFadedLayers(source));
	assert(Decode(fadeJson, targets, 60, decoded) && Encode(decoded) == fadeJson);
	oldRoot["animation_layers"] = fadeJson;
	assert(!DecodeProject(oldRoot, decoded));
	oldRoot["format"] = AnimationLayerFadeProjectFormat;
	assert(DecodeProject(oldRoot, decoded) && Encode(decoded) == fadeJson);
	oldRoot["animation_layers"] = repeatJson;
	assert(!DecodeProject(oldRoot, decoded));
	for (const QJsonValue badFade : {QJsonValue(-.01), QJsonValue(.8), QJsonValue("0.25"), QJsonValue()})
	{
		QJsonObject bad = fadeJson;
		auto tracks = bad["tracks"].toArray();
		auto track = tracks[0].toObject();
		auto layers = track["layers"].toArray();
		auto layer = layers[0].toObject();
		layer["fade_in"] = badFade;
		layers[0] = layer;
		track["layers"] = layers;
		tracks[0] = track;
		bad["tracks"] = tracks;
		assert(!Decode(bad, targets, 60, decoded) && Encode(decoded) == fadeJson);
	}
	fadeTrack[0].sample.fadeIn = fadeTrack[0].sample.fadeOut = 0;
	source.tracks["cube_a"] = std::make_shared<const StoredAnimationTrack>(fadeTrack);
	assert(Encode(source) == repeatJson);

}
