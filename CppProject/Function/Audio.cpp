#include "Generated/Scripts.hpp"

#include "Asset/DataStructure.hpp"
#include "Asset/Sound.hpp"
#include "Asset/SpatialAudio.hpp"
#include "Library/AudioClipTiming.hpp"
#include "Library/AudioTrackMeter.hpp"
#include "Library/AudioPlaybackPhase.hpp"
#include "Asset/Sprite.hpp"
#include "Asset/Video.hpp"
#include "AppHandler.hpp"
#include "AppWindow.hpp"
#include "Animation/AnimationLayerService.hpp"
#include <QDialog>
#include <QDialogButtonBox>
#include <QDoubleSpinBox>
#include <QComboBox>
#include <QFormLayout>
#include <QLabel>
#include <QTimer>

#include <QSet>
#include <algorithm>
#include <cmath>
#include <limits>
#include <cstdint>
#include <unordered_map>

namespace CppProject
{
	VecType SpatialAudioGains(obj_timeline* timeline)
	{
		obj_timeline* camera = ObjTypeOpt(obj_timeline, global::_app->timeline_camera);
		if (!camera)
			return VecType(0, 0);
		VecType offset = timeline->world_pos - camera->world_pos;
		RealType distance = offset.GetLength();
		RealType gain = SpatialAudioAttenuation(distance, timeline->audio_radius, timeline->audio_falloff);
		MatrixType matrix = camera->matrix;
		VecType right(matrix.Real(0), matrix.Real(1), matrix.Real(2));
		RealType pan = distance > 0 ? VecType::DotProduct(offset / distance, right.GetNormalized()) : 0;
		return VecType(gain, std::clamp(pan, -1.0, 1.0));
	}

	void tl_audio_spatial_update(Scope<obj_timeline> self, IntType index, RealType volume)
	{
		SoundInstance* instance = FindSoundInstance(index);
		if (!instance)
			return;
		obj_timeline* timeline = ObjType(obj_timeline, self->id);
		BoolType spatial = timeline->type == e_tl_type_SURFACE ? timeline->video_spatial : timeline->audio_spatial;
		VecType spatialValues = spatial ? SpatialAudioGains(timeline) : VecType(1, 0);
		instance->gain = volume;
		instance->spatialGain = spatialValues.x;
		instance->spatialPan = spatialValues.y;
		if (instance->spatial != spatial)
		{
			instance->spatial = spatial;
			if (instance->alSource)
			{
				ALfloat offset = 0;
				alGetSourcef(instance->alSource, AL_SEC_OFFSET, &offset);
				instance->position = offset;
				alSourceStop(instance->alSource);
				alDeleteSources(1, &instance->alSource);
				instance->alSource = 0;
			}
			if (!instance->paused)
				instance->Start();
		}
		instance->ApplySpatial();
	}

	struct PlaneVideo
	{
		IntType resourceTexture = 0;
		std::unique_ptr<Video> decoder;
	};
	static std::unordered_map<IntType, PlaneVideo> planeVideos;

	void plane_video_free(Scope<obj_timeline> self)
	{
		obj_timeline* timeline = ObjType(obj_timeline, self->id);
		if (timeline->video_sound_play_index)
			audio_stop_sound(timeline->video_sound_play_index);
		timeline->video_sound_play_index = null_;
		if (Sprite* sprite = FindSprite(timeline->video_texture))
			delete sprite;
		timeline->video_texture = null_;
		planeVideos.erase(timeline->id);
	}

	void res_load_video(Scope<obj_resource> self)
	{
		obj_resource* res = ObjType(obj_resource, self->id);
		res->ready = false;
		res->video_has_audio = false;
		res->video_duration = 0;
		if (res->sound_index)
			audio_free_buffer_sound(res->sound_index);
		res->sound_index = null_;
		res->sound_samples = 0;
		Video video((StringType(global::load_folder) + "/" + res->filename).QStr());
		if (!video.valid || !video.FrameAt(0) || !video.valid || video.image.isNull())
		{
			DEBUG("Video load failed: " + video.error);
			error("error/load_video");
			return;
		}
		Sprite* sprite = new Sprite(video.image, QPoint());
		sprite->useTexturePage = false;
		res->texture = sprite->id;
		res->video_duration = video.duration;
		res->video_has_audio = video.hasAudio;
		if (video.hasAudio)
			res_load_audio(self);
		else
			res->ready = true;
	}

