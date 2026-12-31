#pragma once
#include "AnimationClip.hpp"
#include <QJsonArray>
#include <QJsonObject>
#include <QMap>
#include <QSet>
#include <QVector>
#include <utility>
#include <initializer_list>

namespace CppProject
{
	inline constexpr int AnimationLayerRepeatProjectFormat = 43;
	inline constexpr int AnimationLayerFadeProjectFormat = 44;
	inline constexpr int MaxAnimationLayerTracks = 256;
	inline constexpr int MaxAnimationLayerInstances = 1024;
	struct NamedAnimationClip
	{
		QString name;
		std::shared_ptr<const AnimationClip> clip;
	};

	struct StoredAnimationLayer
	{
		QString id;
		QString clipId;
		AnimationClipInstance sample;
	};

	using AnimationClipCatalog = QMap<QString, NamedAnimationClip>;
	using StoredAnimationTrack = QVector<StoredAnimationLayer>;

	struct AnimationLayerTrack
	{
		std::shared_ptr<const StoredAnimationTrack> instances;
		LayerPose composed{};
		bool active = false;
	};

	struct AnimationLayerHistory
	{
		QString target;
		std::shared_ptr<const AnimationClipCatalog> beforeCatalog, afterCatalog;
		std::shared_ptr<const StoredAnimationTrack> beforeTrack, afterTrack;
	};

	inline bool EvaluateStoredAnimationTrack(const LayerPose& base, const StoredAnimationTrack& track,
		double marker, double tempo, LayerPose& output)
	{
		LayerPose pose = base;
		for (const auto& layer : track)
		{
			LayerSample sample;
			const auto status = SampleAnimationClip(layer.sample, marker, tempo, sample);
			if (status == AnimationClipSample::Invalid ||
				(status == AnimationClipSample::Active && !ComposeAnimationLayers(pose, &sample, 1, pose)))
				return false;
		}
		output = pose;
		return true;
	}

	struct AnimationLayerDocument
	{
		AnimationClipCatalog clips;
		QMap<QString, std::shared_ptr<const StoredAnimationTrack>> tracks;
	};

	namespace AnimationLayerJson
	{
		inline bool Fields(const QJsonObject& obj, std::initializer_list<const char*> keys)
		{
			if (obj.size() != int(keys.size()))
				return false;
			for (const char* key : keys)
				if (!obj.contains(QLatin1String(key)))
					return false;
			return true;
		}

		inline bool Number(const QJsonValue& value, double& output)
		{
			if (!value.isDouble() || !std::isfinite(value.toDouble()))
				return false;
			output = value.toDouble();
			return true;
		}

