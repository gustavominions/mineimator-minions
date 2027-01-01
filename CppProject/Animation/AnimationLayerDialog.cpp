#include "AnimationLayerDialog.hpp"
#include "AnimationLayerRuntime.hpp"
#include "AnimationLayerService.hpp"
#include "Mcp/KeyframeBatch.hpp"
#include "Asset/DataStructure.hpp"
#include "AppHandler.hpp"
#include "AppWindow.hpp"

#include <QCheckBox>
#include <QComboBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QFileDialog>
#include <QFileInfo>
#include <QDir>
#include <QFormLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QPointer>
#include <QPushButton>
#include <QSignalBlocker>
#include <QSpinBox>
#include <QTimer>
#include <QVBoxLayout>
#include <cstdio>
#ifdef MINEIMATOR_WORLD_LIFECYCLE_TEST
#include <QStyle>
#include <QStyleOptionButton>
#endif

namespace CppProject
{
	namespace
	{
		QString SelectedCube()
		{
			QString target;
			int selected = 0;
			withAll (obj_timeline, noone)
			{
				if (!(self->selected > 0))
					continue;
				++selected;
				if (self->type == e_tl_type_CUBE)
					target = self->save_id.ToStr().QStr();
			}
			return selected == 1 ? target : QString();
		}

		QString Number(double value)
		{
			return QString::number(value, 'g', 17);
		}

		QString SelectedId(const QListWidget* list)
		{
			const auto* item = list->currentItem();
			return item ? item->data(Qt::UserRole).toString() : QString();
		}

		void SelectId(QListWidget* list, const QString& id)
		{
			for (int i = 0; i < list->count(); ++i)
				if (list->item(i)->data(Qt::UserRole).toString() == id)
				{
					list->setCurrentRow(i);
					return;
				}
			list->setCurrentRow(id.isEmpty() && list->count() ? 0 : -1);
		}

