#include "Texture.hpp"

#include "AppHandler.hpp"
#include "GraphicsApiHandler.hpp"
#include <QFile>
#include <QDebug>
#include <chrono>

namespace CppProject
{
	struct SamplerAuditReadback
	{
		GLint wrapS = 0, wrapT = 0, minFilter = 0, magFilter = 0;
		GLfloat bias = 0, maxLod = 0;
		bool operator==(const SamplerAuditReadback& b) const
		{
			return wrapS == b.wrapS && wrapT == b.wrapT && minFilter == b.minFilter &&
				magFilter == b.magFilter && bias == b.bias && maxLod == b.maxLod;
		}
	};

	struct SamplerAuditOwned
	{
		QOpenGLContext* context = nullptr;
		bool known = false, verified = false;
		GLenum min = 0, mag = 0;
		IntType bias = 0, maxLod = 0;
		SamplerAuditReadback readback;
	};

	static QHash<GLuint, SamplerAuditOwned> samplerAuditTextures;
	static QSet<GLuint> samplerAuditRetired;
	static bool samplerAuditActive = false, samplerAuditQuery = false;
	static qint64 samplerAuditTotal = 0, samplerAuditOwned = 0, samplerAuditRepeat = 0;
	static qint64 samplerAuditChanged = 0, samplerAuditFirst = 0, samplerAuditUnknown = 0;
	static qint64 samplerAuditContextMismatch = 0, samplerAuditChecked = 0, samplerAuditMismatch = 0;
	static qint64 samplerAuditCpuNs = 0, samplerAuditOwnedCpuNs = 0, samplerAuditRepeatCpuNs = 0;
	static bool samplerAuditCurrentRepeated = false;
	static qint64 samplerAuditCreated = 0, samplerAuditDeleted = 0, samplerAuditReused = 0;
	static qint64 samplerAuditDuplicate = 0, samplerAuditUpdates = 0, samplerAuditMips = 0;
	static SamplerAuditOwned* samplerAuditCurrent = nullptr;
	static std::chrono::steady_clock::time_point samplerAuditStart;

	static const QString& SamplerAuditFlag()
	{
		static const QString flag = qEnvironmentVariable("MINEIMATOR_SAMPLER_AUDIT_FLAG");
		return flag;
	}

	static void SamplerAuditCreate(GLuint id)
	{
		if (SamplerAuditFlag().isEmpty() || !id)
			return;
		if (samplerAuditTextures.contains(id))
			++samplerAuditDuplicate;
		if (samplerAuditRetired.remove(id))
			++samplerAuditReused;
		SamplerAuditOwned entry;
		entry.context = QOpenGLContext::currentContext();
		samplerAuditTextures.insert(id, entry);
		++samplerAuditCreated;
	}

	static void SamplerAuditDestroy(GLuint id)
	{
		if (SamplerAuditFlag().isEmpty() || !id)
			return;
		if (samplerAuditTextures.remove(id))
		{
			samplerAuditRetired.insert(id);
			++samplerAuditDeleted;
		}
	}

	static SamplerAuditReadback SamplerAuditRead()
	{
		SamplerAuditReadback state;
		GFX->glGetTexParameteriv(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, &state.wrapS);
		GFX->glGetTexParameteriv(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, &state.wrapT);
		GFX->glGetTexParameteriv(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, &state.minFilter);
		GFX->glGetTexParameteriv(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, &state.magFilter);
		GFX->glGetTexParameterfv(GL_TEXTURE_2D, GL_TEXTURE_LOD_BIAS, &state.bias);
		GFX->glGetTexParameterfv(GL_TEXTURE_2D, GL_TEXTURE_MAX_LOD, &state.maxLod);
		return state;
	}

	void SamplerAuditBegin(bool image)
	{
		const QString& flag = SamplerAuditFlag();
		samplerAuditActive = IS_OPENGL && image && !flag.isEmpty();
		if (!samplerAuditActive)
			return;
		samplerAuditQuery = QFile::exists(flag);
		samplerAuditTotal = samplerAuditOwned = samplerAuditRepeat = samplerAuditChanged = samplerAuditFirst = samplerAuditUnknown = 0;
		samplerAuditContextMismatch = samplerAuditChecked = samplerAuditMismatch = samplerAuditCpuNs = samplerAuditOwnedCpuNs = samplerAuditRepeatCpuNs = 0;
	}

