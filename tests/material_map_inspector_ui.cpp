#include "Render/MaterialMapInspector.hpp"
#include "Generated/Scripts.hpp"
#include "Asset/Sprite.hpp"
#include "Asset/VertexBuffer.hpp"
#include <QSet>
#include <cmath>
#include <cstring>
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
	static void CheckNativeAlphaGeometry()
	{
		auto check=[](bool ok,const QString& why){if(!ok) throw why;};
		const IntType previousBuffer=global::buffer_current;
		const IntType previousVbuffer=global::vbuffer_current;
		const RealType previousAlpha=draw_get_alpha();
		const IntType previousColor=draw_get_color();
		auto reference=[&](IntType surface,IntType wid,IntType hei)
		{
			ArrType arr;
			global::buffer_current=buffer_create(wid*hei*4,buffer_fixed,4);
			buffer_get_surface(global::buffer_current,surface,0);
			for(IntType y=0;y<hei;++y)
				for(IntType x=0;x<wid;++x)
					arr[x][y]=buffer_read_alpha(x,y,wid);
			buffer_delete(global::buffer_current);
			return arr;
		};
		auto exact=[&](const ArrType& got,const ArrType& expected,IntType wid,IntType hei)
		{
			check(got.Size()==wid && expected.Size()==wid,"native alpha column count changed");
			for(IntType x=0;x<wid;++x)
			{
				const auto& a=got.ValueRef(x).Arr();
				const auto& b=expected.ValueRef(x).Arr();
				check(a.Size()==hei && b.Size()==hei,"native alpha row count changed");
				for(IntType y=0;y<hei;++y)
				{
					const auto& av=a.ValueRef(y);const auto& bv=b.ValueRef(y);
					check(av.IsReal() && bv.IsReal(),"native alpha numeric representation changed");
					const RealType aa=av.ToReal(),bb=bv.ToReal();
					check(std::memcmp(&aa,&bb,sizeof(aa))==0,"native alpha bits changed");
				}
			}
		};
		auto begin=[&](IntType w,IntType h)
		{
			const IntType surface=surface_create({w,h});
			check(surface_exists(surface),"native alpha surface creation failed");
			surface_set_target(surface);
			draw_clear_alpha(c_black,0.0);
			gpu_set_blendmode_ext(bm_one,bm_zero);
			draw_set_color(c_white);
			return surface;
		};
		auto finish=[&]()
		{
			surface_reset_target();
			draw_set_alpha(previousAlpha);
			draw_set_color(previousColor);
			gpu_set_blendmode(bm_normal);
		};
		const IntType gradient=begin(256,3);
		for(IntType x=0;x<256;++x)
		{
			draw_set_alpha(RealType(x)/255.0);
			draw_rectangle(x,0,x+1,3,false);
		}
		finish();
		const ArrType gradientReference=reference(gradient,256,3);
		const ArrType gradientActual=surface_get_alpha_array(gradient);
		exact(gradientActual,gradientReference,256,3);
		QSet<int> levels;
		for(IntType x=0;x<256;++x)
			levels.insert(int(std::round(gradientActual.ValueRef(x).Arr().RealValue(1)*255)));
		check(levels.size()>200,"native alpha gradient did not exercise varied levels");
		surface_free(gradient);

		const IntType shape=begin(8,6);
		draw_set_alpha(1.0);
		for(const QPoint& p:{QPoint(1,1),QPoint(2,1),QPoint(1,2),QPoint(5,3)})
			draw_rectangle(p.x(),p.y(),p.x()+1,p.y()+1,false);
		draw_set_alpha(0.5);
		draw_rectangle(6,4,7,5,false);
		finish();
		const ArrType shapeReference=reference(shape,8,6);
		const ArrType shapeActual=surface_get_alpha_array(shape);
		exact(shapeActual,shapeReference,8,6);
		int opaque=0,partial=0,edges=0;
		auto full=[&](IntType x,IntType y){
			return x>=0 && y>=0 && x<8 && y<6 && shapeReference.ValueRef(x).Arr().RealValue(y)==1.0;
		};
		for(IntType x=0;x<8;++x)
			for(IntType y=0;y<6;++y)
			{
				const RealType a=shapeReference.ValueRef(x).Arr().RealValue(y);
				if(a>0 && a<1) ++partial;
				if(full(x,y))
				{
					++opaque;
					edges+=int(!full(x-1,y))+int(!full(x+1,y))+int(!full(x,y-1))+int(!full(x,y+1));
				}
			}
		check(opaque==4 && partial==1 && edges==12,"native alpha shape occupancy differs");
		auto makeMesh=[&](const ArrType& arr)
		{
			vbuffer_start();
			vbuffer_add_pixels(arr,point3D(IntType(0)));
			return vbuffer_done().ToInt();
		};
		const IntType oldMesh=makeMesh(shapeReference),newMesh=makeMesh(shapeActual);
		const auto* old=FindVertexBuffer(oldMesh);
		const auto* now=FindVertexBuffer(newMesh);
		check(old && now && old->numIndices==edges*6 && now->numIndices==old->numIndices &&
			old->numVertices==now->numVertices && old->numVertices>0 &&
			old->vertexData.Size()==old->numVertices && now->vertexData.Size()==now->numVertices &&
			old->indexData.Size()==old->numIndices && now->indexData.Size()==now->numIndices,
			"native alpha extrusion mesh topology changed");
		for(IntType i=0;i<old->numVertices;++i)
		{
			const auto& a=old->vertexData.Value(i);const auto& b=now->vertexData.Value(i);
			const float av[]={a.x,a.y,a.z,a.u,a.v},bv[]={b.x,b.y,b.z,b.u,b.v};
			check(std::memcmp(av,bv,sizeof(av))==0 && a.data1==b.data1 && a.data2==b.data2 && a.tangent==b.tangent,
				"native alpha extrusion vertex/UV/normal changed");
		}
		for(IntType i=0;i<old->numIndices;++i)
			check(old->indexData.Value(i)==now->indexData.Value(i),"native alpha extrusion index changed");
		vbuffer_destroy(oldMesh);vbuffer_destroy(newMesh);surface_free(shape);
		global::buffer_current=previousBuffer;global::vbuffer_current=previousVbuffer;
		std::fprintf(stderr,"native alpha gradient and exact extruded mesh passed\n");
		std::fflush(stderr);
	}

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
			CheckNativeAlphaGeometry();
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
