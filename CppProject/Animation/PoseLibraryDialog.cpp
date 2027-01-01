#include "PoseLibraryDialog.hpp"
#include "PoseLibraryService.hpp"
#include "Mcp/KeyframeBatch.hpp"
#include "AppHandler.hpp"
#include "AppWindow.hpp"

#include <QDialog>
#include <QCheckBox>
#include <QDialogButtonBox>
#include <QFileDialog>
#include <QFileInfo>
#include <QDir>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QPointer>
#include <QPushButton>
#include <QSignalBlocker>
#include <QTimer>
#include <QVBoxLayout>
#include <array>
#include <cstdio>

namespace CppProject
{
	namespace
	{
		class PoseDialog final : public QDialog
		{
		public:
			PoseDialog(QWidget* parent, QString target) : QDialog(parent, Qt::Tool), targetId(std::move(target))
			{
				setWindowTitle("Pose library");
				setObjectName("poseLibraryDialog");
				setAttribute(Qt::WA_DeleteOnClose);
				setModal(false);
				resize(490, 430);

				auto* layout = new QVBoxLayout(this);
				auto* targetRow = new QHBoxLayout;
				targetLabel = new QLabel;
				targetLabel->setWordWrap(true);
				useSelection = new QPushButton("Use selected rig");
				useSelection->setObjectName("useSelection");
				targetRow->addWidget(targetLabel, 1);
				targetRow->addWidget(useSelection);
				layout->addLayout(targetRow);

				poses = new QListWidget;
				poses->setObjectName("poses");
				layout->addWidget(poses, 1);
				auto* form = new QFormLayout;
				name = new QLineEdit;
				name->setObjectName("name");
				name->setMaxLength(128);
				name->setPlaceholderText("Pose name or import as");
				frame = new QLineEdit(QString::number(std::round(global::_app->timeline_marker.ToReal()), 'f', 0));
				frame->setObjectName("frame");
				form->addRow("Name", name);
				auto* frameRow = new QHBoxLayout;
				frameRow->addWidget(frame, 1);
				usePlayhead = new QPushButton("Use playhead");
				usePlayhead->setObjectName("poseUsePlayhead");
				frameRow->addWidget(usePlayhead);
				form->addRow("Apply frame", frameRow);
				frame->setToolTip("Destination keyframe for Apply pose. Capture reads the current preview pose.");
				grouped = new QCheckBox("One undo (existing keys)");
				grouped->setObjectName("grouped");
				grouped->setToolTip("All model parts must have an existing animated rotation key at the destination frame.");
				form->addRow(grouped);
				layout->addLayout(form);

				auto* row = new QHBoxLayout;
				capture = Button(row, "Capture", "capture");
				clone = Button(row, "Clone", "clone");
				rename = Button(row, "Rename", "rename");
				remove = Button(row, "Delete", "delete");
				apply = Button(row, "Apply pose", "apply");
				layout->addLayout(row);
				auto* mirrorRow = new QHBoxLayout;
				mirror = Button(mirrorRow, "Mirror clone", "mirror");
				exportFile = Button(mirrorRow, "Save pose...", "exportFile");
				importFile = Button(mirrorRow, "Load pose...", "importFile");
				mirrorRow->addStretch(1);
				layout->addLayout(mirrorRow);
				status = new QLabel;
				status->setObjectName("poseLibraryStatus");
				status->setWordWrap(true);
				layout->addWidget(status);

				connect(useSelection, &QPushButton::clicked, this, [this] {
					const QString selected = SelectedPoseLibraryTarget();
					if (selected.isEmpty())
					{
						status->setText("Select one model root or bodypart.");
						return;
					}
					targetId = selected;
					frame->setText(QString::number(std::round(global::_app->timeline_marker.ToReal()), 'f', 0));
					status->clear();
					Refresh(true);
				});
				connect(usePlayhead, &QPushButton::clicked, this, [this] {
					if (!PoseLibraryEditorIdle())
					{
						status->setText("Finish the current editor operation first.");
						return;
					}
					const double marker = global::_app->timeline_marker.ToReal();
					if (!ValidKeyframeFrame(marker))
					{
						status->setText("Playhead must be at a nonnegative integer frame.");
						return;
					}
					frame->setText(QString::number(marker, 'f', 0));
					status->setText("Apply frame set to playhead.");
				});
				connect(poses, &QListWidget::currentItemChanged, this, [this] {
					const auto* item = poses->currentItem();
					if (item)
						name->setText(item->data(Qt::UserRole + 1).toString());
					UpdateEnabled();
				});
				connect(capture, &QPushButton::clicked, this, [this] { Execute("capture"); });
				connect(clone, &QPushButton::clicked, this, [this] { Execute("clone"); });
				connect(mirror, &QPushButton::clicked, this, [this] { Execute("mirror_clone"); });
				connect(rename, &QPushButton::clicked, this, [this] { Execute("rename"); });
				connect(remove, &QPushButton::clicked, this, [this] { Execute("delete"); });
				connect(apply, &QPushButton::clicked, this, [this] { Execute("apply"); });
				connect(exportFile, &QPushButton::clicked, this, [this] { ChooseFile(true); });
				connect(importFile, &QPushButton::clicked, this, [this] { ChooseFile(false); });

				auto* timer = new QTimer(this);
				connect(timer, &QTimer::timeout, this, [this] { Refresh(); Trace(); });
				timer->start(200);
				Refresh(true);
			}