	void SamplerAuditBefore(IntType id, GLenum min, GLenum mag, IntType bias, IntType maxLod)
	{
		samplerAuditCurrent = nullptr;
		samplerAuditCurrentRepeated = false;
		if (SamplerAuditFlag().isEmpty())
			return;
		if (samplerAuditActive)
			++samplerAuditTotal;
		auto it = samplerAuditTextures.find(GLuint(id));
		if (it == samplerAuditTextures.end())
		{
			if (samplerAuditActive)
				++samplerAuditUnknown;
		}
		else if (it->context != QOpenGLContext::currentContext() || it->context != GFX->glContext)
		{
			it->known = it->verified = false;
			if (samplerAuditActive)
				++samplerAuditContextMismatch;
		}
		else
		{
			samplerAuditCurrent = &it.value();
			bool repeated = it->known && it->min == min && it->mag == mag && it->bias == bias && it->maxLod == maxLod;
			samplerAuditCurrentRepeated = repeated;
			if (samplerAuditActive)
			{
				++samplerAuditOwned;
				if (!it->known)
					++samplerAuditFirst;
				else if (repeated)
					++samplerAuditRepeat;
				else
					++samplerAuditChanged;
				if (samplerAuditQuery && repeated && it->verified)
				{
					++samplerAuditChecked;
					if (!(SamplerAuditRead() == it->readback))
						++samplerAuditMismatch;
				}
			}
			if (!repeated)
				it->verified = false;
			it->known = true;
			it->min = min;
			it->mag = mag;
			it->bias = bias;
			it->maxLod = maxLod;
		}
		if (samplerAuditActive)
			samplerAuditStart = std::chrono::steady_clock::now();
	}

	void SamplerAuditAfter()
	{
		if (!samplerAuditActive)
			return;
		const qint64 ns = std::chrono::duration_cast<std::chrono::nanoseconds>(
			std::chrono::steady_clock::now() - samplerAuditStart).count();
		samplerAuditCpuNs += ns;
		if (samplerAuditCurrent)
		{
			samplerAuditOwnedCpuNs += ns;
			if (samplerAuditCurrentRepeated)
				samplerAuditRepeatCpuNs += ns;
			if (samplerAuditQuery && !samplerAuditCurrent->verified)
			{
				samplerAuditCurrent->readback = SamplerAuditRead();
				samplerAuditCurrent->verified = true;
			}
		}
	}

	void SamplerAuditEnd()
	{
		if (!samplerAuditActive)
			return;
		qInfo().noquote() << "SAMPLER_PARAM_AUDIT" << int(samplerAuditQuery) <<
			samplerAuditTotal << samplerAuditOwned << samplerAuditRepeat << samplerAuditChanged <<
			samplerAuditFirst << samplerAuditUnknown << samplerAuditContextMismatch <<
			samplerAuditChecked << samplerAuditMismatch << samplerAuditCpuNs << samplerAuditOwnedCpuNs << samplerAuditRepeatCpuNs <<
			samplerAuditCreated << samplerAuditDeleted << samplerAuditReused << samplerAuditDuplicate <<
			samplerAuditUpdates << samplerAuditMips;
		samplerAuditActive = false;
	}

	QHash<IntType, BoolType> Texture::hasMipMaps;

#if OS_WINDOWS
	QHash<IntType, ID3D11ShaderResourceView*> Texture::d3dIdSRVMap;
	IntType Texture::d3dSRVNextId = 1;
#endif

