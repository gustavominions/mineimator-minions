#include "PoseLibraryService.hpp"
#include "PoseFile.hpp"
#include "PoseLibraryRuntime.hpp"
#include "NativeTimelineEdit.hpp"
#include <QHash>
#include <QScopedValueRollback>
#include <array>
#include <QUuid>

namespace CppProject
{
	using namespace NativeTimelineEdit;
	namespace
	{
		PoseActionResult PoseError(const QString& error) { return {{}, error}; }
		PoseActionResult PoseSuccess(const QJsonObject& value) { return {value, {}}; }

		obj_timeline* FindPoseTarget(const QString& id)
		{
			if (!global::_app || id.isEmpty())
				return nullptr;
			const VarType found = save_id_find(StringType(id));
			return found == null_ ? nullptr : ObjTypeOpt(obj_timeline, found.ToInt());
		}
	}
	static bool ReadPoseRig(obj_timeline* root, QString& model, QHash<QString, obj_timeline*>& parts)
	{
		if (!root || root->type == e_tl_type_MODEL_PART)
			return false;
		model = root->model_name.ToStr().QStr();
		if (model.isEmpty() && root->temp != null_)
			if (obj_template* tmp = ObjTypeOpt(obj_template, root->temp.ToInt()))
				model = tmp->model_name.ToStr().QStr();
		if (model.isEmpty())
			return false;
		if (List* tls = FindList(global::_app->project_timeline_list))
		{
			for (IntType i = 0; i < tls->vec.size(); ++i)
			{
				obj_timeline* tl = ObjTypeOpt(obj_timeline, tls->vec[i].value.ToInt());
				if (!tl || tl->type != e_tl_type_MODEL_PART || tl->part_of != root->id)
					continue;
				const QString name = tl->model_part_name.ToStr().QStr();
				if (name.isEmpty() || parts.contains(name) || parts.size() >= 256 ||
					tl->value.Arr().Size() <= e_value_ROT_Z)
					return false;
				parts.insert(name, tl);
			}
		}
		if (parts.isEmpty())
			return false;
		for (obj_timeline* tl : parts)
		{
			if (tl->parent == root->id)
				continue;
			obj_timeline* parent = ObjTypeOpt(obj_timeline, tl->parent.ToInt());
			if (!parent || parts.value(parent->model_part_name.ToStr().QStr()) != parent)
				return false;
		}
		return true;
	}

	static QString PosePartParent(obj_timeline* root, obj_timeline* part)
	{
		if (part->parent == root->id)
			return QString();
		return ObjTypeOpt(obj_timeline, part->parent.ToInt())->model_part_name.ToStr().QStr();
	}

	static QString CapturePoseRecipe(obj_timeline* root, QJsonObject& pose)
	{
		if (global::_app->timeline_playing || global::frame_inline_target != null_)
			return "Pause playback and finish the active inline edit first.";
		QString model;
		QHash<QString, obj_timeline*> parts;
		if (!ReadPoseRig(root, model, parts))
			return "Expected a model with 1 to 256 uniquely named model parts and internal parents.";
		QJsonObject items;
		for (auto it = parts.constBegin(); it != parts.constEnd(); ++it)
		{
			obj_timeline* part = it.value();
			QJsonArray rotation;
			for (IntType vid : {e_value_ROT_X, e_value_ROT_Y, e_value_ROT_Z})
			{
				const double value = part->value.Value(vid).ToReal();
				if (!std::isfinite(value))
					return "Nonfinite rotation in model part: " + it.key();
				rotation.append(value);
			}
			items[it.key()] = QJsonObject{{"parent", PosePartParent(root, part)}, {"rotation", rotation}};
		}
		pose = QJsonObject{{"version", 1}, {"model", model}, {"parts", items}};
		return QString();
	}


	PoseActionResult CaptureNativePose(obj_timeline* root)
	{
		QJsonObject pose;
		const QString error = CapturePoseRecipe(root, pose);
		if (!error.isEmpty())
			return PoseError(error);
		return PoseSuccess(QJsonObject{{"save_id", root->save_id.ToStr().QStr()}, {"pose", pose}});
	}


