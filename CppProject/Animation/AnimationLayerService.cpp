#include "AnimationLayerService.hpp"
#include "AnimationClipFile.hpp"
#include "AnimationLayerRuntime.hpp"
#include "Asset/DataStructure.hpp"
#include "Mcp/KeyframeBatch.hpp"
#include <QUuid>

namespace CppProject
{
	namespace
	{
		AnimationLayerActionResult LayerError(const QString& error) { return {{}, error}; }
		AnimationLayerActionResult LayerSuccess(const QJsonObject& value) { return {value, {}}; }
	}

	bool AnimationLayerEditorIdle()
	{
		return global::_app && global::frame_inline_target == null_ && global::_app->window_state == "" &&
			global::_app->window_busy == "" && !global::_app->timeline_playing &&
			!global::history_undo && !global::history_redo;
	}

	AnimationLayerActionResult ExecuteAnimationLayerAction(const QString& name, const QJsonObject& args)
	{
		if (!global::_app)
			return LayerError("Editor is not ready.");
		AnimationLayerDocument document;
		if (!CollectAnimationLayerDocument(document))
			return LayerError("Animation layer project state is invalid.");
		if (name == "list_animation_layers")
		{
			if (args.contains("include_keys") && !args["include_keys"].isBool())
				return LayerError("include_keys must be boolean.");
			QJsonObject result = AnimationLayerJson::Encode(document);
			if (!args["include_keys"].toBool())
			{
				QJsonArray clips;
				for (const QJsonValue& value : result["clips"].toArray())
				{
					QJsonObject clip = value.toObject();
					const QJsonArray keys = clip.take("keys").toArray();
					clip["keyframes"] = keys.size();
					clip["length"] = keys.last().toObject()["frame"];
					clips.append(clip);
				}
				result["clips"] = clips;
			}
			QJsonArray tracks;
			const auto blocked = AnimationLayerBlockedTargets();
			for (const QJsonValue& value : result["tracks"].toArray())
			{
				QJsonObject track = value.toObject();
				const auto* tl = FindAnimationLayerTarget(track["target"].toString());
				track["supported"] = AnimationLayerTimelineSupported(tl) && !blocked.contains(tl->id);
				tracks.append(track);
			}
			result["tracks"] = tracks;
			return LayerSuccess(result);
		}
		if (!AnimationLayerEditorIdle())
			return LayerError("Finish the current editor operation first.");

		auto validate = [&]()
		{
			if (document.clips.isEmpty())
				return document.tracks.isEmpty();
			QSet<QString> targets;
			for (auto it = document.tracks.constBegin(); it != document.tracks.constEnd(); ++it)
				targets.insert(it.key());
			AnimationLayerDocument validated;
			return AnimationLayerJson::Decode(AnimationLayerJson::Encode(document), targets,
				global::_app->project_tempo.ToReal(), validated);
		};
		auto catalog = [&]() -> std::shared_ptr<const AnimationClipCatalog>
		{
			return document.clips.isEmpty() ? nullptr :
				std::make_shared<const AnimationClipCatalog>(document.clips);
		};

		if (name == "export_animation_layer_clip")
		{
			if (args.size() != 2 || !args["clip_id"].isString() || !args["path"].isString())
				return LayerError("Expected clip_id and path.");
			const QString id = args["clip_id"].toString();
			const auto clip = document.clips.constFind(id);
			if (clip == document.clips.constEnd())
				return LayerError("Animation clip not found.");
			QString written, error;
			if (!AnimationClipFile::Write(args["path"].toString(), clip.value(), written, error))
				return LayerError(error);
			return LayerSuccess(QJsonObject{{"saved", true}, {"path", written}, {"clip_id", id}, {"name", clip.value().name}});
		}
		if (name == "import_animation_layer_clip")
		{
			if (!args["path"].isString() || args.size() != (args.contains("name") ? 2 : 1) ||
				(args.contains("name") && !args["name"].isString()))
				return LayerError("Expected path and optional name.");
			NamedAnimationClip clip;
			QString error;
			if (!AnimationClipFile::Read(args["path"].toString(), clip, error))
				return LayerError(error);
			if (args.contains("name"))
				clip.name = args["name"].toString().trimmed();
			if (clip.name.isEmpty() || clip.name.size() > 256)
				return LayerError("Clip name must contain 1 to 256 characters.");
			const QString id = QUuid::createUuid().toString(QUuid::WithoutBraces);
			document.clips.insert(id, clip);
			if (!validate())
				return LayerError("Animation clip library limit reached.");
			CommitAnimationLayerHistory(QString(), catalog(), nullptr);
			return LayerSuccess(QJsonObject{{"clip_id", id}, {"name", clip.name},
				{"tempo", clip.clip->tempo}, {"keyframes", int(clip.clip->keys.size())}, {"length", clip.clip->keys.back().frame}});
		}

		if (name == "create_animation_layer_clip")
		{
			obj_timeline* tl = args["save_id"].isString() ? FindAnimationLayerTarget(args["save_id"].toString()) : nullptr;
			const QString clipName = args["name"].toString().trimmed();
			const double start = args["start_frame"].toDouble(-1), end = args["end_frame"].toDouble(-1);
			if (!tl || tl->type != e_tl_type_CUBE || clipName.isEmpty() || clipName.size() > 256 ||
				!args["start_frame"].isDouble() || !args["end_frame"].isDouble() ||
				!ValidKeyframeFrame(start) || !ValidKeyframeFrame(end) || start > end)
				return LayerError("Choose a cube, clip name and valid keyframe range.");
			AnimationClip clip;
			clip.tempo = global::_app->project_tempo.ToReal();
			const std::array<IntType, 9> channels{
				e_value_POS_X, e_value_POS_Y, e_value_POS_Z, e_value_ROT_X, e_value_ROT_Y, e_value_ROT_Z,
				e_value_SCA_X, e_value_SCA_Y, e_value_SCA_Z
			};
			if (List* list = FindList(tl->keyframe_list))
				for (const auto& entry : list->vec)
				{
					const auto* key = ObjTypeOpt(obj_keyframe, entry.value.ToInt());
					if (!key)
						continue;
					const double frame = key->position.ToReal();
					if (frame < start || frame > end)
						continue;
					if (!ValidKeyframeFrame(frame) || clip.keys.size() >= 256 ||
						key->value.Value(e_value_CHANNEL_CURVES) != STR(0) ||
						key->value.Value(e_value_TRANSITION).ToStr().QStr() != "linear")
						return LayerError("Only up to 256 linear keyframes are supported.");
					AnimationClipKey stored;
					stored.frame = frame;
					for (size_t i = 0; i < channels.size(); ++i)
						stored.pose[i] = key->value.Value(channels[i]).ToReal();
					clip.keys.push_back(stored);
				}
			if (clip.keys.empty())
				return LayerError("No keyframes in clip range.");
			std::sort(clip.keys.begin(), clip.keys.end(),
				[](const AnimationClipKey& a, const AnimationClipKey& b) { return a.frame < b.frame; });
			const double first = clip.keys.front().frame;
			for (auto& key : clip.keys)
				key.frame -= first;
			if (!ValidateAnimationClip(clip))
				return LayerError("Invalid clip poses or duration.");
			const QString id = QUuid::createUuid().toString(QUuid::WithoutBraces);
			const int count = int(clip.keys.size());
			const double length = clip.keys.back().frame;
			document.clips.insert(id, {clipName, std::make_shared<const AnimationClip>(std::move(clip))});
			if (!validate())
				return LayerError("Animation clip library limit reached.");
			CommitAnimationLayerHistory(QString(), catalog(), nullptr);
			return LayerSuccess(QJsonObject{{"clip_id", id}, {"keyframes", count}, {"length", length}});
		}

		if (name == "rename_animation_layer_clip")
		{
			const QString id = args["clip_id"].toString();
			const QString newName = args["new_name"].toString().trimmed();
			if (!args["clip_id"].isString() || id.isEmpty() || !args["new_name"].isString() ||
				newName.isEmpty() || newName.size() > 256)
				return LayerError("Specify a clip id and a name of 1 to 256 characters.");
			auto clip = document.clips.find(id);
			if (clip == document.clips.end())
				return LayerError("Animation clip not found.");
			const bool changed = clip.value().name != newName;
			if (changed)
			{
				clip.value().name = newName;
				if (!validate())
					return LayerError("Invalid animation clip name.");
				CommitAnimationLayerHistory(QString(), catalog(), nullptr);
			}
			return LayerSuccess(QJsonObject{{"clip_id", id}, {"name", newName}, {"changed", changed}});
		}

		if (name == "delete_animation_layer_clip")
		{
			const QString id = args["clip_id"].toString();
			if (!document.clips.contains(id))
				return LayerError("Animation clip not found.");
			for (const auto& track : document.tracks)
				for (const auto& layer : *track)
					if (layer.clipId == id)
						return LayerError("Remove all layers using this clip first.");
			document.clips.remove(id);
			CommitAnimationLayerHistory(QString(), catalog(), nullptr);
			return LayerSuccess(QJsonObject{{"clip_id", id}, {"removed", true}});
		}

		obj_timeline* tl = args["save_id"].isString() ? FindAnimationLayerTarget(args["save_id"].toString()) : nullptr;
		if (!tl || tl->type != e_tl_type_CUBE || tl->lock)
			return LayerError("Choose an unlocked cube.");
		const QString target = tl->save_id.ToStr().QStr();
		const auto previous = document.tracks.value(target);
		StoredAnimationTrack track = previous ? *previous : StoredAnimationTrack();
		if (name == "set_animation_layer_active_set")
		{
			if (args.size() != 2 || !args["layer_ids"].isArray() || track.isEmpty() ||
				args["layer_ids"].toArray().size() > track.size())
				return LayerError("Specify the complete enabled layer id set for an existing track.");
			if (!AnimationLayerTimelineSupported(tl) || AnimationLayerBlockedTargets(tl->id).contains(tl->id))
				return LayerError("Live layers require an unconstrained cube within a cube/folder hierarchy.");
			QSet<QString> active;
			for (const auto& value : args["layer_ids"].toArray())
			{
				if (!value.isString() || active.contains(value.toString()))
					return LayerError("Expected distinct existing layer ids.");
				active.insert(value.toString());
			}
			int changed = 0;
			QJsonArray ordered;
			for (auto& layer : track)
			{
				const bool enabled = active.remove(layer.id);
				if (enabled)
					ordered.append(layer.id);
				if (layer.sample.enabled != enabled)
				{
					layer.sample.enabled = enabled;
					++changed;
				}
			}
			if (!active.isEmpty())
				return LayerError("Layer id is not in this track.");
			if (changed)
			{
				const auto next = std::make_shared<const StoredAnimationTrack>(std::move(track));
				document.tracks.insert(target, next);
				if (!validate())
					return LayerError("Invalid animation layer state.");
				CommitAnimationLayerHistory(target, catalog(), next);
			}
			return LayerSuccess(QJsonObject{{"target", target}, {"layer_ids", ordered}, {"changed", changed}});
		}
		const QString suppliedId = args["layer_id"].toString();
		int index = -1;
		for (int i = 0; i < track.size(); ++i)
			if (track[i].id == suppliedId)
			{
				index = i;
				break;
			}
		if (args.contains("layer_id") && (!args["layer_id"].isString() || index < 0))
			return LayerError("Animation layer not found.");
		if (name == "remove_animation_layer")
		{
			if (index < 0)
				return LayerError("Specify an existing layer_id.");
			track.removeAt(index);
			const auto next = track.isEmpty() ? nullptr : std::make_shared<const StoredAnimationTrack>(std::move(track));
			CommitAnimationLayerHistory(target, catalog(), next);
			return LayerSuccess(QJsonObject{{"layer_id", suppliedId}, {"removed", true}});
		}
		if (name != "set_animation_layer")
			return LayerError("Unknown animation layer action.");
		if (!AnimationLayerTimelineSupported(tl) || AnimationLayerBlockedTargets(tl->id).contains(tl->id))
			return LayerError("Live layers require an unconstrained cube within a cube/folder hierarchy.");
		const QString clipId = args["clip_id"].toString();
		const auto clip = document.clips.constFind(clipId);
		if (clip == document.clips.constEnd())
			return LayerError("Animation clip not found.");
		StoredAnimationLayer layer;
		if (index >= 0)
			layer = track[index];
		else
			layer.id = QUuid::createUuid().toString(QUuid::WithoutBraces);
		layer.clipId = clipId;
		layer.sample.clip = clip.value().clip;
		const auto readNumber = [&](const char* key, double& out)
		{
			return !args.contains(key) || AnimationLayerJson::Number(args[key], out);
		};
		double mask = layer.sample.mask, cycles = layer.sample.cycles, order = index < 0 ? track.size() : index;
		if (!args["start_frame"].isDouble() || !readNumber("start_frame", layer.sample.start) ||
			!readNumber("speed", layer.sample.speed) || !readNumber("weight", layer.sample.weight) ||
			!readNumber("fade_in", layer.sample.fadeIn) || !readNumber("fade_out", layer.sample.fadeOut) ||
			(args.contains("fade_curve") && !AnimationLayerJson::DecodeFadeCurve(args["fade_curve"], layer.sample.fadeCurve)) ||
			!readNumber("mask", mask) || mask < 0 || mask > LayerAll || std::floor(mask) != mask ||
			!readNumber("cycles", cycles) || cycles < 1 || cycles > 256 || std::floor(cycles) != cycles ||
			!readNumber("order", order) || order < 0 || std::floor(order) != order ||
			(args.contains("enabled") && !args["enabled"].isBool()))
			return LayerError("Invalid animation layer parameters.");
		layer.sample.mask = uint16_t(mask);
		layer.sample.cycles = uint16_t(cycles);
		if (!HasAnimationClipFade(layer.sample))
			layer.sample.fadeCurve = Animation::TransitionCurve::Smoothstep;
		if (args.contains("enabled"))
			layer.sample.enabled = args["enabled"].toBool();
		if (!ValidateAnimationClipInstance(layer.sample) || !AnimationClipEnd(layer.sample, global::_app->project_tempo.ToReal()))
			return LayerError("Invalid animation layer values or duration.");
		if (index >= 0 && order == index)
		{
			const auto& old = track[index];
			const auto& a = old.sample;
			const auto& b = layer.sample;
			if (old.clipId == layer.clipId && a.clip == b.clip && a.start == b.start &&
				a.speed == b.speed && a.weight == b.weight && a.mask == b.mask &&
				a.enabled == b.enabled && a.cycles == b.cycles && a.fadeIn == b.fadeIn &&
				a.fadeOut == b.fadeOut && a.fadeCurve == b.fadeCurve)
				return LayerSuccess(QJsonObject{{"layer_id", layer.id}, {"clip_id", clipId},
					{"target", target}, {"order", index}, {"cycles", int(b.cycles)}, {"changed", false}});
		}
		if (index >= 0)
			track.removeAt(index);
		if (order > track.size())
			return LayerError("Invalid animation layer order.");
		track.insert(int(order), layer);
		const auto next = std::make_shared<const StoredAnimationTrack>(std::move(track));
		document.tracks.insert(target, next);
		if (!validate())
			return LayerError("Animation layer limit or duration exceeded.");
		CommitAnimationLayerHistory(target, catalog(), next);
		return LayerSuccess(QJsonObject{{"layer_id", layer.id}, {"clip_id", clipId},
			{"target", target}, {"order", int(order)}, {"cycles", int(layer.sample.cycles)}, {"changed", true}});
	}
}