		class LayerDialog final : public QDialog
		{
		public:
			explicit LayerDialog(QWidget* parent, const QString& target) : QDialog(parent, Qt::Tool)
			{
				setWindowTitle("Animation layers and clips");
				setAttribute(Qt::WA_DeleteOnClose);
				setObjectName("animationLayersDialog");
				setModal(false);
				resize(760, 510);

				auto* root = new QVBoxLayout(this);
				auto* targetRow = new QHBoxLayout;
				targetLabel = new QLabel;
				targetLabel->setWordWrap(true);
				auto* useSelection = new QPushButton("Use selected cube");
				TargetName(useSelection, "useSelection");
				targetRow->addWidget(targetLabel, 1);
				targetRow->addWidget(useSelection);
				root->addLayout(targetRow);

				auto* columns = new QHBoxLayout;
				auto* libraryBox = new QGroupBox("Reusable clips");
				auto* library = new QVBoxLayout(libraryBox);
				clips = new QListWidget;
				TargetName(clips, "clips");
				library->addWidget(clips, 1);
				auto* captureForm = new QFormLayout;
				clipName = new QLineEdit;
				TargetName(clipName, "clipName");
				clipName->setPlaceholderText("Clip name");
				clipName->setMaxLength(256);
				captureStart = new QLineEdit("0");
				captureEnd = new QLineEdit("0");
				TargetName(captureStart, "captureStart");
				TargetName(captureEnd, "captureEnd");
				captureForm->addRow("Name", clipName);
				captureForm->addRow("First frame", captureStart);
				captureForm->addRow("Last frame", captureEnd);
				library->addLayout(captureForm);
				selectedRange = new QPushButton("Use selected key range");
				TargetName(selectedRange, "captureSelectedRange");
				selectedRange->setToolTip("Use the first and last selected keys on this cube. Capture includes every base key between them.");
				library->addWidget(selectedRange);
				capture = new QPushButton("Capture linear base keyframes");
				renameClip = new QPushButton("Rename selected clip");
				removeClip = new QPushButton("Delete unused clip");
				TargetName(capture, "capture");
				TargetName(renameClip, "renameClip");
				TargetName(removeClip, "removeClip");
				library->addWidget(capture);
				library->addWidget(renameClip);
				library->addWidget(removeClip);
				auto* files = new QHBoxLayout;
				saveClip = new QPushButton("Save clip...");
				loadClip = new QPushButton("Load clip...");
				TargetName(saveClip, "saveClip");
				TargetName(loadClip, "loadClip");
				files->addWidget(saveClip);
				files->addWidget(loadClip);
				library->addLayout(files);
				columns->addWidget(libraryBox, 1);

				auto* tracksBox = new QGroupBox("Live layers (top to bottom)");
				auto* tracks = new QVBoxLayout(tracksBox);
				layers = new QListWidget;
				TargetName(layers, "layers");
				tracks->addWidget(layers, 1);
				auto* form = new QFormLayout;
				start = new QLineEdit("0");
				speed = new QLineEdit("1");
				endFrame = new QLineEdit;
				TargetName(endFrame, "layerEndFrame");
				endLabel = new QLabel("End frame");
				TargetName(endLabel, "layerEndLabel");
				fitEnd = new QPushButton("Fit end");
				TargetName(fitEnd, "layerFitEnd");
				fitEnd->setToolTip("Retime the saved layer to the end frame. Its start and cycle count stay fixed; fade percentages stay fixed and their durations scale.");
				weight = new QLineEdit("1");
				fadeIn = new QLineEdit("0");
				fadeOut = new QLineEdit("0");
				fadeCurve = new QComboBox;
				fadeCurve->addItem("Smoothstep", "smoothstep");
				fadeCurve->addItem("Linear", "linear");
				fadeCurve->addItem("Ease in/out cubic", "ease_in_out_cubic");
				TargetName(fadeIn, "fadeIn");
				TargetName(fadeOut, "fadeOut");
				TargetName(fadeCurve, "fadeCurve");
				cycles = new QSpinBox;
				cycles->setRange(1, 256);
				cycles->setValue(1);
				TargetName(start, "start");
				TargetName(speed, "speed");
				TargetName(weight, "weight");
				TargetName(cycles, "cycles");
				mask = new QComboBox;
				mask->addItem("All transform channels", int(LayerAll));
				mask->addItem("Position", int(LayerPosition));
				mask->addItem("Rotation", int(LayerRotation));
				mask->addItem("Scale", int(LayerScale));
				mask->addItem("Position and rotation", int(LayerPosition | LayerRotation));
				mask->addItem("Position and scale", int(LayerPosition | LayerScale));
				mask->addItem("Rotation and scale", int(LayerRotation | LayerScale));
				mask->addItem("None", 0);
				mute = new QCheckBox("Muted");
				TargetName(mute, "mute");
				form->addRow("Start frame", start);
				form->addRow("Speed", speed);
				auto* endRow = new QHBoxLayout;
				endRow->addWidget(endFrame, 1);
				endRow->addWidget(fitEnd);
				form->addRow(endLabel, endRow);
				form->addRow("Weight", weight);
				form->addRow("Cycles", cycles);
				form->addRow("Fade in (% of layer)", fadeIn);
				form->addRow("Fade out (% of layer)", fadeOut);
				form->addRow("Fade curve", fadeCurve);
				form->addRow("Channels", mask);
				form->addRow(QString(), mute);
				tracks->addLayout(form);
				auto* actions = new QHBoxLayout;
				add = new QPushButton("Add layer");
				update = new QPushButton("Update");
				remove = new QPushButton("Remove");
				TargetName(add, "add");
				TargetName(update, "update");
				TargetName(remove, "remove");
				actions->addWidget(add);
				actions->addWidget(update);
				actions->addWidget(remove);
				tracks->addLayout(actions);
				auto* stackActions = new QHBoxLayout;
				up = new QPushButton("Move up");
				down = new QPushButton("Move down");
				solo = new QPushButton("Solo selected");
				unmuteAll = new QPushButton("Unmute all");
				TargetName(up, "layerUp");
				TargetName(down, "layerDown");
				TargetName(solo, "layerSolo");
				TargetName(unmuteAll, "layerUnmuteAll");
				for (auto* button : {up, down, solo, unmuteAll})
					stackActions->addWidget(button);
				tracks->addLayout(stackActions);
				moveToPlayhead = new QPushButton("Move selected layer to playhead");
				TargetName(moveToPlayhead, "layerMoveToPlayhead");
				moveToPlayhead->setToolTip("Move the saved layer to the current marker. Keep its other properties and unapplied form edits.");
				tracks->addWidget(moveToPlayhead);
				columns->addWidget(tracksBox, 1);
				root->addLayout(columns, 1);
				status = new QLabel("Linear TRS override layers. Changes use editor undo history.");
				TargetName(status, "animationLayerStatus");
				status->setWordWrap(true);
				root->addWidget(status);

				connect(useSelection, &QPushButton::clicked, this, [this] { SetTarget(SelectedCube()); });
				connect(clips, &QListWidget::currentRowChanged, this, [this] { UpdateEnabled(); });
				connect(saveClip, &QPushButton::clicked, this, [this] { ChooseClipFile(true); });
				connect(loadClip, &QPushButton::clicked, this, [this] { ChooseClipFile(false); });
				connect(layers, &QListWidget::currentRowChanged, this, [this] { LoadSelectedLayer(); UpdateEnabled(); });
				connect(endFrame, &QLineEdit::textEdited, this, [this] { endDraft = true; });
				connect(selectedRange, &QPushButton::clicked, this, [this] { UseSelectedRange(); });
				connect(capture, &QPushButton::clicked, this, [this] { Capture(); });
				connect(renameClip, &QPushButton::clicked, this, [this]
				{
					Run("rename_animation_layer_clip", {{"clip_id", SelectedId(clips)}, {"new_name", clipName->text()}});
				});
				connect(removeClip, &QPushButton::clicked, this, [this]
				{
					Run("delete_animation_layer_clip", {{"clip_id", SelectedId(clips)}});
				});
				connect(add, &QPushButton::clicked, this, [this] { EditLayer(false); });
				connect(update, &QPushButton::clicked, this, [this] { EditLayer(true); });
				connect(up, &QPushButton::clicked, this, [this] { MoveLayer(-1); });
				connect(down, &QPushButton::clicked, this, [this] { MoveLayer(1); });
				connect(moveToPlayhead, &QPushButton::clicked, this, [this] { MoveLayerToPlayhead(); });
				connect(fitEnd, &QPushButton::clicked, this, [this] { FitLayerEnd(); });
				connect(solo, &QPushButton::clicked, this, [this] { ActiveSet(false); });
				connect(unmuteAll, &QPushButton::clicked, this, [this] { ActiveSet(true); });
				connect(remove, &QPushButton::clicked, this, [this]
				{
					if (!CurrentTrack())
						return;
					Run("remove_animation_layer", {{"save_id", targetId}, {"layer_id", SelectedId(layers)}});
				});

				SetTarget(target);
				auto* timer = new QTimer(this);
				connect(timer, &QTimer::timeout, this, [this] { Refresh(); Trace(); });
				timer->start(250);
			}

