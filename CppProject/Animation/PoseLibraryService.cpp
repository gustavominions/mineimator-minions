#include "PoseLibraryService.hpp"
#include "PoseLibraryRuntime.hpp"
#include "NativeTimelineEdit.hpp"
#include <QHash>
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


	PoseActionResult ApplyNativePose(obj_timeline* root, const QJsonObject& pose, RealType frame)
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

		QJsonArray completed;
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
			completed.append(it.key());
		}
		return PoseSuccess(QJsonObject{{"save_id", root->save_id.ToStr().QStr()},
			{"frame", frame}, {"completed", completed}, {"undo_grouped", false}});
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
		if (action != "capture")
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
			return ApplyNativePose(FindPoseTarget(args["save_id"].toString()), poses[index].toObject()["pose"].toObject(), frame);
		}
		if (!PoseLibraryEditorIdle())
			return PoseError("Finish the current editor operation first.");
		QJsonObject entry;
		if (action == "delete")
		{
			entry = poses.takeAt(index).toObject();
		}
		else if (action == "capture" || action == "clone" || action == "rename")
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
					recipe = poses[index].toObject()["pose"].toObject();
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