		private:
			QPushButton* Button(QHBoxLayout* row, const QString& text, const QString& id)
			{
				auto* button = new QPushButton(text);
				button->setObjectName(id);
				row->addWidget(button);
				return button;
			}

			QString SelectedId() const
			{
				const auto* item = poses->currentItem();
				return item ? item->data(Qt::UserRole).toString() : QString();
			}

			void Refresh(bool force = false, QString selected = QString())
			{
				const auto next = global::_app ? global::_app->pose_library : nullptr;
				if (force || catalog != next)
				{
					if (selected.isEmpty())
						selected = SelectedId();
					catalog = next;
					const QSignalBlocker blocker(poses);
					poses->clear();
					int selectedRow = -1;
					if (catalog)
						for (const QJsonValue& value : *catalog)
						{
							const QJsonObject entry = value.toObject();
							const QJsonObject recipe = entry["pose"].toObject();
							const QString id = entry["id"].toString(), label = entry["name"].toString();
							auto* item = new QListWidgetItem(QString("%1\n%2 | %3 parts")
								.arg(label, recipe["model"].toString()).arg(recipe["parts"].toObject().size()), poses);
							item->setData(Qt::UserRole, id);
							item->setData(Qt::UserRole + 1, label);
							if (id == selected)
								selectedRow = poses->count() - 1;
						}
					poses->setCurrentRow(selectedRow >= 0 ? selectedRow : poses->count() ? 0 : -1);
					if (const auto* item = poses->currentItem())
						name->setText(item->data(Qt::UserRole + 1).toString());
				}
				UpdateEnabled();
			}

			void UpdateEnabled()
			{
				const QString target = PoseLibraryTargetLabel(targetId);
				targetLabel->setText(target.isEmpty() ? "No compatible rig selected" : "Target: " + target);
				const bool idle = PoseLibraryEditorIdle();
				const bool selected = !SelectedId().isEmpty();
				useSelection->setEnabled(idle);
				usePlayhead->setEnabled(idle);
				capture->setEnabled(idle && !target.isEmpty());
				clone->setEnabled(idle && selected);
				mirror->setEnabled(idle && selected && !target.isEmpty());
				rename->setEnabled(idle && selected);
				remove->setEnabled(idle && selected);
				apply->setEnabled(idle && selected && !target.isEmpty());
				exportFile->setEnabled(idle && selected);
				importFile->setEnabled(idle);
			}

