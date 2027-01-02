#include "Render/CameraLensService.hpp"
#include "Render/CameraFocusMath.hpp"
#include "AppHandler.hpp"
#include "AppWindow.hpp"
#include "Asset/DataStructure.hpp"
#include "Mcp/KeyframeBatch.hpp"
#include <QColor>
#include <QComboBox>
#include <QJsonArray>
#include <QMap>
#include <QSet>
#include <QDialog>
#include <QFormLayout>
#include <QLabel>
#include <QLineEdit>
#include <QPointer>
#include <QPushButton>
#include <QScopedValueRollback>
#include <QSignalBlocker>
#include <QTimer>
#include <QVBoxLayout>
#include <QHBoxLayout>
#include <QTableWidget>
#include <QStringList>

namespace CppProject::CameraLens
{
	namespace
	{
		bool Supports(const obj_timeline* camera)
		{
			return global::_app && camera && camera->type == e_tl_type_CAMERA;
		}

		obj_keyframe* Keyframe(obj_timeline* camera, double frame)
		{
			if (!Supports(camera) || !ValidKeyframeFrame(frame))
				return nullptr;
			if (const List* keys = FindList(camera->keyframe_list))
				for (const auto& entry : keys->vec)
					if (auto* key = ObjTypeOpt(obj_keyframe, entry.value.ToInt()))
						if (key->position.ToReal() == frame)
							return key;
			return nullptr;
		}

		struct Selection
		{
			struct TimelineEntry { obj_timeline* timeline; BoolType selected; VarType keyframe, count; };
			struct KeyEntry { obj_keyframe* key; BoolType selected; };
			QVector<TimelineEntry> timelines;
			QVector<KeyEntry> keys;
			VarType marker;
			bool restored = false;

			using Target = QPair<obj_timeline*, obj_keyframe*>;

			Selection(obj_timeline* target, obj_keyframe* key) : Selection(QVector<Target>{{target, key}}) {}

			explicit Selection(const QVector<Target>& targets)
			{
				marker = global::_app->timeline_marker;
				QSet<IntType> timelineIds, keyIds;
				for (const auto& target : targets)
				{
					timelineIds.insert(target.first->id);
					keyIds.insert(target.second->id);
				}
				withAll (obj_timeline, global::_app->id)
					if (self->selected || timelineIds.contains(self->id))
						timelines.push_back({static_cast<obj_timeline*>(Obj(self->id)), BoolType(self->selected),
							self->keyframe_select, self->keyframe_select_amount});
				withAll (obj_keyframe, global::_app->id)
					if (self->selected || keyIds.contains(self->id))
						keys.push_back({static_cast<obj_keyframe*>(Obj(self->id)), BoolType(self->selected)});
				for (const auto& entry : timelines)
				{
					entry.timeline->selected = false;
					entry.timeline->keyframe_select = null_;
					entry.timeline->keyframe_select_amount = IntType(0);
				}
				for (const auto& entry : keys)
					entry.key->selected = false;
				for (const auto& target : targets)
				{
					target.first->selected = true;
					target.first->keyframe_select = target.second->id;
					target.first->keyframe_select_amount = IntType(1);
					target.second->selected = true;
				}
			}

			void restore()
			{
				if (restored)
					return;
				for (const auto& entry : timelines)
				{
					entry.timeline->selected = entry.selected;
					entry.timeline->keyframe_select = entry.keyframe;
					entry.timeline->keyframe_select_amount = entry.count;
				}
				for (const auto& entry : keys)
					entry.key->selected = entry.selected;
				global::_app->timeline_marker = marker;
				restored = true;
			}

			~Selection() { restore(); }
		};

		bool Editable(obj_timeline* camera, double frame)
		{
			return Supports(camera) && camera->animated && !camera->lock && Keyframe(camera, frame) &&
				global::frame_inline_target == null_ && global::_app->window_state == "" &&
				global::_app->window_busy == "" && !global::_app->timeline_playing &&
				!global::history_undo && !global::history_redo;
		}

		obj_keyframe* FindKeyframe(obj_timeline* timeline, double frame)
		{
			if (!timeline || !ValidKeyframeFrame(frame))
				return nullptr;
			if (const List* keys = FindList(timeline->keyframe_list))
				for (const auto& item : keys->vec)
					if (auto* key = ObjTypeOpt(obj_keyframe, item.value.ToInt()))
						if (key->position.ToReal() == frame)
							return key;
			return nullptr;
		}

		obj_timeline* DirectCameraEffect(obj_timeline* camera, IntType effectType)
		{
			if (!Supports(camera))
				return nullptr;
			obj_timeline* effect = nullptr;
			if (const auto* children = FindList(camera->tree_list))
				for (const auto& item : children->vec)
					if (auto* child = ObjTypeOpt(obj_timeline, item.value.ToInt());
						child && child->parent == camera->id && child->type == e_tl_type_CAMERA_EFFECT &&
						child->camera_effect_type == effectType)
					{
						if (effect)
							return nullptr;
						effect = child;
					}
			return effect;
		}

		obj_timeline* FocusEffect(obj_timeline* camera, QString& error)
		{
			if (!Supports(camera))
			{
				error = "Camera timeline not found.";
				return nullptr;
			}
			tl_camera_effects_get(ScopeAny(camera->id));
			if (camera->camera_effect_enabled.Value(e_cam_fx_SHAKE) > 0)
			{
				error = "Disable camera shake before focusing to a target.";
				return nullptr;
			}
			if (!(camera->camera_effect_enabled.Value(e_cam_fx_DOF) > 0) ||
				camera->camera_effect_scope.Value(e_cam_fx_DOF) != camera->id)
			{
				error = "Attach and enable a depth-of-field effect on this camera.";
				return nullptr;
			}
			obj_timeline* result = nullptr;
			withAll (obj_timeline, global::_app->id)
			{
				if (self->type != e_tl_type_CAMERA_EFFECT || self->camera_effect_type != e_cam_fx_DOF ||
					!self->value_inherit.Value(e_value_VISIBLE) || self->hide > 0)
					continue;
				VarType parent = self->parent;
				while (parent != null_ && parent != global::_app->id)
				{
					auto* ancestor = ObjTypeOpt(obj_timeline, parent.ToInt());
					if (!ancestor)
						break;
					if (ancestor->type == e_tl_type_CAMERA)
						break;
					parent = ancestor->parent;
				}
				if (parent != camera->id)
					continue;
				if (result || self->parent != camera->id)
				{
					error = "Use exactly one active direct depth-of-field child on this camera.";
					return nullptr;
				}
				result = static_cast<obj_timeline*>(Obj(self->id));
			}
			if (!result)
				error = "Active depth-of-field effect not found.";
			return result;
		}

		CameraFocus::Point FocusPoint(VecType v)
		{
			return {v.Real(X_), v.Real(Y_), v.Real(Z_)};
		}

		bool FocusContext(obj_timeline* camera, obj_timeline* target, FocusReading& out,
			obj_timeline*& effect, obj_keyframe*& key, QString& error, bool edit)
		{
			if (!global::_app || !target || target == camera || target->type == e_tl_type_CAMERA_EFFECT ||
				target->type == e_tl_type_AUDIO_TRACK || target->type == e_tl_type_MODIFIER ||
				global::_app->timeline_playing || global::_app->window_state != "" ||
				global::_app->window_busy != "" || global::frame_inline_target != null_ ||
				global::history_undo || global::history_redo)
			{
				error = "Choose a spatial target while the editor is idle and playback is paused.";
				return false;
			}
			effect = FocusEffect(camera, error);
			if (!effect)
				return false;
			const double frame = global::_app->timeline_marker.ToReal();
			key = FindKeyframe(effect, frame);
			if (!effect->animated || !key || (edit && (camera->lock || effect->lock)))
			{
				error = edit ? "Choose an unlocked existing depth-of-field keyframe at the current marker." :
					"Choose an existing depth-of-field keyframe at the current marker.";
				return false;
			}
			const VecType origin = point3D_copy(camera->world_pos);
			const VecType forward = point3D_mul_matrix(point3D(IntType(0), IntType(1), IntType(0)), camera->matrix);
			const auto depth = CameraFocus::OpticalDepth(FocusPoint(origin), FocusPoint(forward),
				FocusPoint(point3D_copy(target->world_pos)));
			if (!depth || *depth > RealType(global::_app->project_render_distance))
			{
				error = "Target pivot must be in front of the camera and inside the render distance.";
				return false;
			}
			const double nativeDepth = RealType(round(RealType(*depth)));
			if (!(nativeDepth > 0) ||
				tl_value_clamp_constraint(ScopeAny(effect->id), e_value_CAM_FX_DOF_DEPTH,
					tl_value_clamp(e_value_CAM_FX_DOF_DEPTH, RealType(nativeDepth))).ToReal() != nativeDepth)
			{
				error = "Target depth is outside native depth-of-field limits.";
				return false;
			}
			out = {frame, *depth, nativeDepth, key->value.Value(e_value_CAM_FX_DOF_DEPTH).ToReal()};
			error.clear();
			return true;
		}