	static bool CheckSampledPoseLimits(obj_timeline* part, const QJsonArray& rotations)
	{
		for (int axis = 0; axis < 3; ++axis)
		{
			const IntType channel = e_value_ROT_X + axis;
			const RealType value = rotations[axis].toDouble();
			if (tl_value_clamp_constraint(ScopeAny(part->id), channel,
				tl_value_clamp(channel, value)).ToReal() != value)
				return false;
		}
		return true;
	}

	static bool SamplePoseLimits(obj_timeline* part, const QJsonArray& rotations,
		const std::array<obj_timeline*, 3>& sources, size_t index)
	{
		while (index < sources.size() && !sources[index])
			++index;
		if (index == sources.size())
			return CheckSampledPoseLimits(part, rotations);
		auto* child = sources[index];
		QScopedValueRollback value(child->value);
		QScopedValueRollback prev(child->keyframe_prev);
		QScopedValueRollback current(child->keyframe_current);
		QScopedValueRollback next(child->keyframe_next);
		QScopedValueRollback progress(child->keyframe_progress);
		QScopedValueRollback eased(child->keyframe_progress_ease);
		QScopedValueRollback animate(child->keyframe_animate);
		QScopedValueRollback transition(child->keyframe_transition);
		QScopedValueRollback valid(child->keyframe_value_cache_valid);
		QScopedValueRollback reuse(child->keyframe_value_cache_reuse);
		QScopedValueRollback channels(child->keyframe_value_cache_channels);
		QScopedValueRollback cacheCurrent(child->keyframe_value_cache_current);
		QScopedValueRollback cacheNext(child->keyframe_value_cache_next);
		QScopedValueRollback cacheAnimate(child->keyframe_value_cache_animate);
		QScopedValueRollback cacheStart(child->keyframe_value_cache_start);
		QScopedValueRollback flags(child->update_value_flags);
		tl_update_values(ScopeAny(child->id), true);
		return SamplePoseLimits(part, rotations, sources, index + 1);
	}

	static bool CheckDestinationPoseLimits(obj_timeline* part, const QJsonArray& rotations, RealType frame)
	{
		const auto sources = TimelineEditLimitSources(part);
		if (!sources[0] && !sources[1] && !sources[2])
			return CheckSampledPoseLimits(part, rotations);
		QScopedValueRollback marker(global::_app->timeline_marker);
		global::_app->timeline_marker = frame;
		QScopedValueRollback value(part->value);
		QScopedValueRollback matrix(part->update_matrix);
		QScopedValueRollback applied(part->modifier_values_applied);
		return SamplePoseLimits(part, rotations, sources, 0);
	}