		private:
			static void TargetName(QWidget* widget, const char* name)
			{
				widget->setObjectName(QLatin1String(name));
			}

			void SetTarget(const QString& target)
			{
				targetId = target;
				track.reset();
				catalog.reset();
				clipName->clear();
				captureStart->setText("0");
				captureEnd->setText(Number(global::_app ? global::_app->timeline_length.ToReal() : 0));
				start->setText(Number(global::_app ? global::_app->timeline_marker.ToReal() : 0));
				speed->setText("1");
				endDraft = false;
				endFrame->clear();
				weight->setText("1");
				fadeIn->setText("0");
				fadeOut->setText("0");
				fadeCurve->setCurrentIndex(0);
				cycles->setValue(1);
				mask->setCurrentIndex(0);
				mute->setChecked(false);
				Refresh(true, QString(), true);
			}

			void Refresh(bool force = false, const QString& wantedLayer = QString(), bool reset = false, bool preserveFields = false)
			{
				const auto nextCatalog = global::_app ? global::_app->animation_clip_catalog : nullptr;
				const auto* tl = FindAnimationLayerTarget(targetId);
				const auto nextTrack = AnimationTrackOf(tl);
				if (force || nextCatalog != catalog || nextTrack != track)
				{
					const QString clipId = reset ? QString() : SelectedId(clips);
					const QString layerId = reset ? QString() : wantedLayer.isEmpty() ? SelectedId(layers) : wantedLayer;
					const bool reloadFields = !preserveFields && (force || nextTrack != track || reset);
					const QSignalBlocker clipSignals(clips), layerSignals(layers);
					catalog = nextCatalog;
					track = nextTrack;
					clips->clear();
					if (catalog)
						for (auto it = catalog->constBegin(); it != catalog->constEnd(); ++it)
						{
							const auto& clip = *it.value().clip;
							auto* item = new QListWidgetItem(QString("%1\n%2 frames at %3 FPS")
								.arg(it.value().name, Number(clip.keys.back().frame), Number(clip.tempo)), clips);
							item->setData(Qt::UserRole, it.key());
						}
					SelectId(clips, clipId);
					layers->clear();
					if (track)
						for (int i = 0; i < track->size(); ++i)
						{
							const auto& layer = (*track)[i];
							const auto name = catalog ? catalog->value(layer.clipId).name : layer.clipId;
							auto* item = new QListWidgetItem(
								QString("%1. %2%3\nstart %4 | weight %5 | speed %6 | cycles %7")
									.arg(i+1).arg(name, layer.sample.enabled ? QString() : QString(" (muted)"),
										Number(layer.sample.start), Number(layer.sample.weight), Number(layer.sample.speed))
									.arg(int(layer.sample.cycles)), layers);
							item->setData(Qt::UserRole, layer.id);
						}
					SelectId(layers, layerId);
					if (reloadFields)
						LoadSelectedLayer();
				}
				UpdateEnabled();
			}