		bool CutHasModifiers(const obj_timeline* camera)
		{
			if (camera->value.Value(e_value_MODIFIER_FRAMESKIP) > 0)
				return true;
			if (const List* children = FindList(camera->tree_list))
				for (const auto& entry : children->vec)
					if (const auto* child = ObjTypeOpt(obj_timeline, entry.value.ToInt());
						child && child->type == e_tl_type_MODIFIER && child->parent == camera->id)
						return true;
			return false;
		}

		bool CutTargets(double frame, QVector<Selection::Target>& targets, QString& error, bool edit)
		{
			if (!global::_app || !ValidKeyframeFrame(frame))
			{
				error = "Choose an existing integer camera keyframe.";
				return false;
			}
			const auto* list = FindList(global::_app->project_timeline_list);
			if (!list)
			{
				error = "No camera timelines.";
				return false;
			}
			for (const auto& entry : list->vec)
			{
				auto* camera = ObjTypeOpt(obj_timeline, entry.value.ToInt());
				if (!Supports(camera))
					continue;
				auto* key = Keyframe(camera, frame);
				if (camera->parent != global::_app->id || camera->hide > 0 ||
					!camera->animated || CutHasModifiers(camera) || !key ||
					(edit && !Editable(camera, frame)))
				{
					error = edit ?
						"Every scene camera needs an unlocked animated root timeline, no hide flag or authored modifiers, and an existing keyframe at this frame; pause playback before editing." :
						"Every scene camera needs an animated root timeline, no hide flag or authored modifiers, and an existing keyframe at this frame.";
					return false;
				}
				targets.push_back({camera, key});
				if (targets.size() > MaxKeyframeBatch)
				{
					error = "Too many aligned camera keyframes.";
					return false;
				}
			}
			if (targets.size() < 2)
			{
				error = "Choose at least two aligned scene cameras.";
				return false;
			}
			return true;
		}

		QJsonObject CutJson(const QVector<Selection::Target>& targets, double frame, int changed)
		{
			QString authored, active;
			QJsonArray cameras, visible;
			for (const auto& target : targets)
			{
				const auto* camera = target.first;
				const bool shown = target.second->value.Value(e_value_VISIBLE) > 0;
				const QString id = camera->save_id.ToStr().QStr();
				if (shown)
				{
					visible.append(id);
					if (authored.isEmpty())
						authored = id;
				}
				if (active.isEmpty() && (shown || camera->selected))
					active = id;
				cameras.append(QJsonObject{{"camera_save_id", id}, {"name", camera->display_name.ToStr().QStr()},
					{"visible", shown}, {"selected", bool(camera->selected)}});
			}
			return QJsonObject{{"frame", frame}, {"changed", changed},
				{"authored_camera_save_id", authored.isEmpty() ? QJsonValue(QJsonValue::Null) : QJsonValue(authored)},
				{"native_camera_with_current_selection", active.isEmpty() ? QJsonValue(QJsonValue::Null) : QJsonValue(active)},
				{"selection_override", authored != active}, {"visible_camera_save_ids", visible}, {"cameras", cameras}};
		}

		class ShotListDialog final : public QDialog
		{
		public:
			explicit ShotListDialog(QWidget* parent) : QDialog(parent, Qt::Tool)
			{
				setAttribute(Qt::WA_DeleteOnClose);
				setWindowTitle("Camera cut sheet");
				setObjectName("cameraShotListDialog");
				auto* layout = new QVBoxLayout(this);
				auto* help = new QLabel("Authored camera keyframes only. Unaligned keys and selection overrides are shown; interpolated intervals are not evaluated.", this);
				help->setWordWrap(true);
				layout->addWidget(help);
				table = new QTableWidget(0,5,this);
				table->setObjectName("cameraShotListRows");
				table->setHorizontalHeaderLabels({"Frame","Status","Visible cameras","Native preview","Missing keys"});
				table->setEditTriggers(QAbstractItemView::NoEditTriggers);
				table->setSelectionBehavior(QAbstractItemView::SelectRows);
				table->setSelectionMode(QAbstractItemView::SingleSelection);
				layout->addWidget(table);
				status = new QLabel(this);
				status->setObjectName("cameraShotListStatus");
				status->setWordWrap(true);
				layout->addWidget(status);
				auto* buttons = new QHBoxLayout;
				previous = new QPushButton("Previous",this);
				previous->setObjectName("cameraShotListPrevious");
				next = new QPushButton("Next",this);
				next->setObjectName("cameraShotListNext");
				auto* refresh = new QPushButton("Refresh",this);
				refresh->setObjectName("cameraShotListRefresh");
				buttons->addWidget(previous);
				buttons->addWidget(next);
				buttons->addWidget(refresh);
				go = new QPushButton("Go to selected frame",this);
				go->setObjectName("cameraShotListGo");
				go->setToolTip("Move the paused timeline marker without changing the selected cameras or the pinned lens key.");
				buttons->addWidget(go);
				previewCut = new QPushButton("Preview cut (clear selection)",this);
				previewCut->setObjectName("cameraShotListPreviewCut");
				previewCut->setToolTip("Go to an exclusive aligned cut and clear all selected timelines and keys so native preview uses its authored camera.");
				buttons->addWidget(previewCut);
				layout->addLayout(buttons);
				connect(previous,&QPushButton::clicked,this,[this] { offset=std::max(0,offset-PageSize); Refresh(); });
				connect(next,&QPushButton::clicked,this,[this] { offset+=PageSize; Refresh(); });
				connect(refresh,&QPushButton::clicked,this,[this] { Refresh(); });
				connect(table,&QTableWidget::itemSelectionChanged,this,[this] {
					const int row=table->currentRow();
					const auto* cell=row>=0 && !table->selectedItems().isEmpty() ? table->item(row,0) : nullptr;
					go->setEnabled(cell != nullptr);
					previewCut->setEnabled(cell && !cell->data(Qt::UserRole).toString().isEmpty());
				});
				connect(go,&QPushButton::clicked,this,[this] { Go(); });
				connect(previewCut,&QPushButton::clicked,this,[this] { Go(true); });
				resize(840,420);
				Refresh();
			}

		private:
			static QString Name(const QString& id)
			{
				if (id.isEmpty()) return "None";
				const VarType found = save_id_find(StringType(id));
				const auto* camera = ObjTypeOpt(obj_timeline, found.ToInt());
				return camera ? camera->display_name.ToStr().QStr() : id;
			}

			static QString Names(const QJsonArray& ids)
			{
				QStringList names;
				for (const auto& id : ids)
					names.append(Name(id.toString()));
				return names.join(", ");
			}

