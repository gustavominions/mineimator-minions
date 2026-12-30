#include "Render/MaterialMapInspector.hpp"
#include "Generated/Scripts.hpp"
#include "Asset/Sprite.hpp"
#include "Render/TexturePage.hpp"
#include "AppHandler.hpp"
#include "AppWindow.hpp"

#include <QComboBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QLabel>
#include <QPointer>
#include <QPixmap>
#include <QTimer>
#include <QVBoxLayout>
#include <algorithm>
#include <cmath>

namespace CppProject
{
	namespace
	{
		constexpr int PreviewSide = 512;
		enum Channel { PackedRgb, PackedAlpha, Roughness, Metallic, Emissive, Reflectance, Subsurface };

		QPointer<QDialog> inspector;
		quint64 generation = 0;

		QImage Snapshot(const obj_resource* resource, QSize& sourceSize)
		{
			if (!resource || resource->type != e_res_type_TEXTURE || !resource->ready || resource->is_video)
				return {};
			const auto* sprite = FindSprite(IntType(resource->texture));
			if (!sprite || sprite->frames.size() != 1 || !sprite->frames.front())
				return {};
			const auto* frame = sprite->frames.front();
			const QImage* source = &frame->image;
			QRect rect = source->rect();
			if (frame->pageLoc)
			{
				const auto* location = frame->pageLoc;
				if (!location->page)
					return {};
				source = &location->page->image;
				rect = location->rect;
			}
			if (source->isNull() || rect.isEmpty() || !source->rect().contains(rect))
				return {};
			sourceSize = rect.size();
			const QSize size = sourceSize.scaled(PreviewSide, PreviewSide, Qt::KeepAspectRatio)
				.boundedTo(sourceSize).expandedTo(QSize(1, 1));
			QImage image(size, QImage::Format_RGBA8888);
			if (image.isNull())
				return {};
			for (int y = 0; y < size.height(); ++y)
				for (int x = 0; x < size.width(); ++x)
				{
					const int sx = rect.x() + int(qint64(x) * rect.width() / size.width());
					const int sy = rect.y() + int(qint64(y) * rect.height() / size.height());
					image.setPixelColor(x, y, source->pixelColor(sx, sy));
				}
			return image;
		}

		int PreviewByte(double value)
		{
			return int(std::lround(std::clamp(value, 0.0, 1.0) * 255.0));
		}

		QImage ChannelImage(const QImage& packed, bool lab, int channel)
		{
			QImage image(packed.size(), QImage::Format_RGBA8888);
			if (image.isNull())
				return {};
			for (int y = 0; y < packed.height(); ++y)
			{
				const uchar* src = packed.constScanLine(y);
				uchar* dst = image.scanLine(y);
				for (int x = 0; x < packed.width(); ++x, src += 4, dst += 4)
				{
					const int r = src[0], g = src[1], b = src[2], a = src[3];
					const bool metal = g / 255.0 > .898;
					const int value = channel == PackedAlpha ? a :
						channel == Roughness ? 255-r :
						channel == Metallic ? (lab ? (metal ? 255 : 0) : g) :
						channel == Emissive ? (lab ? (a == 255 ? 0 : PreviewByte((a/255.0)/.9961)) : b) :
						channel == Reflectance ? (metal ? 255 : g) :
						channel == Subsurface ? (metal || b/255.0 <= .255 ? 0 : PreviewByte((b/255.0-.255)/.745)) : 0;
					dst[0] = channel == PackedRgb ? r : value;
					dst[1] = channel == PackedRgb ? g : value;
					dst[2] = channel == PackedRgb ? b : value;
					dst[3] = 255;
				}
			}
			return image;
		}

		void OpenInspector(const obj_resource* resource)
		{
			if (inspector)
				inspector->close();
			auto* dialog = new QDialog(App->mainWindow, Qt::Tool);
			inspector = dialog;
			dialog->setAttribute(Qt::WA_DeleteOnClose);
			dialog->setObjectName("materialMapInspector");
			dialog->setWindowTitle("Material map channels");
			auto* root = new QVBoxLayout(dialog);
			QSize original;
			const QImage packed = Snapshot(resource, original);
			const bool lab = resource->material_format == e_material_FORMAT_LABPBR;
			const bool seus = resource->material_format == e_material_FORMAT_SEUS;
			if (packed.isNull() || (!lab && !seus))
			{
				root->addWidget(new QLabel("Native texture pixels or material format unavailable."));
				dialog->show();
				return;
			}
			auto* heading = new QLabel(QString("%1 | %2 | %3 x %4")
				.arg(resource->display_name.ToStr().QStr(), lab ? QString("LabPBR") : QString("SEUS"))
				.arg(original.width()).arg(original.height()));
			heading->setObjectName("materialMapHeading");
			root->addWidget(heading);
			auto* info = new QLabel(lab ?
				"Map factors only. LabPBR metallic codes suppress subsurface; zero reflectance is a native sentinel." :
				"Map factors only. SEUS ignores packed alpha.");
			info->setWordWrap(true);
			root->addWidget(info);
			if (packed.size() != original)
				root->addWidget(new QLabel("Nearest sampled preview (not full resolution)."));
			auto* channel = new QComboBox;
			channel->setObjectName("materialMapChannel");
			channel->addItem("Packed RGB", PackedRgb);
			channel->addItem("Packed alpha", PackedAlpha);
			channel->addItem("Roughness", Roughness);
			channel->addItem("Metallic", Metallic);
			channel->addItem("Map emissive factor", Emissive);
			if (lab)
			{
				channel->addItem("Reflectance (F0; zero sentinel shown black)", Reflectance);
				channel->addItem("Map subsurface factor", Subsurface);
			}
			root->addWidget(channel);
			auto* preview = new QLabel;
			preview->setObjectName("materialMapPreview");
			preview->setScaledContents(true);
			preview->setFixedSize(packed.size().scaled(PreviewSide, PreviewSide, Qt::KeepAspectRatio)
				.expandedTo(QSize(1, 1)));
			root->addWidget(preview, 0, Qt::AlignHCenter);
			auto* buttons = new QDialogButtonBox(QDialogButtonBox::Close);
			root->addWidget(buttons);
			QObject::connect(buttons, &QDialogButtonBox::rejected, dialog, &QDialog::close);
			auto update = [channel, preview, packed, lab] {
				preview->setPixmap(QPixmap::fromImage(ChannelImage(packed, lab, channel->currentData().toInt())));
			};
			QObject::connect(channel, QOverload<int>::of(&QComboBox::currentIndexChanged), dialog, update);
			update();
			dialog->show();
			dialog->raise();
		}
	}

	void QueueMaterialMapInspector(IntType resourceId)
	{
		if (!App || !App->mainWindow || !global::_app)
			return;
		const auto* resource = ObjTypeOpt(obj_resource, resourceId);
		if (!resource)
			return;
		const auto saveId = resource->save_id;
		const quint64 current = generation;
		QTimer::singleShot(0, App->mainWindow, [resourceId, saveId, current] {
			if (current != generation || !App || !App->mainWindow || App->mainWindow->closing || !global::_app)
				return;
			const auto* resource = ObjTypeOpt(obj_resource, resourceId);
			if (resource && resource->save_id == saveId)
				OpenInspector(resource);
		});
	}

	void CloseMaterialMapInspector()
	{
		++generation;
		if (inspector)
		{
			inspector->close();
			inspector.clear();
		}
	}
}
