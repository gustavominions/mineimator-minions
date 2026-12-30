#include "Render/CameraLensService.hpp"
#include "AppHandler.hpp"
#include "AppWindow.hpp"
#include "Asset/DataStructure.hpp"
#include "Mcp/KeyframeBatch.hpp"
#include <QComboBox>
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

			Selection(obj_timeline* target, obj_keyframe* key)
			{
				marker = global::_app->timeline_marker;
				withAll (obj_timeline, global::_app->id)
					if (self->selected || self->id == target->id)
						timelines.push_back({static_cast<obj_timeline*>(Obj(self->id)), BoolType(self->selected),
							self->keyframe_select, self->keyframe_select_amount});
				withAll (obj_keyframe, global::_app->id)
					if (self->selected || self->id == key->id)
						keys.push_back({static_cast<obj_keyframe*>(Obj(self->id)), BoolType(self->selected)});
				for (const auto& entry : timelines)
				{
					entry.timeline->selected = false;
					entry.timeline->keyframe_select = null_;
					entry.timeline->keyframe_select_amount = IntType(0);
				}
				for (const auto& entry : keys)
					entry.key->selected = false;
				target->selected = true;
				target->keyframe_select = key->id;
				target->keyframe_select_amount = IntType(1);
				key->selected = true;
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
				Reading reading;
				QString error;
				if (Read(camera, DefaultSensorHeight, frame, reading, error) ||
					Read(camera, DefaultSensorHeight, std::nullopt, reading, error))
					focal->setText(QString::number(reading.focal, 'g', 17));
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
						status->setText(changed ? "Lens saved to camera keyframe." : "Lens is unchanged.");
					Preview();
				});
				Preview();
			}

			bool Matches(obj_timeline* camera, double requestedFrame) const
			{
				return Target() == camera && requestedFrame == frame;
			}

		private:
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
			QComboBox* presets = nullptr;
			QLineEdit* focal = nullptr;
			QLineEdit* sensor = nullptr;
			QLabel* preview = nullptr;
			QLabel* status = nullptr;
			QPushButton* apply = nullptr;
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

	bool Apply(obj_timeline* camera, double frame, double focal, double sensorHeight,
		Reading& out, bool& changed, QString& error)
	{
		changed = false;
		const auto fov = VerticalFov(focal, sensorHeight);
		if (!fov || !Editable(camera, frame))
		{
			error = "Choose an unlocked existing camera keyframe and a lens within native FOV 1 to 170.";
			return false;
		}
		Reading before;
		if (!Read(camera, sensorHeight, frame, before, error))
			return false;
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

	QDialog* OpenEditor(obj_timeline* camera, double frame)
	{
		if (!Supports(camera) || !App || !App->mainWindow)
			return nullptr;
		if (editor && editor->Matches(camera, frame))
		{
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