			void LoadSelectedLayer()
			{
				endDraft = false;
				const QString id = SelectedId(layers);
				if (!track)
					return;
				for (const auto& layer : *track)
				{
					if (layer.id != id)
						continue;
					const QSignalBlocker clipSignals(clips);
					SelectId(clips, layer.clipId);
					start->setText(Number(layer.sample.start));
					speed->setText(Number(layer.sample.speed));
					const auto end = AnimationClipEnd(layer.sample, global::_app->project_tempo.ToReal());
					SyncEndField(end);
					weight->setText(Number(layer.sample.weight));
					fadeIn->setText(Number(layer.sample.fadeIn * 100));
					fadeOut->setText(Number(layer.sample.fadeOut * 100));
					fadeCurve->setCurrentIndex(fadeCurve->findData(AnimationLayerJson::FadeCurveName(layer.sample.fadeCurve)));
					cycles->setValue(int(layer.sample.cycles));
					int index = mask->findData(int(layer.sample.mask));
					if (index < 0)
					{
						mask->addItem(QString("Custom mask %1").arg(layer.sample.mask), int(layer.sample.mask));
						index = mask->count() - 1;
					}
					mask->setCurrentIndex(index);
					mute->setChecked(!layer.sample.enabled);
					break;
				}
			}

			void SyncEndField(const std::optional<double>& end)
			{
				if (endDraft)
					return;
				const QString text = end ? Number(*end) : QString();
				if (endFrame->text() != text)
					endFrame->setText(text);
			}

			void UpdateEnabled()
			{
				const auto* tl = FindAnimationLayerTarget(targetId);
				const bool idle = AnimationLayerEditorIdle();
				const bool cube = tl && tl->type == e_tl_type_CUBE;
				const bool supported = cube && AnimationLayerTimelineSupported(tl) &&
					!AnimationLayerBlockedTargets(tl->id).contains(tl->id);
				const bool editable = idle && supported && !tl->lock;
				if (!cube)
					targetLabel->setText("Select one cube in the timeline, then choose Use selected cube.");
				else
				{
					QString text = "Target: " + tl->display_name.ToStr().QStr();
					if (!supported)
						text += " (layers suspended: unconstrained cube/folder ancestry required)";
					else if (tl->lock)
						text += " (locked)";
					else if (!idle)
						text += " (finish current editor operation)";
					targetLabel->setText(text);
				}
				const bool clipSelected = !SelectedId(clips).isEmpty();
				const bool layerSelected = !SelectedId(layers).isEmpty();
				capture->setEnabled(idle && cube);
				selectedRange->setEnabled(idle && cube);
				renameClip->setEnabled(idle && clipSelected);
				removeClip->setEnabled(idle && clipSelected);
				saveClip->setEnabled(idle && clipSelected);
				loadClip->setEnabled(idle);
				add->setEnabled(editable && clipSelected);
				update->setEnabled(editable && clipSelected && layerSelected);
				moveToPlayhead->setEnabled(editable && layerSelected);
				const int selectedRow = layers->currentRow();
				const auto* selected = track && selectedRow >= 0 && selectedRow < track->size() ? &(*track)[selectedRow] : nullptr;
				const auto end = selected && global::_app ? AnimationClipEnd(selected->sample, global::_app->project_tempo.ToReal()) : std::nullopt;
				endLabel->setText(end ? QString("End (%1)").arg(Number(*end)) : QString("End frame"));
				SyncEndField(end);
				const bool hasSpan = end && *end > selected->sample.start;
				endFrame->setEnabled(editable && hasSpan);
				fitEnd->setEnabled(editable && hasSpan);
				remove->setEnabled(idle && cube && !tl->lock && layerSelected);
				const int row = layers->currentRow();
				up->setEnabled(editable && row > 0);
				down->setEnabled(editable && row >= 0 && row + 1 < layers->count());
				solo->setEnabled(editable && layerSelected && layers->count() > 1);
				bool muted = false;
				if (track)
					for (const auto& layer : *track)
						muted |= !layer.sample.enabled;
				unmuteAll->setEnabled(editable && muted);
			}