			void Go(bool previewAuthored = false)
			{
				if (!global::_app || load_active() || global::frame_inline_target != null_ ||
					global::_app->window_state != "" || global::_app->window_busy != "" ||
					global::_app->timeline_playing || global::history_undo || global::history_redo ||
					(previewAuthored && global::_app->timeline_move_obj != null_))
				{
					status->setText("Pause playback and finish the editor operation before going to a frame.");
					return;
				}
				const int index=table->currentRow();
				auto* cell=index>=0 && !table->selectedItems().isEmpty() ? table->item(index,0) : nullptr;
				bool ok=false;
				const double frame=cell ? cell->text().toDouble(&ok) : 0;
				if (!ok || !ValidKeyframeFrame(frame))
					return;
				QJsonObject current;
				QString error;
				if (!ReadCutSheet(offset, PageSize, current, error))
				{
					Refresh();
					return;
				}
				const auto frames=current["frames"].toArray();
				if (index>=frames.size() || frames[index].toObject()["frame"].toDouble(-1)!=frame)
				{
					Refresh();
					status->setText("Shot list changed. Select the current frame again.");
					return;
				}
				const auto row=frames[index].toObject();
				if (previewAuthored && (row["status"].toString() != "exclusive" ||
					cell->data(Qt::UserRole).toString().isEmpty() ||
					row["authored_camera_save_id"].toString() != cell->data(Qt::UserRole).toString()))
				{
					Refresh();
					status->setText("Authored cut changed. Select the current exclusive frame again.");
					return;
				}
				ScopeAny app(global::_app->id);
				if (previewAuthored)
				{
					tl_deselect_all();
					app_update_tl_edit(app);
				}
				global::_app->timeline_marker=RealType(frame);
				app_update_animate(app,false,null_,true);
				view_changed();
				if (previewAuthored)
				{
					Refresh();
					if (const auto* displayed=table->item(index,0); displayed && displayed->text().toDouble()==frame)
						table->selectRow(index);
					status->setText(QString("Authored cut preview at frame %1. Selection cleared; pinned lens key unchanged.").arg(frame));
				}
				else
					status->setText(QString("Timeline marker at frame %1. Camera selection and pinned lens key unchanged.").arg(frame));
			}

			void Refresh()
			{
				QJsonObject result;
				QString error;
				table->setRowCount(0);
				previous->setEnabled(false);
				next->setEnabled(false);
				go->setEnabled(false);
				previewCut->setEnabled(false);
				if (!ReadCutSheet(offset, PageSize, result, error))
				{
					status->setText(error);
					return;
				}
				const int total = result["total"].toInt();
				if (offset >= total && offset)
				{
					offset = total > 0 ? ((total-1)/PageSize)*PageSize : 0;
					Refresh();
					return;
				}
				const auto rows = result["frames"].toArray();
				table->setRowCount(rows.size());
				for (int i=0; i<rows.size(); ++i)
				{
					const auto row = rows[i].toObject();
					QString preview = row.contains("native_camera_with_current_selection") ?
						Name(row["native_camera_with_current_selection"].toString()) : "Unavailable";
					if (row["selection_override"].toBool()) preview += " (selection override)";
					const QString values[]{QString::number(row["frame"].toDouble(),'g',17),row["status"].toString(),
						Names(row["visible_camera_save_ids"].toArray()),preview,Names(row["missing_camera_save_ids"].toArray())};
					for (int c=0; c<5; ++c)
						table->setItem(i,c,new QTableWidgetItem(values[c]));
					if (row["status"].toString() == "exclusive")
						table->item(i,0)->setData(Qt::UserRole,row["authored_camera_save_id"].toString());
				}
				table->resizeColumnsToContents();
				status->setText(QString("%1-%2 of %3 authored frames").arg(rows.isEmpty() ? 0 : offset+1)
					.arg(offset+rows.size()).arg(total));
				previous->setEnabled(offset>0);
				next->setEnabled(!result["next_offset"].isNull());
			}

			static constexpr int PageSize=8;
			int offset=0;
			QTableWidget* table;
			QLabel* status;
			QPushButton* previous;
			QPushButton* next;
			QPushButton* go;
			QPushButton* previewCut;
		};

