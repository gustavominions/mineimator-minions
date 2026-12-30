#include "Render/GradePresetFile.hpp"
#include "AppHandler.hpp"
#include "AppWindow.hpp"

#include <QDir>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QJsonDocument>
#include <QPointer>
#include <QTemporaryFile>
#include <QTimer>

namespace CppProject::GradePresetFile
{
	namespace
	{
		constexpr int MaxBytes = 4096;
		QPointer<QFileDialog> dialog;
		quint64 generation = 0;

		bool ValidPath(const QFileInfo& info)
		{
			return info.isAbsolute() && !info.fileName().isEmpty() &&
				info.suffix().compare("migrade", Qt::CaseInsensitive) == 0;
		}

		void Notify(bool warning, const QString& text)
		{
			if (global::_app)
				toast_new(ScopeAny(global::_app->id), warning ? e_toast_WARNING : e_toast_POSITIVE, StringType(text));
		}
	}

	bool Read(const QString& path, ArrType& values, QString& error)
	{
		const QFileInfo info(path);
		if (!ValidPath(info) || !info.isFile() || info.isSymLink())
		{
			error = "Expected an existing absolute .migrade file.";
			return false;
		}
		QFile file(info.absoluteFilePath());
		if (!file.open(QIODevice::ReadOnly))
		{
			error = "Could not open grade file.";
			return false;
		}
		const QByteArray bytes = file.read(MaxBytes + 1);
		if (file.error() != QFileDevice::NoError || bytes.isEmpty() || bytes.size() > MaxBytes ||
			QString::fromUtf8(bytes).toUtf8() != bytes)
		{
			error = "Grade file must be UTF-8 and at most 4096 bytes.";
			return false;
		}
		QJsonParseError parse{};
		const auto document = QJsonDocument::fromJson(bytes, &parse);
		ArrType next;
		if (parse.error != QJsonParseError::NoError || !document.isObject() ||
			!project_grade_parse_preset(document.object(), next))
		{
			error = "Invalid version 1 creative grade preset.";
			return false;
		}
		values = next;
		error.clear();
		return true;
	}

	bool Write(const QString& path, const QJsonObject& preset, QString& writtenPath, QString& error)
	{
		ArrType values;
		const QByteArray bytes = QJsonDocument(preset).toJson(QJsonDocument::Compact);
		if (bytes.size() > MaxBytes || !project_grade_parse_preset(preset, values))
		{
			error = "Invalid creative grade preset.";
			return false;
		}
		const QFileInfo info(path);
		const QString parent = info.absoluteDir().canonicalPath();
		if (!ValidPath(info) || parent.isEmpty() || info.exists() || info.isSymLink())
		{
			error = "Expected a new absolute .migrade file in an existing directory.";
			return false;
		}
		const QString target = QDir(parent).filePath(info.fileName());
		QTemporaryFile temporary(QDir(parent).filePath(".migrade-XXXXXX"));
		if (!temporary.open() || temporary.write(bytes) != bytes.size() || !temporary.flush())
		{
			error = "Could not write grade file.";
			return false;
		}
		temporary.close();
		const QFileInfo finalInfo(target);
		if (finalInfo.exists() || finalInfo.isSymLink() || !temporary.rename(target))
		{
			error = "Could not publish grade file; existing files are not replaced.";
			return false;
		}
		temporary.setAutoRemove(false);
		writtenPath = target;
		error.clear();
		return true;
	}

	void QueueDialog(bool save)
	{
		if (!App || !App->mainWindow || !global::_app)
			return;
		const auto current = generation;
		const auto grade = project_grade_preset();
		QTimer::singleShot(0, App->mainWindow, [save, current, grade] {
			if (!App || !App->mainWindow || App->mainWindow->closing || !global::_app || current != generation)
				return;
			if (dialog)
			{
				dialog->show();
				dialog->raise();
				return;
			}
			auto* picker = new QFileDialog(App->mainWindow);
			dialog = picker;
			picker->setObjectName("gradePresetFileDialog");
			picker->setAttribute(Qt::WA_DeleteOnClose);
			picker->setOption(QFileDialog::DontUseNativeDialog);
			picker->setOption(QFileDialog::DontConfirmOverwrite);
			picker->setWindowModality(Qt::WindowModal);
			picker->setWindowTitle(save ? "Save creative grade" : "Load creative grade");
			picker->setNameFilter("Creative grade (*.migrade)");
			picker->setDefaultSuffix("migrade");
			picker->setAcceptMode(save ? QFileDialog::AcceptSave : QFileDialog::AcceptOpen);
			picker->setFileMode(save ? QFileDialog::AnyFile : QFileDialog::ExistingFile);
			if (save)
				picker->selectFile("grade.migrade");
			const QPointer<QFileDialog> active(picker);
			QObject::connect(picker, &QFileDialog::accepted, picker, [active, current, grade, save] {
				if (!active || active.data() != dialog.data() || current != generation || !global::_app)
					return;
				const auto files = active->selectedFiles();
				if (files.size() != 1)
					return;
				if (project_grade_preset() != grade || global::frame_inline_target != null_)
				{
					Notify(true, "Creative grade changed or an inline edit is active. Reopen the file dialog.");
					return;
				}
				QString error;
				if (save)
				{
					QString written;
					if (!Write(files.front(), grade, written, error))
						Notify(true, error);
					else
						Notify(false, "Creative grade saved.");
				}
				else
				{
					ArrType values;
					if (!Read(files.front(), values, error))
						Notify(true, error);
					else
					{
						action_project_grade_apply(ScopeAny(global::_app->id), values);
						Notify(false, "Creative grade loaded.");
					}
				}
			});
			picker->open();
		});
	}

	void CloseDialog()
	{
		++generation;
		if (dialog)
		{
			dialog->reject();
			dialog.clear();
		}
	}
}