		inline bool Id(const QJsonValue& value, QString& output)
		{
			if (!value.isString())
				return false;
			const QString id = value.toString();
			if (id.isEmpty() || id.size() > 64)
				return false;
			for (QChar ch : id)
			{
				const ushort c = ch.unicode();
				if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
					(c >= '0' && c <= '9') || c == '_' || c == '-'))
					return false;
			}
			output = id;
			return true;
		}

		inline bool DecodeClip(const QJsonValue& value, QString& id, NamedAnimationClip& output)
		{
			if (!value.isObject())
				return false;
			const QJsonObject obj = value.toObject();
			if (!Fields(obj, {"id", "name", "tempo", "keys"}) || !Id(obj.value("id"), id) ||
				!obj.value("name").isString() || !obj.value("keys").isArray())
				return false;
			const QString name = obj.value("name").toString();
			if (name.isEmpty() || name.size() > 256)
				return false;
			AnimationClip clip;
			const QJsonArray keys = obj.value("keys").toArray();
			if (!Number(obj.value("tempo"), clip.tempo) || keys.isEmpty() || keys.size() > 256)
				return false;
			clip.keys.reserve(size_t(keys.size()));
			for (const QJsonValue& item : keys)
			{
				if (!item.isObject())
					return false;
				const QJsonObject key = item.toObject();
				AnimationClipKey decoded;
				if (!Fields(key, {"frame", "pose"}) || !Number(key.value("frame"), decoded.frame) ||
					!key.value("pose").isArray())
					return false;
				const QJsonArray pose = key.value("pose").toArray();
				if (pose.size() != int(decoded.pose.size()))
					return false;
				for (int i = 0; i < pose.size(); ++i)
					if (!Number(pose[i], decoded.pose[size_t(i)]))
						return false;
				clip.keys.push_back(decoded);
			}
			if (!ValidateAnimationClip(clip))
				return false;
			output = {name, std::make_shared<const AnimationClip>(std::move(clip))};
			return true;
		}

		inline QString FadeCurveName(Animation::TransitionCurve curve)
		{
			switch (curve)
			{
			case Animation::TransitionCurve::Linear: return "linear";
			case Animation::TransitionCurve::EaseInOutCubic: return "ease_in_out_cubic";
			default: return "smoothstep";
			}
		}

		inline bool DecodeFadeCurve(const QJsonValue& value, Animation::TransitionCurve& curve)
		{
			if (!value.isString())
				return false;
			const auto name = value.toString();
			if (name == "linear") curve = Animation::TransitionCurve::Linear;
			else if (name == "smoothstep") curve = Animation::TransitionCurve::Smoothstep;
			else if (name == "ease_in_out_cubic") curve = Animation::TransitionCurve::EaseInOutCubic;
			else return false;
			return true;
		}

		inline bool DecodeLayer(const QJsonValue& value, const AnimationClipCatalog& clips,
			double projectTempo, StoredAnimationLayer& output, int version = 1)
		{
			if (!value.isObject())
				return false;
			const QJsonObject obj = value.toObject();
			StoredAnimationLayer layer;
			double mask, cycles = 1;
			const bool fields = version == 1 ? Fields(obj, {"id", "clip", "start", "speed", "weight", "mask", "enabled"}) :
				(version == 2 ? Fields(obj, {"id", "clip", "start", "speed", "weight", "mask", "enabled", "cycles"}) :
				version == 3 && Fields(obj, {"id", "clip", "start", "speed", "weight", "mask", "enabled", "cycles", "fade_in", "fade_out", "fade_curve"}) &&
					Number(obj.value("fade_in"), layer.sample.fadeIn) && Number(obj.value("fade_out"), layer.sample.fadeOut) &&
					DecodeFadeCurve(obj.value("fade_curve"), layer.sample.fadeCurve)) &&
				Number(obj.value("cycles"), cycles) && cycles >= 1 && cycles <= 256 && std::floor(cycles) == cycles;
			if (!fields ||
				!Id(obj.value("id"), layer.id) || !Id(obj.value("clip"), layer.clipId) ||
				!Number(obj.value("start"), layer.sample.start) || !Number(obj.value("speed"), layer.sample.speed) ||
				!Number(obj.value("weight"), layer.sample.weight) || !Number(obj.value("mask"), mask) ||
				mask < 0 || mask > LayerAll || std::floor(mask) != mask || !obj.value("enabled").isBool())
				return false;
			const auto clip = clips.constFind(layer.clipId);
			if (clip == clips.constEnd())
				return false;
			layer.sample.clip = clip.value().clip;
			layer.sample.mask = uint16_t(mask);
			layer.sample.cycles = uint16_t(cycles);
			layer.sample.enabled = obj.value("enabled").toBool();
			if (!ValidateAnimationClipInstance(layer.sample))
				return false;
			if (!AnimationClipEnd(layer.sample, projectTempo))
				return false;
			output = std::move(layer);
			return true;
		}

		inline bool Decode(const QJsonObject& obj, const QSet<QString>& targets, double projectTempo,
			AnimationLayerDocument& output)
		{
			double version;
			if (!Fields(obj, {"version", "clips", "tracks"}) || !Number(obj.value("version"), version) ||
				(version != 1 && version != 2 && version != 3) || !obj.value("clips").isArray() || !obj.value("tracks").isArray() ||
				!std::isfinite(projectTempo) || projectTempo <= 0)
				return false;
			const QJsonArray clips = obj.value("clips").toArray(), tracks = obj.value("tracks").toArray();
			if (clips.isEmpty() || clips.size() > 256 || tracks.size() > MaxAnimationLayerTracks)
				return false;
			AnimationLayerDocument document;
			int totalKeys = 0, totalLayers = 0;
			for (const QJsonValue& item : clips)
			{
				QString id;
				NamedAnimationClip clip;
				if (!DecodeClip(item, id, clip) || document.clips.contains(id))
					return false;
				totalKeys += int(clip.clip->keys.size());
				if (totalKeys > 8192)
					return false;
				document.clips.insert(id, std::move(clip));
			}
			for (const QJsonValue& item : tracks)
			{
				if (!item.isObject())
					return false;
				const QJsonObject track = item.toObject();
				if (!Fields(track, {"target", "layers"}) || !track.value("target").isString() ||
					!track.value("layers").isArray())
					return false;
				const QString target = track.value("target").toString();
				const QJsonArray layers = track.value("layers").toArray();
				if (target.isEmpty() || target.size() > 128 || !targets.contains(target) ||
					document.tracks.contains(target) || layers.isEmpty() || layers.size() > 16)
					return false;
				totalLayers += layers.size();
				if (totalLayers > MaxAnimationLayerInstances)
					return false;
				QSet<QString> ids;
				StoredAnimationTrack decoded;
				decoded.reserve(layers.size());
				for (const QJsonValue& layerValue : layers)
				{
					StoredAnimationLayer layer;
					if (!DecodeLayer(layerValue, document.clips, projectTempo, layer, int(version)) || ids.contains(layer.id))
						return false;
					ids.insert(layer.id);
					decoded.push_back(std::move(layer));
				}
				document.tracks.insert(target, std::make_shared<const StoredAnimationTrack>(std::move(decoded)));
			}
			output = std::move(document);
			return true;
		}

		inline bool HasRepeatedLayers(const AnimationLayerDocument& document)
		{
			for (const auto& track : document.tracks)
				for (const auto& layer : *track)
					if (layer.sample.cycles > 1)
						return true;
			return false;
		}

		inline bool HasFadedLayers(const AnimationLayerDocument& document)
		{
			for (const auto& track : document.tracks)
				for (const auto& layer : *track)
					if (HasAnimationClipFade(layer.sample))
						return true;
			return false;
		}

		inline bool DecodeProject(const QJsonObject& root, AnimationLayerDocument& output)
		{
			double format, tempo;
			if (!Number(root.value("format"), format) ||
				(format != 39 && format != AnimationLayerRepeatProjectFormat && format != AnimationLayerFadeProjectFormat) ||
				!root.value("animation_layers").isObject() ||
				root.value("animation_layers").toObject().value("version") != QJsonValue(format == AnimationLayerFadeProjectFormat ? 3 : format == AnimationLayerRepeatProjectFormat ? 2 : 1) ||
				!root.value("project").isObject() ||
				!Number(root.value("project").toObject().value("tempo"), tempo))
				return false;
			QMap<QString, int> counts;
			QSet<QString> targets;
			for (const char* type : {"timelines", "templates", "resources"})
			{
				const QJsonValue entries = root.value(QLatin1String(type));
				if (entries.isUndefined())
					continue;
				if (!entries.isArray())
					return false;
				for (const QJsonValue& entry : entries.toArray())
				{
					if (!entry.isObject())
						return false;
					const QJsonObject obj = entry.toObject();
					const QJsonValue idValue = obj.value("id");
					if (!idValue.isString())
						continue;
					const QString id = idValue.toString();
					counts[id]++;
					if (QLatin1String(type) == QLatin1String("timelines") && obj.value("type") == QJsonValue("cube") &&
						!id.isEmpty() && id != "root" && id != "default" && id != "minecraft")
						targets.insert(id);
				}
			}
			for (auto it = targets.begin(); it != targets.end();)
				if (counts.value(*it) != 1)
					it = targets.erase(it);
				else
					++it;
			AnimationLayerDocument decoded;
			if (!Decode(root.value("animation_layers").toObject(), targets, tempo, decoded) ||
				(format == AnimationLayerRepeatProjectFormat && !HasRepeatedLayers(decoded)) ||
				(format == AnimationLayerFadeProjectFormat && !HasFadedLayers(decoded)))
				return false;
			output = std::move(decoded);
			return true;
		}

		inline QJsonObject Encode(const AnimationLayerDocument& document)
		{
			QJsonArray clips, tracks;
			const bool repeated = HasRepeatedLayers(document);
			const bool faded = HasFadedLayers(document);
			for (auto it = document.clips.constBegin(); it != document.clips.constEnd(); ++it)
			{
				QJsonArray keys;
				const auto& clip = *it.value().clip;
				for (const auto& key : clip.keys)
				{
					QJsonArray pose;
					for (double value : key.pose)
						pose.append(value);
					keys.append(QJsonObject{{"frame", key.frame}, {"pose", pose}});
				}
				clips.append(QJsonObject{{"id", it.key()}, {"name", it.value().name},
					{"tempo", clip.tempo}, {"keys", keys}});
			}
			for (auto it = document.tracks.constBegin(); it != document.tracks.constEnd(); ++it)
			{
				QJsonArray layers;
				for (const auto& layer : *it.value())
				{
					const auto& sample = layer.sample;
					QJsonObject value{{"id", layer.id}, {"clip", layer.clipId},
						{"start", sample.start}, {"speed", sample.speed}, {"weight", sample.weight},
						{"mask", int(sample.mask)}, {"enabled", sample.enabled}};
					if (repeated || faded)
						value["cycles"] = int(sample.cycles);
					if (faded)
					{
						value["fade_in"] = sample.fadeIn;
						value["fade_out"] = sample.fadeOut;
						value["fade_curve"] = FadeCurveName(sample.fadeCurve);
					}
					layers.append(value);
				}
				tracks.append(QJsonObject{{"target", it.key()}, {"layers", layers}});
			}
			return {{"version", faded ? 3 : repeated ? 2 : 1}, {"clips", clips}, {"tracks", tracks}};
		}
	}
}