		class Editor final : public QDialog
		{
		public:
			Editor(obj_timeline* camera, double frame)
				: QDialog(App->mainWindow, Qt::Tool), cameraId(camera->id),
				saveId(camera->save_id.ToStr().QStr()), frame(frame)
			{
				setAttribute(Qt::WA_DeleteOnClose);
				setWindowTitle("Camera lens and framing");
				setObjectName("cameraLensDialog");
				setModal(false);
				auto* layout = new QVBoxLayout(this);
				auto* target = new QLabel(camera->display_name.ToStr().QStr() + " / frame " + QString::number(frame, 'g', 17));
				layout->addWidget(target);
				auto* form = new QFormLayout;
				presets = new QComboBox;
				presets->setObjectName("cameraLensPreset");
				presets->addItem("Custom", 0);
				for (int mm : {24, 35, 50, 85, 135})
					presets->addItem(QString("%1 mm").arg(mm), mm);
				focal = new QLineEdit;
				focal->setObjectName("cameraLensFocal");
				sensor = new QLineEdit("24");
				sensor->setObjectName("cameraLensSensor");
				form->addRow("Lens preset", presets);
				form->addRow("Focal length (mm)", focal);
				form->addRow("Vertical sensor gate (mm)", sensor);
				layout->addLayout(form);
				preview = new QLabel;
				preview->setWordWrap(true);
				preview->setObjectName("cameraLensPreview");
				layout->addWidget(preview);
				auto* help = new QLabel("Native camera FOV is vertical. The sensor gate is an interpretation, not a separate saved camera property. Apply edits an existing camera keyframe.");
				help->setWordWrap(true);
				layout->addWidget(help);
				apply = new QPushButton("Apply lens");
				apply->setObjectName("cameraLensApply");
				layout->addWidget(apply);
				status = new QLabel;
				status->setWordWrap(true);
				status->setObjectName("cameraLensStatus");
				layout->addWidget(status);
				auto* applyKeys = new QPushButton("Apply lens to selected camera keys");
				applyKeys->setObjectName("cameraLensApplyKeys");
				layout->addWidget(applyKeys);
				connect(applyKeys, &QPushButton::clicked, this, [this] {
					bool focalOk = false, sensorOk = false;
					const double mm = focal->text().toDouble(&focalOk), gate = sensor->text().toDouble(&sensorOk);
					auto* camera = Target();
					if (!camera || !focalOk || !sensorOk)
					{
						status->setText("Enter finite positive lens and sensor values.");
						return;
					}
					QVector<LensTarget> targets;
					if (const auto* keys = FindList(camera->keyframe_list))
						for (const auto& entry : keys->vec)
							if (auto* key = ObjTypeOpt(obj_keyframe, entry.value.ToInt()); key && key->selected)
								targets.push_back({camera, key->position.ToReal(), mm, gate});
					QJsonObject result;
					QString error;
					if (!ApplyLenses(targets, result, error))
						status->setText(error);
					else
					{
						status->setText(QString("Lens saved to selected keys (%1 changed).").arg(result["changed"].toInt()));
						Reading authored;
						const auto desired = VerticalFov(mm, gate);
						if (desired && Read(camera, gate, this->frame, authored, error) && authored.verticalFov == *desired)
							RememberLens(authored.verticalFov);
					}
				});
				auto* exposure = new QLineEdit;
				exposureInput = exposure;
				exposure->setObjectName("cameraExposureStops");
				QJsonObject exposureReading;
				QString exposureError;
				if (ReadExposure(camera, frame, exposureReading, exposureError) && exposureReading["stops"].isDouble())
					exposure->setText(QString::number(exposureReading["stops"].toDouble(), 'g', 17));
				committedExposure = exposure->text();
				auto* exposureForm = new QFormLayout;
				exposureForm->addRow("Exposure (stops)", exposure);
				layout->addLayout(exposureForm);
				auto* exposureApply = new QPushButton("Apply exposure");
				exposureApply->setObjectName("cameraExposureApply");
				layout->addWidget(exposureApply);
				auto* exposureStatus = new QLabel("Requires an existing direct light-management effect keyframe.");
				exposureStatus->setObjectName("cameraExposureStatus");
				exposureStatus->setWordWrap(true);
				layout->addWidget(exposureStatus);
				connect(exposureApply, &QPushButton::clicked, this, [this, exposure, exposureStatus] {
					bool ok = false;
					const double stops = exposure->text().toDouble(&ok);
					QJsonObject result;
					QString error;
					if (!ok)
						exposureStatus->setText("Enter exposure from -8 to +8 stops.");
					else if (!ApplyExposures({{Target(), this->frame, stops}}, result, error))
						exposureStatus->setText(error);
					else
					{
						committedExposure = exposure->text();
						exposureStatus->setText(result["changed"].toInt() ? "Exposure saved to effect keyframe." : "Exposure is unchanged.");
					}
				});
				auto* exposureApplyKeys = new QPushButton("Apply exposure to selected effect keys");
				exposureApplyKeys->setObjectName("cameraExposureApplyKeys");
				exposureApplyKeys->setToolTip("Select keys on this camera's light-management effect. One undo restores the batch.");
				layout->addWidget(exposureApplyKeys);
				connect(exposureApplyKeys, &QPushButton::clicked, this, [this, exposure, exposureStatus] {
					bool ok = false;
					const double stops = exposure->text().toDouble(&ok);
					if (!ok)
					{
						exposureStatus->setText("Enter exposure from -8 to +8 stops.");
						return;
					}
					auto* camera = Target();
					QVector<ExposureTarget> targets;
					if (auto* effect = DirectCameraEffect(camera, e_cam_fx_LIGHT_MANAGEMENT))
						if (const auto* keys = FindList(effect->keyframe_list))
							for (const auto& entry : keys->vec)
								if (auto* key = ObjTypeOpt(obj_keyframe, entry.value.ToInt());
									key && key->timeline == effect->id && key->selected)
									targets.push_back({camera, key->position.ToReal(), stops});
					QJsonObject result;
					QString error;
					if (!ApplyExposures(targets, result, error))
						exposureStatus->setText(error);
					else
					{
						for (const auto& target : targets)
							if (target.frame == this->frame)
								committedExposure = exposure->text();
						exposureStatus->setText(QString("Exposure saved to selected effect keys (%1 changed).").arg(result["changed"].toInt()));
					}
				});
				auto* focusLabel = new QLabel("Focus at current marker (target pivot)");
				layout->addWidget(focusLabel);
				focusTarget = new QComboBox;
				focusTarget->setObjectName("cameraFocusTarget");
				layout->addWidget(focusTarget);
				focusApply = new QPushButton("Focus to target");
				focusApply->setObjectName("cameraFocusApply");
				RefreshFocusTargets();
				layout->addWidget(focusApply);
				focusStatus = new QLabel("Requires an enabled depth-of-field child and its existing keyframe.");
				focusStatus->setObjectName("cameraFocusStatus");
				focusStatus->setWordWrap(true);
				layout->addWidget(focusStatus);
				connect(focusTarget, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this](int index) {
					focusApply->setEnabled(index > 0);
				});
				connect(focusApply, &QPushButton::clicked, this, [this] {
					const QString sid = focusTarget->currentData().toString();
					const VarType id = save_id_find(StringType(sid));
					auto* object = id != null_ ? ObjTypeOpt(obj_timeline, id.ToInt()) : nullptr;
					FocusReading focus;
					QString failure;
					bool changed = false;
					if (!ApplyFocus(Target(), object, focus, changed, failure))
						focusStatus->setText(failure);
					else
						focusStatus->setText(QString("Depth %1 at frame %2 (%3)")
							.arg(focus.depth).arg(focus.frame).arg(changed ? "saved" : "unchanged"));
				});
				auto* bokeh = new QComboBox;
				bokehPreset = bokeh;
				bokeh->setObjectName("cameraBokehShape");
				bokeh->addItem("Custom", -1);
				bokeh->addItem("Circular", 0);
				bokeh->addItem("Pentagon", 5);
				bokeh->addItem("Hexagon", 6);
				bokeh->addItem("Octagon", 8);
				QJsonObject dofReading;
				QString dofError;
				if (ConfigureDof(camera, frame, {}, dofReading, dofError))
				{
					const int index = bokeh->findData(dofReading["blades"].toInt());
					if (index >= 0)
						bokeh->setCurrentIndex(index);
				}
				committedBokeh = bokeh->currentIndex();
				auto* bokehForm = new QFormLayout;
				bokehForm->addRow("Bokeh shape", bokeh);
				layout->addLayout(bokehForm);
				auto* bokehApply = new QPushButton("Apply bokeh shape");
				bokehApply->setObjectName("cameraBokehApply");
				layout->addWidget(bokehApply);
				auto* bokehStatus = new QLabel("Requires an existing depth-of-field effect keyframe.");
				bokehStatus->setObjectName("cameraBokehStatus");
				bokehStatus->setWordWrap(true);
				layout->addWidget(bokehStatus);
				connect(bokehApply, &QPushButton::clicked, this, [this, bokeh, bokehStatus] {
					const int blades = bokeh->currentData().toInt();
					QJsonObject result;
					QString error;
					if (blades < 0)
						bokehStatus->setText("Choose a bokeh shape preset.");
					else if (!ConfigureDof(Target(), this->frame, QJsonObject{{"blades", blades}}, result, error))
						bokehStatus->setText(error);
					else
					{
						committedBokeh = bokeh->currentIndex();
						bokehStatus->setText(result["changed"].toBool() ? "Bokeh shape saved." : "Bokeh shape is unchanged.");
					}
				});
				auto* cut = new QPushButton("Show only this camera at keyframe");
				cut->setObjectName("cameraCutApply");
				layout->addWidget(cut);
				auto* cutStatus = new QLabel("Requires aligned existing keyframes on every unlocked root camera. Selected hidden cameras can still override native preview.");
				cutStatus->setWordWrap(true);
				cutStatus->setObjectName("cameraCutStatus");
				layout->addWidget(cutStatus);
				connect(cut, &QPushButton::clicked, this, [this, cutStatus] {
					QJsonObject result;
					QString error;
					if (!ApplyCut(Target(), this->frame, result, error))
						cutStatus->setText(error);
					else
						cutStatus->setText(QString("Cut authored at frame %1 (%2 changed)%3")
							.arg(this->frame).arg(result["changed"].toInt())
							.arg(result["selection_override"].toBool() ? ". Current camera selection overrides preview." : ""));
				});
				auto* shotList = new QPushButton("Open camera cut sheet");
				shotList->setObjectName("cameraShotListOpen");
				layout->addWidget(shotList);
				connect(shotList,&QPushButton::clicked,this,[this] {
					if (auto* existing = findChild<QDialog*>("cameraShotListDialog"))
					{
						existing->show();
						existing->raise();
					}
					else
						(new ShotListDialog(this))->show();
				});
				Reading reading;
				QString error;
				if (Read(camera, DefaultSensorHeight, frame, reading, error) ||
					Read(camera, DefaultSensorHeight, std::nullopt, reading, error))
				{
					focal->setText(QString::number(reading.focal, 'g', 17));
					RememberLens(reading.verticalFov);
				}
				else
				{
					committedFocal = focal->text();
					committedSensor = sensor->text();
				}
				connect(presets, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this](int index) {
					const int mm = presets->itemData(index).toInt();
					if (mm > 0)
						focal->setText(QString::number(mm));
				});
				connect(focal, &QLineEdit::textEdited, this, [this] {
					const QSignalBlocker block(presets);
					presets->setCurrentIndex(0);
				});
				connect(focal, &QLineEdit::textChanged, this, [this] { Preview(); });
				connect(sensor, &QLineEdit::textChanged, this, [this] { Preview(); });
				connect(apply, &QPushButton::clicked, this, [this] {
					bool focalOk = false, sensorOk = false, changed = false;
					const double mm = focal->text().toDouble(&focalOk), gate = sensor->text().toDouble(&sensorOk);
					Reading result;
					QString error;
					if (!focalOk || !sensorOk)
						status->setText("Enter finite positive lens and sensor values.");
					else if (!Apply(Target(), this->frame, mm, gate, result, changed, error))
						status->setText(error);
					else
					{
						status->setText(changed ? "Lens saved to camera keyframe." : "Lens is unchanged.");
						RememberLens(result.verticalFov);
					}
					Preview();
				});
				Preview();
			}

			bool Matches(obj_timeline* camera, double requestedFrame) const
			{
				return Target() == camera && requestedFrame == frame;
			}

			void RefreshLens()
			{
				if (focal->text() == committedFocal && sensor->text() == committedSensor)
				{
					bool ok = false;
					const double gate = sensor->text().toDouble(&ok);
					Reading current;
					QString error;
					if (ok && Read(Target(), gate, frame, current, error) &&
						(!committedFov || current.verticalFov != *committedFov))
					{
						const QSignalBlocker block(presets);
						presets->setCurrentIndex(0);
						focal->setText(QString::number(current.focal, 'g', 17));
						RememberLens(current.verticalFov);
					}
				}
				RefreshEffects();
				RefreshFocusTargets();
				Preview();
			}

