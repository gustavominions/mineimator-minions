#pragma once
#include "Generated/Scripts.hpp"
#include <QFile>
#include <QJsonDocument>

namespace CppProject
{
	inline constexpr int AnimationLayerProjectFormat = 39;

	inline bool AnimationLayerTimelineSupported(const obj_timeline* tl)
	{
		if (!tl || tl->type != e_tl_type_CUBE || tl->part_of != null_ ||
			tl->modifier_values_applied || tl->value.Value(e_value_PATH_OBJ) != null_)
			return false;
		VarType parent = tl->parent;
		if (parent == global::_app->id)
			return true;
		const IntType count = ds_list_size(global::_app->project_timeline_list);
		for (IntType depth = 0; parent != global::_app->id; ++depth)
		{
			if (depth >= count || !instance_exists(parent) || Obj(parent)->subAssetId != ID_obj_timeline)
				return false;
			const auto* ancestor = static_cast<obj_timeline*>(Obj(parent));
			if ((ancestor->type != e_tl_type_CUBE && ancestor->type != e_tl_type_FOLDER) ||
				ancestor->part_of != null_ || ancestor->modifier_values_applied ||
				ancestor->value.Value(e_value_PATH_OBJ) != null_)
				return false;
			parent = ancestor->parent;
		}
		return true;
	}

	inline std::shared_ptr<const StoredAnimationTrack> AnimationTrackOf(const obj_timeline* tl)
	{
		return tl && tl->animation_layer_track ? tl->animation_layer_track->instances : nullptr;
	}

	inline void SetAnimationTrack(obj_timeline* tl, std::shared_ptr<const StoredAnimationTrack> instances)
	{
		if (instances && !instances->isEmpty())
		{
			tl->animation_layer_track = std::make_unique<AnimationLayerTrack>();
			tl->animation_layer_track->instances = std::move(instances);
		}
		else
			tl->animation_layer_track.reset();
		tl->update_matrix = true;
	}

	inline obj_timeline* FindAnimationLayerTarget(const QString& target)
	{
		if (target.isEmpty())
			return nullptr;
		const auto id = save_id_find(StringType(target));
		return instance_exists(id) && Obj(id)->subAssetId == ID_obj_timeline ?
			static_cast<obj_timeline*>(Obj(id)) : nullptr;
	}

	inline bool CollectAnimationLayerDocument(AnimationLayerDocument& doc)
	{
		AnimationLayerDocument snapshot;
		if (global::_app->animation_clip_catalog)
			snapshot.clips = *global::_app->animation_clip_catalog;
		QSet<QString> targets;
		withAll (obj_timeline, noone)
		{
			const auto track = AnimationTrackOf(static_cast<obj_timeline*>(Obj(self->id)));
			if (!track || track->isEmpty())
				continue;
			const QString id = self->save_id.ToStr().QStr();
			if (id.isEmpty() || targets.contains(id) || self->type != e_tl_type_CUBE)
				return false;
			targets.insert(id);
			for (const auto& layer : *track)
			{
				const auto clip = snapshot.clips.constFind(layer.clipId);
				if (clip == snapshot.clips.constEnd() || clip.value().clip != layer.sample.clip)
					return false;
			}
			snapshot.tracks.insert(id, track);
		}
		if (!snapshot.clips.isEmpty())
		{
			for (const auto& clip : snapshot.clips)
				if (!clip.clip)
					return false;
			AnimationLayerDocument validated;
			if (!AnimationLayerJson::Decode(AnimationLayerJson::Encode(snapshot), targets,
				global::_app->project_tempo.ToReal(), validated))
				return false;
		}
		else if (!snapshot.tracks.isEmpty())
			return false;
		doc = std::move(snapshot);
		return true;
	}

	inline bool LoadAnimationLayerDocument(const QString& filename, AnimationLayerDocument& document)
	{
		QFile file(filename);
		if (!file.open(QIODevice::ReadOnly))
			return false;
		QJsonParseError parseError;
		const QJsonDocument json = QJsonDocument::fromJson(file.readAll(), &parseError);
		return parseError.error == QJsonParseError::NoError && json.isObject() &&
			AnimationLayerJson::DecodeProject(json.object(), document);
	}