	void plane_video_update(Scope<obj_timeline> self, IntType resourceId, BoolType temporaryPose)
	{
		obj_timeline* timeline = ObjType(obj_timeline, self->id);
		obj_resource* res = ObjTypeOpt(obj_resource, resourceId);
		if (!res || !res->is_video || !res->texture)
		{
			plane_video_free(self);
			return;
		}
		PlaneVideo& plane = planeVideos[timeline->id];
		if (!plane.decoder || plane.resourceTexture != res->texture)
		{
			plane_video_free(self);
			PlaneVideo& replacement = planeVideos[timeline->id];
			replacement.resourceTexture = res->texture;
			replacement.decoder = std::make_unique<Video>((StringType(res->load_directory) + "/" + res->filename).QStr());
			if (!replacement.decoder->valid)
			{
				DEBUG("Plane video load failed: " + replacement.decoder->error);
				error("error/load_video");
			}
		}
		Video& video = *planeVideos[timeline->id].decoder;
		if (!video.valid)
			return;
		RealType firstFrame = 0;
		if (List* frames = FindList(timeline->keyframe_list))
			if (!frames->vec.empty())
				if (obj_keyframe* first = ObjTypeOpt(obj_keyframe, frames->vec[0].value))
					firstFrame = first->position;
		RealType elapsed = (global::_app->timeline_marker - firstFrame) / global::_app->project_tempo;
		RealType seconds = timeline->video_start + std::max(0.0, elapsed);
		BoolType active = elapsed >= 0 && (timeline->video_loop || seconds < video.duration);
		seconds = std::max(0.0, seconds);
		if (timeline->video_loop)
			seconds = std::fmod(seconds, video.duration);
		if (video.FrameAt(seconds))
		{
			Sprite* sprite = FindSprite(timeline->video_texture);
			if (!sprite)
			{
				sprite = new Sprite(video.image, QPoint());
				sprite->useTexturePage = false;
				timeline->video_texture = sprite->id;
			}
			else if (!sprite->frames[0]->ReplaceStandaloneImage(video.image))
			{
				delete sprite->frames[0];
				sprite->frames[0] = new Sprite::Frame(video.image, false);
			}
		}
		if (!video.valid)
		{
			DEBUG("Plane video decode failed: " + video.error);
			error("error/load_video");
		}
		if (temporaryPose)
			return;
		BoolType playing = active && video.valid && !timeline->hide && timeline->value_inherit[e_value_VISIBLE] &&
			global::_app->timeline_playing && global::_app->window_busy != "timeline/marker" &&
			global::_app->window_state != "export_movie";
		if (!playing || !res->sound_index || !res->ready ||
			seconds >= (RealType)res->sound_samples / sample_rate_)
		{
			audio_stop_sound(timeline->video_sound_play_index);
			timeline->video_sound_play_index = null_;
			return;
		}
		if (!FindSoundInstance(timeline->video_sound_play_index))
		{
			timeline->video_sound_play_index = audio_play_sound(res->sound_index, 0, false);
			audio_pause_sound(timeline->video_sound_play_index);
			audio_sound_set_track_position(timeline->video_sound_play_index, seconds);
			tl_audio_spatial_update(self, timeline->video_sound_play_index, timeline->video_volume);
			audio_resume_sound(timeline->video_sound_play_index);
		}
		else
		{
			RealType position = audio_sound_get_track_position(timeline->video_sound_play_index);
			if (std::abs(position - seconds) > 0.1)
				audio_sound_set_track_position(timeline->video_sound_play_index, seconds);
			tl_audio_spatial_update(self, timeline->video_sound_play_index, timeline->video_volume);
		}
	}

	BoolType audio_is_ready(IntType index)
	{
		if (Sound* sound = FindSound(index))
			return sound->IsReady();
		
		return false;
	}

	bool HasAudioTrackFades()
	{
		for (IntType id : Object::GetAll(ID_obj_timeline))
			if (auto* track = ObjTypeOpt(obj_timeline, id); track && track->type == e_tl_type_AUDIO_TRACK &&
				(track->audio_fade_in > 0 || track->audio_fade_out > 0) && !track->delete_ready)
				return true;
		return false;
	}