	PoseActionResult ApplyNativePose(obj_timeline* root, const QJsonObject& pose, RealType frame, bool grouped)
	{
		if (global::frame_inline_target != null_)
			return PoseError("Finish the active inline edit first.");
		QString model;
		QHash<QString, obj_timeline*> parts;
		if (!ReadPoseRig(root, model, parts))
			return PoseError("Compatible model root not found.");

		if (!ValidKeyframeFrame(frame))
			return PoseError("frame must be a nonnegative integer.");
		if (pose.size() != 3 || pose["version"].toDouble(-1) != 1 ||
			pose["model"].toString() != model || !pose["parts"].isObject())
			return PoseError("Unsupported pose format or model mismatch.");
		const QJsonObject items = pose["parts"].toObject();
		if (items.size() != parts.size())
			return PoseError("Pose model part count does not match.");

		for (auto it = items.constBegin(); it != items.constEnd(); ++it)
		{
			obj_timeline* part = parts.value(it.key());
			const QJsonObject item = it.value().toObject();
			const QJsonValue parent = item["parent"];
			const QJsonValue rotation = item["rotation"];
			if (!part || item.size() != 2 || !parent.isString() ||
				parent.toString() != PosePartParent(root, part) || !IsNumericPoint(rotation, 3))
				return PoseError("Invalid or incompatible pose part: " + it.key());
			if (part->lock)
				return PoseError("Unlock model part before applying pose: " + it.key());
			for (const QJsonValue& value : rotation.toArray())
				if (!std::isfinite(value.toDouble()))
					return PoseError("Nonfinite rotation in pose part: " + it.key());
		}

		if (grouped)
		{
			if (!PoseLibraryEditorIdle() || items.size() > int(MaxKeyframeBatch))
				return PoseError("Pause playback and finish the current editor operation before grouped pose apply.");
			struct Target
			{
				obj_timeline* timeline;
				IntType index;
				std::array<VarType, 3> before, after;
				bool changed = false;
			};
			QVector<Target> targets;
			std::array<bool, 3> channels{};
			QJsonArray completed;
			int changed = 0;
			for (auto it = items.constBegin(); it != items.constEnd(); ++it)
			{
				auto* part = parts.value(it.key());
				if (!part->animated || !part->value_type.IntValue(e_value_type_TRANSFORM_ROT))
					return PoseError("Grouped pose requires existing animated rotation keys: " + it.key());
				auto* key = FindKeyframe(part, frame);
				if (!key)
					return PoseError("Grouped pose requires an existing key at the destination frame: " + it.key());
				const IntType index = ds_list_find_index(part->keyframe_list, key->id);
				if (index < 0)
					return PoseError("Pose key is not in the native timeline list: " + it.key());
				Target target{part, index, {}, {}, false};
				const auto rotations = it.value().toObject()["rotation"].toArray();
				if (!CheckDestinationPoseLimits(part, rotations, frame))
					return PoseError("Pose rotation is outside native limits: " + it.key());
				for (int axis = 0; axis < 3; ++axis)
				{
					const IntType channel = e_value_ROT_X + axis;
					const RealType value = rotations[axis].toDouble();
					target.before[axis] = key->value.Value(channel);
					target.after[axis] = target.before[axis];
					if (target.before[axis].ToReal() != value)
					{
						target.after[axis] = value;
						target.changed = true;
						channels[axis] = true;
					}
				}
				changed += target.changed;
				targets.append(std::move(target));
				completed.append(it.key());
			}
			if (changed)
			{
				ScopeAny app(global::_app->id);
				QScopedValueRollback<BoolType> separate(global::history_separate, true);
				const IntType historyId = history_set(app, ID_tl_value_set);
				auto* history = static_cast<obj_history*>(Obj(historyId));
				history->par_script = ID_tl_value_set;
				history->tl_set_amount = 0;
				history->kf_add_amount = 0;
				history->kf_set_amount = changed;
				ArrType vids;
				for (int axis = 0; axis < 3; ++axis)
					if (channels[axis])
						vids.Append(e_value_ROT_X + axis);
				history->value = vids;
				history->par_set_amount = vids.Size();
				history->par_set_n = vids.Size();
				for (const auto& target : targets)
				{
					if (!target.changed)
						continue;
					history->kf_set_tl_save_id.Append(save_id_get(target.timeline->id));
					history->kf_set_index.Append(target.index);
					history->kf_set_created.Append(false);
					ArrType previous, next;
					for (int axis = 0; axis < 3; ++axis)
						if (channels[axis])
						{
							previous.Append(target.before[axis]);
							next.Append(target.after[axis]);
						}
					history->kf_set_old_value.Append(previous);
					history->kf_set_new_value.Append(next);
				}
				global::history_data = historyId;
				{
					QScopedValueRollback<BoolType> redo(global::history_redo, true);
					tl_value_set(app);
				}
				global::_app->project_changed = true;
				view_changed();
			}
			return PoseSuccess(QJsonObject{{"save_id", root->save_id.ToStr().QStr()}, {"frame", frame},
				{"completed", completed}, {"undo_grouped", true}, {"changed_parts", changed}});
		}

		QJsonArray completed, clamped;
		QJsonObject requested, applied;
		for (auto it = items.constBegin(); it != items.constEnd(); ++it)
		{
			obj_timeline* part = parts.value(it.key());
			const QJsonArray rotation = it.value().toObject()["rotation"].toArray();
			QList<QPair<IntType, VarType>> edits;
			edits.append(qMakePair(IntType(e_value_ROT_X), VarType(rotation[0].toDouble())));
			edits.append(qMakePair(IntType(e_value_ROT_Y), VarType(rotation[1].toDouble())));
			edits.append(qMakePair(IntType(e_value_ROT_Z), VarType(rotation[2].toDouble())));
			if (!ApplyTimelineEdits(part, frame, true, edits))
				return {QJsonObject{{"completed", completed}, {"failed_part", it.key()},
					{"error", "Failed to apply pose part."}}, "Failed to apply pose part."};
			const auto* key = FindKeyframe(part, frame);
			if (!key)
				return {QJsonObject{{"completed", completed}, {"failed_part", it.key()},
					{"error", "Applied pose keyframe is missing."}}, "Applied pose keyframe is missing."};
			QJsonArray authored;
			for (IntType channel : {e_value_ROT_X, e_value_ROT_Y, e_value_ROT_Z})
			{
				const double value = key->value.Value(channel).ToReal();
				if (!std::isfinite(value))
					return {QJsonObject{{"completed", completed}, {"failed_part", it.key()},
						{"error", "Applied pose rotation is nonfinite."}}, "Applied pose rotation is nonfinite."};
				authored.append(value);
			}
			requested[it.key()] = rotation;
			applied[it.key()] = authored;
			if (authored != rotation)
				clamped.append(it.key());
			completed.append(it.key());
		}
		return PoseSuccess(QJsonObject{{"save_id", root->save_id.ToStr().QStr()},
			{"frame", frame}, {"completed", completed}, {"undo_grouped", false},
			{"requested_rotations", requested}, {"applied_rotations", applied}, {"clamped_parts", clamped}});
	}


