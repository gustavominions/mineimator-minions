#include "Render/CameraLensService.hpp"
#include <QComboBox>
#include <QCoreApplication>
#include <QDialog>
#include <QLabel>
#include <QLineEdit>
#include <QPointer>
#include <QPushButton>
#include <cstdio>
#include <exception>

namespace CppProject
{
	bool RunNativeCameraLensUiTest()
	{
		if (qEnvironmentVariableIntValue("MINEIMATOR_NATIVE_CAMERA_LENS_TEST") != 1)
			return false;
		static bool started = false;
		if (started || !global::_app || load_active() || global::_app->window_state != "")
			return true;
		started = true;
		auto check = [](bool condition, const QString& reason) {
			if (!condition)
				throw reason;
		};

		try
		{
			ScopeAny scope(global::_app->id);
			popup_close(scope);
			project_reset(scope);
			auto createCamera = [&]() -> obj_timeline* {
				QSet<IntType> previous;
				if (auto* list = FindList(global::_app->project_timeline_list))
					for (const auto& item : list->vec)
						previous.insert(item.value.ToInt());
				global::_app->bench_tab = e_bench_tab_CAMERA;
				action_bench_create(scope, e_bench_button_CREATE, false);
				obj_timeline* camera = nullptr;
				int count = 0;
				if (auto* list = FindList(global::_app->project_timeline_list))
					for (const auto& item : list->vec)
						if (!previous.contains(item.value.ToInt()))
							if (auto* tl = ObjTypeOpt(obj_timeline, item.value.ToInt()))
								if (tl->type == e_tl_type_CAMERA)
								{
									camera = tl;
									++count;
								}
				check(camera && count == 1, "Native camera creation failed");
				return camera;
			};
			auto* camera = createCamera();
			auto* other = createCamera();
			action_tl_keyframe_create(scope, camera->id, IntType(0));
			action_tl_keyframe_create(scope, other->id, IntType(0));
			tl_deselect_all();
			tl_select(ScopeAny(camera->id));
			app_update_tl_edit(scope);
			CameraLens::Reading original, unrelated;
			QString error;
			check(CameraLens::Read(camera, 24, 0.0, original, error) &&
				CameraLens::Read(other, 24, 0.0, unrelated, error), "Camera keyframe missing");
			QPointer<QDialog> dialog = CameraLens::OpenEditor(camera, 0);
			check(dialog && dialog->isVisible(), "Lens dialog did not open");
			qApp->processEvents();
			auto* preset = dialog->findChild<QComboBox*>("cameraLensPreset");
			auto* sensor = dialog->findChild<QLineEdit*>("cameraLensSensor");
			auto* apply = dialog->findChild<QPushButton*>("cameraLensApply");
			auto* preview = dialog->findChild<QLabel*>("cameraLensPreview");
			check(preset && sensor && apply && preview, "Lens controls missing");
			tl_deselect_all();
			tl_select(ScopeAny(other->id));
			app_update_tl_edit(scope);
			const RealType historyBefore = global::_app->history_amount;
			const RealType markerBefore = global::_app->timeline_marker.ToReal();
			preset->setCurrentIndex(preset->findData(35));
			qApp->processEvents();
			check(preview->text().contains("37.84929") && apply->isEnabled(), "Lens preview or Apply unavailable");
			sensor->setText("0");
			check(!apply->isEnabled() && global::_app->history_amount == historyBefore, "Invalid sensor changed history");
			sensor->setText("24");
			check(apply->isEnabled(), "Valid sensor did not enable Apply");
			apply->click();
			qApp->processEvents();
			CameraLens::Reading reading, otherNow;
			check(CameraLens::Read(camera, 24, 0.0, reading, error) && reading.verticalFov == 37.84929 &&
				global::_app->history_amount == historyBefore + 1, "Lens native Apply failed");
			check(CameraLens::Read(other, 24, 0.0, otherNow, error) && otherNow.verticalFov == unrelated.verticalFov &&
				other->selected && !camera->selected && global::_app->timeline_marker.ToReal() == markerBefore,
				"Lens Apply changed unrelated camera or selection");
			apply->click();
			check(global::_app->history_amount == historyBefore + 1, "Lens no-op added history");
			action_toolbar_undo(scope);
			check(CameraLens::Read(camera, 24, 0.0, reading, error) && reading.verticalFov == original.verticalFov,
				"Lens native undo failed");
			action_toolbar_redo(scope);
			check(CameraLens::Read(camera, 24, 0.0, reading, error) && reading.verticalFov == 37.84929,
				"Lens native redo failed");
			project_reset(scope);
			qApp->processEvents();
			QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
			check(!dialog || !dialog->isVisible(), "Project reset did not close lens dialog");
			std::fprintf(stderr, "native camera lens UI checks passed\n");
			std::fflush(stderr);
			qApp->exit(0);
		}
		catch (const QString& error)
		{
			CameraLens::CloseEditor();
			std::fprintf(stderr, "native camera lens UI failed: %s\n", qPrintable(error));
			std::fflush(stderr);
			qApp->exit(1);
		}
		catch (const std::exception& error)
		{
			CameraLens::CloseEditor();
			std::fprintf(stderr, "native camera lens UI failed: %s\n", error.what());
			std::fflush(stderr);
			qApp->exit(1);
		}
		return true;
	}
}