			void ChooseFile(bool save)
			{
				if (!PoseLibraryEditorIdle() || (save && SelectedId().isEmpty()))
					return;
				if (fileDialog)
				{
					fileDialog->raise();
					return;
				}
				const QString id = SelectedId();
				const QString overrideName = name->isModified() ? name->text().trimmed() : QString();
				const auto snapshot = global::_app->pose_library;
				auto* picker = new QFileDialog(this);
				fileDialog = picker;
				picker->setAttribute(Qt::WA_DeleteOnClose);
				picker->setObjectName("poseFileDialog");
				picker->setOption(QFileDialog::DontUseNativeDialog);
				picker->setOption(QFileDialog::DontConfirmOverwrite);
				picker->setWindowModality(Qt::WindowModal);
				picker->setWindowTitle(save ? "Save pose" : "Load pose");
				picker->setNameFilter("Creative pose (*.mipose)");
				picker->setDefaultSuffix("mipose");
				picker->setAcceptMode(save ? QFileDialog::AcceptSave : QFileDialog::AcceptOpen);
				picker->setFileMode(save ? QFileDialog::AnyFile : QFileDialog::ExistingFile);
				const QString directory = global::_app->project_folder.QStr();
				if (!directory.isEmpty() && QDir(directory).exists())
					picker->setDirectory(directory);
				if (save)
					picker->selectFile("pose.mipose");
				const QPointer<QFileDialog> active(picker);
				connect(picker, &QFileDialog::accepted, this, [this, active, snapshot, id, overrideName, save] {
#ifdef MINEIMATOR_WORLD_LIFECYCLE_TEST
					if (active && qEnvironmentVariableIsSet("MINEIMATOR_POSE_LIBRARY_QA"))
					{
						std::fprintf(stderr, "POSE_LIBRARY_FILE_ACCEPTED wid=%llu save=%d\n",
							static_cast<unsigned long long>(active->winId()), save ? 1 : 0);
						std::fflush(stderr);
					}
#endif
					if (!isVisible() || !active || active.data() != fileDialog.data() || !PoseLibraryEditorIdle() ||
						global::_app->pose_library != snapshot)
					{
						status->setText("Pose library changed or editor is busy. Reopen the file dialog.");
						return;
					}
					const auto files = active->selectedFiles();
					if (files.size() != 1)
						return;
					QJsonObject args{{"action", save ? "export_file" : "import_file"}, {"path", files.front()}};
					if (save)
						args["pose_id"] = id;
					else if (!overrideName.isEmpty())
						args["name"] = overrideName;
					const auto result = ExecutePoseLibraryAction(args);
					if (!result.error.isEmpty())
					{
						status->setText(result.error);
						return;
					}
					status->setText(save ? "Pose file saved." : "Pose imported. Select Apply pose to keyframe it.");
					if (!save)
						Refresh(true, result.value["id"].toString());
				});
				picker->open();
			}

			void Execute(const QString& action)
			{
				if (!PoseLibraryEditorIdle())
				{
					status->setText("Finish the current editor operation first.");
					return;
				}
				QJsonObject args{{"action", action}, {"pose_id", SelectedId()}, {"name", name->text()}, {"save_id", targetId}};
				if (action == "apply")
				{
					bool ok;
					const double value = frame->text().toDouble(&ok);
					if (!ok)
					{
						status->setText("Enter an integer frame.");
						return;
					}
					args["frame"] = value;
					if (grouped->isChecked())
						args["grouped"] = true;
				}
				const auto result = ExecutePoseLibraryAction(args);
#ifdef MINEIMATOR_WORLD_LIFECYCLE_TEST
				if (action == "apply" && qEnvironmentVariableIsSet("MINEIMATOR_POSE_LIBRARY_QA"))
				{
					std::fprintf(stderr, "POSE_LIBRARY_APPLY target=%s pose=%s frame=%.0f grouped=%d ok=%d undo_grouped=%d error=%s\n",
						targetId.toUtf8().constData(), args["pose_id"].toString().toUtf8().constData(),
						args["frame"].toDouble(), args["grouped"].toBool() ? 1 : 0, result.error.isEmpty() ? 1 : 0,
						result.value["undo_grouped"].toBool() ? 1 : 0, result.error.toUtf8().toHex().constData());
					std::fflush(stderr);
				}
#endif
				if (!result.error.isEmpty())
				{
					status->setText(result.error);
					Refresh();
					return;
				}
				const QString id = result.value["id"].toString();
				status->setText(action == "apply" ? (result.value["undo_grouped"].toBool() ?
					"Pose applied. One undo restores all changed keys." : "Pose applied. Undo uses native keyframe actions.") : "Pose library updated.");
				Refresh(true, id);
			}