			bool CurrentTrack()
			{
				if (AnimationTrackOf(FindAnimationLayerTarget(targetId)) == track)
					return true;
				Refresh(true);
				status->setText("Layer changed in the editor. Review the values and retry.");
				return false;
			}

			void MoveLayer(int direction)
			{
				if (!CurrentTrack() || !track)
					return;
				const int row = layers->currentRow(), destination = row + direction;
				if (row < 0 || row >= track->size() || destination < 0 || destination >= track->size())
					return;
				const auto& layer = (*track)[row];
				Run("set_animation_layer", {{"save_id", targetId}, {"layer_id", layer.id},
					{"clip_id", layer.clipId}, {"start_frame", layer.sample.start}, {"order", destination}});
			}

			void FitLayerEnd()
			{
				if (!AnimationLayerEditorIdle())
				{
					status->setText("Finish the current editor operation first.");
					return;
				}
				if (!CurrentTrack() || !track)
					return;
				const int row = layers->currentRow();
				if (row < 0 || row >= track->size())
					return;
				const auto& layer = (*track)[row];
				const auto current = AnimationClipEnd(layer.sample, global::_app->project_tempo.ToReal());
				SyncEndField(current);
				bool ok = current.has_value();
				const double requested = endDraft ? endFrame->text().toDouble(&ok) : current.value_or(0);
				const auto fit = ok ? FitAnimationClipEnd(layer.sample, requested, global::_app->project_tempo.ToReal()) : std::nullopt;
				if (!fit)
				{
					status->setText("Enter a valid end frame after the saved start, up to 1000000.");
					return;
				}
				Run("set_animation_layer", {{"save_id", targetId}, {"layer_id", layer.id},
					{"clip_id", layer.clipId}, {"start_frame", layer.sample.start}, {"speed", fit->speed}}, false, fit->end);
			}

			void MoveLayerToPlayhead()
			{
				if (!AnimationLayerEditorIdle())
				{
					status->setText("Finish the current editor operation first.");
					return;
				}
				if (!CurrentTrack() || !track)
					return;
				const int row = layers->currentRow();
				if (row < 0 || row >= track->size())
					return;
				const auto& layer = (*track)[row];
				Run("set_animation_layer", {{"save_id", targetId}, {"layer_id", layer.id},
					{"clip_id", layer.clipId}, {"start_frame", global::_app->timeline_marker.ToReal()}}, true);
			}

			void ActiveSet(bool all)
			{
				if (!CurrentTrack() || !track)
					return;
				QJsonArray ids;
				if (all)
					for (const auto& layer : *track)
						ids.append(layer.id);
				else if (!SelectedId(layers).isEmpty())
					ids.append(SelectedId(layers));
				else
					return;
				Run("set_animation_layer_active_set", {{"save_id", targetId}, {"layer_ids", ids}});
			}

