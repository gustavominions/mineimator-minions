#include "Render/CameraLensService.hpp"
#include "Animation/NativeTimelineEdit.hpp"
#include "Asset/Surface.hpp"
#include "Render/GraphicsApiHandler.hpp"
#include <QApplication>
#include <QTableWidget>
#include <QPixmap>
#include <QTabWidget>
#include <vector>
#include <cmath>
#include <QComboBox>
#include <QJsonArray>
#include <QCoreApplication>
#include <QDialog>
#include <QLabel>
#include <QLineEdit>
#include <QDoubleSpinBox>
#include <QPointer>
#include <QPushButton>
#include <cstdio>
#include <exception>

namespace CppProject
{
	QDialog* OpenLightTemperatureEditor(obj_timeline* light);
	bool QueueViewportScopesSnapshot(IntType viewId);
	bool RunNativeCameraLensUiTest()
	{
		if (qEnvironmentVariableIntValue("MINEIMATOR_NATIVE_CAMERA_LENS_TEST") != 1)
			return false;
		static bool started = false;
		if (started || !global::_app || load_active() || global::_app->window_state != "")
			return true;
		auto* viewport = ObjTypeOpt(obj_view, global::_app->view_main);
		auto* sourceSurface = viewport ? FindSurface(viewport->surface.ToInt()) : nullptr;
		if (!sourceSurface || sourceSurface->size.isEmpty())
			return true;
		started = true;
		auto check = [](bool condition, const QString& reason) {
			if (!condition)
				throw reason;
		};

		try
		{
			ScopeAny scope(global::_app->id);
			const auto marker = global::_app->timeline_marker;
			const auto history = global::_app->history_amount;
			const auto changed = global::_app->project_changed;
			GFX->SubmitBatch();
			const QImage source = sourceSurface->ToImage();
			check(!source.isNull() && source.format() == QImage::Format_RGBA8888, "Native viewport source unavailable");
			check(QueueViewportScopesSnapshot(viewport->id), "Native viewport scopes capture failed");
			check(sourceSurface->ToImage() == source && global::_app->timeline_marker == marker &&
				global::_app->history_amount == history && global::_app->project_changed == changed,
				"Viewport snapshot changed source or authored state");
			qApp->processEvents();
			QPointer<QDialog> scopeDialog;
			for (auto* widget : QApplication::topLevelWidgets())
				if (widget->objectName() == "viewportScopesDialog")
					scopeDialog = qobject_cast<QDialog*>(widget);
			check(scopeDialog && scopeDialog->isVisible(), "Viewport scopes dialog did not open");
			auto* values = scopeDialog->findChild<QTableWidget*>("viewportScopesValues");
			auto* close = scopeDialog->findChild<QPushButton*>("viewportScopesClose");
			auto* plot = scopeDialog->findChild<QLabel*>("viewportScopesWaveform");
			const int cols = std::min(source.width(), 32);
			check(values && values->rowCount() == cols && close && plot && plot->isVisible(), "Viewport scopes controls missing");
			std::vector<double> lo(cols,1), hi(cols,0), sum(cols,0);
			std::vector<qint64> visible(cols,0);
			std::vector<qint64> density(129 * 129,0);
			std::array<std::array<qint64,256>,4> histogram{};
			std::vector<std::array<int,3>> rgbMin(cols,{255,255,255}), rgbMax(cols,{0,0,0});
			std::vector<std::array<qint64,3>> rgbSum(cols);
			for (int y = 0; y < source.height(); ++y)
				for (int x = 0; x < source.width(); ++x)
				{
					const uchar* pixel = source.constScanLine(y) + x * 4;
					if (!pixel[3]) continue;
					const int c = x * cols / source.width();
					const double luma = (2126 * pixel[0] + 7152 * pixel[1] + 722 * pixel[2]) / 2550000.0;
					lo[c] = std::min(lo[c],luma);
					hi[c] = std::max(hi[c],luma);
					sum[c] += luma;
					++visible[c];
					for (int ch=0; ch<3; ++ch) ++histogram[ch][pixel[ch]];
					++histogram[3][(2126*pixel[0]+7152*pixel[1]+722*pixel[2]+5000)/10000];
					for (int ch=0; ch<3; ++ch)
					{
						rgbMin[c][ch]=std::min(rgbMin[c][ch],int(pixel[ch]));
						rgbMax[c][ch]=std::max(rgbMax[c][ch],int(pixel[ch]));
						rgbSum[c][ch]+=pixel[ch];
					}
					const double cb = (-1146*pixel[0] - 3854*pixel[1] + 5000*pixel[2]) / 2550000.0;
					const double cr = (5000*pixel[0] - 4542*pixel[1] - 458*pixel[2]) / 2550000.0;
					const int dx = int(std::floor((cb + 0.5)*128 + 0.5));
					const int dy = int(std::floor((0.5 - cr)*128 + 0.5));
					++density[dy*129+dx];
				}
			check(std::any_of(visible.begin(), visible.end(), [](qint64 n) { return n > 0; }), "Viewport source has no visible pixels");
			for (int c = 0; c < cols; ++c)
				check(values->item(c,0)->text().toLongLong() == visible[c] &&
					std::abs(values->item(c,1)->text().toDouble() - (visible[c] ? lo[c] : 0)) < 1e-7 &&
					std::abs(values->item(c,2)->text().toDouble() - (visible[c] ? sum[c] / visible[c] : 0)) < 1e-7 &&
					std::abs(values->item(c,3)->text().toDouble() - hi[c]) < 1e-7, "Native viewport waveform differs from source pixels");
			auto* vectorPlot = scopeDialog->findChild<QLabel*>("viewportScopesVectorscope");
			check(vectorPlot && vectorPlot->isVisible(), "Native vectorscope plot missing");
			const QImage vectorImage = vectorPlot->pixmap(Qt::ReturnByValue).toImage();
			check(vectorImage.size() == QSize(258,258), "Native vectorscope plot dimensions differ");
			const double peak = std::log1p(double(*std::max_element(density.begin(), density.end())));
			for (int y = 0; y < 129; ++y)
				for (int x = 0; x < 129; ++x)
				{
					const auto count = density[y*129+x];
					const int level = count ? 48 + int(std::round(207*std::log1p(double(count))/peak)) : (x==64 || y==64 ? 40 : 24);
					check(vectorImage.pixelColor(x*2,y*2) == QColor(level,level,level), "Native vectorscope plot differs from source pixel density");
				}
			std::fprintf(stderr, "native viewport vectorscope exact chroma density and alpha coverage passed\n");
			auto* tabs = scopeDialog->findChild<QTabWidget*>("viewportScopesTabs");
			check(tabs && tabs->count()==3 && tabs->tabText(1)=="RGB parade" && tabs->tabText(2)=="Histogram", "Native RGB parade tab missing");
			tabs->setCurrentIndex(1);
			qApp->processEvents();
			auto* rgbPlot = scopeDialog->findChild<QLabel*>("viewportScopesRgbParade");
			auto* rgbValues = scopeDialog->findChild<QTableWidget*>("viewportScopesRgbValues");
			check(rgbPlot && rgbPlot->isVisible() && rgbValues && rgbValues->rowCount()==cols && rgbValues->columnCount()==9,
				"Native RGB parade controls missing");
			const QImage rgbImage = rgbPlot->pixmap(Qt::ReturnByValue).toImage();
			check(rgbImage.size()==QSize(864,220), "RGB parade plot dimensions differ");
			for (int col=0; col<cols; ++col)
				for (int ch=0; ch<3; ++ch)
				{
					const double minimum=visible[col] ? rgbMin[col][ch]/255.0 : 0;
					const double maximum=rgbMax[col][ch]/255.0;
					const double average=visible[col] ? double(rgbSum[col][ch])/(255.0*visible[col]) : 0;
					const double expected[]{minimum,average,maximum};
					for (int n=0; n<3; ++n)
						check(std::abs(rgbValues->item(col,ch*3+n)->text().toDouble()-expected[n])<1e-7,
							"Native RGB parade table differs from actual source pixels");
					if (visible[col])
					{
						const int x=ch*288+(2*col+1)*288/(2*cols);
						const double position=216*(1-average);
						const int y=int(std::round(position));
						const bool tie=std::abs(position-std::floor(position)-0.5)<1e-10;
						check(rgbImage.pixelColor(x,y)==QColor(245,245,245) ||
							(tie && y>0 && rgbImage.pixelColor(x,y-1)==QColor(245,245,245)), "Native RGB parade mean marker differs from source");
					}
				}
			std::fprintf(stderr, "native viewport RGB parade exact channel ranges and means passed\n");
			tabs->setCurrentIndex(2);
			qApp->processEvents();
			auto* tonePlot=scopeDialog->findChild<QLabel*>("viewportScopesHistogram");
			auto* toneValues=scopeDialog->findChild<QTableWidget*>("viewportScopesHistogramValues");
			check(tonePlot && tonePlot->isVisible() && toneValues && toneValues->rowCount()==256 && toneValues->columnCount()==5,
				"Native viewport histogram tab missing");
			const QImage toneImage=tonePlot->pixmap(Qt::ReturnByValue).toImage();
			check(toneImage.size()==QSize(768,256), "Native histogram plot dimensions differ");
			const QColor colors[]{QColor(236,82,82),QColor(86,208,105),QColor(91,150,242),QColor(220,220,220)};
			for (int bin=0; bin<256; ++bin)
			{
				check(toneValues->item(bin,0)->text().toInt()==bin, "Native histogram code label differs");
				for (int ch=0; ch<4; ++ch)
				{
					check(toneValues->item(bin,ch+1)->text().toLongLong()==histogram[ch][bin], "Native histogram exact pixel bin differs");
					const int x=(ch%2)*384+bin, y=(ch/2)*128+126;
					check(toneImage.pixelColor(x,y)==(histogram[ch][bin] ? colors[ch] : QColor(24,24,24)),
						"Native histogram occupancy plot differs from source pixels");
				}
			}
			std::fprintf(stderr,"native viewport histogram exact RGB luma bins and alpha coverage passed\n");
			close->click();
			qApp->processEvents();
			check(!scopeDialog || !scopeDialog->isVisible(), "Viewport scopes dialog did not close");
			check(global::_app->timeline_marker == marker && global::_app->history_amount == history &&
				global::_app->project_changed == changed, "Viewport scopes dialog changed project state");
			std::fprintf(stderr, "native viewport scope snapshot exact source waveform and read-only dialog passed\n");
			popup_close(scope);
			project_reset(scope);
			global::_app->bench_tab = e_bench_tab_LIGHT_SOURCE;
			idVar(global::_app->bench_settings, light_type) = e_tl_type_POINT_LIGHT;
			action_bench_create(scope, e_bench_button_CREATE, false);
			obj_timeline* light = nullptr;
			for (IntType id : Object::GetAll(ID_obj_timeline))
				if (auto* candidate = ObjTypeOpt(obj_timeline, id); candidate && candidate->type == e_tl_type_POINT_LIGHT)
					light = candidate;
			check(light, "Native light creation failed");
			action_tl_keyframe_create(scope, light->id, IntType(0));
			action_tl_keyframe_create(scope, light->id, IntType(10));
			obj_keyframe* lightKey = nullptr;
			obj_keyframe* lightLater = nullptr;
			if (auto* keys = FindList(light->keyframe_list))
				for (const auto& item : keys->vec)
					if (auto* key = ObjTypeOpt(obj_keyframe, item.value.ToInt()))
						if (key->position == IntType(0)) lightKey = key;
						else if (key->position == IntType(10)) lightLater = key;
			check(lightKey && lightLater, "Native light keys missing");
			tl_deselect_all();
			tl_keyframe_select(lightKey->id);
			global::_app->timeline_marker = IntType(0);
			app_update_tl_edit(scope);
			app_update_animate(scope, false, null_, true);
			const VarType oldColor = lightKey->value.Value(e_value_LIGHT_COLOR);
			const VarType laterColor = lightLater->value.Value(e_value_LIGHT_COLOR);
			const RealType lightHistory = global::_app->history_amount;
			QPointer<QDialog> lightDialog = OpenLightTemperatureEditor(light);
			check(lightDialog && lightDialog->isVisible(), "Native custom temperature dialog missing");
			auto* kelvin = lightDialog->findChild<QDoubleSpinBox*>("lightTemperatureKelvin");
			auto* swatch = lightDialog->findChild<QLabel*>("lightTemperatureSwatch");
			auto* applyColor = lightDialog->findChild<QPushButton*>("lightTemperatureApply");
			check(kelvin && swatch && applyColor && kelvin->minimum()==1000 && kelvin->maximum()==20000,
				"Native custom temperature controls absent");
			kelvin->setValue(4123.5);
			check(swatch->text()=="#FFB769" && lightKey->value.Value(e_value_LIGHT_COLOR)==oldColor &&
				global::_app->history_amount==lightHistory, "Temperature preview changed authored color");
			tl_deselect_all();
			tl_keyframe_select(lightLater->id);
			app_update_tl_edit(scope);
			applyColor->click();
			check(lightKey->value.Value(e_value_LIGHT_COLOR)==oldColor && lightLater->value.Value(e_value_LIGHT_COLOR)==laterColor &&
				global::_app->history_amount==lightHistory, "Temperature applied to a stale selected key");
			tl_deselect_all();
			tl_keyframe_select(lightKey->id);
			global::_app->timeline_marker = IntType(0);
			app_update_tl_edit(scope);
			applyColor->click();
			const IntType expectedTint = make_color_rgb(255,183,105);
			check(lightKey->value.Value(e_value_LIGHT_COLOR)==expectedTint && lightLater->value.Value(e_value_LIGHT_COLOR)==laterColor &&
				global::_app->history_amount==lightHistory+1, "Custom temperature did not update only selected key");
			applyColor->click();
			check(global::_app->history_amount==lightHistory+1, "Repeated color introduced unnecessary history");
			action_toolbar_undo(scope);
			check(lightKey->value.Value(e_value_LIGHT_COLOR)==oldColor, "Custom temperature undo failed");
			action_toolbar_redo(scope);
			check(lightKey->value.Value(e_value_LIGHT_COLOR)==expectedTint && lightLater->value.Value(e_value_LIGHT_COLOR)==laterColor,
				"Custom temperature redo changed another key");
			project_reset(scope);
			qApp->processEvents();
			check(!lightDialog || !lightDialog->isVisible(), "Project reset retained custom light temperature dialog");
			std::fprintf(stderr, "native custom light temperature swatch and selected key isolation, history and reset passed\n");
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
			const VarType portrait = find_videotemplate(IntType(720), IntType(1280));
			const VarType square = find_videotemplate(IntType(1080), IntType(1080));
			const VarType scopePreset = find_videotemplate(IntType(2390), IntType(1000));
			check(portrait > 0 && square > 0 && scopePreset > 0, "Native cinematic video templates missing");
			const VarType projectWidth = global::_app->project_video_width, projectHeight = global::_app->project_video_height;
			const VarType originalTemplate = find_videotemplate(projectWidth, projectHeight);
			check(originalTemplate > 0, "Original native video template missing");
			action_project_video_template(scope, portrait);
			check(global::_app->project_video_width == IntType(720) && global::_app->project_video_height == IntType(1280),
				"Native portrait project template failed");
			action_toolbar_undo(scope);
			check(global::_app->project_video_width == projectWidth && global::_app->project_video_height == projectHeight,
				"Native portrait project template undo failed");
			action_toolbar_redo(scope);
			check(global::_app->project_video_width == IntType(720) && global::_app->project_video_height == IntType(1280),
				"Native portrait project template redo failed");
			action_project_video_template(scope, originalTemplate);
			check(global::_app->project_video_width == projectWidth && global::_app->project_video_height == projectHeight &&
				global::_app->history_pos == 0, "Native video template fixture did not restore clean history cursor");
			std::fprintf(stderr, "native shared cinematic video template menu catalog and project action passed\n");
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
			auto* focal = dialog->findChild<QLineEdit*>("cameraLensFocal");
			check(focal && original.verticalFov != 37.84929 && focal->text() == "35",
				"Native stale lens fixture invalid");
			auto reopenLens = [&](double expectedFov) {
				const auto amount = global::_app->history_amount;
				const auto position = global::_app->history_pos;
				const auto dirty = global::_app->project_changed;
				const auto marker = global::_app->timeline_marker;
				const auto cameraSelected = camera->selected, otherSelected = other->selected;
				const auto cameraKeys = camera->keyframe_select_amount, otherKeys = other->keyframe_select_amount;
				const auto editing = global::tl_edit;
				check(CameraLens::OpenEditor(camera, 0) == dialog.data(), "Reopening replaced the pinned lens panel");
				check(CameraLens::Read(camera, 24, 0.0, reading, error) && reading.verticalFov == expectedFov &&
					CameraLens::Read(other, 24, 0.0, otherNow, error) && otherNow.verticalFov == unrelated.verticalFov &&
					global::_app->history_amount == amount && global::_app->history_pos == position &&
					global::_app->project_changed == dirty && global::_app->timeline_marker == marker &&
					camera->selected == cameraSelected && other->selected == otherSelected &&
					camera->keyframe_select_amount == cameraKeys && other->keyframe_select_amount == otherKeys &&
					global::tl_edit == editing, "Reopening lens mutated authored state");
			};
			reopenLens(original.verticalFov);
			check(focal->text().toDouble() == original.focal && preset->currentData().toInt() == 0 &&
				preview->text().contains(QString::number(original.verticalFov, 'f', 5)),
				"Lens reopen did not refresh the committed focal after undo");
			const auto noOpAmount = global::_app->history_amount;
			const auto noOpPosition = global::_app->history_pos;
			const auto noOpDirty = global::_app->project_changed;
			apply->click();
			check(CameraLens::Read(camera, 24, 0.0, reading, error) && reading.verticalFov == original.verticalFov &&
				global::_app->history_amount == noOpAmount && global::_app->history_pos == noOpPosition &&
				global::_app->project_changed == noOpDirty, "Applying refreshed lens was not a no-op");
			const QString committedText = focal->text();
			focal->setText("83.125");
			action_toolbar_redo(scope);
			check(CameraLens::Read(camera, 24, 0.0, reading, error) && reading.verticalFov == 37.84929,
				"Lens native redo failed");
			reopenLens(37.84929);
			check(focal->text() == "83.125" && sensor->text() == "24", "Reopening discarded a focal draft");
			focal->setText(committedText);
			sensor->setText("36");
			reopenLens(37.84929);
			check(focal->text() == committedText && sensor->text() == "36", "Reopening discarded a sensor draft");
			sensor->setText("24");
			preset->setCurrentIndex(preset->findData(85));
			reopenLens(37.84929);
			check(focal->text() == "85" && sensor->text() == "24" && preset->currentData().toInt() == 85,
				"Reopening discarded a preset draft");
			preset->setCurrentIndex(0);
			focal->setText(committedText);
			reopenLens(37.84929);
			check(focal->text().toDouble() == reading.focal,
				"Restoring committed input did not resume lens refresh");
			std::fprintf(stderr, "native lens reopen refreshed committed focal and preserved all drafts\n");
			action_tl_keyframe_create(scope, camera->id, IntType(10));
			CameraLens::Reading beforeBatch0, beforeBatch10;
			check(CameraLens::Read(camera, 24, 0.0, beforeBatch0, error) &&
				CameraLens::Read(camera, 24, 10.0, beforeBatch10, error), "Batch lens fixture keys missing");
			tl_deselect_all();
			for (auto* selectedCamera : {camera, other})
				if (auto* keys = FindList(selectedCamera->keyframe_list))
					for (const auto& item : keys->vec)
						if (auto* key = ObjTypeOpt(obj_keyframe, item.value.ToInt()))
							tl_keyframe_select(key->id);
			app_update_tl_edit(scope);
			auto* batchApply = dialog->findChild<QPushButton*>("cameraLensApplyKeys");
			check(batchApply && camera->keyframe_select_amount == 2 && other->keyframe_select_amount == 1,
				"Selected camera lens keys missing");
			preset->setCurrentIndex(preset->findData(50));
			const auto batchFov = CameraLens::VerticalFov(50, 24);
			const RealType batchHistory = global::_app->history_amount;
			const double batchMarker = global::_app->timeline_marker.ToReal();
			batchApply->click();
			CameraLens::Reading batch0, batch10;
			check(batchFov && CameraLens::Read(camera, 24, 0.0, batch0, error) &&
				CameraLens::Read(camera, 24, 10.0, batch10, error) && batch0.verticalFov == *batchFov &&
				batch10.verticalFov == *batchFov && global::_app->history_amount == batchHistory + 1 &&
				camera->keyframe_select_amount == 2 && other->keyframe_select_amount == 1 &&
				global::_app->timeline_marker.ToReal() == batchMarker &&
				CameraLens::Read(other, 24, 0.0, otherNow, error) && otherNow.verticalFov == unrelated.verticalFov,
				"Native batch lens Apply failed");
			batchApply->click();
			check(global::_app->history_amount == batchHistory + 1, "Batch lens no-op added history");
			action_toolbar_undo(scope);
			check(CameraLens::Read(camera, 24, 0.0, batch0, error) && batch0.verticalFov == beforeBatch0.verticalFov &&
				CameraLens::Read(camera, 24, 10.0, batch10, error) && batch10.verticalFov == beforeBatch10.verticalFov,
				"Native batch lens undo failed");
			action_toolbar_redo(scope);
			check(CameraLens::Read(camera, 24, 0.0, batch0, error) && batch0.verticalFov == *batchFov &&
				CameraLens::Read(camera, 24, 10.0, batch10, error) && batch10.verticalFov == *batchFov,
				"Native batch lens redo failed");
			action_toolbar_undo(scope);
			std::fprintf(stderr, "native camera selected lens keys panel and grouped history passed\n");
			CameraLens::CloseEditor();
			qApp->processEvents();
			tl_deselect_all();
			tl_select(ScopeAny(camera->id));
			app_update_tl_edit(scope);
			check(action_tl_camera_effect_add(scope, e_cam_fx_LIGHT_MANAGEMENT), "Native light-management creation failed");
			obj_timeline* exposureEffect = nullptr;
			if (auto* children = FindList(camera->tree_list))
				for (const auto& item : children->vec)
					if (auto* child = ObjTypeOpt(obj_timeline, item.value.ToInt()))
						if (child->type == e_tl_type_CAMERA_EFFECT && child->camera_effect_type == e_cam_fx_LIGHT_MANAGEMENT)
							exposureEffect = child;
			check(exposureEffect, "Native exposure effect missing");
			action_tl_keyframe_create(scope, exposureEffect->id, IntType(0));
			tl_deselect_all();
			tl_select(ScopeAny(other->id));
			app_update_tl_edit(scope);
			QJsonObject beforeExposure;
			check(CameraLens::ReadExposure(camera, 0, beforeExposure, error), "Native exposure key missing");
			const double previousExposure = beforeExposure["multiplier"].toDouble();
			const RealType exposureHistory = global::_app->history_amount;
			const RealType exposureMarker = global::_app->timeline_marker.ToReal();
			dialog = CameraLens::OpenEditor(camera, 0);
			check(dialog && dialog->isVisible(), "Exposure dialog did not open");
			auto* exposure = dialog->findChild<QLineEdit*>("cameraExposureStops");
			auto* exposureApply = dialog->findChild<QPushButton*>("cameraExposureApply");
			auto* exposureStatus = dialog->findChild<QLabel*>("cameraExposureStatus");
			check(exposure && exposureApply && exposureStatus, "Exposure controls missing");
			exposure->setText("9");
			exposureApply->click();
			check(global::_app->history_amount == exposureHistory, "Invalid exposure changed history");
			exposure->setText("1");
			exposureApply->click();
			QJsonObject resultExposure;
			check(exposureStatus->text().contains("saved") && CameraLens::ReadExposure(camera, 0, resultExposure, error) &&
				resultExposure["multiplier"].toDouble() == 2.0 && resultExposure["stops"].toDouble() == 1.0 &&
				global::_app->history_amount == exposureHistory + 1 && other->selected && !camera->selected &&
				global::_app->timeline_marker.ToReal() == exposureMarker, "Native exposure panel failed");
			exposureApply->click();
			check(global::_app->history_amount == exposureHistory + 1, "Native exposure no-op added history");
			action_toolbar_undo(scope);
			check(CameraLens::ReadExposure(camera, 0, resultExposure, error) &&
				resultExposure["multiplier"].toDouble() == previousExposure, "Native exposure undo failed");
			action_toolbar_redo(scope);
			check(CameraLens::ReadExposure(camera, 0, resultExposure, error) &&
				resultExposure["multiplier"].toDouble() == 2.0, "Native exposure redo failed");
			std::fprintf(stderr, "native camera exposure stops panel and undo history passed\n");
			auto* exposureApplyKeys = dialog->findChild<QPushButton*>("cameraExposureApplyKeys");
			check(exposureApplyKeys && exposureApplyKeys->isEnabled(), "Selected exposure key control missing");
			action_tl_keyframe_create(scope, exposureEffect->id, IntType(10));
			action_tl_keyframe_create(scope, exposureEffect->id, IntType(20));
			check(CameraLens::ApplyExposures({{camera,10,0},{camera,20,-1}}, resultExposure, error),
				"Native distinct exposure fixture failed");
			tl_deselect_all();
			tl_select(ScopeAny(other->id));
			app_update_tl_edit(scope);
			check(action_tl_camera_effect_add(scope, e_cam_fx_LIGHT_MANAGEMENT), "Native unrelated exposure creation failed");
			obj_timeline* otherExposure = nullptr;
			if (const auto* children = FindList(other->tree_list))
				for (const auto& item : children->vec)
					if (auto* child = ObjTypeOpt(obj_timeline, item.value.ToInt());
						child && child->parent == other->id && child->type == e_tl_type_CAMERA_EFFECT &&
						child->camera_effect_type == e_cam_fx_LIGHT_MANAGEMENT)
						otherExposure = child;
			check(otherExposure, "Native unrelated direct exposure missing");
			action_tl_keyframe_create(scope, otherExposure->id, IntType(0));
			check(CameraLens::ApplyExposures({{other,0,2}}, resultExposure, error), "Native unrelated exposure fixture failed");
			auto findExposureKey = [](obj_timeline* timeline, double frame) -> obj_keyframe* {
				if (const auto* keys = FindList(timeline->keyframe_list))
					for (const auto& item : keys->vec)
						if (auto* key = ObjTypeOpt(obj_keyframe, item.value.ToInt());
							key && key->timeline == timeline->id && key->position.ToReal() == frame)
							return key;
				return nullptr;
			};
			auto* exposure0 = findExposureKey(exposureEffect,0);
			auto* exposure10 = findExposureKey(exposureEffect,10);
			auto* exposure20 = findExposureKey(exposureEffect,20);
			auto* unrelatedExposure0 = findExposureKey(otherExposure,0);
			auto* root0 = findExposureKey(camera,0);
			check(exposure0 && exposure10 && exposure20 && unrelatedExposure0 && root0, "Native exposure keys missing");
			const auto rootFov = root0->value.Value(e_value_CAM_FOV).ToReal();
			auto exposureValues = [&] {
				const std::array<CameraLens::ExposureTarget,4> rows{{{camera,0,0},{camera,10,0},{camera,20,0},{other,0,0}}};
				std::array<double,4> values{};
				for (int i=0; i<4; ++i)
				{
					QJsonObject read;
					check(CameraLens::ReadExposure(rows[i].camera, rows[i].frame, read, error), "Native exposure read failed");
					values[i] = read["multiplier"].toDouble();
				}
				check(root0->value.Value(e_value_CAM_FOV).ToReal() == rootFov, "Exposure batch changed camera FOV");
				return values;
			};
			const std::array<double,4> initialExposure{2,1,0.5,4}, changedExposure{0.25,0.25,0.5,4};
			check(exposureValues() == initialExposure, "Native distinguishable exposure controls missing");
			tl_deselect_all();
			tl_keyframe_select(root0->id);
			tl_keyframe_select(unrelatedExposure0->id);
			app_update_tl_edit(scope);
			auto exposureState = [&] {
				return std::array<double,4>{global::_app->history_amount, global::_app->history_pos,
					global::_app->project_changed ? 1.0 : 0.0, global::_app->timeline_marker.ToReal()};
			};
			const auto emptyState = exposureState();
			const auto emptyEditing = global::tl_edit;
			exposure->setText("-2");
			exposureApplyKeys->click();
			check(exposureValues() == initialExposure && exposureState() == emptyState && global::tl_edit == emptyEditing &&
				exposureStatus->text().contains("1 to 256") && root0->selected && unrelatedExposure0->selected,
				"Exposure batch accepted only unrelated selected keys");
			tl_keyframe_select(exposure0->id);
			tl_keyframe_select(exposure10->id);
			app_update_tl_edit(scope);
			auto exposureSelection = [&] {
				return exposure0->selected && exposure10->selected && !exposure20->selected &&
					root0->selected && unrelatedExposure0->selected && exposureEffect->keyframe_select_amount == 2 &&
					otherExposure->keyframe_select_amount == 1 && camera->keyframe_select_amount == 1;
			};
			check(exposureSelection(), "Native selected exposure and unrelated keys missing");
			const auto exposureBatchBefore = exposureState();
			const auto exposureBatchEditing = global::tl_edit;
			check(exposureBatchBefore[1] == 0, "Native exposure fixture contains pending redo");
			exposure->setText("9");
			exposureApplyKeys->click();
			check(exposureValues() == initialExposure && exposureState() == exposureBatchBefore && exposureSelection() &&
				global::tl_edit == exposureBatchEditing && exposureStatus->text().contains("-8 to +8"), "Invalid exposure batch changed native state");
			exposure->setText("-2");
			exposureApplyKeys->click();
			const auto exposureBatchAfter = exposureState();
			check(exposureValues() == changedExposure && exposureSelection() && exposureStatus->text().contains("2 changed") &&
				exposureBatchAfter[0] == exposureBatchBefore[0]+1 && exposureBatchAfter[1] == 0 &&
				exposureBatchAfter[3] == exposureBatchBefore[3] && global::tl_edit == exposureBatchEditing,
				"Native selected exposure batch did not isolate two keys in one history event");
			exposureApplyKeys->click();
			check(exposureValues() == changedExposure && exposureState() == exposureBatchAfter && exposureSelection() &&
				global::tl_edit == exposureBatchEditing && exposureStatus->text().contains("0 changed"), "Repeated exposure batch changed state");
			action_toolbar_undo(scope);
			check(exposureValues() == initialExposure && exposureState()[0] == exposureBatchAfter[0] && exposureState()[1] == 1,
				"Native selected exposure batch undo did not restore every key");
			action_toolbar_redo(scope);
			check(exposureValues() == changedExposure && exposureState()[0] == exposureBatchAfter[0] && exposureState()[1] == 0,
				"Native selected exposure batch redo did not restore every key");
			std::fprintf(stderr, "native camera selected effect exposure keys grouped history and isolation passed\n");
			CameraLens::CloseEditor();
			qApp->processEvents();
			const double rawMultiplier = 1.0 / 3.0;
			QList<QPair<IntType, VarType>> rawExposureEdits;
			rawExposureEdits.append(qMakePair(IntType(e_value_CAM_FX_EXPOSURE), VarType(rawMultiplier)));
			check(NativeTimelineEdit::ApplyTimelineEdits(exposureEffect, 0, true, rawExposureEdits), "Native raw exposure edit failed");
			QJsonObject rawReading;
			check(CameraLens::ReadExposure(camera,0,rawReading,error) && rawReading["multiplier"].toDouble()==rawMultiplier,
				"Native raw precision fixture was quantized before opening the panel");
			tl_deselect_all();
			tl_select(ScopeAny(other->id));
			app_update_tl_edit(scope);
			const auto rawState=exposureState();
			const auto rawValues=exposureValues();
			dialog=CameraLens::OpenEditor(camera,0);
			check(dialog && dialog->isVisible(),"Native raw exposure dialog missing");
			auto* rawInput=dialog->findChild<QLineEdit*>("cameraExposureStops");
			auto* rawApply=dialog->findChild<QPushButton*>("cameraExposureApply");
			auto* rawStatus=dialog->findChild<QLabel*>("cameraExposureStatus");
			check(rawInput && rawApply && rawStatus,"Native raw exposure controls missing");
			bool rawTextOk=false;
			const double displayedStops=rawInput->text().toDouble(&rawTextOk);
			check(rawTextOk,"Native raw exposure display is not numeric");
			rawApply->click();
			QJsonObject rawAfter;
			check(CameraLens::ReadExposure(camera,0,rawAfter,error) && other->selected && !camera->selected,
				"Native raw exposure apply changed selection or key access");
			const auto rawAfterValues=exposureValues();
			const auto rawAfterState=exposureState();
			const bool rawIdentity=rawAfter==rawReading && rawAfterValues==rawValues && rawAfterState==rawState &&
				rawStatus->text().contains("unchanged");
			std::fprintf(stderr,"native untouched exposure panel raw multiplier before %.17g displayed stops %.17g after %.17g exact %d\n",
				rawMultiplier, displayedStops, rawAfter["multiplier"].toDouble(), int(rawIdentity));
			if (!rawIdentity)
			{
				check(rawAfterValues==std::array<double,4>{0.33333,rawValues[1],rawValues[2],rawValues[3]} &&
					rawAfterState[0]==rawState[0]+1,"Unexpected native raw exposure baseline failure");
				action_toolbar_undo(scope);
				check(exposureValues()==rawValues,"Native raw exposure undo failed");
			}
			auto* rawApplyKeys=dialog->findChild<QPushButton*>("cameraExposureApplyKeys");
			check(rawApplyKeys,"Native raw exposure selected keys apply missing");
			tl_deselect_all();
			tl_keyframe_select(root0->id);
			tl_keyframe_select(unrelatedExposure0->id);
			tl_keyframe_select(exposure0->id);
			tl_keyframe_select(exposure10->id);
			app_update_tl_edit(scope);
			check(exposureSelection(),"Native raw exposure selected and unrelated keys missing");
			const auto rawMixedBefore=exposureState();
			const auto rawMixedEditing=global::tl_edit;
			rawApplyKeys->click();
			const std::array<double,4> rawMixed{rawMultiplier,0.33333,rawValues[2],rawValues[3]};
			const auto rawMixedAfter=exposureState();
			check(exposureValues()==rawMixed && exposureSelection() && global::tl_edit==rawMixedEditing &&
				rawMixedAfter[0]==rawMixedBefore[0]+1 && rawMixedAfter[1]==0 &&
				rawMixedAfter[3]==rawMixedBefore[3] && rawStatus->text().contains("1 changed"),
				"Native raw mixed selected exposure apply changed the representative or unrelated keys");
			rawApplyKeys->click();
			check(exposureValues()==rawMixed && exposureState()==rawMixedAfter && exposureSelection() &&
				global::tl_edit==rawMixedEditing && rawStatus->text().contains("0 changed"),
				"Native raw mixed selected exposure reapply added history");
			action_toolbar_undo(scope);
			check(exposureValues()==rawValues && exposureState()[1]==1,"Native raw mixed selected exposure undo failed");
			action_toolbar_redo(scope);
			check(exposureValues()==rawMixed && exposureState()[1]==0,"Native raw mixed selected exposure redo failed");
			action_toolbar_undo(scope);
			check(exposureValues()==rawValues,"Native raw mixed selected exposure restoration failed");
			std::fprintf(stderr,"native raw representative exposure exact, mixed selected key apply and history passed\n");
			tl_deselect_all();
			tl_select(ScopeAny(other->id));
			app_update_tl_edit(scope);
			rawInput->setText("0.5");
			rawApply->click();
			check(exposureValues()==std::array<double,4>{1.41421,rawValues[1],rawValues[2],rawValues[3]},
				"Native explicit fractional exposure edit failed");
			action_toolbar_undo(scope);
			check(exposureValues()==rawValues,"Native explicit fractional exposure undo failed");
			action_toolbar_redo(scope);
			check(exposureValues()[0]==1.41421,"Native explicit fractional exposure redo failed");
			action_toolbar_undo(scope);
			check(exposureValues()==rawValues,"Native explicit fractional exposure second undo failed");
			action_toolbar_undo(scope);
			check(exposureValues()==changedExposure,"Native raw fixture restoration failed");
			std::fprintf(stderr,"native explicit fractional exposure panel history and unchanged adjacent keys passed\n");
			CameraLens::CloseEditor();
			qApp->processEvents();
			auto* subject = createCamera();
			const VecType origin = point3D_copy(camera->world_pos);
			const VecType ahead = point3D_mul_matrix(point3D(IntType(0), IntType(1), IntType(0)), camera->matrix);
			const VecType direction = vec3_normalize(vec3_sub(ahead, origin));
			const VecType position = vec3_add(origin, vec3_mul(direction, IntType(100)));
			tl_value_set_vec3(ScopeAny(subject->id), e_value_POS_X, position);
			tl_value_set_vec3(ScopeAny(subject->id), e_value_POS_X, position, true);
			tl_update_values(ScopeAny(subject->id));
			subject->update_matrix = true;
			tl_update_matrix(ScopeAny(subject->id));
			tl_deselect_all();
			tl_select(ScopeAny(camera->id));
			app_update_tl_edit(scope);
			check(action_tl_camera_effect_add(scope, e_cam_fx_DOF), "Native DOF creation failed");
			obj_timeline* effect = nullptr;
			if (auto* children = FindList(camera->tree_list))
				for (const auto& item : children->vec)
					if (auto* child = ObjTypeOpt(obj_timeline, item.value.ToInt()))
						if (child->type == e_tl_type_CAMERA_EFFECT && child->camera_effect_type == e_cam_fx_DOF)
							effect = child;
			check(effect, "Native DOF child missing");
			action_tl_keyframe_create(scope, effect->id, IntType(0));
			tl_camera_effects_reset();
			tl_deselect_all();
			tl_select(ScopeAny(other->id));
			app_update_tl_edit(scope);
			CameraLens::FocusReading focus;
			check(CameraLens::ReadFocus(camera, subject, focus, error) && focus.depth == 100,
				"Native optical target depth invalid: " + error);
			const double previous = focus.previousDepth;
			check(previous != focus.depth, "Native DOF fixture already focused");
			const RealType focusHistory = global::_app->history_amount;
			dialog = CameraLens::OpenEditor(camera, 0);
			check(dialog && dialog->isVisible(), "Focus dialog did not open");
			auto* target = dialog->findChild<QComboBox*>("cameraFocusTarget");
			auto* focusApply = dialog->findChild<QPushButton*>("cameraFocusApply");
			auto* focusStatus = dialog->findChild<QLabel*>("cameraFocusStatus");
			check(target && focusApply && focusStatus && !focusApply->isEnabled(), "Native focus controls missing");
			target->setCurrentIndex(target->findData(subject->save_id.ToStr().QStr()));
			check(focusApply->isEnabled(), "Native focus target not selectable");
			focusApply->click();
			qApp->processEvents();
			check(focusStatus->text().contains("saved") &&
				CameraLens::ReadFocus(camera, subject, focus, error) && focus.previousDepth == 100 &&
				global::_app->history_amount == focusHistory + 1 &&
				other->selected && !camera->selected, "Native focus apply failed: " + focusStatus->text());
			focusApply->click();
			check(global::_app->history_amount == focusHistory + 1, "Focus no-op added history");
			action_toolbar_undo(scope);
			check(CameraLens::ReadFocus(camera, subject, focus, error) && focus.previousDepth == previous,
				"Native focus undo failed");
			action_toolbar_redo(scope);
			check(CameraLens::ReadFocus(camera, subject, focus, error) && focus.previousDepth == 100,
				"Native focus redo failed");
			auto* bokeh = dialog->findChild<QComboBox*>("cameraBokehShape");
			auto* bokehApply = dialog->findChild<QPushButton*>("cameraBokehApply");
			auto* bokehStatus = dialog->findChild<QLabel*>("cameraBokehStatus");
			check(bokeh && bokehApply && bokehStatus, "Native bokeh controls missing");
			QJsonObject originalDof;
			check(CameraLens::ConfigureDof(camera, 0, {}, originalDof, error), "Native DOF key unavailable");
			const RealType bokehHistory = global::_app->history_amount;
			bokeh->setCurrentIndex(bokeh->findData(6));
			bokehApply->click();
			QJsonObject shapedDof;
			check(CameraLens::ConfigureDof(camera, 0, {}, shapedDof, error) &&
				shapedDof["blades"].toInt() == 6 && bokehStatus->text().contains("saved") &&
				global::_app->history_amount == bokehHistory + 1 && other->selected && !camera->selected,
				"Native bokeh preset apply failed");
			for (auto it = originalDof.constBegin(); it != originalDof.constEnd(); ++it)
				if (it.key() != "blades")
					check(shapedDof[it.key()] == it.value(), "Bokeh preset changed unrelated native setting");
			bokehApply->click();
			check(global::_app->history_amount == bokehHistory + 1, "Native bokeh no-op added history");
			action_toolbar_undo(scope);
			check(CameraLens::ConfigureDof(camera, 0, {}, shapedDof, error) && shapedDof == originalDof, "Native bokeh undo failed");
			action_toolbar_redo(scope);
			check(CameraLens::ConfigureDof(camera, 0, {}, shapedDof, error) && shapedDof["blades"].toInt() == 6, "Native bokeh redo failed");
			std::fprintf(stderr, "native camera bokeh shape preset panel and grouped history passed\n");
			auto* reopenedExposure = dialog->findChild<QLineEdit*>("cameraExposureStops");
			auto* reopenedApply = dialog->findChild<QPushButton*>("cameraExposureApply");
			check(reopenedExposure && reopenedApply, "Native paired effect controls missing");
			const QString oldStops = reopenedExposure->text();
			const int oldBlades = bokeh->currentData().toInt();
			QJsonObject freshExposure, freshDof, edited;
			check(CameraLens::ApplyExposures({{camera,0,1.25}}, edited, error) &&
				CameraLens::ReadExposure(camera,0,freshExposure,error) &&
				CameraLens::ConfigureDof(camera,0,QJsonObject{{"blades",8}},edited,error) &&
				CameraLens::ConfigureDof(camera,0,{},freshDof,error), "Native external camera effect edits failed");
			const auto freshState = exposureState();
			const auto freshValues = exposureValues();
			check(freshExposure["stops"].isDouble() && freshExposure["stops"].toDouble() != oldStops.toDouble() &&
				oldBlades == 6 && freshDof["blades"].toInt() == 8, "Native effect refresh fixture lacks distinct values");
			check(CameraLens::OpenEditor(camera,0)==dialog && exposureState()==freshState &&
				exposureValues()==freshValues && other->selected && !camera->selected,
				"Native effect panel reopen mutated authored state or selection");
			const QString currentStops = reopenedExposure->text();
			const int currentBlades = bokeh->currentData().toInt();
			reopenedApply->click();
			bokehApply->click();
			QJsonObject afterExposure, afterDof;
			check(CameraLens::ReadExposure(camera,0,afterExposure,error) &&
				CameraLens::ConfigureDof(camera,0,{},afterDof,error), "Native reopened effect readback failed");
			const bool refreshed = currentStops.toDouble()==freshExposure["stops"].toDouble() &&
				currentBlades==8 && afterExposure==freshExposure && afterDof==freshDof &&
				exposureState()==freshState && exposureValues()==freshValues;
			std::fprintf(stderr,"native reopened effects exposure old %s expected %.17g displayed %s after %.17g blades old %d displayed %d after %d exact %d\n",
				qPrintable(oldStops),freshExposure["stops"].toDouble(),qPrintable(currentStops),
				afterExposure["multiplier"].toDouble(),oldBlades,currentBlades,afterDof["blades"].toInt(),int(refreshed));
			check(refreshed,"Untouched reopened camera effects overwrote external edits or history");
			reopenedExposure->setText("0.75");
			bokeh->setCurrentIndex(bokeh->findData(5));
			check(CameraLens::ApplyExposures({{camera,0,-0.5}}, edited, error) &&
				CameraLens::ReadExposure(camera,0,freshExposure,error) &&
				CameraLens::ConfigureDof(camera,0,QJsonObject{{"blades",0}},edited,error) &&
				CameraLens::ConfigureDof(camera,0,{},freshDof,error), "Native external edits with drafts failed");
			const auto draftState = exposureState();
			const auto draftValues = exposureValues();
			check(CameraLens::OpenEditor(camera,0)==dialog && reopenedExposure->text()=="0.75" &&
				bokeh->currentData().toInt()==5 && exposureState()==draftState && exposureValues()==draftValues,
				"Reopening discarded an exposure or bokeh draft");
			reopenedExposure->setText(currentStops);
			bokeh->setCurrentIndex(bokeh->findData(8));
			check(CameraLens::OpenEditor(camera,0)==dialog && reopenedExposure->text().toDouble()==freshExposure["stops"].toDouble() &&
				bokeh->currentData().toInt()==0 && exposureState()==draftState && exposureValues()==draftValues,
				"Restoring committed effect controls did not resume refresh");
			reopenedApply->click();
			bokehApply->click();
			check(CameraLens::ReadExposure(camera,0,afterExposure,error) && afterExposure==freshExposure &&
				CameraLens::ConfigureDof(camera,0,{},afterDof,error) && afterDof==freshDof &&
				exposureState()==draftState && exposureValues()==draftValues,
				"Refreshed effect no-op changed native state");
			check(CameraLens::ConfigureDof(camera,0,QJsonObject{{"blades",7}},edited,error) &&
				CameraLens::ConfigureDof(camera,0,{},freshDof,error), "Native custom bokeh fixture failed");
			const auto customState=exposureState();
			check(CameraLens::OpenEditor(camera,0)==dialog && bokeh->currentData().toInt()==-1,
				"Reopening a nonpreset native blade count retained a stale preset");
			bokehApply->click();
			check(CameraLens::ConfigureDof(camera,0,{},afterDof,error) && afterDof==freshDof &&
				exposureState()==customState && other->selected && !camera->selected,
				"Custom bokeh refresh authored a stale preset");
			std::fprintf(stderr,"native camera effect reopen refresh preserves exact external values and deliberate drafts\n");
			CameraLens::CloseEditor();
			qApp->processEvents();
			QJsonObject cut;
			check(!CameraLens::ReadCut(0, cut, error), "Cut accepted camera without aligned keyframe");
			action_tl_keyframe_create(scope, subject->id, IntType(0));
			check(CameraLens::ReadCut(0, cut, error) && cut["visible_camera_save_ids"].toArray().size() == 3,
				"Native aligned cameras missing: " + error);
			const QJsonArray order = cut["cameras"].toArray();
			const QString firstId = order.first().toObject()["camera_save_id"].toString();
			const QString lastId = order.last().toObject()["camera_save_id"].toString();
			const VarType firstObject = save_id_find(StringType(firstId));
			const VarType lastObject = save_id_find(StringType(lastId));
			auto* firstCamera = ObjTypeOpt(obj_timeline, firstObject.ToInt());
			auto* lastCamera = ObjTypeOpt(obj_timeline, lastObject.ToInt());
			check(firstCamera && lastCamera && firstCamera != lastCamera, "Native camera order invalid");
			tl_deselect_all();
			tl_select(ScopeAny(firstCamera->id));
			app_update_tl_edit(scope);
			const RealType cutHistory = global::_app->history_amount;
			dialog = CameraLens::OpenEditor(lastCamera, 0);
			check(dialog && dialog->isVisible(), "Cut dialog did not open");
			auto* cutApply = dialog->findChild<QPushButton*>("cameraCutApply");
			auto* cutStatus = dialog->findChild<QLabel*>("cameraCutStatus");
			check(cutApply && cutStatus, "Cut controls missing");
			cutApply->click();
			qApp->processEvents();
			check(CameraLens::ReadCut(0, cut, error) && cut["authored_camera_save_id"].toString() == lastId &&
				cut["visible_camera_save_ids"].toArray().size() == 1 &&
				cut["selection_override"].toBool() && cutStatus->text().contains("2 changed") &&
				global::_app->history_amount == cutHistory + 1 && firstCamera->selected && !lastCamera->selected,
				"Native cut failed: " + cutStatus->text());
			cutApply->click();
			check(global::_app->history_amount == cutHistory + 1, "Cut no-op added history");
			action_toolbar_undo(scope);
			check(CameraLens::ReadCut(0, cut, error) && cut["visible_camera_save_ids"].toArray().size() == 3,
				"Native cut undo failed");
			action_toolbar_redo(scope);
			check(CameraLens::ReadCut(0, cut, error) && cut["visible_camera_save_ids"].toArray().size() == 1 &&
				cut["authored_camera_save_id"].toString() == lastId, "Native cut redo failed");
			for (IntType frame=20; frame<30; ++frame)
				action_tl_keyframe_create(scope, lastCamera->id, frame);
			tl_deselect_all();
			tl_select(ScopeAny(firstCamera->id));
			app_update_tl_edit(scope);
			const auto shotMarker=global::_app->timeline_marker;
			const auto shotHistory=global::_app->history_amount;
			const auto shotChanged=global::_app->project_changed;
			auto* openShots=dialog->findChild<QPushButton*>("cameraShotListOpen");
			check(openShots, "Native cut sheet button missing");
			openShots->click();
			qApp->processEvents();
			QPointer<QDialog> shotDialog=dialog->findChild<QDialog*>("cameraShotListDialog");
			check(shotDialog && shotDialog->isVisible(), "Native cut sheet dialog did not open");
			auto* rows=shotDialog->findChild<QTableWidget*>("cameraShotListRows");
			auto* shotPrevious=shotDialog->findChild<QPushButton*>("cameraShotListPrevious");
			auto* shotNext=shotDialog->findChild<QPushButton*>("cameraShotListNext");
			auto* shotRefresh=shotDialog->findChild<QPushButton*>("cameraShotListRefresh");
			check(rows && shotPrevious && shotNext && shotRefresh, "Native cut sheet controls missing");
			auto checkPage=[&](int offset) {
				QJsonObject expected;
				check(CameraLens::ReadCutSheet(offset,8,expected,error), "Native cut sheet oracle failed: "+error);
				const auto frames=expected["frames"].toArray();
				check(rows->rowCount()==frames.size() && shotPrevious->isEnabled()==(offset>0) &&
					shotNext->isEnabled()==!expected["next_offset"].isNull(), "Native cut sheet page controls differ");
				for (int r=0; r<frames.size(); ++r)
				{
					const auto row=frames[r].toObject();
					check(rows->item(r,0)->text().toDouble()==row["frame"].toDouble() &&
						rows->item(r,1)->text()==row["status"].toString(), "Native cut sheet authored frame/status differs");
				}
				check(global::_app->timeline_marker==shotMarker && global::_app->history_amount==shotHistory &&
					global::_app->project_changed==shotChanged && firstCamera->selected && !lastCamera->selected,
					"Native cut sheet mutated editor state");
			};
			checkPage(0);
			check(rows->item(0,1)->text()=="exclusive" && rows->item(0,2)->text()==lastCamera->display_name.ToStr().QStr() &&
				rows->item(0,3)->text().contains("selection override"), "Native cut sheet camera/override labels differ");
			check(shotNext->isEnabled(), "Native cut sheet fixture lacks second page");
			shotNext->click();
			checkPage(8);
			check(rows->item(0,1)->text()=="unaligned" && !rows->item(0,4)->text().isEmpty(), "Native cut sheet missing keys not visible");
			shotPrevious->click();
			checkPage(0);
			shotRefresh->click();
			checkPage(0);
			std::fprintf(stderr,"native camera cut sheet panel paginated authored frames, missing keys and read-only state passed\n");
			auto* go=shotDialog->findChild<QPushButton*>("cameraShotListGo");
			auto* shotStatus=shotDialog->findChild<QLabel*>("cameraShotListStatus");
			check(go && shotStatus && !go->isEnabled(), "Native cut sheet jump controls missing");
			shotNext->click();
			QJsonObject beforeJump;
			check(CameraLens::ReadCutSheet(8,8,beforeJump,error), "Native shot jump oracle failed");
			rows->selectRow(0);
			const double destination=rows->item(0,0)->text().toDouble();
			check(destination!=shotMarker && go->isEnabled(), "Native shot jump fixture has no distinct destination");
			go->click();
			QJsonObject afterJump;
			check(global::_app->timeline_marker==destination && !global::_app->timeline_playing &&
				global::_app->history_amount==shotHistory && global::_app->project_changed==shotChanged &&
				firstCamera->selected && !lastCamera->selected && CameraLens::ReadCutSheet(8,8,afterJump,error) &&
				beforeJump==afterJump && shotStatus->text().contains("Timeline marker at frame"), "Native shot jump changed authored state");
			shotPrevious->click();
			rows->selectRow(0);
			go->click();
			check(global::_app->timeline_marker==0 && global::_app->history_amount==shotHistory &&
				global::_app->project_changed==shotChanged && firstCamera->selected && !lastCamera->selected,
				"Native shot jump to start changed authored state");
			std::fprintf(stderr,"native camera cut sheet navigation moves paused marker without changing authored keys or selection\n");
			auto* previewCut=shotDialog->findChild<QPushButton*>("cameraShotListPreviewCut");
			check(previewCut && previewCut->isVisible() && previewCut->isEnabled() &&
				global::_app->timeline_camera == firstCamera->id, "Native authored cut preview fixture missing");
			struct ShotKey { IntType id; double frame; ArrType values; };
			auto shotKeys=[&] {
				std::vector<ShotKey> keys;
				for (const auto* cam : {camera,other,subject})
					if (const auto* list=FindList(cam->keyframe_list))
						for (const auto& item : list->vec)
							if (const auto* key=ObjTypeOpt(obj_keyframe,item.value.ToInt()))
								keys.push_back({key->id,key->position.ToReal(),key->value.Arr()});
				return keys;
			};
			auto sameShotKeys=[&](const std::vector<ShotKey>& expected) {
				const auto actual=shotKeys();
				if (actual.size()!=expected.size()) return false;
				for (size_t i=0; i<actual.size(); ++i)
				{
					if (actual[i].id!=expected[i].id || actual[i].frame!=expected[i].frame ||
						!(actual[i].values==expected[i].values)) return false;
					for (IntType v=0; v<actual[i].values.Size(); ++v)
						if (actual[i].values.ValueRef(v).GetType()!=expected[i].values.ValueRef(v).GetType()) return false;
				}
				return true;
			};
			auto allSelectionCleared=[] {
				for (IntType id : Object::GetAll(ID_obj_timeline))
					if (const auto* tl=ObjTypeOpt(obj_timeline,id); tl && tl->selected) return false;
				for (IntType id : Object::GetAll(ID_obj_keyframe))
					if (const auto* key=ObjTypeOpt(obj_keyframe,id); key && key->selected) return false;
				return global::tl_edit_amount == 0;
			};
			const auto originalShotKeys=shotKeys();
			check(sameShotKeys(originalShotKeys), "Native shot key snapshot is not exact");
			QJsonObject staleCut;
			check(CameraLens::ApplyCut(firstCamera,0,staleCut,error) && staleCut["authored_camera_save_id"].toString()==firstId,
				"Native stale exclusive cut fixture failed");
			const auto staleKeys=shotKeys();
			const auto staleHistory=global::_app->history_amount;
			const auto staleCursor=global::_app->history_pos;
			const auto staleDirty=global::_app->project_changed;
			const auto staleMarker=global::_app->timeline_marker;
			previewCut->click();
			check(sameShotKeys(staleKeys) && global::_app->history_amount==staleHistory &&
				global::_app->history_pos==staleCursor && global::_app->project_changed==staleDirty &&
				global::_app->timeline_marker==staleMarker && firstCamera->selected && !lastCamera->selected &&
				shotStatus->text().contains("Authored cut changed"), "Stale authored cut preview changed editor state");
			action_toolbar_undo(scope);
			check(sameShotKeys(originalShotKeys), "Native stale cut undo lost authored keys");
			tl_deselect_all();
			obj_keyframe* firstShotKey=nullptr;
			if (const auto* keys=FindList(firstCamera->keyframe_list))
				for (const auto& item : keys->vec)
					if (auto* key=ObjTypeOpt(obj_keyframe,item.value.ToInt()); key && key->position.ToReal()==0)
						firstShotKey=key;
			check(firstShotKey, "Native cut preview selected key missing");
			tl_keyframe_select(firstShotKey->id);
			app_update_tl_edit(scope);
			app_update_animate(scope,false,null_,true);
			shotRefresh->click();
			shotNext->click();
			rows->selectRow(0);
			const auto previewHistory=global::_app->history_amount;
			const auto previewCursor=global::_app->history_pos;
			const auto previewDirty=global::_app->project_changed;
			const auto previewMarker=global::_app->timeline_marker;
			check(rows->item(0,1)->text()=="unaligned" && !previewCut->isEnabled() && go->isEnabled(),
				"Unaligned row allows authored preview");
			previewCut->click();
			check(global::_app->timeline_marker==previewMarker && firstShotKey->selected && firstCamera->selected &&
				global::_app->history_amount==previewHistory && global::_app->history_pos==previewCursor &&
				global::_app->project_changed==previewDirty && sameShotKeys(originalShotKeys),
				"Disabled unaligned preview changed state");
			go->click();
			check(global::_app->timeline_marker!=0 && firstShotKey->selected && firstCamera->selected &&
				global::_app->timeline_camera==firstCamera->id, "Native preview override did not survive ordinary Go");
			shotPrevious->click();
			rows->selectRow(0);
			check(previewCut->isEnabled() && rows->item(0,3)->text().contains("selection override"),
				"Native exclusive override row missing");
			previewCut->click();
			QJsonObject previewedCut;
			check(global::_app->timeline_marker==0 && !global::_app->timeline_playing && allSelectionCleared() &&
				global::_app->timeline_camera==lastCamera->id && sameShotKeys(originalShotKeys) &&
				global::_app->history_amount==previewHistory && global::_app->history_pos==previewCursor &&
				global::_app->project_changed==previewDirty && CameraLens::ReadCut(0,previewedCut,error) &&
				previewedCut["authored_camera_save_id"].toString()==lastId && !previewedCut["selection_override"].toBool() &&
				previewedCut["native_camera_with_current_selection"].toString()==lastId &&
				rows->currentRow()==0 && !rows->item(0,3)->text().contains("selection override"),
				"Authored cut preview did not resolve the native override without authoring");
			tl_select(ScopeAny(firstCamera->id));
			app_update_tl_edit(scope);
			app_update_animate(scope,false,null_,true);
			shotRefresh->click();
			QJsonObject unlockedSheet, unlockedCut;
			check(CameraLens::ReadCutSheet(0,8,unlockedSheet,error) && CameraLens::ReadCut(0,unlockedCut,error),
				"Native unlocked cut control missing");
			check(!lastCamera->lock && lastCamera != firstCamera, "Native lock fixture not distinct");
			action_tl_lock(scope,lastCamera->id);
			check(lastCamera->lock && firstCamera->selected && !lastCamera->selected, "Native camera lock did not apply");
			const auto lockedHistory=global::_app->history_amount;
			const auto lockedChanged=global::_app->project_changed;
			const auto lockedMarker=global::_app->timeline_marker;
			QJsonObject lockedSheet, lockedCut;
			check(CameraLens::ReadCutSheet(0,8,lockedSheet,error) && lockedSheet==unlockedSheet &&
				CameraLens::ReadCut(0,lockedCut,error) && lockedCut==unlockedCut, "Native locked inspection changed cut data");
			shotRefresh->click();
			const auto lockedFrames=lockedSheet["frames"].toArray();
			check(rows->rowCount()==lockedFrames.size() && shotNext->isEnabled(), "Native locked cut sheet did not refresh");
			for (int i=0; i<lockedFrames.size(); ++i)
			{
				const auto row=lockedFrames[i].toObject();
				check(rows->item(i,0)->text().toDouble()==row["frame"].toDouble() &&
					rows->item(i,1)->text()==row["status"].toString(), "Native locked cut sheet row changed");
			}
			check(global::_app->history_amount==lockedHistory && global::_app->project_changed==lockedChanged &&
				global::_app->timeline_marker==lockedMarker, "Native locked inspection mutated scene");
			shotNext->click();
			rows->selectRow(0);
			const double lockedDestination=rows->item(0,0)->text().toDouble();
			check(go->isEnabled() && lockedDestination!=lockedMarker, "Locked cut sheet jump fixture missing");
			go->click();
			check(global::_app->timeline_marker==lockedDestination && global::_app->history_amount==lockedHistory &&
				global::_app->project_changed==lockedChanged && lastCamera->lock && firstCamera->selected && !lastCamera->selected,
				"Native locked cut sheet jump changed authored state");
			cutApply->click();
			check(global::_app->history_amount==lockedHistory && global::_app->timeline_marker==lockedDestination &&
				lastCamera->lock && cutStatus->text().contains("unlocked"), "Locked cut authoring was not rejected");
			std::fprintf(stderr,"native locked camera cut sheet refresh and marker jump preserve lock and history\n");
			const auto lockedShotKeys=shotKeys();
			const auto lockedCursor=global::_app->history_pos;
			shotPrevious->click();
			rows->selectRow(0);
			check(previewCut->isEnabled() && firstCamera->selected && global::_app->timeline_camera==firstCamera->id,
				"Native locked authored preview fixture unavailable");
			previewCut->click();
			check(global::_app->timeline_marker==0 && !global::_app->timeline_playing && lastCamera->lock &&
				global::_app->timeline_camera==lastCamera->id && allSelectionCleared() && sameShotKeys(lockedShotKeys) &&
				global::_app->history_amount==lockedHistory && global::_app->history_pos==lockedCursor &&
				global::_app->project_changed==lockedChanged && shotStatus->text().contains("Authored cut preview"),
				"Native locked authored cut preview changed state or failed to resolve camera");
			std::fprintf(stderr,"native authored cut preview resolves actual camera override without authored changes, stale and locked controls passed\n");
			project_reset(scope);
			qApp->processEvents();
			QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
			check((!dialog || !dialog->isVisible()) && (!shotDialog || !shotDialog->isVisible()), "Project reset did not close camera dialogs");
			std::fprintf(stderr, "native existing camera lens panel controls and project reset passed\n");
			auto* focusCamera = createCamera();
			auto* firstFocus = createCamera();
			action_tl_keyframe_create(scope, focusCamera->id, IntType(0));
			const VecType focusOrigin=point3D_copy(focusCamera->world_pos);
			const VecType focusAhead=point3D_mul_matrix(point3D(IntType(0),IntType(1),IntType(0)),focusCamera->matrix);
			const VecType focusDirection=vec3_normalize(vec3_sub(focusAhead,focusOrigin));
			auto placeFocus = [&](obj_timeline* object, IntType depth) {
				const VecType pos=vec3_add(focusOrigin,vec3_mul(focusDirection,depth));
				tl_value_set_vec3(ScopeAny(object->id),e_value_POS_X,pos);
				tl_value_set_vec3(ScopeAny(object->id),e_value_POS_X,pos,true);
				tl_update_values(ScopeAny(object->id));
				object->update_matrix=true;
				tl_update_matrix(ScopeAny(object->id));
			};
			placeFocus(firstFocus,100);
			tl_deselect_all();
			tl_select(ScopeAny(focusCamera->id));
			app_update_tl_edit(scope);
			check(action_tl_camera_effect_add(scope,e_cam_fx_DOF),"Focus picker fixture DOF creation failed");
			obj_timeline* pickerDof=nullptr;
			if (const auto* children=FindList(focusCamera->tree_list))
				for (const auto& item : children->vec)
					if (auto* child=ObjTypeOpt(obj_timeline,item.value.ToInt()); child && child->type==e_tl_type_CAMERA_EFFECT && child->camera_effect_type==e_cam_fx_DOF)
						pickerDof=child;
			check(pickerDof,"Focus picker fixture DOF missing");
			action_tl_keyframe_create(scope,pickerDof->id,IntType(0));
			tl_camera_effects_reset();
			global::_app->timeline_marker=0;
			tl_deselect_all();
			tl_select(ScopeAny(firstFocus->id));
			app_update_tl_edit(scope);
			dialog=CameraLens::OpenEditor(focusCamera,0);
			check(dialog && dialog->isVisible(),"Focus picker fixture dialog missing");
			auto* picker=dialog->findChild<QComboBox*>("cameraFocusTarget");
			auto* pickerApply=dialog->findChild<QPushButton*>("cameraFocusApply");
			check(picker && pickerApply && !pickerApply->isEnabled(),"Focus picker fixture controls missing");
			const QString firstFocusId=firstFocus->save_id.ToStr().QStr();
			picker->setCurrentIndex(picker->findData(firstFocusId));
			check(picker->currentData().toString()==firstFocusId && pickerApply->isEnabled(),"Initial focus target missing");
			pickerApply->click();
			CameraLens::FocusReading pickerReading;
			check(CameraLens::ReadFocus(focusCamera,firstFocus,pickerReading,error) && pickerReading.previousDepth==100,"Initial focus control failed");
			auto* secondFocus=createCamera();
			placeFocus(secondFocus,160);
			const QString secondFocusId=secondFocus->save_id.ToStr().QStr();
			tl_deselect_all();
			tl_select(ScopeAny(firstFocus->id));
			app_update_tl_edit(scope);
			check(CameraLens::ReadFocus(focusCamera,secondFocus,pickerReading,error) && pickerReading.depth==160 && pickerReading.previousDepth==100,"New focus target geometry control failed");
			QJsonObject pickerBefore,pickerAfter;
			check(CameraLens::ConfigureDof(focusCamera,0,{},pickerBefore,error),"Focus picker initial DOF snapshot failed");
			action_tl_name(scope,StringType("focus renamed"));
			const QString renamedFocus=firstFocus->display_name.ToStr().QStr();
			check(renamedFocus.contains("focus renamed"),"Focus picker native rename failed");
			const auto pickerHistory=global::_app->history_amount;
			const auto pickerCursor=global::_app->history_pos;
			const auto pickerDirty=global::_app->project_changed;
			const auto pickerEditing=global::tl_edit;
			check(CameraLens::OpenEditor(focusCamera,0)==dialog &&
				CameraLens::ConfigureDof(focusCamera,0,{},pickerAfter,error) && pickerAfter==pickerBefore &&
				global::_app->history_amount==pickerHistory && global::_app->history_pos==pickerCursor &&
				global::_app->project_changed==pickerDirty && global::tl_edit==pickerEditing &&
				firstFocus->selected && !secondFocus->selected && !focusCamera->selected &&
				picker->currentData().toString()==firstFocusId && pickerApply->isEnabled(),"Focus picker refresh mutated native state or chosen target");

			const int newTargetIndex=picker->findData(secondFocusId);
			const bool renamed=picker->currentText()==renamedFocus;
			const auto firstFocusObjectId=firstFocus->id;
			action_tl_remove_inline(scope,firstFocusObjectId);
			check(save_id_find(StringType(firstFocusId))==null_,"Focus picker native delete failed");
			tl_deselect_all();
			tl_select(ScopeAny(secondFocus->id));
			app_update_tl_edit(scope);
			const auto deleteHistory=global::_app->history_amount;
			const auto deleteCursor=global::_app->history_pos;
			const auto deleteDirty=global::_app->project_changed;
			const auto deleteEditing=global::tl_edit;
			check(CameraLens::OpenEditor(focusCamera,0)==dialog &&
				CameraLens::ConfigureDof(focusCamera,0,{},pickerAfter,error) && pickerAfter==pickerBefore &&
				global::_app->history_amount==deleteHistory && global::_app->history_pos==deleteCursor &&
				global::_app->project_changed==deleteDirty && global::tl_edit==deleteEditing &&
				secondFocus->selected && !focusCamera->selected,"Deleted focus picker refresh mutated state");
			const bool removed=picker->findData(firstFocusId)<0 && picker->currentIndex()==0 && !pickerApply->isEnabled();
			std::fprintf(stderr,"native focus picker refresh renamed %d new %d deleted %d expected depth %.17g\n",
				int(renamed),newTargetIndex,int(removed),pickerReading.depth);
			check(renamed && newTargetIndex>0 && removed,"Reopened focus picker omitted scene changes");
			picker->setCurrentIndex(picker->findData(secondFocusId));
			pickerApply->click();
			check(CameraLens::ReadFocus(focusCamera,secondFocus,pickerReading,error) && pickerReading.previousDepth==160 &&
				global::_app->history_amount==deleteHistory+1 && secondFocus->selected && !focusCamera->selected,
				"New focus target apply failed");
			action_toolbar_undo(scope);
			check(CameraLens::ConfigureDof(focusCamera,0,{},pickerAfter,error) && pickerAfter==pickerBefore,"New focus target undo failed");
			action_toolbar_redo(scope);
			check(CameraLens::ReadFocus(focusCamera,secondFocus,pickerReading,error) && pickerReading.previousDepth==160,"New focus target redo failed");
			std::fprintf(stderr,"native focus picker refresh preserves selected target and exposes new spatial target with exact history\n");
			project_reset(scope);
			qApp->processEvents();

			check(rawIdentity, "Untouched exposure panel changed raw native multiplier or history");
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