			void Trace()
			{
#ifdef MINEIMATOR_WORLD_LIFECYCLE_TEST
				if (!qEnvironmentVariableIsSet("MINEIMATOR_POSE_LIBRARY_QA") || !isVisible())
					return;
				std::fprintf(stderr, "POSE_LIBRARY_STATE target=%s selected=%s frame=%s grouped=%d idle=%d\n",
					targetId.toUtf8().constData(), SelectedId().toUtf8().constData(), frame->text().toUtf8().toHex().constData(),
					grouped->isChecked() ? 1 : 0, PoseLibraryEditorIdle() ? 1 : 0);
				const QPoint checkCenter = grouped->mapToGlobal(QPoint(8, grouped->height() / 2));
				std::fprintf(stderr, "POSE_LIBRARY_UI grouped wid=%llu x=%d y=%d enabled=%d\n",
					static_cast<unsigned long long>(winId()), checkCenter.x(), checkCenter.y(), grouped->isEnabled() ? 1 : 0);
				for (QWidget* control : std::array<QWidget*, 12>{useSelection, usePlayhead, name, frame, capture, clone, rename, remove, apply, mirror, exportFile, importFile})
				{
					const QPoint center = control->mapToGlobal(control->rect().center());
					std::fprintf(stderr, "POSE_LIBRARY_UI %s wid=%llu x=%d y=%d enabled=%d\n",
						control->objectName().toUtf8().constData(), static_cast<unsigned long long>(winId()),
						center.x(), center.y(), control->isEnabled() ? 1 : 0);
				}
				if (fileDialog && fileDialog->isVisible())
				{
					auto* edit = fileDialog->findChild<QLineEdit*>("fileNameEdit");
					auto* box = fileDialog->findChild<QDialogButtonBox*>("buttonBox");
					auto* accept = box ? box->button(fileDialog->acceptMode() == QFileDialog::AcceptSave ?
						QDialogButtonBox::Save : QDialogButtonBox::Open) : nullptr;
					const auto selected = fileDialog->selectedFiles();
					if (selected.size() == 1 && accept)
					{
						const QFileInfo info(selected.front());
						std::fprintf(stderr, "POSE_LIBRARY_FILE_SELECTION wid=%llu path=%s enabled=%d exists=%d\n",
							static_cast<unsigned long long>(fileDialog->winId()),
							info.absoluteFilePath().toUtf8().toHex().constData(),
							accept->isEnabled() ? 1 : 0, info.isFile() ? 1 : 0);
					}
					for (QWidget* control : std::array<QWidget*,2>{edit, accept})
						if (control && control->isVisible())
						{
							const QPoint center = control->mapToGlobal(control->rect().center());
							std::fprintf(stderr, "POSE_LIBRARY_UI %s wid=%llu x=%d y=%d enabled=%d\n",
								control == edit ? "fileName" : "fileAccept",
								static_cast<unsigned long long>(fileDialog->winId()), center.x(), center.y(),
								control->isEnabled() ? 1 : 0);
						}
				}
				for (int i = 0; i < poses->count(); ++i)
				{
					const auto* item = poses->item(i);
					const QRect rect = poses->visualItemRect(item);
					if (!poses->viewport()->rect().intersects(rect))
						continue;
					const QPoint center = poses->viewport()->mapToGlobal(rect.center());
					std::fprintf(stderr, "POSE_LIBRARY_ROW %s wid=%llu x=%d y=%d\n",
						item->data(Qt::UserRole).toString().toUtf8().constData(), static_cast<unsigned long long>(winId()),
						center.x(), center.y());
				}
				std::fflush(stderr);
#endif
			}

			QString targetId;
			std::shared_ptr<const PoseCatalog> catalog;
			QLabel* targetLabel;
			QLabel* status;
			QListWidget* poses;
			QLineEdit* name;
			QLineEdit* frame;
			QCheckBox* grouped;
			QPushButton* useSelection;
			QPushButton* usePlayhead;
			QPushButton* capture;
			QPushButton* clone;
			QPushButton* mirror;
			QPushButton* rename;
			QPushButton* remove;
			QPushButton* apply;
			QPushButton* exportFile;
			QPushButton* importFile;
			QPointer<QFileDialog> fileDialog;
		};

		QPointer<PoseDialog> dialog;
		quint64 generation = 0;
	}

	void QueuePoseLibraryDialog()
	{
		if (!App || !App->mainWindow || !global::_app)
			return;
		const QString target = SelectedPoseLibraryTarget();
		const quint64 current = generation;
		QTimer::singleShot(0, App->mainWindow, [target, current] {
			if (!App || !App->mainWindow || App->mainWindow->closing || !global::_app || current != generation)
				return;
			if (!dialog)
				dialog = new PoseDialog(App->mainWindow, target);
			dialog->show();
			dialog->raise();
			dialog->activateWindow();
		});
	}

	void ClosePoseLibraryDialog()
	{
		++generation;
		if (dialog)
		{
			dialog->close();
			dialog.clear();
		}
	}
}
