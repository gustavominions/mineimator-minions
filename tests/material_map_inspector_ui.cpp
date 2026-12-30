#include "Render/MaterialMapInspector.hpp"
#include "Generated/Scripts.hpp"
#include "Asset/Sprite.hpp"
#include "Render/TexturePage.hpp"
#include "AppHandler.hpp"
#include "AppWindow.hpp"

#include <QComboBox>
#include <QCoreApplication>
#include <QDialog>
#include <QDialogButtonBox>
#include <QPushButton>
#include <QMouseEvent>
#include <array>
#include <QLabel>
#include <QPointer>
#include <QPixmap>
#include <cstdio>

namespace CppProject
{
	bool RunNativeMaterialMapInspectorTest()
	{
		if (qEnvironmentVariableIntValue("MINEIMATOR_NATIVE_MATERIAL_MAP_TEST") != 1)
			return false;
		static bool started = false;
		if (started || !global::_app || load_active() || global::_app->window_state != "")
			return true;
		started = true;
		auto check = [](bool condition, const QString& error) {
			if (!condition)
				throw error;
		};
		try
		{
			ScopeAny app(global::_app->id);
			popup_close(app);
			project_reset(app);
			const IntType previousPage = TexturePage::currentPageIndex;
			const IntType page = TexturePage::CreatePage();
			TexturePage::SetCurrent(page);
			QImage packed(4, 1, QImage::Format_RGBA8888);
			packed.setPixelColor(0,0,QColor(0,0,0,255));
			packed.setPixelColor(1,0,QColor(255,128,128,128));
			packed.setPixelColor(2,0,QColor(128,229,255,254));
			packed.setPixelColor(3,0,QColor(64,228,65,0));
			auto* sprite = new Sprite(packed, QPoint());
			auto* resource = new obj_resource;
			resource->type = e_res_type_TEXTURE;
			resource->texture = sprite->id;
			resource->ready = true;
			resource->is_video = false;
			resource->filename = StringType("material-fixture.png");
			resource->display_name = StringType("material map fixture");
			resource->material_format = e_material_FORMAT_LABPBR;
			res_add_lists(ScopeAny(resource->id));
			global::res_edit = resource->id;
			auto snapshot = [&]() {
				const auto* frame = sprite->frames[0];
				return frame->pageLoc ? frame->pageLoc->page->image.copy(frame->pageLoc->rect) : frame->image.copy();
			};
			auto unchanged = [&](const QImage& original) {
				check(snapshot() == original,"material inspector changed native texture bytes");
			};
			auto physicalClose = [&](QDialog* dialog) {
				auto* box = dialog->findChild<QDialogButtonBox*>();
				auto* button = box ? box->button(QDialogButtonBox::Close) : nullptr;
				check(button && button->isVisible(),"native material inspector close button missing");
				QMouseEvent press(QEvent::MouseButtonPress, button->rect().center(), Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
				QMouseEvent release(QEvent::MouseButtonRelease, button->rect().center(), Qt::LeftButton, Qt::NoButton, Qt::NoModifier);
				QCoreApplication::sendEvent(button,&press);
				QCoreApplication::sendEvent(button,&release);
				check(!dialog->isVisible(),"native material inspector close button did not close dialog");
				QCoreApplication::sendPostedEvents(nullptr,QEvent::DeferredDelete);
			};
			auto inspect = [&]() {
				const auto amount = global::_app->history_amount;
				const auto dirty = global::_app->project_changed;
				QueueMaterialMapInspector(resource->id);
				qApp->processEvents();
				auto* dialog = App->mainWindow->findChild<QDialog*>("materialMapInspector");
				check(dialog && dialog->isVisible(), "material inspector did not open");
				check(global::_app->history_amount == amount && global::_app->project_changed == dirty,
					"material inspector changed project");
				return dialog;
			};
			auto verify = [&](QDialog* dialog, const char* title, const std::array<int,4>& expected) {
				auto* channel = dialog->findChild<QComboBox*>("materialMapChannel");
				auto* preview = dialog->findChild<QLabel*>("materialMapPreview");
				check(channel && preview, "material inspector controls missing");
				const int index = channel->findText(QString::fromLatin1(title));
				check(index >= 0, QString("missing material channel %1").arg(QString::fromLatin1(title)));
				channel->setCurrentIndex(index);
				qApp->processEvents();
				const QPixmap* pixmap = preview->pixmap();
				check(pixmap && pixmap->size() == packed.size(), "material preview size differs");
				const QImage image = pixmap->toImage();
				for (int x = 0; x < 4; ++x)
					check(image.pixelColor(x,0) == QColor(expected[x],expected[x],expected[x],255),
						QString("material channel %1 pixel %2 differs").arg(QString::fromLatin1(title)).arg(x));
			};
			auto raw = [&](QDialog* dialog) {
				auto* channel = dialog->findChild<QComboBox*>("materialMapChannel");
				auto* preview = dialog->findChild<QLabel*>("materialMapPreview");
				check(channel && preview, "packed preview missing");
				channel->setCurrentIndex(channel->findText("Packed RGB"));
				qApp->processEvents();
				const QImage image = preview->pixmap()->toImage();
				for (int x = 0; x < 4; ++x)
				{
					const QColor pixel = packed.pixelColor(x,0);
					check(image.pixelColor(x,0)==QColor(pixel.red(),pixel.green(),pixel.blue(),255),
						"packed RGB lost transparent texel bytes");
				}
			};
			auto lab = [&](QDialog* dialog) {
				raw(dialog);
				verify(dialog,"Packed alpha",{255,128,254,0});
				verify(dialog,"Roughness",{255,0,127,191});
				verify(dialog,"Metallic",{0,0,255,0});
				verify(dialog,"Map emissive factor",{0,129,255,0});
				verify(dialog,"Reflectance (F0; zero sentinel shown black)",{0,128,255,228});
				verify(dialog,"Map subsurface factor",{0,85,0,0});
			};
			const auto standalone = snapshot();
			auto* dialog = inspect();
			lab(dialog);
			physicalClose(dialog);
			unchanged(standalone);
			check(sprite->frames[0]->MoveToTexturePage(), "native atlas fixture allocation failed");
			const auto atlas = snapshot();
			dialog = inspect();
			lab(dialog);
			physicalClose(dialog);
			unchanged(atlas);
			action_res_material_format(app,e_material_FORMAT_SEUS);
			dialog = inspect();
			raw(dialog);
			verify(dialog,"Roughness",{255,0,127,191});
			verify(dialog,"Metallic",{0,128,229,228});
			verify(dialog,"Map emissive factor",{0,128,255,65});
			check(dialog->findChild<QComboBox*>("materialMapChannel")->findText("Map subsurface factor") < 0,
				"SEUS exposed LabPBR-only channel");
			physicalClose(dialog);
			unchanged(atlas);
			action_toolbar_undo(app);
			check(resource->material_format==e_material_FORMAT_LABPBR,"native format undo failed");
			dialog=inspect();
			lab(dialog);
			QPointer<QDialog> resetDialog(dialog);
			project_reset(app);
			QCoreApplication::sendPostedEvents(nullptr,QEvent::DeferredDelete);
			check(!resetDialog || !resetDialog->isVisible(),"project reset left material inspector open");
			TexturePage::DestroyPage(page);
			TexturePage::SetCurrent(previousPage);
			std::fprintf(stderr,"native material map inspector loaded standalone and atlas pixels, exact channels and read-only history passed\n");
			std::fflush(stderr);
			qApp->exit(0);
		}
		catch (const QString& error)
		{
			CloseMaterialMapInspector();
			std::fprintf(stderr,"native material map inspector failed: %s\n",qPrintable(error));
			std::fflush(stderr);
			qApp->exit(1);
		}
		return true;
	}
}