		private:
			void RefreshFocusTargets()
			{
				const QString selected = focusTarget->currentData().toString();
				const QSignalBlocker block(focusTarget);
				focusTarget->clear();
				focusTarget->addItem("Choose a target", QString());
				const auto* camera = Target();
				if (camera)
					if (const auto* timelines = FindList(global::_app->project_timeline_list))
						for (const auto& item : timelines->vec)
							if (const auto* tl = ObjTypeOpt(obj_timeline, item.value.ToInt()))
								if (tl != camera && tl->type != e_tl_type_CAMERA_EFFECT &&
									tl->type != e_tl_type_AUDIO_TRACK && tl->type != e_tl_type_MODIFIER)
									focusTarget->addItem(tl->display_name.ToStr().QStr(), tl->save_id.ToStr().QStr());
				const int index = focusTarget->findData(selected);
				focusTarget->setCurrentIndex(index < 0 ? 0 : index);
				focusApply->setEnabled(index > 0);
			}

			void RefreshEffects()
			{
				QJsonObject reading;
				QString error;
				if (exposureInput->text() == committedExposure)
				{
					const QString value = ReadExposure(Target(), frame, reading, error) && reading["stops"].isDouble() ?
						QString::number(reading["stops"].toDouble(), 'g', 17) : QString();
					exposureInput->setText(value);
					committedExposure = value;
				}
				if (bokehPreset->currentIndex() == committedBokeh)
				{
					const int index = ConfigureDof(Target(), frame, {}, reading, error) ?
						bokehPreset->findData(reading["blades"].toInt()) : -1;
					bokehPreset->setCurrentIndex(index < 0 ? 0 : index);
					committedBokeh = bokehPreset->currentIndex();
				}
			}

			void RememberLens(double fov)
			{
				committedFov = fov;
				committedFocal = focal->text();
				committedSensor = sensor->text();
			}

			obj_timeline* Target() const
			{
				auto* camera = ObjTypeOpt(obj_timeline, cameraId);
				return Supports(camera) && camera->save_id.ToStr().QStr() == saveId ? camera : nullptr;
			}

			void Preview()
			{
				bool focalOk = false, sensorOk = false;
				const double mm = focal->text().toDouble(&focalOk), gate = sensor->text().toDouble(&sensorOk);
				const auto vertical = focalOk && sensorOk ? VerticalFov(mm, gate) : std::nullopt;
				Reading reading;
				QString error;
				const bool exact = Read(Target(), gate, frame, reading, error);
				const bool readable = exact || Read(Target(), gate, std::nullopt, reading, error);
				if (!vertical || !readable)
				{
					preview->setText("Lens outside native camera range.");
					apply->setEnabled(false);
					return;
				}
				const auto horizontal = HorizontalFov(*vertical, reading.width / reading.height);
				if (!horizontal)
				{
					preview->setText("Invalid camera aspect ratio.");
					apply->setEnabled(false);
					return;
				}
				preview->setText(QString("Vertical FOV %1 deg | Horizontal FOV %2 deg (%3 × %4)")
					.arg(*vertical, 0, 'f', 5).arg(*horizontal, 0, 'f', 3).arg(reading.width).arg(reading.height));
				const bool editable = exact && Editable(Target(), frame);
				apply->setEnabled(editable);
				if (!editable)
					status->setText("Choose an unlocked existing camera keyframe while playback is paused.");
			}