	inline bool InstallLoadedAnimationLayers(const AnimationLayerDocument& document)
	{
		QVector<QPair<obj_timeline*, std::shared_ptr<const StoredAnimationTrack>>> targets;
		for (auto it = document.tracks.constBegin(); it != document.tracks.constEnd(); ++it)
		{
			const VarType remapped = DsMap(global::save_id_map).Value(StringType(it.key()));
			const auto id = save_id_find(remapped);
			if (!instance_exists(id) || Obj(id)->subAssetId != ID_obj_timeline ||
				static_cast<obj_timeline*>(Obj(id))->type != e_tl_type_CUBE)
				return false;
			targets.append(qMakePair(static_cast<obj_timeline*>(Obj(id)), it.value()));
		}
		global::_app->animation_clip_catalog = document.clips.isEmpty() ? nullptr :
			std::make_shared<const AnimationClipCatalog>(document.clips);
		for (const auto& target : targets)
			SetAnimationTrack(target.first, target.second);
		return true;
	}

	inline void SaveAnimationLayerDocument(const AnimationLayerDocument& document)
	{
		if (global::json_add_comma)
			buffer_write_byte(e_json_char_COMMA);
		buffer_write_byte(e_json_char_RETURN);
		buffer_write_byte(e_json_char_NEW_LINE);
		json_save_indent();
		buffer_write_string(StringType("\"animation_layers\": "));
		buffer_write_string(StringType(QString::fromUtf8(QJsonDocument(AnimationLayerJson::Encode(document)).toJson(QJsonDocument::Compact))));
		global::json_add_comma = true;
	}

	inline bool HasLiveAnimationTracks()
	{
		if (!global::_app->animation_clip_catalog)
			return false;
		withAll (obj_timeline, noone)
			if (const auto track = AnimationTrackOf(static_cast<obj_timeline*>(Obj(self->id))); track && !track->isEmpty())
				return true;
		return false;
	}

	inline bool AnimationLayersFitTempo(double tempo)
	{
		if (!global::_app->animation_clip_catalog)
			return true;
		if (!std::isfinite(tempo) || tempo <= 0)
			return false;
		withAll (obj_timeline, noone)
		{
			const auto track = AnimationTrackOf(static_cast<obj_timeline*>(Obj(self->id)));
			if (!track)
				continue;
			for (const auto& stored : *track)
			{
				const auto& layer = stored.sample;
				const double end = layer.start + (layer.clip->keys.back().frame * tempo / layer.clip->tempo) / layer.speed;
				if (!std::isfinite(end) || end > 1000000)
					return false;
			}
		}
		return true;
	}

	inline QSet<IntType> AnimationLayerBlockedTargets(IntType candidate = null_)
	{
		QSet<IntType> blocked;
		if (!global::_app->animation_clip_catalog && candidate == null_)
			return blocked;
		withAll (obj_timeline, noone)
		{
			for (IntType channel : {e_value_IK_TARGET, e_value_IK_TARGET_ANGLE, e_value_BEND_IK_TARGET,
				e_value_LOOK_AT_TARGET, e_value_POS_TARGET, e_value_ROT_TARGET, e_value_SCALE_TARGET, e_value_COPY_BEND_TARGET})
			{
				const VarType target = self->value.Value(channel);
				if (instance_exists(target) && Obj(target)->subAssetId == ID_obj_timeline &&
					(static_cast<obj_timeline*>(Obj(target))->animation_layer_track || target.ToInt() == candidate))
					blocked.insert(target.ToInt());
			}
		}
		return blocked;
	}

	inline bool CanReplayAnimationLayerHistory(const AnimationLayerHistory& history)
	{
		return history.target.isEmpty() || FindAnimationLayerTarget(history.target) != nullptr;
	}

	inline void ReplayAnimationLayerHistory(const AnimationLayerHistory& history, bool redo)
	{
		global::_app->animation_clip_catalog = redo ? history.afterCatalog : history.beforeCatalog;
		if (auto* tl = FindAnimationLayerTarget(history.target))
			SetAnimationTrack(tl, redo ? history.afterTrack : history.beforeTrack);
		tl_update_length();
		app_update_animate(ScopeAny(global::_app->id), false, null_, true);
	}

	inline void CommitAnimationLayerHistory(const QString& target,
		std::shared_ptr<const AnimationClipCatalog> catalog, std::shared_ptr<const StoredAnimationTrack> track)
	{
		const auto* tl = FindAnimationLayerTarget(target);
		auto history = std::make_shared<const AnimationLayerHistory>(AnimationLayerHistory{
			target, global::_app->animation_clip_catalog, std::move(catalog), AnimationTrackOf(tl), std::move(track)
		});
		auto* entry = static_cast<obj_history*>(Obj(history_set(ScopeAny(global::_app->id), null_)));
		entry->animation_layer_history = history;
		ReplayAnimationLayerHistory(*history, true);
	}
}