	static QString OppositePosePart(const QString& name)
	{
		if (name.startsWith("left_"))
			return "right_" + name.mid(5);
		if (name.startsWith("right_"))
			return "left_" + name.mid(6);
		return name;
	}

	PoseActionResult MirrorNativePose(obj_timeline* root, const QJsonObject& pose)
	{
		if (!PoseLibraryEditorIdle())
			return PoseError("Finish the current editor operation first.");
		QString model;
		QHash<QString, obj_timeline*> parts;
		if (!ReadPoseRig(root, model, parts) || root->type != e_tl_type_CHARACTER || model != "human" ||
			!parts.contains("left_arm") || !parts.contains("right_arm") ||
			!parts.contains("left_leg") || !parts.contains("right_leg"))
			return PoseError("Rotation mirroring requires a compatible native human character.");
		if (pose.size() != 3 || pose["version"].toDouble(-1) != 1 ||
			pose["model"].toString() != model || !pose["parts"].isObject())
			return PoseError("Unsupported pose format or model mismatch.");
		const QJsonObject source = pose["parts"].toObject();
		if (source.size() != parts.size())
			return PoseError("Pose model part count does not match.");

		const auto restMatches = [](double a, double b) {
			return std::isfinite(a) && std::isfinite(b) && std::abs(a - b) <= 1e-6;
		};
		QHash<QString, obj_model_part*> geometry;
		for (auto it = parts.constBegin(); it != parts.constEnd(); ++it)
		{
			obj_model_part* part = it.value()->model_part == null_ ? nullptr :
				ObjTypeOpt(obj_model_part, it.value()->model_part.ToInt());
			if (!part)
				return PoseError("Model part lacks native rest geometry: " + it.key());
			geometry.insert(it.key(), part);
		}
		const obj_model_part* left = geometry.value("left_arm");
		const obj_model_part* right = geometry.value("right_arm");
		IntType lateral = -1;
		for (IntType candidate = 0; candidate < 2; ++candidate)
		{
			bool matches = std::abs(left->position.Value(candidate).ToReal()) > 1e-6;
			for (IntType axis = 0; axis < 3; ++axis)
				matches = matches && restMatches(left->position.Value(axis).ToReal(),
					right->position.Value(axis).ToReal() * (axis == candidate ? -1 : 1));
			if (matches)
			{
				if (lateral >= 0)
					return PoseError("Human arm rest positions have ambiguous reflection axes.");
				lateral = candidate;
			}
		}
		if (lateral < 0)
			return PoseError("Human arm rest positions are not symmetric about the native origin.");

		QJsonObject result, pairs, partIds;
		for (auto it = parts.constBegin(); it != parts.constEnd(); ++it)
		{
			const QString name = it.key(), opposite = OppositePosePart(name);
			const QString parent = PosePartParent(root, it.value());
			obj_timeline* other = parts.value(opposite, nullptr);
			if (!other || PosePartParent(root, other) != OppositePosePart(parent))
				return PoseError("Model hierarchy is not symmetric at part: " + name);
			const obj_model_part* a = geometry.value(name);
			const obj_model_part* b = geometry.value(opposite);
			for (IntType axis = 0; axis < 3; ++axis)
			{
				if (!restMatches(a->position.Value(axis).ToReal(), b->position.Value(axis).ToReal() * (axis == lateral ? -1 : 1)) ||
					!restMatches(a->rotation.Value(axis).ToReal(), b->rotation.Value(axis).ToReal() * (axis == lateral ? 1 : -1)))
					return PoseError("Model rest transform is not symmetric at part: " + name);
			}
			const QJsonObject item = source[opposite].toObject();
			const QJsonValue rotationValue = item["rotation"];
			if (item.size() != 2 || !item["parent"].isString() ||
				item["parent"].toString() != PosePartParent(root, other) || !IsNumericPoint(rotationValue, 3))
				return PoseError("Invalid pose part: " + opposite);
			QJsonArray rotation;
			const QJsonArray original = rotationValue.toArray();
			for (IntType axis = 0; axis < 3; ++axis)
			{
				const double angle = original[int(axis)].toDouble();
				if (!std::isfinite(angle))
					return PoseError("Nonfinite rotation in pose part: " + opposite);
				rotation.append(axis == lateral ? angle : -angle);
			}
			result[name] = QJsonObject{{"parent", parent}, {"rotation", rotation}};
			pairs[name] = opposite;
			partIds[name] = it.value()->save_id.ToStr().QStr();
		}
		return PoseSuccess(QJsonObject{{"save_id", root->save_id.ToStr().QStr()},
			{"reflection_axis", lateral == 0 ? "x" : "y"}, {"pairs", pairs}, {"part_save_ids", partIds},
			{"pose", QJsonObject{{"version", 1}, {"model", model}, {"parts", result}}}});
	}