			IntType cameraId;
			QString saveId;
			double frame;
			std::optional<double> committedFov;
			QString committedFocal, committedSensor, committedExposure;
			int committedBokeh = 0;
			QLineEdit* exposureInput = nullptr;
			QComboBox* bokehPreset = nullptr;
			QComboBox* presets = nullptr;
			QLineEdit* focal = nullptr;
			QLineEdit* sensor = nullptr;
			QLabel* preview = nullptr;
			QLabel* status = nullptr;
			QPushButton* apply = nullptr;
			QComboBox* focusTarget = nullptr;
			QPushButton* focusApply = nullptr;
			QLabel* focusStatus = nullptr;
		};

		QPointer<Editor> editor;
		quint64 generation = 0;
	}

	bool Read(obj_timeline* camera, double sensorHeight, std::optional<double> frame,
		Reading& out, QString& error)
	{
		if (!Supports(camera) || !Positive(sensorHeight))
		{
			error = "Choose a camera and positive finite sensor height.";
			return false;
		}
		auto* key = frame ? Keyframe(camera, *frame) : nullptr;
		if (frame && !key)
		{
			error = "Camera keyframe not found.";
			return false;
		}
		const auto value = [&](IntType channel) -> VarType {
			return key ? key->value.Value(channel) : camera->value.Value(channel);
		};
		Reading candidate;
		candidate.frame = frame ? *frame : global::_app->timeline_marker.ToReal();
		candidate.keyframe = key != nullptr || Keyframe(camera, candidate.frame) != nullptr;
		candidate.sensorHeight = sensorHeight;
		candidate.verticalFov = value(e_value_CAM_FOV).ToReal();
		if (value(e_value_CAM_SIZE_USE_PROJECT) > 0)
		{
			candidate.width = RealType(global::_app->project_video_width);
			candidate.height = RealType(global::_app->project_video_height);
		}
		else
		{
			candidate.width = value(e_value_CAM_WIDTH).ToReal();
			candidate.height = value(e_value_CAM_HEIGHT).ToReal();
		}
		const auto focal = EquivalentFocal(candidate.verticalFov, sensorHeight);
		const auto horizontal = Positive(candidate.width) && Positive(candidate.height) ?
			HorizontalFov(candidate.verticalFov, candidate.width / candidate.height) : std::nullopt;
		if (!focal || !horizontal)
		{
			error = "Invalid native camera FOV or dimensions.";
			return false;
		}
		candidate.focal = *focal;
		candidate.horizontalFov = *horizontal;
		out = candidate;
		error.clear();
		return true;
	}

	struct EffectField
	{
		const char* name;
		IntType channel;
		double minimum, maximum;
		bool integer;
		bool color = false;
	};

	static bool ConfigureEffectFields(obj_timeline* camera, double frame, const QJsonObject& edits, QJsonObject& out,
		QString& error, IntType type, const QString& label, const EffectField* fields, int fieldCount)
	{
		auto* effect = DirectCameraEffect(camera, type);
		auto* key = effect ? FindKeyframe(effect, frame) : nullptr;
		if (!key)
		{
			error = "Choose an existing keyframe on one direct " + label + " camera effect.";
			return false;
		}
		if (!edits.isEmpty() && (!global::_app || load_active() || camera->lock || effect->lock || !effect->animated ||
			global::frame_inline_target != null_ || global::_app->window_state != "" || global::_app->window_busy != "" ||
			global::_app->timeline_playing || global::history_undo || global::history_redo))
		{
			error = "Choose an unlocked effect keyframe in an idle editor.";
			return false;
		}
		ArrType vids, previous, next;
		int accepted = 0;
		for (int n = 0; n < fieldCount; ++n)
		{
			const auto& field = fields[n];
			if (!edits.contains(field.name))
				continue;
			++accepted;
			const QJsonValue input = edits[field.name];
			VarType value;
			if (field.color)
			{
				const QString hex = input.toString();
				const QColor color(hex);
				if (!input.isString() || hex.size() != 7 || !hex.startsWith('#') || !color.isValid())
				{
					error = "Invalid native effect color: " + QString(field.name);
					return false;
				}
				value = IntType(color.red() | (color.green() << 8) | (color.blue() << 16));
			}
			else
			{
				const double number = input.toDouble();
				if (!input.isDouble() || !std::isfinite(number) || number < field.minimum || number > field.maximum ||
					(field.integer && number != std::floor(number)))
				{
					error = "Invalid native " + label + " value: " + QString(field.name);
					return false;
				}
				const double previousValue = key->value.Value(field.channel).ToReal();
				value = RealType(number == previousValue ? previousValue : std::round(number * 100000.0) / 100000.0);
			}
			if (tl_value_clamp_constraint(ScopeAny(effect->id), field.channel,
				tl_value_clamp(field.channel, value)).ToReal() != value.ToReal())
			{
				error = "Camera effect value is outside native limits.";
				return false;
			}
			if (key->value.Value(field.channel).ToReal() != value.ToReal())
			{
				vids.Append(field.channel);
				previous.Append(key->value.Value(field.channel));
				next.Append(value);
			}
		}
		if (accepted != edits.size())
		{
			error = "Unknown " + label + " field.";
			return false;
		}
		const bool changed = vids.Size() > 0;
		if (changed)
		{
			const IntType index = ds_list_find_index(effect->keyframe_list, key->id);
			if (index < 0)
			{
				error = "Camera effect keyframe is missing from native list.";
				return false;
			}
			ScopeAny app(global::_app->id);
			QScopedValueRollback<BoolType> separate(global::history_separate, true);
			const IntType historyId = history_set(app, ID_tl_value_set);
			auto* history = static_cast<obj_history*>(Obj(historyId));
			history->par_script = ID_tl_value_set;
			history->tl_set_amount = 0;
			history->kf_add_amount = 0;
			history->kf_set_amount = 1;
			history->value = vids;
			history->par_set_amount = vids.Size();
			history->par_set_n = vids.Size();
			history->kf_set_tl_save_id.Append(save_id_get(effect->id));
			history->kf_set_index.Append(index);
			history->kf_set_created.Append(false);
			history->kf_set_old_value.Append(previous);
			history->kf_set_new_value.Append(next);
			global::history_data = historyId;
			{
				QScopedValueRollback<BoolType> redo(global::history_redo, true);
				tl_value_set(app);
			}
			global::_app->project_changed = true;
			view_changed();
		}
		out = QJsonObject{{"camera_save_id", camera->save_id.ToStr().QStr()}, {"effect_save_id", effect->save_id.ToStr().QStr()},
			{"frame", frame}, {"changed", changed}};
		for (int n = 0; n < fieldCount; ++n)
		{
			const auto& field = fields[n];
			const VarType value = key->value.Value(field.channel);
			if (field.color)
			{
				const IntType bgr = value.ToInt();
				out[field.name] = QColor(bgr & 255, (bgr >> 8) & 255, (bgr >> 16) & 255).name().toUpper();
			}
			else
				out[field.name] = value.ToReal();
		}
		error.clear();
		return true;
	}

	bool ConfigureDof(obj_timeline* camera, double frame, const QJsonObject& edits, QJsonObject& out, QString& error)
	{
		const EffectField fields[]{
			{"depth", e_value_CAM_FX_DOF_DEPTH, 0, global::_app ? global::_app->project_render_distance.ToReal() : 0, false},
			{"range", e_value_CAM_FX_DOF_RANGE, 0, no_limit, false},
			{"fade_size", e_value_CAM_FX_DOF_FADE_SIZE, 0, no_limit, false},
			{"blur_size", e_value_CAM_FX_DOF_BLUR_SIZE, 0, 0.1, false},
			{"blur_ratio", e_value_CAM_FX_DOF_BLUR_RATIO, -1, 1, false},
			{"blades", e_value_CAM_FX_BLADE_AMOUNT, 0, 16, true},
			{"blade_angle", e_value_CAM_FX_BLADE_ANGLE, -no_limit, no_limit, false},
			{"blade_stretch", e_value_CAM_FX_BLADE_STRETCH, -1, 1, false}
		};
		return ConfigureEffectFields(camera, frame, edits, out, error, e_cam_fx_DOF, "depth-of-field", fields, sizeof fields / sizeof fields[0]);
	}

	bool ConfigureBloom(obj_timeline* camera, double frame, const QJsonObject& edits, QJsonObject& out, QString& error)
	{
		const EffectField fields[]{
			{"radius", e_value_CAM_FX_BLOOM_RADIUS, 0, no_limit / 100.0, false},
			{"intensity", e_value_CAM_FX_BLOOM_INTENSITY, 0, no_limit / 100.0, false},
			{"threshold", e_value_CAM_FX_BLOOM_THRESHOLD, 0, no_limit, false},
			{"transition", e_value_CAM_FX_BLOOM_TRANSITION, 0, no_limit, false},
			{"ratio", e_value_CAM_FX_BLOOM_RATIO, 0, 1, false},
			{"tint", e_value_CAM_FX_BLOOM_BLEND, 0, 0, false, true}
		};
		return ConfigureEffectFields(camera, frame, edits, out, error, e_cam_fx_BLOOM, "bloom", fields, sizeof fields / sizeof fields[0]);
	}

	bool ConfigureGrade(obj_timeline* camera, double frame, const QJsonObject& edits, QJsonObject& out, QString& error)
	{
		const EffectField fields[]{
			{"contrast", e_value_CAM_FX_CONTRAST, 0, no_limit, false},
			{"brightness", e_value_CAM_FX_BRIGHTNESS, -no_limit, no_limit, false},
			{"saturation", e_value_CAM_FX_SATURATION, 0, no_limit, false},
			{"vibrance", e_value_CAM_FX_VIBRANCE, 0, no_limit, false},
			{"color_burn", e_value_CAM_FX_COLOR_BURN, 0, 0, false, true}
		};
		return ConfigureEffectFields(camera, frame, edits, out, error, e_cam_fx_COLOR_CORRECTION, "color-correction", fields, sizeof fields / sizeof fields[0]);
	}

	bool ReadExposure(obj_timeline* camera, double frame, QJsonObject& out, QString& error)
	{
		auto* effect = DirectCameraEffect(camera, e_cam_fx_LIGHT_MANAGEMENT);
		auto* key = effect ? FindKeyframe(effect, frame) : nullptr;
		if (!key)
		{
			error = "Choose an existing keyframe on one direct light-management camera effect.";
			return false;
		}
		const double value = key->value.Value(e_value_CAM_FX_EXPOSURE).ToReal();
		if (!std::isfinite(value) || value < 0)
		{
			error = "Invalid native camera exposure.";
			return false;
		}
		out = QJsonObject{{"camera_save_id", camera->save_id.ToStr().QStr()}, {"effect_save_id", effect->save_id.ToStr().QStr()},
			{"frame", frame}, {"multiplier", value}, {"stops", value > 0 ? QJsonValue(std::log2(value)) : QJsonValue(QJsonValue::Null)}};
		error.clear();
		return true;
	}

	bool ApplyExposures(const QVector<ExposureTarget>& inputs, QJsonObject& out, QString& error)
	{
		if (inputs.isEmpty() || inputs.size() > MaxKeyframeBatch || !global::_app || load_active() ||
			global::frame_inline_target != null_ || global::_app->window_state != "" || global::_app->window_busy != "" ||
			global::_app->timeline_playing || global::history_undo || global::history_redo)
		{
			error = "Choose 1 to 256 existing exposure keyframes in an idle editor.";
			return false;
		}
		struct Target
		{
			obj_timeline* camera;
			obj_timeline* effect;
			obj_keyframe* key;
			IntType index;
			double previous, next, requested;
		};
		QVector<Target> targets;
		QSet<IntType> seen;
		int changed = 0;
		for (const auto& input : inputs)
		{
			auto* effect = DirectCameraEffect(input.camera, e_cam_fx_LIGHT_MANAGEMENT);
			auto* key = effect ? FindKeyframe(effect, input.frame) : nullptr;
			if (!key || input.camera->lock || effect->lock || !effect->animated ||
				seen.contains(key->id) || !std::isfinite(input.stops) || input.stops < -8 || input.stops > 8)
			{
				error = "Choose distinct existing unlocked light-management keyframes and exposure from -8 to +8 stops.";
				return false;
			}
			const IntType index = ds_list_find_index(effect->keyframe_list, key->id);
			const double previous = key->value.Value(e_value_CAM_FX_EXPOSURE).ToReal();
			const double value = previous > 0 && input.stops == std::log2(previous) ?
				previous : std::round(std::exp2(input.stops) * 100000.0) / 100000.0;
			if (index < 0 || !std::isfinite(previous) || previous < 0 ||
				tl_value_clamp_constraint(ScopeAny(effect->id), e_value_CAM_FX_EXPOSURE,
					tl_value_clamp(e_value_CAM_FX_EXPOSURE, RealType(value))).ToReal() != value)
			{
				error = "Exposure outside native value limits.";
				return false;
			}
			seen.insert(key->id);
			targets.push_back({input.camera, effect, key, index, previous, value, input.stops});
			changed += previous != value;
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
			history->value = ArrType::From({ IntType(e_value_CAM_FX_EXPOSURE) });
			history->par_set_amount = 1;
			history->par_set_n = 1;
			for (const auto& target : targets)
			{
				if (target.previous == target.next)
					continue;
				history->kf_set_tl_save_id.Append(save_id_get(target.effect->id));
				history->kf_set_index.Append(target.index);
				history->kf_set_created.Append(false);
				history->kf_set_old_value.Append(ArrType::From({ RealType(target.previous) }));
				history->kf_set_new_value.Append(ArrType::From({ RealType(target.next) }));
			}
			global::history_data = historyId;
			{
				QScopedValueRollback<BoolType> redo(global::history_redo, true);
				tl_value_set(app);
			}
			global::_app->project_changed = true;
			view_changed();
		}
		QJsonArray rows;
		for (const auto& target : targets)
			rows.append(QJsonObject{{"camera_save_id", target.camera->save_id.ToStr().QStr()},
				{"effect_save_id", target.effect->save_id.ToStr().QStr()}, {"frame", target.key->position.ToReal()},
				{"multiplier", target.next}, {"stops", std::log2(target.next)}, {"requested_stops", target.requested},
				{"changed", target.previous != target.next}});
		out = QJsonObject{{"changed", changed}, {"undo_grouped", true}, {"targets", rows}};
		error.clear();
		return true;
	}

	bool ApplyLenses(const QVector<LensTarget>& inputs, QJsonObject& out, QString& error)
	{
		if (inputs.isEmpty() || inputs.size() > MaxKeyframeBatch || load_active())
		{
			error = "Choose 1 to 256 existing camera keyframes in an idle editor.";
			return false;
		}
		struct Target
		{
			obj_timeline* camera;
			obj_keyframe* key;
			IntType index;
			Reading reading;
			double requested, previous;
			bool changed;
		};
		QVector<Target> targets;
		QSet<IntType> seen;
		int changed = 0;
		for (const auto& input : inputs)
		{
			if (!Positive(input.focal) || !Positive(input.sensorHeight) || !Editable(input.camera, input.frame))
			{
				error = "Choose unlocked existing camera keyframes and valid native lenses.";
				return false;
			}
			auto* key = Keyframe(input.camera, input.frame);
			const IntType index = ds_list_find_index(input.camera->keyframe_list, key->id);
			if (index < 0 || seen.contains(key->id))
			{
				error = "Camera keyframe is missing or duplicated.";
				return false;
			}
			seen.insert(key->id);
			Reading reading;
			if (!Read(input.camera, input.sensorHeight, input.frame, reading, error))
				return false;
			const auto fov = input.focal == reading.focal ? std::optional<double>(reading.verticalFov) :
				VerticalFov(input.focal, input.sensorHeight);
			if (!fov)
			{
				error = "Choose unlocked existing camera keyframes and valid native lenses.";
				return false;
			}
			if (tl_value_clamp_constraint(ScopeAny(input.camera->id), e_value_CAM_FOV,
				tl_value_clamp(e_value_CAM_FOV, RealType(*fov))).ToReal() != *fov)
			{
				error = "Lens is outside the camera's native value limits.";
				return false;
			}
			const double previous = reading.verticalFov;
			const auto focal = EquivalentFocal(*fov, input.sensorHeight);
			const auto horizontal = HorizontalFov(*fov, reading.width / reading.height);
			if (!focal || !horizontal)
			{
				error = "Invalid camera lens or framing.";
				return false;
			}
			reading.verticalFov = *fov;
			reading.focal = *focal;
			reading.horizontalFov = *horizontal;
			const bool differs = previous != *fov;
			targets.push_back({input.camera, key, index, reading, input.focal, previous, differs});
			changed += differs;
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
			history->value = ArrType::From({ IntType(e_value_CAM_FOV) });
			history->par_set_amount = 1;
			history->par_set_n = 1;
			for (const auto& target : targets)
			{
				if (!target.changed)
					continue;
				history->kf_set_tl_save_id.Append(save_id_get(target.camera->id));
				history->kf_set_index.Append(target.index);
				history->kf_set_created.Append(false);
				history->kf_set_old_value.Append(ArrType::From({ RealType(target.previous) }));
				history->kf_set_new_value.Append(ArrType::From({ RealType(target.reading.verticalFov) }));
			}
			global::history_data = historyId;
			{
				QScopedValueRollback<BoolType> redo(global::history_redo, true);
				tl_value_set(app);
			}
			global::_app->project_changed = true;
			view_changed();
		}
		QJsonArray rows;
		for (const auto& target : targets)
		{
			QJsonObject row = Json(target.reading);
			row["camera_save_id"] = target.camera->save_id.ToStr().QStr();
			row["requested_focal_length_mm"] = target.requested;
			row["changed"] = target.changed;
			rows.append(row);
		}
		out = QJsonObject{{"changed", changed}, {"undo_grouped", true}, {"targets", rows}};
		error.clear();
		return true;
	}

	bool Apply(obj_timeline* camera, double frame, double focal, double sensorHeight,
		Reading& out, bool& changed, QString& error)
	{
		changed = false;
		if (!Positive(focal) || !Positive(sensorHeight) || !Editable(camera, frame))
		{
			error = "Choose an unlocked existing camera keyframe and a lens within native FOV 1 to 170.";
			return false;
		}
		Reading before;
		if (!Read(camera, sensorHeight, frame, before, error))
			return false;
		const auto fov = focal == before.focal ? std::optional<double>(before.verticalFov) : VerticalFov(focal, sensorHeight);
		if (!fov)
		{
			error = "Choose an unlocked existing camera keyframe and a lens within native FOV 1 to 170.";
			return false;
		}
		auto* key = Keyframe(camera, frame);
		if (tl_value_clamp_constraint(ScopeAny(camera->id), e_value_CAM_FOV,
			tl_value_clamp(e_value_CAM_FOV, RealType(*fov))).ToReal() != *fov)
		{
			error = "Lens is outside the camera's native value limits.";
			return false;
		}
		if (before.verticalFov == *fov)
		{
			out = before;
			return true;
		}

		struct TargetMap
		{
			IntType id = ds_map_create();
			~TargetMap() { ds_map_destroy(id); }
		} targets;
		DsMap(targets.id)[camera->id] = camera->value.Value(e_value_CAM_FOV);
		DsMap(targets.id)[key->id] = RealType(*fov);
		Selection selection(camera, key);
		ScopeAny app(global::_app->id);
		tl_value_set_start(app, ID_action_tl_frame_cam_fov, false);
		tl_value_set(app, e_value_CAM_FOV, IntType(0), false, false, targets.id);
		{
			QScopedValueRollback<decltype(global::_app->timeline_record_keyframes)>
				record(global::_app->timeline_record_keyframes, false);
			tl_value_set_done();
		}
		selection.restore();
		tl_update_values(ScopeAny(camera->id));
		tl_update_matrix(ScopeAny(camera->id));
		tl_update_matrix(app);
		app_update_tl_edit(app);
		global::_app->project_changed = true;
		render_world_changed();
		view_changed();
		changed = true;
		return Read(camera, sensorHeight, frame, out, error);
	}

	QJsonObject Json(const Reading& state)
	{
		return QJsonObject{{"frame", state.frame}, {"keyframe", state.keyframe},
			{"sensor_height_mm", state.sensorHeight}, {"focal_length_mm", state.focal},
			{"vertical_fov", state.verticalFov}, {"horizontal_fov", state.horizontalFov},
			{"width", state.width}, {"height", state.height}};
	}

	bool ReadFocus(obj_timeline* camera, obj_timeline* target, FocusReading& out, QString& error)
	{
		obj_timeline* effect = nullptr;
		obj_keyframe* key = nullptr;
		return FocusContext(camera, target, out, effect, key, error, false);
	}

	bool ApplyFocus(obj_timeline* camera, obj_timeline* target, FocusReading& out, bool& changed, QString& error)
	{
		changed = false;
		obj_timeline* effect = nullptr;
		obj_keyframe* key = nullptr;
		if (!FocusContext(camera, target, out, effect, key, error, true))
			return false;
		if (out.depth == out.previousDepth)
			return true;

		struct TargetMap
		{
			IntType id = ds_map_create();
			~TargetMap() { ds_map_destroy(id); }
		} targets;
		DsMap(targets.id)[effect->id] = effect->value.Value(e_value_CAM_FX_DOF_DEPTH);
		DsMap(targets.id)[key->id] = RealType(out.depth);
		Selection selection(effect, key);
		ScopeAny app(global::_app->id);
		{
			QScopedValueRollback<decltype(global::camera_effect_type_edit)> fx(global::camera_effect_type_edit, e_cam_fx_DOF);
			tl_value_set_start(app, ID_action_tl_frame_cam_fx_dof_depth, false);
			tl_value_set(app, e_value_CAM_FX_DOF_DEPTH, IntType(0), false, false, targets.id);
			QScopedValueRollback<decltype(global::_app->timeline_record_keyframes)>
				record(global::_app->timeline_record_keyframes, false);
			tl_value_set_done();
		}
		selection.restore();
		tl_update_values(ScopeAny(effect->id));
		tl_update_matrix(ScopeAny(effect->id));
		tl_update_matrix(app);
		app_update_tl_edit(app);
		tl_camera_effects_reset();
		global::_app->project_changed = true;
		render_world_changed();
		view_changed();
		changed = true;
		return true;
	}

	QJsonObject Json(const FocusReading& state)
	{
		return QJsonObject{{"frame", state.frame}, {"optical_depth", state.opticalDepth},
			{"depth", state.depth}, {"previous_depth", state.previousDepth}};
	}

	bool ReadCutSheet(int offset, int limit, QJsonObject& out, QString& error)
	{
		if (!global::_app || offset < 0 || limit < 1 || limit > 32)
		{
			error = "Invalid camera cut sheet page.";
			return false;
		}
		const auto* list = FindList(global::_app->project_timeline_list);
		if (!list)
		{
			error = "No camera timelines.";
			return false;
		}
		QVector<obj_timeline*> cameras;
		QJsonArray cameraIds;
		QMap<double, QVector<Selection::Target>> frames;
		int inspected = 0;
		for (const auto& entry : list->vec)
		{
			auto* camera = ObjTypeOpt(obj_timeline, entry.value.ToInt());
			if (!Supports(camera))
				continue;
			if (camera->parent != global::_app->id || camera->hide > 0 || !camera->animated ||
				CutHasModifiers(camera) || cameras.size() >= MaxKeyframeBatch)
			{
				error = "Cut sheet requires up to 256 animated root cameras without hide flags or authored modifiers.";
				return false;
			}
			cameras.push_back(camera);
			cameraIds.append(camera->save_id.ToStr().QStr());
			const auto* keys = FindList(camera->keyframe_list);
			if (!keys)
				continue;
			for (const auto& item : keys->vec)
			{
				if (++inspected > 32768)
				{
					error = "Cut sheet exceeds 32768 authored camera keyframes.";
					return false;
				}
				auto* key = ObjTypeOpt(obj_keyframe, item.value.ToInt());
				if (!key || !ValidKeyframeFrame(key->position.ToReal()))
				{
					error = "Camera keyframe is not an existing integer frame.";
					return false;
				}
				auto& targets = frames[key->position.ToReal()];
				if (!targets.isEmpty() && targets.back().first == camera)
				{
					error = "Duplicate camera keyframe at one frame.";
					return false;
				}
				targets.push_back({camera, key});
			}
		}
		if (cameras.size() < 2)
		{
			error = "Choose at least two scene cameras.";
			return false;
		}

		QJsonArray rows;
		int index = 0;
		for (auto it = frames.cbegin(); it != frames.cend() && rows.size() < limit; ++it, ++index)
		{
			if (index < offset)
				continue;
			const auto& targets = it.value();
			if (targets.size() != cameras.size())
			{
				QJsonArray missing;
				int target = 0;
				for (auto* camera : cameras)
					if (target < targets.size() && targets[target].first == camera)
						++target;
					else
						missing.append(camera->save_id.ToStr().QStr());
				rows.append(QJsonObject{{"frame", it.key()}, {"status", "unaligned"}, {"missing_camera_save_ids", missing}});
				continue;
			}
			QJsonObject row = CutJson(targets, it.key(), 0);
			row.remove("cameras");
			row.remove("changed");
			const int visible = row["visible_camera_save_ids"].toArray().size();
			row["status"] = visible == 1 ? "exclusive" : (visible == 0 ? "no_visible" : "multiple_visible");
			rows.append(row);
		}
		const int total = frames.size();
		out = QJsonObject{{"camera_save_ids", cameraIds}, {"frames", rows}, {"total", total}, {"offset", offset},
			{"next_offset", index < total ? QJsonValue(index) : QJsonValue(QJsonValue::Null)}};
		error.clear();
		return true;
	}

	bool ReadCut(double frame, QJsonObject& out, QString& error)
	{
		QVector<Selection::Target> targets;
		if (!CutTargets(frame, targets, error, false))
			return false;
		out = CutJson(targets, frame, 0);
		error.clear();
		return true;
	}

	bool ApplyCut(obj_timeline* camera, double frame, QJsonObject& out, QString& error)
	{
		QVector<Selection::Target> targets, changed;
		if (!Supports(camera) || !CutTargets(frame, targets, error, true))
		{
			if (error.isEmpty())
				error = "Camera timeline not found.";
			return false;
		}
		bool found = false;
		for (const auto& target : targets)
		{
			const bool desired = target.first == camera;
			found = found || desired;
			if (bool(target.second->value.Value(e_value_VISIBLE) > 0) != desired)
				changed.push_back(target);
		}
		if (!found)
		{
			error = "Camera is not in the aligned cut.";
			return false;
		}
		if (!changed.isEmpty())
		{
			struct TargetMap
			{
				IntType id = ds_map_create();
				~TargetMap() { ds_map_destroy(id); }
			} values;
			for (const auto& target : changed)
			{
				DsMap(values.id)[target.first->id] = target.first->value.Value(e_value_VISIBLE);
				DsMap(values.id)[target.second->id] = BoolType(target.first == camera);
			}
			Selection selection(changed);
			ScopeAny app(global::_app->id);
			tl_value_set_start(app, ID_action_tl_frame_visible, false);
			tl_value_set(app, e_value_VISIBLE, IntType(0), false, false, values.id);
			{
				QScopedValueRollback<decltype(global::_app->timeline_record_keyframes)>
					record(global::_app->timeline_record_keyframes, false);
				tl_value_set_done();
			}
			selection.restore();
			app_update_tl_edit(app);
			app_update_animate(app, false, null_, true);
			global::_app->project_changed = true;
			render_world_changed();
			view_changed();
		}
		out = CutJson(targets, frame, changed.size());
		error.clear();
		return true;
	}

	QDialog* OpenEditor(obj_timeline* camera, double frame)
	{
		if (!Supports(camera) || !App || !App->mainWindow)
			return nullptr;
		if (editor && editor->Matches(camera, frame))
		{
			editor->RefreshLens();
			editor->show();
			editor->raise();
			return editor;
		}
		if (editor)
			editor->close();
		editor = new Editor(camera, frame);
		editor->show();
		editor->raise();
		return editor;
	}

	void RequestEditor(obj_timeline* camera)
	{
		if (!Supports(camera) || !App || !App->mainWindow)
			return;
		const IntType id = camera->id;
		const QString save = camera->save_id.ToStr().QStr();
		const auto requestedGeneration = generation;
		const double frame = global::_app->timeline_marker.ToReal();
		QTimer::singleShot(0, App->mainWindow, [id, save, requestedGeneration, frame] {
			auto* target = ObjTypeOpt(obj_timeline, id);
			if (requestedGeneration == generation && Supports(target) && target->save_id.ToStr().QStr() == save)
				OpenEditor(target, frame);
		});
	}

	void CloseEditor()
	{
		++generation;
		if (editor)
		{
			editor->close();
			editor.clear();
		}
	}
}