	bool ConfigureAudioTrackFade(int64_t id, double fadeIn, double fadeOut, double curve)
	{
		auto* track = ObjTypeOpt(obj_timeline, IntType(id));
		if (!track || track->type != e_tl_type_AUDIO_TRACK || !ValidAudioTrackFade(fadeIn, fadeOut, curve))
			return false;
		track->audio_fade_in = fadeIn;
		track->audio_fade_out = fadeOut;
		track->audio_fade_curve = fadeIn > 0 || fadeOut > 0 ? int(curve) : 1;
		return true;
	}

	void CopyAudioTrackFade(Object* source, Object* target)
	{
		double in = 0, out = 0;
		int curve = 1;
		auto read = [&](auto* object) { in = object->audio_fade_in; out = object->audio_fade_out; curve = object->audio_fade_curve; };
		auto write = [&](auto* object) { object->audio_fade_in = in; object->audio_fade_out = out; object->audio_fade_curve = curve; };
		if (source->subAssetId == ID_obj_timeline) read(static_cast<obj_timeline*>(source));
		else if (source->subAssetId == ID_obj_history_save) read(static_cast<obj_history_save*>(source));
		if (target->subAssetId == ID_obj_timeline) write(static_cast<obj_timeline*>(target));
		else if (target->subAssetId == ID_obj_history_save) write(static_cast<obj_history_save*>(target));
	}

	bool ApplyAudioTrackFade(int64_t id, double fadeIn, double fadeOut, double curve)
	{
		auto* track = ObjTypeOpt(obj_timeline, IntType(id));
		if (!AnimationLayerEditorIdle() || !track || track->type != e_tl_type_AUDIO_TRACK || !ValidAudioTrackFade(fadeIn, fadeOut, curve))
			return false;
		if (fadeIn == 0 && fadeOut == 0) curve = 1;
		if (track->audio_fade_in == fadeIn && track->audio_fade_out == fadeOut && track->audio_fade_curve == curve)
			return true;
		const auto before = ArrType::From({track->save_id, track->audio_fade_in, track->audio_fade_out, IntType(track->audio_fade_curve)});
		const auto after = ArrType::From({track->save_id, fadeIn, fadeOut, IntType(curve)});
		const IntType history = history_set(ScopeAny(global::_app->id), ID_action_tl_audio_fade);
		idVar(history, old_value) = before;
		idVar(history, new_value) = after;
		idBool(history, save_set_var) = true;
		ConfigureAudioTrackFade(id, fadeIn, fadeOut, curve);
		global::_app->project_changed = true;
		return true;
	}

	void action_tl_audio_fade(ScopeAny self, VarType settings)
	{
		if ((!global::history_undo && !global::history_redo) || !settings.IsArray() || settings.Arr().Size() != 4)
			return;
		const VarType id = save_id_find(settings.Value(0));
		if (id != null_ && ConfigureAudioTrackFade(id.ToInt(), settings.Value(1).ToReal(), settings.Value(2).ToReal(), settings.Value(3).ToReal()))
			global::_app->project_changed = true;
	}