			void ChooseClipFile(bool save)
			{
				const QString id = SelectedId(clips);
				if (!AnimationLayerEditorIdle() || (save && id.isEmpty()))
					return;
				if (clipFileDialog)
				{
					clipFileDialog->raise();
					return;
				}
				const auto snapshot = global::_app->animation_clip_catalog;
				auto* picker = new QFileDialog(this);
				clipFileDialog = picker;
				picker->setObjectName("animationClipFileDialog");
				picker->setAttribute(Qt::WA_DeleteOnClose);
				picker->setOption(QFileDialog::DontUseNativeDialog);
				picker->setOption(QFileDialog::DontConfirmOverwrite);
				picker->setWindowModality(Qt::WindowModal);
				picker->setWindowTitle(save ? "Save animation clip" : "Load animation clip");
				picker->setNameFilter("Animation layer clip (*.miclip)");
				picker->setDefaultSuffix("miclip");
				picker->setAcceptMode(save ? QFileDialog::AcceptSave : QFileDialog::AcceptOpen);
				picker->setFileMode(save ? QFileDialog::AnyFile : QFileDialog::ExistingFile);
				const QString directory = global::_app->project_folder.QStr();
				if (!directory.isEmpty() && QDir(directory).exists())
					picker->setDirectory(directory);
				if (save)
					picker->selectFile("clip.miclip");
				const QPointer<QFileDialog> active(picker);
				connect(picker, &QFileDialog::accepted, this, [this, active, snapshot, id, save] {
#ifdef MINEIMATOR_WORLD_LIFECYCLE_TEST
					if (active && qEnvironmentVariableIsSet("MINEIMATOR_ANIMATION_LAYERS_QA"))
					{
						std::fprintf(stderr, "ANIM_LAYER_FILE_ACCEPTED wid=%llu save=%d\n",
							static_cast<unsigned long long>(active->winId()), save ? 1 : 0);
						std::fflush(stderr);
					}
#endif
					if (!isVisible() || !active || active.data() != clipFileDialog.data() || !AnimationLayerEditorIdle() ||
						global::_app->animation_clip_catalog != snapshot)
					{
						status->setText("Clip library changed or editor is busy. Reopen the file dialog.");
						return;
					}
					const auto files = active->selectedFiles();
					if (files.size() != 1)
						return;
					QJsonObject args{{"path", files.front()}};
					if (save)
						args["clip_id"] = id;
					const auto result = ExecuteAnimationLayerAction(save ? "export_animation_layer_clip" : "import_animation_layer_clip", args);
					if (!result.ok())
					{
						status->setText(result.error);
						return;
					}
					if (!save)
					{
						Refresh();
						SelectId(clips, result.value["clip_id"].toString());
						UpdateEnabled();
					}
					status->setText(save ? "Clip file saved." : "Clip imported. Choose Add layer to use it.");
				});
				picker->open();
			}

			void Run(const QString& action, const QJsonObject& args, bool startOnly = false, std::optional<double> fittedEnd = std::nullopt)
			{
				const auto result = ExecuteAnimationLayerAction(action, args);
#ifdef MINEIMATOR_WORLD_LIFECYCLE_TEST
				if (qEnvironmentVariableIsSet("MINEIMATOR_ANIMATION_LAYERS_QA"))
				{
					std::fprintf(stderr, "ANIM_LAYER_WIDGET_ACTION %s ok=%d enabled=%d\n",
						action.toUtf8().constData(), result.ok() ? 1 : 0, args.value("enabled").toBool() ? 1 : 0);
					std::fflush(stderr);
				}
#endif
				if (!result.ok())
				{
					status->setText(result.error);
					return;
				}
				if (action == "rename_animation_layer_clip")
				{
					Refresh();
					SelectId(clips, result.value.value("clip_id").toString());
					UpdateEnabled();
					status->setText(result.value.value("changed").toBool() ? "Saved to project history." : "Clip name is unchanged.");
					return;
				}
				if (fittedEnd)
				{
					const bool changed = result.value["changed"].toBool();
					if (changed)
						Refresh(true, result.value["layer_id"].toString(), false, true);
					speed->setText(Number(args["speed"].toDouble()));
					endDraft = false;
					endFrame->setText(Number(*fittedEnd));
					status->setText(changed ? QString("Layer retimed. Actual end: %1.").arg(Number(*fittedEnd)) :
						QString("Layer timing unchanged. Actual end: %1.").arg(Number(*fittedEnd)));
					return;
				}
				if (startOnly)
				{
					const bool changed = result.value["changed"].toBool();
					if (changed)
						Refresh(true, result.value["layer_id"].toString(), false, true);
					start->setText(Number(args["start_frame"].toDouble()));
					status->setText(changed ? "Saved to project history." : "Layer already starts at playhead.");
					return;
				}
				Refresh(true, result.value.value("layer_id").toString());
				if (action == "create_animation_layer_clip")
					SelectId(clips, result.value.value("clip_id").toString());
				UpdateEnabled();
				status->setText("Saved to project history.");
			}