	PoseActionResult ExecutePoseLibraryAction(const QJsonObject& args)
	{
		const QString action = args["action"].toString();
		PoseCatalog poses = global::_app->pose_library ? *global::_app->pose_library : PoseCatalog();
		if (action == "list")
		{
			QJsonArray summaries;
			for (const QJsonValue& value : poses)
			{
				QJsonObject entry = value.toObject();
				const QJsonObject recipe = entry.take("pose").toObject();
				entry["model"] = recipe["model"];
				entry["parts"] = recipe["parts"].toObject().size();
				summaries.append(entry);
			}
			return PoseSuccess(QJsonObject{{"poses", summaries}});
		}
		int index = -1;
		if (action != "capture" && action != "import_file")
		{
			const QString id = args["pose_id"].toString();
			for (int i = 0; i < poses.size(); ++i)
				if (poses[i].toObject()["id"].toString() == id)
				{
					index = i;
					break;
				}
			if (index < 0)
				return PoseError("Saved pose not found.");
		}
		if (action == "get")
			return PoseSuccess(poses[index].toObject());
		if (action == "apply")
		{
			RealType frame;
			if (!ReadFrame(args, frame))
				return PoseError("frame must be a nonnegative integer.");
			if (args.contains("grouped") && !args["grouped"].isBool())
				return PoseError("grouped must be a boolean.");
			return ApplyNativePose(FindPoseTarget(args["save_id"].toString()), poses[index].toObject()["pose"].toObject(),
				frame, args["grouped"].toBool(false));
		}
		if (!PoseLibraryEditorIdle())
			return PoseError("Finish the current editor operation first.");
		QJsonObject entry;
		if (action == "export_file")
		{
			if (args.size() != 3 || !args["pose_id"].isString() || !args["path"].isString())
				return PoseError("Expected action, pose_id and path.");
			const auto selected = poses[index].toObject();
			QString written, error;
			if (!PoseFile::Write(args["path"].toString(), selected["name"].toString(),
				selected["pose"].toObject(), written, error))
				return PoseError(error);
			return PoseSuccess(QJsonObject{{"saved", true}, {"path", written},
				{"pose_id", selected["id"]}, {"name", selected["name"]}});
		}
		if (action == "import_file")
		{
			if (!args["path"].isString() || args.size() != (args.contains("name") ? 3 : 2) ||
				(args.contains("name") && !args["name"].isString()))
				return PoseError("Expected action, path and optional name.");
			QString name, error;
			QJsonObject recipe;
			if (!PoseFile::Read(args["path"].toString(), name, recipe, error))
				return PoseError(error);
			if (args.contains("name"))
				name = args["name"].toString().trimmed();
			if (!PoseLibraryJson::Name(name, 128))
				return PoseError("Provide a pose name of 1 to 128 characters.");
			for (const auto& value : poses)
				if (value.toObject()["name"].toString().compare(name, Qt::CaseInsensitive) == 0)
					return PoseError("Pose name already exists. Provide a new name to import.");
			entry = QJsonObject{{"id", QUuid::createUuid().toString(QUuid::WithoutBraces)}, {"name", name}, {"pose", recipe}};
			poses.append(entry);
		}
		else if (action == "delete")
		{
			entry = poses.takeAt(index).toObject();
		}
		else if (action == "capture" || action == "clone" || action == "mirror_clone" || action == "rename")
		{
			const QString name = args["name"].toString().trimmed();
			if (!PoseLibraryJson::Name(name, 128))
				return PoseError("Provide a pose name of 1 to 128 characters.");
			for (int i = 0; i < poses.size(); ++i)
				if ((action != "rename" || i != index) &&
					poses[i].toObject()["name"].toString().compare(name, Qt::CaseInsensitive) == 0)
					return PoseError("Pose name already exists.");
			if (action == "rename")
			{
				entry = poses[index].toObject();
				if (entry["name"].toString() == name)
					return PoseSuccess(entry);
				entry["name"] = name;
				poses[index] = entry;
			}
			else
			{
				QJsonObject recipe;
				if (action == "capture")
				{
					const QString error = CapturePoseRecipe(FindPoseTarget(args["save_id"].toString()), recipe);
					if (!error.isEmpty())
						return PoseError(error);
				}
				else
				{
					recipe = poses[index].toObject()["pose"].toObject();
					if (action == "mirror_clone")
					{
						const auto mirrored = MirrorNativePose(FindPoseTarget(args["save_id"].toString()), recipe);
						if (!mirrored.error.isEmpty())
							return mirrored;
						recipe = mirrored.value["pose"].toObject();
					}
				}
				entry = QJsonObject{{"id", QUuid::createUuid().toString(QUuid::WithoutBraces)}, {"name", name}, {"pose", recipe}};
				poses.append(entry);
			}
		}
		else
			return PoseError("Unknown pose library action.");

		PoseCatalog validated;
		if (!poses.isEmpty() && !PoseLibraryJson::Decode(PoseLibraryJson::Encode(poses), validated))
			return PoseError("Pose library exceeds limits or contains an invalid recipe.");
		CommitPoseLibrary(std::move(poses));
		return PoseSuccess(entry);
	}