	Texture::Texture(const QImage& img)
	{
		if (!img.width() || !img.height())
			return;

	#if OS_WINDOWS
		if (IS_D3D11)
		{
			// Create texture
			const uchar* imgBits = img.constBits();
			D3D11_TEXTURE2D_DESC texDesc = {};
			texDesc.Width = img.width();
			texDesc.Height = img.height();
			texDesc.MipLevels = 0;
			texDesc.ArraySize = 1;
			texDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
			texDesc.SampleDesc.Count = 1;
			texDesc.Usage = D3D11_USAGE_DEFAULT;
			texDesc.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
			texDesc.CPUAccessFlags = 0;
			texDesc.MiscFlags = D3D11_RESOURCE_MISC_GENERATE_MIPS;

			// DirectX 10 max width/height
			QImage imgScaled;
			IntType maxSize = GFX->GetMaxSize();
			if (img.width() > maxSize || img.height() > maxSize)
			{
				if (img.width() > maxSize)
					imgScaled = img.scaledToWidth(maxSize);
				else
					imgScaled = img.scaledToHeight(maxSize);

				texDesc.Width = imgScaled.width();
				texDesc.Height = imgScaled.height();

				imgBits = imgScaled.constBits();
			}

			D3DCheckError(D3DDevice->CreateTexture2D(&texDesc, nullptr, &d3dTex));

			if (!d3dTex)
				return;

			// Create SRV
			D3D11_SHADER_RESOURCE_VIEW_DESC srvDesc = {};
			srvDesc.Format = texDesc.Format;
			srvDesc.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
			srvDesc.Texture2D.MipLevels = -1;
			D3DCheckError(D3DDevice->CreateShaderResourceView(d3dTex, &srvDesc, &d3dSRV));
			
			d3dIdSRVMap[d3dSRVNextId] = d3dSRV;
			d3dSRVId = d3dSRVNextId++;

			// Upload data from QImage
			D3DContext->UpdateSubresource(d3dTex, 0, nullptr, imgBits, texDesc.Width * 4, texDesc.Width * texDesc.Height * 4);
		}
	#endif
		if (IS_OPENGL)
		{
			// Flip incoming data vertically
			IntType rowSize = img.width() * 4;
			GLubyte* data = new GLubyte[rowSize * img.height()];
			for (IntType y = 0; y < img.height(); y++)
				memcpy(data + rowSize * y, img.scanLine(img.height() - 1 - y), rowSize);

			GFX->glGenTextures(1, &glTexId);
			SamplerAuditCreate(glTexId);
			GFX->ResetTextureBindings();
			GFX->glBindTexture(GL_TEXTURE_2D, glTexId);
			GFX->glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, img.width(), img.height(), 0, GL_RGBA, GL_UNSIGNED_BYTE, data);
			GFX->glBindTexture(GL_TEXTURE_2D, 0);

			GL_CHECK_ERROR();

			delete[] data;
		}
	}

	Texture::~Texture()
	{
		GFX->ResetTextureBindings();

	#if OS_WINDOWS
		if (IS_D3D11)
		{
			if (d3dSRVId)
			{
				d3dIdSRVMap.remove(d3dSRVId);

				releaseAndReset(d3dTex);
				releaseAndReset(d3dSRV);

				hasMipMaps.remove(d3dSRVId);
			}
		}
	#endif
		if (IS_OPENGL)
		{
			if (glTexId)
			{
				SamplerAuditDestroy(glTexId);
				GFX->glDeleteTextures(1, &glTexId);
			}
			
			GL_CHECK_ERROR();

			hasMipMaps.remove(glTexId);
		}
	}

	bool Texture::UpdateRegion(const QImage& image, QRect rect)
	{
		rect = rect.intersected(image.rect());
		if (rect.isEmpty())
			return false;

		// Submit geometry using the old pixels before modifying the texture
		GFX->SubmitBatch();
		GFX->ResetTextureBindings();

	#if OS_WINDOWS
		if (IS_D3D11 && d3dTex)
		{
			D3D11_TEXTURE2D_DESC desc;
			d3dTex->GetDesc(&desc);

			// Oversized source images were scaled when the texture was created
			QImage scaled;
			const QImage* source = &image;
			if (desc.Width != image.width() || desc.Height != image.height())
			{
				scaled = image.scaled(desc.Width, desc.Height);
				source = &scaled;
				rect = scaled.rect();
			}

			D3D11_BOX box = {};
			box.left = rect.x();
			box.top = rect.y();
			box.right = rect.x() + rect.width();
			box.bottom = rect.y() + rect.height();
			box.back = 1;

			const uchar* pixels = source->constScanLine(rect.y()) + rect.x() * 4;
			D3DContext->UpdateSubresource(d3dTex, 0, &box, pixels, source->bytesPerLine(), 0);
			hasMipMaps.remove(d3dSRVId);
			return true;
		}
	#endif
		if (IS_OPENGL && glTexId)
		{
			// Match the vertically flipped storage used when creating the texture
			QImage pixels;
			if (image.format() == QImage::Format_RGBA8888)
			{
				pixels = QImage(rect.size(), QImage::Format_RGBA8888);
				if (pixels.isNull())
					return false;
				const size_t rowBytes = size_t(rect.width()) * 4;
				for (int y = 0; y < rect.height(); y++)
					memcpy(pixels.scanLine(y), image.constScanLine(rect.bottom() - y) + size_t(rect.x()) * 4, rowBytes);
			}
			else
				pixels = image.copy(rect).mirrored();
			GLint alignment;
			GFX->glGetIntegerv(GL_UNPACK_ALIGNMENT, &alignment);
			GFX->glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
			GFX->glBindTexture(GL_TEXTURE_2D, glTexId);
			GFX->glTexSubImage2D(GL_TEXTURE_2D, 0, rect.x(), image.height() - rect.y() - rect.height(),
				rect.width(), rect.height(), GL_RGBA, GL_UNSIGNED_BYTE, pixels.constBits());
			if (samplerAuditTextures.contains(glTexId))
				++samplerAuditUpdates;
			GFX->glBindTexture(GL_TEXTURE_2D, 0);
			GFX->glPixelStorei(GL_UNPACK_ALIGNMENT, alignment);
			hasMipMaps.remove(glTexId);

			GL_CHECK_ERROR();
			return true;
		}
		return false;
	}

	IntType Texture::GetId()
	{
	#if OS_WINDOWS
		if (IS_D3D11)
		{
			// Generate mipmaps if needed
			if (d3dSRVId && GFX->mipMap && !hasMipMaps.contains(d3dSRVId))
			{
				GFX->ResetTextureBindings();
				D3DContext->GenerateMips(d3dSRV);
				hasMipMaps[d3dSRVId] = true;
			}

			return d3dSRVId;
		}
	#endif
		if (IS_OPENGL)
		{
			// Generate mipmaps if needed
			if (GFX->mipMap && !hasMipMaps.contains(glTexId))
			{
				GFX->ResetTextureBindings();
				GFX->glBindTexture(GL_TEXTURE_2D, glTexId);
				GFX->glGenerateMipmap(GL_TEXTURE_2D);
				if (samplerAuditTextures.contains(glTexId))
					++samplerAuditMips;
				GFX->glBindTexture(GL_TEXTURE_2D, 0);

				GL_CHECK_ERROR();

				hasMipMaps[glTexId] = true;
			}

			return glTexId;
		}

		return 0;
	}
}