			void UseSelectedRange()
			{
				const auto* tl = FindAnimationLayerTarget(targetId);
				if (!AnimationLayerEditorIdle() || !tl || tl->type != e_tl_type_CUBE)
				{
					status->setText("Choose a cube and finish the current editor operation.");
					return;
				}
				bool found = false;
				double first = 0, last = 0;
				if (const auto* keys = FindList(tl->keyframe_list))
					for (const auto& entry : keys->vec)
					{
						const auto* key = ObjTypeOpt(obj_keyframe, entry.value.ToInt());
						if (!key || key->timeline != tl->id || !key->selected)
							continue;
						const double frame = key->position.ToReal();
						if (!ValidKeyframeFrame(frame))
						{
							status->setText("Selected keys must have nonnegative integer frames.");
							return;
						}
						if (!found)
							first = last = frame;
						else
						{
							if (frame < first) first = frame;
							if (frame > last) last = frame;
						}
						found = true;
					}
				if (!found)
				{
					status->setText("Select keyframes on this cube.");
					return;
				}
				captureStart->setText(Number(first));
				captureEnd->setText(Number(last));
				status->setText("Range set. Capture includes all base keys in the span.");
			}

			void Capture()
			{
				bool firstOk = false, lastOk = false;
				const double first = captureStart->text().toDouble(&firstOk);
				const double last = captureEnd->text().toDouble(&lastOk);
				if (!firstOk || !lastOk)
				{
					status->setText("Enter valid first and last frames.");
					return;
				}
				Run("create_animation_layer_clip", {{"save_id", targetId}, {"name", clipName->text()},
					{"start_frame", first}, {"end_frame", last}});
			}

			void EditLayer(bool existing)
			{
				if (existing && !CurrentTrack())
					return;
				bool startOk = false, speedOk = false, weightOk = false, fadeInOk = false, fadeOutOk = false;
				const double startValue = start->text().toDouble(&startOk);
				const double speedValue = speed->text().toDouble(&speedOk);
				const double weightValue = weight->text().toDouble(&weightOk);
				const double fadeInValue = fadeIn->text().toDouble(&fadeInOk) / 100.0;
				const double fadeOutValue = fadeOut->text().toDouble(&fadeOutOk) / 100.0;
				if (!startOk || !speedOk || !weightOk || !fadeInOk || !fadeOutOk)
				{
					status->setText("Start, speed, weight and fades must be numbers.");
					return;
				}
				QJsonObject args{{"save_id", targetId}, {"clip_id", SelectedId(clips)},
					{"start_frame", startValue}, {"speed", speedValue}, {"weight", weightValue},
					{"mask", mask->currentData().toInt()}, {"enabled", !mute->isChecked()}, {"cycles", cycles->value()},
					{"fade_in", fadeInValue}, {"fade_out", fadeOutValue}, {"fade_curve", fadeCurve->currentData().toString()}};
				if (existing)
					args["layer_id"] = SelectedId(layers);
				Run("set_animation_layer", args);
			}