	void QueueAudioTrackFadeDialog(int64_t id)
	{
		if (!App || !App->mainWindow || !AnimationLayerEditorIdle())
			return;
		auto* track = ObjTypeOpt(obj_timeline, IntType(id));
		if (!track || track->type != e_tl_type_AUDIO_TRACK)
			return;
		const QString saveId = track->save_id.ToStr().QStr();
		QTimer::singleShot(0, App->mainWindow, [id, saveId] {
			if (!App || !App->mainWindow || App->mainWindow->closing || !AnimationLayerEditorIdle()) return;
			auto* target = ObjTypeOpt(obj_timeline, IntType(id));
			if (!target || target->save_id.ToStr().QStr() != saveId || target->type != e_tl_type_AUDIO_TRACK) return;
			auto* dialog = new QDialog(App->mainWindow);
			dialog->setAttribute(Qt::WA_DeleteOnClose);
			dialog->setObjectName("audio-fade-dialog");
			dialog->setWindowTitle("Audio clip fades");
			auto* form = new QFormLayout(dialog);
			auto spin = [&](const char* name, double value) {
				auto* box = new QDoubleSpinBox(dialog);
				box->setObjectName(name);
				box->setRange(0, 86400);
				box->setDecimals(3);
				box->setSingleStep(.1);
				box->setValue(value);
				return box;
			};
			auto* in = spin("fade-in", target->audio_fade_in);
			auto* out = spin("fade-out", target->audio_fade_out);
			auto* curve = new QComboBox(dialog);
			curve->setObjectName("fade-curve");
			curve->addItems({"Linear", "Equal power", "S curve"});
			curve->setCurrentIndex(target->audio_fade_curve);
			form->addRow("Fade in (seconds)", in);
			form->addRow("Fade out (seconds)", out);
			form->addRow("Curve", curve);
			auto* status = new QLabel("Applies to every clip on this track.", dialog);
			form->addRow(status);
			auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, dialog);
			form->addRow(buttons);
			QObject::connect(buttons, &QDialogButtonBox::rejected, dialog, &QDialog::reject);
			QObject::connect(buttons, &QDialogButtonBox::accepted, dialog, [=] {
				auto* current = ObjTypeOpt(obj_timeline, IntType(id));
				if (!current || current->save_id.ToStr().QStr() != saveId || !ApplyAudioTrackFade(id, in->value(), out->value(), curve->currentIndex()))
				{
					status->setText("Track unavailable or editor busy.");
					return;
				}
				dialog->accept();
			});
			dialog->open();
		});
	}

	AudioClipFade GetAudioClipFade(int64_t keyframe)
	{
		auto* key = ObjTypeOpt(obj_keyframe, IntType(keyframe));
		auto* track = key ? ObjTypeOpt(obj_timeline, key->timeline.ToInt()) : nullptr;
		if (!track || track->type != e_tl_type_AUDIO_TRACK || !(track->audio_fade_in > 0 || track->audio_fade_out > 0) ||
			!(global::_app->project_tempo > 0))
			return {};
		const double tempo = global::_app->project_tempo.ToReal();
		return {{track->audio_fade_in, track->audio_fade_out, AudioFadeCurve(track->audio_fade_curve)},
			key->position.ToReal() / tempo, tl_keyframe_length(key->id) / tempo};
	}

	double AudioClipFadedVolume(int64_t keyframe, double marker)
	{
		auto* key = ObjTypeOpt(obj_keyframe, IntType(keyframe));
		if (!key)
			return 0.0;
		const double volume = key->value.Value(e_value_SOUND_VOLUME).ToReal();
		const auto fade = GetAudioClipFade(keyframe);
		return fade.Enabled() ? volume * fade.GainAt(marker / global::_app->project_tempo.ToReal()) : volume;
	}

	double AudioClipSourcePosition(int64_t keyframe, double marker)
	{
		obj_keyframe* key = ObjTypeOpt(obj_keyframe, IntType(keyframe));
		if (!key || !global::_app || !(global::_app->project_tempo > 0) ||
			marker < key->position.ToReal() || marker >= key->position.ToReal() + tl_keyframe_length(key->id))
			return -1;
		const VarType soundId = key->value.Value(e_value_SOUND_OBJ);
		obj_resource* resource = soundId == null_ ? nullptr : ObjTypeOpt(obj_resource, soundId.ToInt());
		if (!resource || resource->type != e_res_type_SOUND || !resource->ready || !(resource->sound_samples > 0))
			return -1;
		const int64_t sample = AudioClipSourceSampleAt(IntType(resource->sound_samples), int(sample_rate_),
			key->value.Value(e_value_SOUND_START).ToReal(), key->value.Value(e_value_SOUND_END).ToReal(),
			key->value.Value(e_value_SOUND_PITCH).ToReal(),
			(marker - key->position.ToReal()) / global::_app->project_tempo.ToReal());
		return sample < 0 ? -1.0 : double(sample) / sample_rate_;
	}

	int64_t StartAudioClipPlayback(int64_t keyframe, double marker)
	{
		const double position = AudioClipSourcePosition(keyframe, marker);
		if (position < 0)
			return null_;
		obj_keyframe* key = ObjTypeOpt(obj_keyframe, IntType(keyframe));
		obj_timeline* timeline = key ? ObjTypeOpt(obj_timeline, key->timeline.ToInt()) : nullptr;
		if (!timeline)
			return null_;
		const VarType sound = key->value.Value(e_value_SOUND_OBJ);
		const IntType instance = audio_play_sound(idInt(sound, sound_index), 0, key->value.Value(e_value_SOUND_END) > IntType(0));
		if (instance < 0)
			return null_;
		audio_pause_sound(instance);
		audio_sound_pitch(instance, key->value.Value(e_value_SOUND_PITCH).ToReal());
		audio_sound_set_track_position(instance, position);
		const RealType volume = AudioClipFadedVolume(keyframe, marker);
		audio_sound_gain(instance, volume, 0.0);
		tl_audio_spatial_update(Scope<obj_timeline>(timeline->id), instance, volume);
		audio_resume_sound(instance);
		return instance;
	}

	bool AudioReactiveReferenceType(int64_t id)
	{
		if (!instance_exists(IntType(id)))
			return false;
		if (obj_timeline* timeline = ObjTypeOpt(obj_timeline, IntType(id)))
			return timeline->type == e_tl_type_AUDIO_TRACK;
		if (obj_resource* resource = ObjTypeOpt(obj_resource, IntType(id)))
			return resource->type == e_res_type_SOUND;
		return false;
	}

	static bool reactiveOwner(const obj_timeline* timeline)
	{
		return timeline && timeline->type == e_tl_type_MODIFIER && timeline->modifier_type == e_modifier_AUDIO_REACTIVE;
	}

	static void refreshReactiveOwner(obj_timeline* timeline)
	{
		timeline->keyframe_value_cache_valid = false;
		timeline->update_matrix = true;
		if (reactiveOwner(timeline) && timeline->parent != global::_app->id)
		{
			obj_timeline* parent = ObjTypeOpt(obj_timeline, timeline->parent.ToInt());
			if (parent)
			{
				parent->update_matrix = true;
				tl_update_values(ScopeAny(timeline->id), true);
			}
		}
	}

	void CaptureAudioReactiveReferences(int64_t source, int64_t history)
	{
		obj_history_save* save = ObjTypeOpt(obj_history_save, IntType(history));
		if (!save || !AudioReactiveReferenceType(source))
			return;
		using Ref = obj_history_save::AudioReactiveRef;
		save->audio_reactive_refs.clear();
		for (IntType id : Object::GetAll(ID_obj_timeline))
		{
			obj_timeline* owner = ObjTypeOpt(obj_timeline, id);
			if (!reactiveOwner(owner))
				continue;
			const QString sid = owner->save_id.ToStr().QStr();
			if (owner->value_default.Value(e_value_MODIFIER_AUDIO_SOURCE) == IntType(source))
				save->audio_reactive_refs.append(Ref{sid, 0, Ref::Default});
			if (!owner->animated && owner->value.Value(e_value_MODIFIER_AUDIO_SOURCE) == IntType(source))
				save->audio_reactive_refs.append(Ref{sid, 0, Ref::Current});
			if (List* list = FindList(owner->keyframe_list))
				for (const auto& entry : list->vec)
					if (obj_keyframe* key = ObjTypeOpt(obj_keyframe, entry.value.ToInt()))
						if (key->value.Value(e_value_MODIFIER_AUDIO_SOURCE) == IntType(source))
							save->audio_reactive_refs.append(Ref{sid, key->position.ToReal(), Ref::Keyframe});
		}
	}

	void RestoreAudioReactiveReferences(int64_t source, int64_t history)
	{
		obj_history_save* save = ObjTypeOpt(obj_history_save, IntType(history));
		if (!save || save->audio_reactive_refs.isEmpty() || !AudioReactiveReferenceType(source) ||
			save_id_get(IntType(source)) != save->save_id)
			return;
		using Ref = obj_history_save::AudioReactiveRef;
		QSet<IntType> dirty;
		for (const Ref& ref : save->audio_reactive_refs)
		{
			const VarType id = save_id_find(StringType(ref.owner));
			obj_timeline* owner = id == null_ ? nullptr : ObjTypeOpt(obj_timeline, id.ToInt());
			if (!reactiveOwner(owner))
				continue;
			if (ref.slot == Ref::Default && owner->value_default.Value(e_value_MODIFIER_AUDIO_SOURCE) == null_)
				owner->value_default[e_value_MODIFIER_AUDIO_SOURCE] = IntType(source);
			else if (ref.slot == Ref::Current && !owner->animated && owner->value.Value(e_value_MODIFIER_AUDIO_SOURCE) == null_)
				owner->value[e_value_MODIFIER_AUDIO_SOURCE] = IntType(source);
			else if (ref.slot == Ref::Keyframe)
				if (List* list = FindList(owner->keyframe_list))
					for (const auto& entry : list->vec)
						if (obj_keyframe* key = ObjTypeOpt(obj_keyframe, entry.value.ToInt()))
							if (key->position.ToReal() == ref.frame &&
								key->value.Value(e_value_MODIFIER_AUDIO_SOURCE) == null_)
								key->value[e_value_MODIFIER_AUDIO_SOURCE] = IntType(source);
			dirty.insert(owner->id);
		}
		for (IntType id : dirty)
			if (obj_timeline* owner = ObjTypeOpt(obj_timeline, id))
				refreshReactiveOwner(owner);
	}

	void ClearAudioReactiveReferences(int64_t source)
	{
		if (!AudioReactiveReferenceType(source))
			return;
		QSet<IntType> dirty;
		for (IntType id : Object::GetAll(ID_obj_timeline))
		{
			obj_timeline* owner = ObjTypeOpt(obj_timeline, id);
			if (!owner)
				continue;
			if (owner->value_default.Value(e_value_MODIFIER_AUDIO_SOURCE) == IntType(source))
			{
				owner->value_default[e_value_MODIFIER_AUDIO_SOURCE] = null_;
				dirty.insert(id);
			}
			if (owner->value.Value(e_value_MODIFIER_AUDIO_SOURCE) == IntType(source))
			{
				owner->value[e_value_MODIFIER_AUDIO_SOURCE] = null_;
				dirty.insert(id);
			}
			if (reactiveOwner(owner))
				if (List* list = FindList(owner->keyframe_list))
					for (const auto& entry : list->vec)
						if (obj_keyframe* key = ObjTypeOpt(obj_keyframe, entry.value.ToInt()))
							if (key->value.Value(e_value_MODIFIER_AUDIO_SOURCE) == IntType(source))
							{
								key->value[e_value_MODIFIER_AUDIO_SOURCE] = null_;
								dirty.insert(id);
							}
		}
		for (IntType id : dirty)
			if (obj_timeline* owner = ObjTypeOpt(obj_timeline, id))
				refreshReactiveOwner(owner);
	}

	void CountAudioReactiveSoundReferences(int64_t timeline)
	{
		obj_timeline* owner = ObjTypeOpt(obj_timeline, IntType(timeline));
		if (!reactiveOwner(owner))
			return;
		auto count = [](const VarType& source) {
			obj_resource* resource = source == null_ ? nullptr : ObjTypeOpt(obj_resource, source.ToInt());
			if (resource && resource->type == e_res_type_SOUND)
				++resource->count;
		};
		count(owner->value_default.Value(e_value_MODIFIER_AUDIO_SOURCE));
		if (!owner->animated)
			count(owner->value.Value(e_value_MODIFIER_AUDIO_SOURCE));
		else if (List* list = FindList(owner->keyframe_list))
			for (const auto& entry : list->vec)
				if (obj_keyframe* key = ObjTypeOpt(obj_keyframe, entry.value.ToInt()))
					count(key->value.Value(e_value_MODIFIER_AUDIO_SOURCE));
	}

	bool MeasureAudioTrack(int64_t id, double frame, int count, AudioTrackMeter& result)
	{
		obj_timeline* track = ObjTypeOpt(obj_timeline, IntType(id));
		const double tempo = global::_app->project_tempo.ToReal();
		AudioTrackMeter meter{};
		if (!track || track->type != e_tl_type_AUDIO_TRACK || count < 1 || count > 4096 ||
			!(tempo > 0) || !std::isfinite(tempo) || !(frame >= 0) ||
			!AudioClipSampleTime(frame / tempo, sample_rate_, meter.firstSample) ||
			meter.firstSample > std::numeric_limits<int64_t>::max() - count)
			return false;
		if (track->hide || !track->animated)
		{
			result = meter;
			return true;
		}
		QVector<float> mixed(count * 2, 0.f);
		if (List* keys = FindList(track->keyframe_list))
		{
			for (const auto& entry : keys->vec)
			{
				obj_keyframe* key = ObjTypeOpt(obj_keyframe, entry.value.ToInt());
				if (!key)
					continue;
				const double volume = key->value.Value(e_value_SOUND_VOLUME).ToReal();
				const VarType sourceId = key->value.Value(e_value_SOUND_OBJ);
				if (!(volume > 0) || sourceId == null_)
					continue;
				AudioClipTiming timing;
				if (!MakeAudioClipTiming(key->position.ToReal() / tempo,
					key->value.Value(e_value_SOUND_START).ToReal(), key->value.Value(e_value_SOUND_END).ToReal(),
					key->value.Value(e_value_SOUND_PITCH).ToReal(), sample_rate_, timing))
					continue;
				if (timing.first >= meter.firstSample + count)
					break;
				obj_resource* source = ObjTypeOpt(obj_resource, sourceId.ToInt());
				Sound* sound = source && source->type == e_res_type_SOUND && source->ready ? FindSound(source->sound_index) : nullptr;
				if (!sound || !sound->IsReady() || sound->samples <= 0 ||
					sound->samples > sound->pcm.size() / (2 * IntType(sizeof(int16_t))))
				{
					++meter.unresolvedClips;
					continue;
				}
				const auto window = GetAudioClipWindow(timing, sound->samples, meter.firstSample, count);
				if (window.first >= window.last)
					continue;
				if (++meter.activeClips > 128)
					return false;
				const int16_t* data = reinterpret_cast<const int16_t*>(sound->pcm.constData());
				const auto fade = GetAudioClipFade(key->id);
				for (int64_t i = window.first; i < window.last; ++i)
				{
					const int64_t sample = window.SourceSample(i);
					if (sample < 0 || sample >= sound->samples)
						continue;
					const float gain = fade.Enabled() ? float(volume) * float(fade.GainAt(double(meter.firstSample + i) / sample_rate_)) : float(volume);
					for (int channel = 0; channel < 2; ++channel)
					{
						float& target = mixed[int(2 * i + channel)];
						const float next = target + (float(data[2 * sample + channel]) / sample_max) * gain;
						meter.clippingEvents += next < -1.f || next > 1.f;
						target = std::clamp(next, -1.f, 1.f);
					}
				}
			}
		}
		for (int i = 0; i < count; ++i)
			for (int channel = 0; channel < 2; ++channel)
			{
				const double value = mixed[i * 2 + channel];
				meter.peak[channel] = std::max(meter.peak[channel], std::abs(value));
				meter.rms[channel] += value * value;
			}
		for (int channel = 0; channel < 2; ++channel)
			meter.rms[channel] = std::sqrt(meter.rms[channel] / count);
		result = meter;
		return true;
	}

	RealType audio_reactive_sample(IntType index, RealType timeSec, IntType mode, RealType freqMin, RealType freqMax)
	{
		Sound* sound = FindSound(index);
		if (!sound || !sound->IsReady() || sound->pcm.isEmpty())
			return 0.0;

		constexpr int sampleRate = 44100;
		constexpr int channels = 2;
		const int totalFrames = sound->pcm.size() / (int(sizeof(int16_t)) * channels);
		if (totalFrames <= 0)
			return 0.0;

		int centerFrame = int(std::round(timeSec * sampleRate));
		if (centerFrame < 0 || centerFrame >= totalFrames)
			return 0.0;

		const int windowSize = 512;
		int startFrame = std::max(0, centerFrame - windowSize / 2);
		int endFrame = std::min(totalFrames, startFrame + windowSize);
		int count = endFrame - startFrame;
		if (count <= 0)
			return 0.0;

		const int16_t* samples = reinterpret_cast<const int16_t*>(sound->pcm.constData());
		if (mode == 0)
		{
			// Overall RMS amplitude in [0, 1]
			double sumSq = 0.0;
			for (int i = startFrame; i < endFrame; i++)
			{
				double mono = (double(samples[i * channels]) + double(samples[i * channels + 1])) * (0.5 / 32768.0);
				sumSq += mono * mono;
			}
			return std::clamp(std::sqrt(sumSq / double(count)) * 1.41421356, 0.0, 1.0);
		}
		else
		{
			// Frequency band energy via Goertzel across 4 log-spaced probes in [freqMin, freqMax]
			double fLo = std::clamp(freqMin, 20.0, 20000.0);
			double fHi = std::clamp(freqMax, fLo, 20000.0);
			constexpr int probes = 4;
			double totalEnergy = 0.0;
			for (int p = 0; p < probes; p++)
			{
				double t = (probes > 1) ? double(p) / double(probes - 1) : 0.0;
				double freq = fLo * std::pow(fHi / fLo, t);
				double omega = 2.0 * 3.14159265358979323846 * freq / double(sampleRate);
				double coeff = 2.0 * std::cos(omega);
				double s1 = 0.0, s2 = 0.0;
				for (int i = startFrame; i < endFrame; i++)
				{
					double mono = (double(samples[i * channels]) + double(samples[i * channels + 1])) * (0.5 / 32768.0);
					double s0 = mono + coeff * s1 - s2;
					s2 = s1;
					s1 = s0;
				}
				double magSq = s1 * s1 + s2 * s2 - coeff * s1 * s2;
				totalEnergy += std::sqrt(std::max(0.0, magSq)) / double(count);
			}
			return std::clamp((totalEnergy / double(probes)) * 4.0, 0.0, 1.0);
		}
	}

	void res_load_audio(ScopeAny self)
	{
		obj_resource* res = ObjType(obj_resource, self->id);
		StringType fname = StringType(global::load_folder) + "/" + res->filename;
		if (res->sound_index)
			delete FindSound(res->sound_index);

		res->sound_index = null_;
		res->sound_samples = 0;
		res->ready = false;

		if (!file_exists_lib(fname))
		{
			res->load_stage = "";
			return;
		}

		QString tmpFname = "";
		if (res->creator == global::_app->bench_settings && res->minecraft_hash != "")
			tmpFname = fname.QStr();

		// Queue file decode
		Sound* snd = new Sound;
		res->sound_index = snd->id;
		res->sound_max_sample = ArrType();
		res->sound_min_sample = ArrType();

		snd->LoadAsync(fname.QStr(), res->id, tmpFname);

		res->load_stage = "";
	}

	static BoolType IsDigit(QChar character)
	{
		return character >= QChar('0') && character <= QChar('9');
	}

	static IntType NaturalCompare(const QString& left, const QString& right)
	{
		int leftIndex = 0;
		int rightIndex = 0;

		while (leftIndex < left.size() && rightIndex < right.size())
		{
			QChar leftCharacter = left[leftIndex];
			QChar rightCharacter = right[rightIndex];

			if (IsDigit(leftCharacter) && IsDigit(rightCharacter))
			{
				int leftEnd = leftIndex;
				int rightEnd = rightIndex;
				
				while (leftEnd < left.size() && IsDigit(left[leftEnd]))
					leftEnd++;
				
				while (rightEnd < right.size() && IsDigit(right[rightEnd]))
					rightEnd++;

				int leftNumber = leftIndex;
				int rightNumber = rightIndex;
				
				while (leftNumber < leftEnd && left[leftNumber] == QChar('0'))
					leftNumber++;
				
				while (rightNumber < rightEnd && right[rightNumber] == QChar('0'))
					rightNumber++;

				int leftLength = leftEnd - leftNumber;
				int rightLength = rightEnd - rightNumber;
				
				if (leftLength != rightLength)
					return leftLength < rightLength ? -1 : 1;

				for (int i = 0; i < leftLength; i++)
					if (left[leftNumber + i] != right[rightNumber + i])
						return left[leftNumber + i] < right[rightNumber + i] ? -1 : 1;

				leftIndex = leftEnd;
				rightIndex = rightEnd;
				continue;
			}

			if (leftCharacter != rightCharacter)
				return leftCharacter < rightCharacter ? -1 : 1;

			leftIndex++;
			rightIndex++;
		}

		if (leftIndex < left.size())
			return 1;

		if (rightIndex < right.size())
			return -1;

		return 0;
	}

	void soundlist_sort(IntType listId)
	{
		List* list = FindList(listId);
		if (!list || list->vec.size() < 2)
			return;

		struct SoundSortRow
		{
			IntType index;
			QString name;
		};

		QVector<SoundSortRow> rows;
		rows.reserve(list->vec.size());
		for (int i = 0; i < list->vec.size(); i++)
			rows.append({ i, list->vec[i].value.Value(1).Str().QStr().toLower() });

		std::sort(rows.begin(), rows.end(), [](const SoundSortRow& left, const SoundSortRow& right)
			{
				IntType compare = NaturalCompare(left.name, right.name);
				return compare ? compare < 0 : left.index < right.index;
			});

		QVector<List::ListValue> sorted;
		sorted.reserve(list->vec.size());
		for (const SoundSortRow& row : rows)
			sorted.append(list->vec[row.index]);

		list->vec.swap(sorted);
	}
}
