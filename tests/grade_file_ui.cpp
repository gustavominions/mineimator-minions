#include "Render/GradePresetFile.hpp"
#include <QApplication>
#include <QCoreApplication>
#include <QDialogButtonBox>
#include <QElapsedTimer>
#include <QEventLoop>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QJsonDocument>
#include <QKeyEvent>
#include <QLineEdit>
#include <QMouseEvent>
#include <QPointer>
#include <QPushButton>
#include <QTemporaryDir>
#include <QTimer>
#include <cstdio>
#include <exception>

namespace CppProject
{
	bool RunNativeGradeFileUiTest()
	{
		if (qEnvironmentVariableIntValue("MINEIMATOR_NATIVE_GRADE_FILE_UI_TEST") != 1)
			return false;
		static bool started = false;
		if (started || !global::_app || load_active() || global::_app->window_state != "")
			return true;
		started = true;
		auto check = [](bool value, const QString& message) {
			if (!value)
				throw message;
		};
		auto waitFor = [](auto predicate) {
			QElapsedTimer timer;
			timer.start();
			while (!predicate() && timer.elapsed() < 5000)
			{
				QEventLoop events;
				QTimer::singleShot(10, &events, &QEventLoop::quit);
				events.exec();
			}
			return predicate();
		};
		auto findDialog = []() -> QFileDialog* {
			for (auto* widget : QApplication::topLevelWidgets())
				if (widget->objectName() == "gradePresetFileDialog" && widget->isVisible())
					return qobject_cast<QFileDialog*>(widget);
			return nullptr;
		};
		auto open = [&](bool save) {
			GradePresetFile::QueueDialog(save);
			check(waitFor([&] { return findDialog() != nullptr; }), "grade file chooser did not open");
			QPointer<QFileDialog> picker = findDialog();
			check(picker && picker->acceptMode() == (save ? QFileDialog::AcceptSave : QFileDialog::AcceptOpen),
				"wrong native grade file chooser mode");
			return picker;
		};
		auto choose = [&](QPointer<QFileDialog> picker, const QString& path) {
			const QFileInfo file(path);
			picker->setDirectory(file.absolutePath());
			QPointer<QLineEdit> edit = picker->findChild<QLineEdit*>("fileNameEdit");
			QPointer<QDialogButtonBox> buttons = picker->findChild<QDialogButtonBox*>("buttonBox");
			check(edit && buttons, "grade file chooser controls missing");
			QPointer<QPushButton> accept = buttons->button(picker->acceptMode() == QFileDialog::AcceptSave ?
				QDialogButtonBox::Save : QDialogButtonBox::Open);
			check(accept && waitFor([&] { return picker && edit && accept && edit->isVisible() && accept->isVisible() &&
				QFileInfo(picker->directory().absolutePath()).canonicalFilePath() == file.absoluteDir().canonicalPath(); }),
				"grade chooser directory was not ready");
			edit->setFocus();
			edit->selectAll();
			for (const QChar ch : file.fileName())
			{
				const int key = ch.toUpper().unicode();
				QKeyEvent press(QEvent::KeyPress, key, Qt::NoModifier, QString(ch));
				QKeyEvent release(QEvent::KeyRelease, key, Qt::NoModifier, QString(ch));
				qApp->sendEvent(edit.data(), &press);
				qApp->sendEvent(edit.data(), &release);
			}
			check(waitFor([&] {
				if (!picker || !accept || !accept->isEnabled())
					return false;
				const QStringList selected = picker->selectedFiles();
				return selected.size() == 1 && QFileInfo(selected.front()).fileName() == file.fileName() &&
					QFileInfo(selected.front()).absoluteDir().canonicalPath() == file.absoluteDir().canonicalPath();
			}), "grade chooser did not select requested filename");
			auto accepted = std::make_shared<bool>(false);
			QObject::connect(picker.data(), &QFileDialog::accepted, picker.data(), [accepted] { *accepted = true; });
			const QPoint point = accept->rect().center();
			QMouseEvent press(QEvent::MouseButtonPress, QPointF(point), QPointF(accept->mapTo(picker.data(), point)),
				QPointF(accept->mapToGlobal(point)), Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
			QMouseEvent release(QEvent::MouseButtonRelease, QPointF(point), QPointF(accept->mapTo(picker.data(), point)),
				QPointF(accept->mapToGlobal(point)), Qt::LeftButton, Qt::NoButton, Qt::NoModifier);
			qApp->sendEvent(accept.data(), &press);
			if (accept) qApp->sendEvent(accept.data(), &release);
			check(waitFor([&] { return *accepted && (!picker || !picker->isVisible()); }), "grade chooser did not emit accepted");
			QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
		};

		try
		{
			ScopeAny scope(global::_app->id);
			popup_close(scope);
			project_reset(scope);
			const auto neutral = project_grade_preset();
			ArrType values = project_grade_default();
			values[0] = .5;
			values[1] = -.2;
			values[4] = 1.5;
			values[6] = IntType(0x123456);
			check(action_project_grade_apply(scope, values), "native grade authoring failed");
			const auto authored = project_grade_preset();
			const auto expected = QJsonDocument(authored).toJson(QJsonDocument::Compact);
			const auto history = global::_app->history_amount;
			const auto exposure = global::_app->project_render_exposure;
			const auto gamma = global::_app->project_render_gamma;
			const auto mapper = global::_app->project_render_tonemapper;
			QTemporaryDir root;
			check(root.isValid(), "grade fixture directory missing");
			const QString path = root.filePath("look.migrade");
			choose(open(true), path);
			QFile file(path);
			check(file.open(QIODevice::ReadOnly) && file.readAll() == expected, "native save did not write canonical grade");
			file.close();
			check(project_grade_preset() == authored && global::_app->history_amount == history, "grade save changed scene");
			choose(open(true), path);
			check(file.open(QIODevice::ReadOnly) && file.readAll() == expected, "existing grade file changed");
			file.close();
			check(action_project_grade_apply(scope, project_grade_default()), "grade reset setup failed");
			const auto resetHistory = global::_app->history_amount;
			choose(open(false), path);
			check(project_grade_preset() == authored && global::_app->history_amount == resetHistory + 1,
				"native load did not apply as one grade history action");
			const auto loadedHistory = global::_app->history_amount;
			choose(open(false), path);
			check(global::_app->history_amount == loadedHistory, "grade no-op load added history");
			const QString bad = root.filePath("invalid.migrade");
			QFile malformed(bad);
			check(malformed.open(QIODevice::WriteOnly) && malformed.write("{broken") == 7, "malformed fixture failed");
			malformed.close();
			choose(open(false), bad);
			check(project_grade_preset() == authored && global::_app->history_amount == loadedHistory,
				"invalid file changed authored grade");
			const QString bomPath = root.filePath("bom.migrade");
			const QByteArray bomBytes = QByteArray("\xef\xbb\xbf", 3) + expected;
			QFile bomFile(bomPath);
			check(bomFile.open(QIODevice::WriteOnly) && bomFile.write(bomBytes) == bomBytes.size(), "BOM fixture write failed");
			bomFile.close();
			check(action_project_grade_apply(scope, project_grade_default()), "BOM reset setup failed");
			const auto bomHistory = global::_app->history_amount;
			choose(open(false), bomPath);
			check(project_grade_preset() == authored && global::_app->history_amount == bomHistory + 1,
				"native BOM load did not apply as one grade history action");
			action_toolbar_undo(scope);
			check(project_grade_preset() == neutral, "BOM grade undo failed");
			action_toolbar_redo(scope);
			check(project_grade_preset() == authored, "BOM grade redo failed");
			const auto bomLoadedHistory = global::_app->history_amount;
			choose(open(false), bomPath);
			check(project_grade_preset() == authored && global::_app->history_amount == bomLoadedHistory,
				"BOM grade no-op added history");
			check(bomFile.open(QIODevice::ReadOnly) && bomFile.readAll() == bomBytes, "native BOM import changed input");
			bomFile.close();
			std::fprintf(stderr, "native creative grade BOM chooser import and history passed\n");
			auto stale = open(false);
			check(action_project_grade_apply(scope, project_grade_default()), "stale grade setup failed");
			const auto staleHistory = global::_app->history_amount;
			choose(stale, path);
			check(project_grade_preset() == neutral && global::_app->history_amount == staleHistory, "stale chooser applied grade");
			check(global::_app->project_render_exposure == exposure && global::_app->project_render_gamma == gamma &&
				global::_app->project_render_tonemapper == mapper, "grade chooser changed technical settings");
			auto canceled = open(false);
			auto* buttons = canceled->findChild<QDialogButtonBox*>("buttonBox");
			check(buttons && buttons->button(QDialogButtonBox::Cancel), "cancel button missing");
			buttons->button(QDialogButtonBox::Cancel)->click();
			check(waitFor([&] { return !canceled || !canceled->isVisible(); }), "grade cancel did not close");
			QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
			check(project_grade_preset() == neutral && global::_app->history_amount == staleHistory, "grade cancel changed scene");
			auto reset = open(false);
			project_reset(scope);
			QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
			check(!reset || !reset->isVisible(), "project reset left grade chooser open");
			GradePresetFile::QueueDialog(true);
			project_reset(scope);
			qApp->processEvents();
			check(!findDialog(), "stale queued grade chooser opened after reset");
			std::fprintf(stderr, "native creative grade file chooser save/load, no-op, cancel, stale and reset checks passed\n");
			std::fflush(stderr);
			qApp->exit(0);
		}
		catch (const QString& error)
		{
			GradePresetFile::CloseDialog();
			std::fprintf(stderr, "native creative grade file UI failed: %s\n", qPrintable(error));
			std::fflush(stderr);
			qApp->exit(1);
		}
		catch (const std::exception& error)
		{
			GradePresetFile::CloseDialog();
			std::fprintf(stderr, "native creative grade file UI failed: %s\n", error.what());
			std::fflush(stderr);
			qApp->exit(1);
		}
		return true;
	}
}