	bool PoseLibraryEditorIdle()
	{
		return global::_app && global::frame_inline_target == null_ && global::_app->window_state == "" &&
			global::_app->window_busy == "" && !global::_app->timeline_playing &&
			!global::history_undo && !global::history_redo;
	}

	QString PoseLibraryTargetLabel(const QString& id)
	{
		const auto* tl = FindPoseTarget(id);
		if (!tl || tl->type == e_tl_type_MODEL_PART || tl->part_list == null_)
			return QString();
		List* list = FindList(tl->part_list);
		if (!list || list->vec.isEmpty())
			return QString();
		return tl->display_name.ToStr().QStr();
	}

	QString SelectedPoseLibraryTarget()
	{
		if (!global::_app || global::_app->timeline_playing || global::frame_inline_target != null_ ||
			global::tl_edit_amount != IntType(1) || global::tl_edit == null_)
			return QString();
		obj_timeline* tl = ObjTypeOpt(obj_timeline, global::tl_edit.ToInt());
		if (!tl || !tl->selected)
			return QString();
		if (tl->type == e_tl_type_MODEL_PART && tl->part_of != null_)
			tl = ObjTypeOpt(obj_timeline, tl->part_of.ToInt());
		QString model;
		QHash<QString, obj_timeline*> parts;
		return ReadPoseRig(tl, model, parts) ? tl->save_id.ToStr().QStr() : QString();
	}
}
