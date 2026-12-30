#include "Generated/Scripts.hpp"
#include <QCoreApplication>
#include <QDir>
#include <QFileInfo>
#include <cstdio>
#include <exception>

namespace CppProject
{
	bool RunNativeCompositionGuideUiTest()
	{
		if (qEnvironmentVariableIntValue("MINEIMATOR_NATIVE_COMPOSITION_GUIDE_TEST") != 1)
			return false;
		static int phase = 0;
		static int frames = 0;
		if (!global::_app || load_active() || global::_app->window_state != "")
			return true;
		const QDir dir(qEnvironmentVariable("MINEIMATOR_COMPOSITION_CAPTURE_DIR"));
		auto check = [](bool valid, const QString& message) {
			if (!valid)
				throw message;
		};
		try
		{
			ScopeAny app(global::_app->id);
			if (phase == 0)
			{
				check(dir.exists(), "Composition capture directory missing");
				popup_close(app);
				project_reset(app);
				global::_app->project_name = StringType("composition");
				global::_app->bench_tab = e_bench_tab_CAMERA;
				action_bench_create(app, e_bench_button_CREATE, false);
				global::_app->bench_tab = e_bench_tab_SHAPE;
				static_cast<obj_bench_settings*>(Obj(global::_app->bench_settings))->shape_type = e_shape_type_CUBE;
				action_bench_create(app, e_bench_button_CREATE, false);
				tl_deselect_all();
				app_update_tl_edit(app);
				auto* main = ObjTypeOpt(obj_view, global::_app->view_main);
				auto* second = ObjTypeOpt(obj_view, global::_app->view_second);
				check(main && second && !window_exists(e_window_VIEW_SECOND), "Expected embedded editor views");
				if (!second->show)
					action_setting_secondary_view(app);
				check(main->show && second->show, "Native second view not visible");
				global::_app->project_video_width = IntType(640);
				global::_app->project_video_height = IntType(640);
				global::_app->env_ground_show = false;
				global::_app->env_sky_clouds_show = false;
				global::_app->env_fog_show = false;
				global::_app->env_sky_color = make_color_rgb(IntType(64), IntType(96), IntType(128));
				main->camera = view_camera_active;
				second->camera = view_camera_active;
				main->aspect_ratio = true;
				second->aspect_ratio = true;
				main->gizmos = false;
				second->gizmos = false;
				main->transparent_background = false;
				second->transparent_background = false;
				main->grid = true;
				second->grid = true;
				app_update_animate(app, false, null_, true);
				render_world_changed();
				view_changed();
				action_project_composition_guide(app, e_composition_guide_CENTER);
				std::fprintf(stderr, "composition native start center, both views shown\n");
				std::fflush(stderr);
				phase = 1;
				frames = 0;
				return true;
			}
			const IntType mode = phase == 1 ? e_composition_guide_CENTER :
				phase == 2 ? e_composition_guide_SAFE_AREA : e_composition_guide_CINEMA;
			const QString prefix = QString::number(int(mode));
			const bool ready = QFileInfo::exists(dir.filePath(prefix + "-main.json")) &&
				QFileInfo::exists(dir.filePath(prefix + "-second.json")) &&
				QFileInfo::exists(dir.filePath(prefix + "-present.png"));
			if (!ready)
			{
				check(++frames < 180, "Native guide capture not completed for mode " + prefix);
				return true;
			}
			std::fprintf(stderr, "composition native completed mode %d in %d frames\n", int(mode), frames);
			std::fflush(stderr);
			if (phase == 3)
			{
				qApp->exit(0);
				return true;
			}
			++phase;
			frames = 0;
			action_project_composition_guide(app, phase == 2 ? e_composition_guide_SAFE_AREA : e_composition_guide_CINEMA);
			return true;
		}
		catch (const QString& error)
		{
			std::fprintf(stderr, "composition native fixture failed: %s\n", qPrintable(error));
			std::fflush(stderr);
			qApp->exit(1);
		}
		catch (const std::exception& error)
		{
			std::fprintf(stderr, "composition native fixture failed: %s\n", error.what());
			std::fflush(stderr);
			qApp->exit(1);
		}
		return true;
	}
}