			void Trace()
			{
#ifdef MINEIMATOR_WORLD_LIFECYCLE_TEST
				if (qEnvironmentVariableIsSet("MINEIMATOR_ANIMATION_LAYERS_QA") && isVisible())
				{
					for (QWidget* widget : std::array<QWidget*, 22>{add, update, remove, mute, start, weight, speed, endFrame, fitEnd, cycles, fadeIn, fadeOut, fadeCurve, clipName, renameClip, saveClip, loadClip, up, down, solo, unmuteAll, moveToPlayhead})
					{
						QPoint localCenter = widget->rect().center();
						if (widget == mute)
						{
							QStyleOptionButton option;
							option.initFrom(mute);
							option.text = mute->text();
							option.icon = mute->icon();
							option.iconSize = mute->iconSize();
							option.state |= mute->isChecked() ? QStyle::State_On : QStyle::State_Off;
							const QRect hit = mute->style()->subElementRect(QStyle::SE_CheckBoxClickRect, &option, mute);
							std::fprintf(stderr, "ANIM_LAYER_MUTE checked=%d\n", mute->isChecked() ? 1 : 0);
							localCenter = hit.center();
						}
						const QPoint center = widget->mapToGlobal(localCenter);
						std::fprintf(stderr, "ANIM_LAYER_UI %s wid=%llu x=%d y=%d enabled=%d\n",
							widget->objectName().toUtf8().constData(), static_cast<unsigned long long>(winId()),
							center.x(), center.y(), widget->isEnabled() ? 1 : 0);
						std::fflush(stderr);
					}
					if (clipFileDialog && clipFileDialog->isVisible())
					{
						auto* edit = clipFileDialog->findChild<QLineEdit*>("fileNameEdit");
						auto* box = clipFileDialog->findChild<QDialogButtonBox*>("buttonBox");
						auto* accept = box ? box->button(clipFileDialog->acceptMode() == QFileDialog::AcceptSave ?
							QDialogButtonBox::Save : QDialogButtonBox::Open) : nullptr;
						const auto selected = clipFileDialog->selectedFiles();
						if (selected.size() == 1 && accept)
						{
							const QFileInfo info(selected.front());
							std::fprintf(stderr, "ANIM_LAYER_FILE_SELECTION wid=%llu path=%s enabled=%d exists=%d\n",
								static_cast<unsigned long long>(clipFileDialog->winId()),
								info.absoluteFilePath().toUtf8().toHex().constData(), accept->isEnabled() ? 1 : 0,
								info.isFile() ? 1 : 0);
						}
						for (QWidget* control : std::array<QWidget*,2>{edit, accept})
							if (control && control->isVisible())
							{
								const QPoint center = control->mapToGlobal(control->rect().center());
								std::fprintf(stderr, "ANIM_LAYER_UI %s wid=%llu x=%d y=%d enabled=%d\n",
									control == edit ? "fileName" : "fileAccept",
									static_cast<unsigned long long>(clipFileDialog->winId()), center.x(), center.y(),
									control->isEnabled() ? 1 : 0);
							}
					}
					if (const auto* item = clips->currentItem())
						std::fprintf(stderr, "ANIM_LAYER_CLIP_LABEL id=%s text=%s\n",
							SelectedId(clips).toUtf8().constData(), item->text().section('\n', 0, 0).toUtf8().constData());
					if (const auto* item = layers->currentItem())
						std::fprintf(stderr, "ANIM_LAYER_INSTANCE_LABEL id=%s text=%s\n",
							SelectedId(layers).toUtf8().constData(), item->text().section('\n', 0, 0).toUtf8().constData());
					std::fflush(stderr);
				}
#endif
			}

			QString targetId;
			std::shared_ptr<const AnimationClipCatalog> catalog;
			std::shared_ptr<const StoredAnimationTrack> track;
			QLabel* targetLabel;
			QLabel* status;
			QListWidget* clips;
			QListWidget* layers;
			QLineEdit* clipName;
			QLineEdit* captureStart;
			QLineEdit* captureEnd;
			QLineEdit* start;
			QLineEdit* speed;
			QLineEdit* endFrame;
			bool endDraft = false;
			QLabel* endLabel;
			QPushButton* fitEnd;
			QLineEdit* weight;
			QLineEdit* fadeIn;
			QLineEdit* fadeOut;
			QComboBox* fadeCurve;
			QSpinBox* cycles;
			QComboBox* mask;
			QCheckBox* mute;
			QPushButton* capture;
			QPushButton* selectedRange;
			QPushButton* renameClip;
			QPushButton* removeClip;
			QPushButton* saveClip;
			QPushButton* loadClip;
			QPointer<QFileDialog> clipFileDialog;
			QPushButton* add;
			QPushButton* update;
			QPushButton* remove;
			QPushButton* up;
			QPushButton* down;
			QPushButton* moveToPlayhead;
			QPushButton* solo;
			QPushButton* unmuteAll;
		};

		QPointer<LayerDialog> layerDialog;
		quint64 projectGeneration = 0;
	}

	void QueueAnimationLayerDialog()
	{
		if (!App || !App->mainWindow || !global::_app)
			return;
		const QString target = SelectedCube();
		const quint64 generation = projectGeneration;
		QTimer::singleShot(0, App->mainWindow, [target, generation]
		{
			if (!App || !App->mainWindow || App->mainWindow->closing || !global::_app || generation != projectGeneration)
				return;
			if (!layerDialog)
				layerDialog = new LayerDialog(App->mainWindow, target);
			layerDialog->show();
			layerDialog->raise();
			layerDialog->activateWindow();
		});
	}

	void CloseAnimationLayerDialog()
	{
		++projectGeneration;
		if (layerDialog)
		{
			layerDialog->close();
			layerDialog.clear();
		}
	}
}
