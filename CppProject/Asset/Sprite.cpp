#include "Sprite.hpp"

#include "AppHandler.hpp"
#include "Render/Texture.hpp"
#include "Render/TexturePage.hpp"
#include "Shader.hpp"
#include "Surface.hpp"

#include <QtGui/private/qpnghandler_p.h>
#include <QElapsedTimer>

namespace CppProject
{
	QVector<Sprite*> Sprite::allSprites;
	bool NativeVideoTextureLegacy = false, NativeVideoTextureMeasure = false;
	qint64 NativeVideoTextureAllocations = 0, NativeVideoTextureReuses = 0, NativeVideoTextureNs = 0, NativeVideoTextureMipUses = 0;

	static QImage LoadImage(const QString& filename)
	{
		QFile file(filename);
		if (!file.open(QIODevice::ReadOnly))
			return QImage();

		// Decode PNGs directly without image plugin discovery
		if (QPngHandler::canRead(&file))
		{
			QPngHandler reader;
			reader.setDevice(&file);

			QImage image;
			if (reader.read(&image))
				return image;

			return QImage();
		}

		// Keep format detection for other supported image types
		file.close();
		return QImage(filename);
	}

	Sprite::Sprite(Sprite* other) : Asset(ID_Sprite)
	{
		allSprites.append(this);
		size = other->size;
		origin = other->origin;
		frames.reserve(other->frames.size());
		
		for (Frame* frame : other->frames)
		{
			QImage copy;
			if (frame->pageLoc)
			{
				if (frame->pageLoc->page)
					copy = frame->pageLoc->page->image.copy(frame->pageLoc->rect);
			}
			else
				copy = frame->image;

			frames.append(new Frame(copy, false));
		}
	}

	Sprite::Sprite(QString name, IntType subAssetId, int numFrames, QPoint origin) : Asset(ID_Sprite, subAssetId, name)
	{
		allSprites.append(this);
		this->origin = origin;

		const QString prefix = ":/Sprites/" + name + "_frame_";
		frames.reserve(numFrames);
		for (int f = 0; f < numFrames; f++)
		{
			QImage image = LoadImage(prefix + QString::number(f) + ".png");
			image.convertTo(QImage::Format_RGBA8888);

			size = image.size();
			frames.append(new Frame(image, true));
		}
	}

	Sprite::Sprite(QImage image, QPoint origin) : Asset(ID_Sprite)
	{
		allSprites.append(this);
		this->origin = origin;

		image.convertTo(QImage::Format_RGBA8888);
		size = image.size();
		frames.append(new Frame(image, false));
	}

	Sprite::Sprite(const StringType& filename, QPoint origin) : Asset(ID_Sprite)
	{
		allSprites.append(this);
		this->origin = origin;

		QImage image = LoadImage(filename);
		image.convertTo(QImage::Format_RGBA8888);
		size = image.size();
		frames.append(new Frame(image, false));
	}

	Sprite::Sprite(Surface* surface, QPoint origin) : Asset(ID_Sprite)
	{
		allSprites.append(this);
		useTexturePage = (TexturePage::currentPageIndex > 1);
		this->origin = origin;
		size = surface->size;

		frames.append(new Frame(surface->ToImage(), false));
	}
	
	Sprite::Sprite(Surface* surface, QRect rect, QPoint origin) : Asset(ID_Sprite)
	{
		allSprites.append(this);
		useTexturePage = (TexturePage::currentPageIndex > 1);
		this->origin = origin;
		QImage image = surface->ToImage().copy(rect);
		size = image.size();
		frames.append(new Frame(image, false));
	}

	Sprite::~Sprite()
	{
		allSprites.removeOne(this);

		for (Frame* frame : frames)
			delete frame;
	}

	IntType Sprite::GetTexture(IntType index)
	{
		if (index >= frames.size())
			return -1;

		if (index < 0)
			index = 0;

		return frames[index]->GetTexture();
	}

	QColor Sprite::GetPixel(IntType index, QPoint point) const
	{
		if (index < 0 || index >= frames.size())
			return Qt::transparent;

		Frame* frame = frames[index];
		if (frame->pageLoc) // Pixel from texture page
		{
			const QRect& rect = frame->pageLoc->rect;
			if (frame->pageLoc->page && QRect(QPoint(), rect.size()).contains(point))
				return frame->pageLoc->page->image.pixelColor(rect.topLeft() + point);
			else
				return Qt::transparent;
		}
		else if (frame->image.rect().contains(point))
			return frame->image.pixelColor(point);
		return Qt::transparent;
	}

	Sprite::Frame::Frame(QImage image, bool toPage) : image(image)
	{
		texturePageIndex = TexturePage::currentPageIndex;
		if (toPage)
		{
			// Check if image is supported for a texture page
			if (pageLoc = TexturePage::Add(image, texturePageIndex))
				this->image = QImage();
		}
	}

	Sprite::Frame::~Frame()
	{
		deleteAndReset(texture);
		deleteAndReset(pageLoc);
	}

	bool Sprite::Frame::ReplaceStandaloneImage(const QImage& next)
	{
		if (pageLoc || freeCpuData || image.isNull() || next.isNull() ||
			image.size() != next.size() || image.format() != QImage::Format_RGBA8888 ||
			next.format() != QImage::Format_RGBA8888)
			return false;

		image = next;
		uploadPending = texture != nullptr;
		return true;
	}

	IntType Sprite::Frame::GetTexture()
	{
		// Get texture page location ID or texture ID from QImage
		if (pageLoc)
			return pageLoc->id;

		const bool measureVideo = NativeVideoTextureMeasure && nativeVideoFrame && (uploadPending || !texture);
		QElapsedTimer videoTimer;
		if (measureVideo)
			videoTimer.start();
		if (uploadPending)
		{
			uploadPending = false;
			bool updated = false;
		#if OS_WINDOWS
			if (IS_D3D11 && texture && texture->d3dTex && texture->d3dSRV)
			{
				D3D11_TEXTURE2D_DESC desc = {};
				texture->d3dTex->GetDesc(&desc);
				if (desc.Width == UINT(image.width()) && desc.Height == UINT(image.height()) &&
					desc.Format == DXGI_FORMAT_R8G8B8A8_UNORM)
					updated = texture->UpdateRegion(image, image.rect());
			}
		#endif
			if (IS_OPENGL && texture && texture->glTexId &&
				image.width() <= GFX->GetMaxSize() && image.height() <= GFX->GetMaxSize())
				updated = texture->UpdateRegion(image, image.rect());
			if (!updated)
			{
				deleteAndReset(texture);
			}
			else if (measureVideo)
				++NativeVideoTextureReuses;
		}

		if (!texture)
		{
			if (image.isNull())
				return -1;

			texture = new Texture(image);
			if (measureVideo)
				++NativeVideoTextureAllocations;
		}

		const IntType id = texture->GetId();
		if (measureVideo)
			NativeVideoTextureNs += videoTimer.nsecsElapsed();
		if (NativeVideoTextureMeasure && nativeVideoFrame && id > 0 && GFX->mipMap && Texture::hasMipMaps.value(id, false))
			++NativeVideoTextureMipUses;
		if (id > 0 && freeCpuData && !image.isNull())
			image = QImage();

		return id;
	}

	bool Sprite::Frame::MoveToTexturePage()
	{
		if (pageLoc) // Already on texture page
			return false;

		if (pageLoc = TexturePage::Add(image, texturePageIndex))
		{
			deleteAndReset(texture);
			uploadPending = false;
			image = QImage(); // Free image
		}

		return (pageLoc != nullptr);
	}
}
