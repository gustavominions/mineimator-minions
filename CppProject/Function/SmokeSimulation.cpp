#include "Generated/Scripts.hpp"
#include "Asset/Sprite.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <fstream>
#include <unordered_map>
#include <vector>

#include <QCryptographicHash>
#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QFileInfo>
#include <QImage>
#include <QSaveFile>
#include <QRegularExpression>
#include <QTemporaryDir>

namespace CppProject
{
	struct SmokeDomain
	{
		int nx = 32;
		int ny = 32;
		int nz = 32;
		int frame = 0;

		std::vector<float> density;
		std::vector<float> densityPrev;
		std::vector<float> temp;
		std::vector<float> tempPrev;
		std::vector<float> vx, vy, vz;
		std::vector<float> vxPrev, vyPrev, vzPrev;
		std::vector<float> div, p;
		std::vector<uint8_t> solid;

		inline int Idx(int x, int y, int z) const
		{
			x = std::clamp(x, 0, nx - 1);
			y = std::clamp(y, 0, ny - 1);
			z = std::clamp(z, 0, nz - 1);
			return (z * ny + y) * nx + x;
		}

		void Resize(int rx, int ry, int rz)
		{
			nx = std::clamp(rx, 8, 64);
			ny = std::clamp(ry, 8, 64);
			nz = std::clamp(rz, 8, 64);
			frame = 0;
			const size_t n = size_t(nx) * size_t(ny) * size_t(nz);
			density.assign(n, 0.0f);
			densityPrev.assign(n, 0.0f);
			temp.assign(n, 0.0f);
			tempPrev.assign(n, 0.0f);
			vx.assign(n, 0.0f);
			vy.assign(n, 0.0f);
			vz.assign(n, 0.0f);
			vxPrev.assign(n, 0.0f);
			vyPrev.assign(n, 0.0f);
			vzPrev.assign(n, 0.0f);
			div.assign(n, 0.0f);
			p.assign(n, 0.0f);
			solid.assign(n, 0);
		}

		float SampleTrilinear(const std::vector<float>& field, float fx, float fy, float fz) const
		{
			fx = std::clamp(fx, 0.0f, float(nx - 1));
			fy = std::clamp(fy, 0.0f, float(ny - 1));
			fz = std::clamp(fz, 0.0f, float(nz - 1));

			int x0 = int(std::floor(fx));
			int y0 = int(std::floor(fy));
			int z0 = int(std::floor(fz));
			int x1 = std::min(x0 + 1, nx - 1);
			int y1 = std::min(y0 + 1, ny - 1);
			int z1 = std::min(z0 + 1, nz - 1);

			float tx = fx - float(x0);
			float ty = fy - float(y0);
			float tz = fz - float(z0);

			auto at = [&](int x, int y, int z) { return field[(z * ny + y) * nx + x]; };
			float c000 = at(x0, y0, z0), c100 = at(x1, y0, z0);
			float c010 = at(x0, y1, z0), c110 = at(x1, y1, z0);
			float c001 = at(x0, y0, z1), c101 = at(x1, y0, z1);
			float c011 = at(x0, y1, z1), c111 = at(x1, y1, z1);

			float c00 = c000 + (c100 - c000) * tx;
			float c10 = c010 + (c110 - c010) * tx;
			float c01 = c001 + (c101 - c001) * tx;
			float c11 = c011 + (c111 - c011) * tx;

			float c0 = c00 + (c10 - c00) * ty;
			float c1 = c01 + (c11 - c01) * ty;
			return c0 + (c1 - c0) * tz;
		}

		void Project()
		{
			const size_t n = size_t(nx) * size_t(ny) * size_t(nz);
			std::fill(div.begin(), div.end(), 0.0f);
			std::fill(p.begin(), p.end(), 0.0f);

			for (int z = 1; z < nz - 1; z++)
			{
				for (int y = 1; y < ny - 1; y++)
				{
					for (int x = 1; x < nx - 1; x++)
					{
						int i = Idx(x, y, z);
						if (solid[i])
							continue;
						div[i] = -0.5f * (
							(vx[Idx(x + 1, y, z)] - vx[Idx(x - 1, y, z)]) +
							(vy[Idx(x, y + 1, z)] - vy[Idx(x, y - 1, z)]) +
							(vz[Idx(x, y, z + 1)] - vz[Idx(x, y, z - 1)])
						);
					}
				}
			}

			for (int iter = 0; iter < 12; iter++)
			{
				for (int z = 1; z < nz - 1; z++)
				{
					for (int y = 1; y < ny - 1; y++)
					{
						for (int x = 1; x < nx - 1; x++)
						{
							int i = Idx(x, y, z);
							if (solid[i])
							{
								p[i] = 0.0f;
								continue;
							}
							p[i] = (div[i] +
								p[Idx(x - 1, y, z)] + p[Idx(x + 1, y, z)] +
								p[Idx(x, y - 1, z)] + p[Idx(x, y + 1, z)] +
								p[Idx(x, y, z - 1)] + p[Idx(x, y, z + 1)]) / 6.0f;
						}
					}
				}
			}

			for (int z = 1; z < nz - 1; z++)
			{
				for (int y = 1; y < ny - 1; y++)
				{
					for (int x = 1; x < nx - 1; x++)
					{
						int i = Idx(x, y, z);
						if (solid[i])
						{
							vx[i] = vy[i] = vz[i] = 0.0f;
							continue;
						}
						vx[i] -= 0.5f * (p[Idx(x + 1, y, z)] - p[Idx(x - 1, y, z)]);
						vy[i] -= 0.5f * (p[Idx(x, y + 1, z)] - p[Idx(x, y - 1, z)]);
						vz[i] -= 0.5f * (p[Idx(x, y, z + 1)] - p[Idx(x, y, z - 1)]);
					}
				}
			}
			(void)n;
		}

		void Advect(std::vector<float>& dst, const std::vector<float>& src, float dt, float decay)
		{
			for (int z = 1; z < nz - 1; z++)
			{
				for (int y = 1; y < ny - 1; y++)
				{
					for (int x = 1; x < nx - 1; x++)
					{
						int i = Idx(x, y, z);
						if (solid[i])
						{
							dst[i] = 0.0f;
							continue;
						}
						float bx = float(x) - dt * vx[i];
						float by = float(y) - dt * vy[i];
						float bz = float(z) - dt * vz[i];
						dst[i] = SampleTrilinear(src, bx, by, bz) * decay;
					}
				}
			}
		}

		void Step(float dt, float emitStrength, float buoyancy, float dissipation)
		{
			dt = std::clamp(dt, 0.001f, 0.25f);
			dissipation = std::clamp(dissipation, 0.5f, 1.0f);

			// Inject smoke emitter at lower-center sphere
			if (emitStrength > 0.0f)
			{
				float cx = float(nx) * 0.5f;
				float cy = float(ny) * 0.5f;
				float cz = float(nz) * 0.15f;
				float rad = std::max(2.0f, float(std::min(nx, ny)) * 0.16f);
				float radSq = rad * rad;
				for (int z = 1; z < nz - 1; z++)
				{
					for (int y = 1; y < ny - 1; y++)
					{
						for (int x = 1; x < nx - 1; x++)
						{
							float dx = float(x) - cx;
							float dy = float(y) - cy;
							float dz = float(z) - cz;
							if (dx * dx + dy * dy + dz * dz <= radSq)
							{
								int i = Idx(x, y, z);
								if (!solid[i])
								{
									density[i] = std::min(1.0f, density[i] + emitStrength * dt * 2.0f);
									temp[i] = std::min(1.0f, temp[i] + emitStrength * dt * 2.5f);
									vz[i] += buoyancy * dt * 2.0f;
								}
							}
						}
					}
				}
			}

			// Buoyancy force
			const size_t n = size_t(nx) * size_t(ny) * size_t(nz);
			for (size_t i = 0; i < n; i++)
			{
				if (!solid[i])
					vz[i] += buoyancy * temp[i] * dt * 4.0f;
			}

			Project();

			vxPrev = vx;
			vyPrev = vy;
			vzPrev = vz;
			Advect(vx, vxPrev, dt, 0.995f);
			Advect(vy, vyPrev, dt, 0.995f);
			Advect(vz, vzPrev, dt, 0.995f);

			Project();

			densityPrev = density;
			tempPrev = temp;
			Advect(density, densityPrev, dt, dissipation);
			Advect(temp, tempPrev, dt, dissipation * 0.98f);

			frame++;
		}
	};

	static std::unordered_map<IntType, SmokeDomain> smokeDomains;
	static std::vector<IntType> smokePool;

	static SmokeDomain& GetOrCreateSmokeDomain(IntType domainId)
	{
		auto it = smokeDomains.find(domainId);
		if (it == smokeDomains.end())
		{
			SmokeDomain dom;
			dom.Resize(32, 32, 32);
			it = smokeDomains.emplace(domainId, std::move(dom)).first;
		}
		return it->second;
	}

	IntType smoke_simulation_reset(IntType domainId, IntType resX, IntType resY, IntType resZ)
	{
		SmokeDomain& dom = GetOrCreateSmokeDomain(domainId);
		dom.Resize(int(resX), int(resY), int(resZ));
		return 1;
	}

	IntType smoke_simulation_frame_begin(IntType domainId, IntType frameIndex)
	{
		SmokeDomain& dom = GetOrCreateSmokeDomain(domainId);
		std::fill(dom.solid.begin(), dom.solid.end(), 0);
		dom.frame = int(frameIndex);
		return 1;
	}

	IntType smoke_simulation_collider_add(IntType domainId, RealType minX, RealType minY, RealType minZ, RealType maxX, RealType maxY, RealType maxZ)
	{
		SmokeDomain& dom = GetOrCreateSmokeDomain(domainId);
		int x0 = std::clamp(int(std::floor(minX * dom.nx)), 0, dom.nx - 1);
		int y0 = std::clamp(int(std::floor(minY * dom.ny)), 0, dom.ny - 1);
		int z0 = std::clamp(int(std::floor(minZ * dom.nz)), 0, dom.nz - 1);
		int x1 = std::clamp(int(std::ceil(maxX * dom.nx)), 0, dom.nx - 1);
		int y1 = std::clamp(int(std::ceil(maxY * dom.ny)), 0, dom.ny - 1);
		int z1 = std::clamp(int(std::ceil(maxZ * dom.nz)), 0, dom.nz - 1);
		for (int z = z0; z <= z1; z++)
			for (int y = y0; y <= y1; y++)
				for (int x = x0; x <= x1; x++)
					dom.solid[dom.Idx(x, y, z)] = 1;
		return 1;
	}

	IntType smoke_simulation_frame_end(IntType domainId, RealType dt, RealType emitStrength, RealType buoyancy, RealType dissipation)
	{
		SmokeDomain& dom = GetOrCreateSmokeDomain(domainId);
		dom.Step(float(dt), float(emitStrength), float(buoyancy), float(dissipation));
		return dom.frame;
	}

	IntType smoke_simulation_upload_density(IntType domainId, IntType targetSprite)
	{
		auto it = smokeDomains.find(domainId);
		if (it == smokeDomains.end())
			return 0;
		const SmokeDomain& dom = it->second;
		const int cols = std::max(1, int(std::ceil(std::sqrt(double(dom.nz)))));
		const int rows = std::max(1, (dom.nz + cols - 1) / cols);
		const int atlasW = dom.nx * cols;
		const int atlasH = dom.ny * rows;

		QImage img(atlasW, atlasH, QImage::Format_RGBA8888);
		img.fill(Qt::transparent);
		uchar* bits = img.bits();
		const int stride = img.bytesPerLine();

		for (int z = 0; z < dom.nz; z++)
		{
			const int tileX = (z % cols) * dom.nx;
			const int tileY = (z / cols) * dom.ny;
			for (int y = 0; y < dom.ny; y++)
			{
				uchar* rowPtr = bits + (tileY + y) * stride + tileX * 4;
				for (int x = 0; x < dom.nx; x++)
				{
					const int idx = (z * dom.ny + y) * dom.nx + x;
					const uint8_t d = uint8_t(std::clamp(dom.density[idx] * 255.0f, 0.0f, 255.0f));
					const uint8_t t = uint8_t(std::clamp(dom.temp[idx] * 255.0f, 0.0f, 255.0f));
					const uint8_t s = dom.solid[idx] ? 255 : 0;
					rowPtr[x * 4 + 0] = d;
					rowPtr[x * 4 + 1] = t;
					rowPtr[x * 4 + 2] = s;
					rowPtr[x * 4 + 3] = d;
				}
			}
		}

		if (Sprite* oldSprite = FindSprite(targetSprite))
			delete oldSprite;

		Sprite* sprite = new Sprite(img, QPoint());
		sprite->useTexturePage = false;
		return sprite->id;
	}

	ArrType smoke_simulation_info(IntType domainId)
	{
		ArrType info;
		auto it = smokeDomains.find(domainId);
		if (it == smokeDomains.end())
		{
			info.Append(0);
			info.Append(0);
			info.Append(0);
			info.Append(0);
			info.Append(0);
			info.Append(0.0);
			return info;
		}
		const SmokeDomain& dom = it->second;
		int activeVoxels = 0;
		float maxD = 0.0f;
		for (float d : dom.density)
		{
			if (d > 0.01f)
				activeVoxels++;
			if (d > maxD)
				maxD = d;
		}
		info.Append(dom.nx);
		info.Append(dom.ny);
		info.Append(dom.nz);
		info.Append(dom.frame);
		info.Append(activeVoxels);
		info.Append(RealType(maxD));
		return info;
	}

	static bool SaveSmokeDomain(const SmokeDomain& dom, const QString& path, IntType frameIndex)
	{
		QFileInfo fi(path);
		if (!QDir().mkpath(fi.absolutePath()))
			return false;
		QSaveFile out(path);
		if (!out.open(QIODevice::WriteOnly))
			return false;
		const uint32_t header[5] = {
			0x4D535856u, // "VXSM"
			uint32_t(dom.nx),
			uint32_t(dom.ny),
			uint32_t(dom.nz),
			uint32_t(frameIndex)
		};
		if (out.write(reinterpret_cast<const char*>(header), sizeof(header)) != sizeof(header))
			return false;
		std::vector<uint8_t> quant(dom.density.size());
		for (size_t i = 0; i < dom.density.size(); i++)
			quant[i] = uint8_t(std::clamp(dom.density[i] * 255.0f, 0.0f, 255.0f));
		if (out.write(reinterpret_cast<const char*>(quant.data()), qint64(quant.size())) != qint64(quant.size()))
			return false;
		return out.commit();
	}

	IntType smoke_simulation_cache_save(IntType domainId, StringType filePath, IntType frameIndex)
	{
		auto it = smokeDomains.find(domainId);
		return it != smokeDomains.end() && SaveSmokeDomain(it->second, filePath.QStr(), frameIndex) ? 1 : 0;
	}

	static bool SmokeBakeOwnedDirectory(const QString& path)
	{
		const QFileInfo info(path);
		return info.isDir() && !info.isSymLink() && info.canonicalFilePath() == path;
	}

	static bool SmokeBakePresent(const QFileInfo& info)
	{
		return info.exists() || info.isSymLink();
	}

	static bool SmokeBakeOwnedFile(const QString& path)
	{
		const QFileInfo info(path);
		return info.isFile() && !info.isSymLink() && info.canonicalFilePath() == path;
	}

	IntType smoke_simulation_bake_cache(IntType domainId, StringType cacheDirectory, IntType frames,
		IntType resolution, RealType dt, RealType emitStrength, RealType buoyancy, RealType dissipation)
	{
		if (frames < 1 || frames > 300)
			return 0;
		const QFileInfo requested(cacheDirectory.QStr());
		const QFileInfo requestedRoot(requested.absolutePath());
		static const QRegularExpression idPattern(QStringLiteral("^[A-Za-z0-9_-]{1,128}\\z"));
		const QString sid=requested.fileName();
		const QString parent=QFileInfo(requestedRoot.absolutePath()).canonicalFilePath();
		if (parent.isEmpty() || requestedRoot.fileName()!=QStringLiteral(".mine-imator-volume-cache") ||
			!idPattern.match(sid).hasMatch())
			return 0;
		const QString root=QDir(parent).filePath(requestedRoot.fileName());
		if (!SmokeBakePresent(QFileInfo(root)) && !QDir(parent).mkdir(requestedRoot.fileName()))
			return 0;
		if (!SmokeBakeOwnedDirectory(root))
			return 0;
		const QString directory=QDir(root).filePath(sid);
		const bool existing=SmokeBakePresent(QFileInfo(directory));
		if (existing && !SmokeBakeOwnedDirectory(directory))
			return 0;

		struct Frame
		{
			QString target, incoming, backup;
			bool hadOld=false, movedOld=false, movedNew=false;
		};
		std::vector<Frame> paths;
		paths.reserve(size_t(frames)+1);
		QTemporaryDir stage(QDir(root).filePath(QStringLiteral(".bake-XXXXXX")));
		if (!stage.isValid() || !SmokeBakeOwnedDirectory(stage.path()))
			return 0;
		for (IntType f=0; f<=frames; ++f)
		{
			const QString name=QStringLiteral("frame_")+QString::number(qlonglong(f))+QStringLiteral(".vxsmoke");
			Frame frame;
			frame.target=QDir(directory).filePath(name);
			frame.incoming=QDir(stage.path()).filePath(name);
			frame.backup=QDir(stage.path()).filePath(QStringLiteral("old_")+name);
			frame.hadOld=SmokeBakePresent(QFileInfo(frame.target));
			if (frame.hadOld && !SmokeBakeOwnedFile(frame.target))
				return 0;
			paths.push_back(std::move(frame));
		}

		SmokeDomain candidate;
		candidate.Resize(int(resolution),int(resolution),int(resolution));
		for (IntType f=0; f<=frames; ++f)
		{
			std::fill(candidate.solid.begin(),candidate.solid.end(),0);
			candidate.frame=int(f);
			candidate.Step(float(dt),float(emitStrength),float(buoyancy),float(dissipation));
			if (!SaveSmokeDomain(candidate,paths[size_t(f)].incoming,f))
				return 0;
		}

		if (!existing && !QDir(root).mkdir(sid))
			return 0;
		if (!SmokeBakeOwnedDirectory(directory))
			return 0;
		bool committed=true;
		for (auto& frame:paths)
		{
			if (!SmokeBakeOwnedDirectory(directory) || !SmokeBakeOwnedFile(frame.incoming) ||
				SmokeBakePresent(QFileInfo(frame.target))!=frame.hadOld ||
				(frame.hadOld && !SmokeBakeOwnedFile(frame.target)))
			{
				committed=false;
				break;
			}
			if (frame.hadOld)
			{
				if (!QFile::rename(frame.target,frame.backup))
				{
					committed=false;
					break;
				}
				frame.movedOld=true;
			}
			if (!QFile::rename(frame.incoming,frame.target))
			{
				committed=false;
				break;
			}
			frame.movedNew=true;
		}
		if (!committed)
		{
			bool restored=true;
			for (auto i=paths.rbegin(); i!=paths.rend(); ++i)
			{
				if (i->movedNew && (!SmokeBakeOwnedDirectory(directory) || !SmokeBakeOwnedFile(i->target) ||
					!QFile::rename(i->target,i->incoming)))
					restored=false;
				if (i->movedOld && (!SmokeBakeOwnedDirectory(directory) || !SmokeBakeOwnedFile(i->backup) ||
					!QFile::rename(i->backup,i->target)))
					restored=false;
			}
			if (!restored)
			{
				stage.setAutoRemove(false);
				WARNING(QStringLiteral("smoke bake rollback incomplete; recover cache from ")+stage.path());
				return -1;
			}
			if (!existing && SmokeBakeOwnedDirectory(directory))
				QDir(root).rmdir(sid);
			return 0;
		}
		smokeDomains.insert_or_assign(domainId,std::move(candidate));
		return 1;
	}

	IntType smoke_simulation_cache_load(IntType domainId, StringType filePath, IntType frameIndex)
	{
		QFile in(filePath.QStr());
		if (!in.open(QIODevice::ReadOnly))
			return 0;
		uint32_t header[5] = {};
		if (in.read(reinterpret_cast<char*>(header), sizeof(header)) != sizeof(header))
			return 0;
		if (header[0] != 0x4D535856u)
			return 0;
		SmokeDomain& dom = GetOrCreateSmokeDomain(domainId);
		dom.Resize(int(header[1]), int(header[2]), int(header[3]));
		dom.frame = int(frameIndex);
		const size_t n = dom.density.size();
		std::vector<uint8_t> quant(n);
		if (in.read(reinterpret_cast<char*>(quant.data()), qint64(n)) != qint64(n))
			return 0;
		for (size_t i = 0; i < n; i++)
			dom.density[i] = float(quant[i]) / 255.0f;
		return 1;
	}

	void smoke_simulation_pool_begin()
	{
		smokePool.clear();
	}

	BoolType smoke_simulation_pool_add(IntType domainId)
	{
		if (smokeDomains.find(domainId) == smokeDomains.end())
			return false;
		smokePool.push_back(domainId);
		return true;
	}

	IntType smoke_simulation_pool_build()
	{
		return IntType(smokePool.size());
	}

	void smoke_simulation_destroy(IntType domainId)
	{
		smokeDomains.erase(domainId);
	}

	void smoke_simulations_clear()
	{
		smokeDomains.clear();
		smokePool.clear();
	}

	BoolType project_file_save_atomic(StringType filePath, StringType content)
	{
		QSaveFile out(filePath.QStr());
		if (!out.open(QIODevice::WriteOnly | QIODevice::Truncate))
			return false;
		QByteArray utf8 = content.QStr().toUtf8();
		if (out.write(utf8) != utf8.size())
			return false;
		return out.commit();
	}

	StringType file_sha256(StringType filePath)
	{
		QFile f(filePath.QStr());
		if (!f.open(QIODevice::ReadOnly))
			return "";
		QCryptographicHash hash(QCryptographicHash::Sha256);
		if (!hash.addData(&f))
			return "";
		return StringType(QString::fromLatin1(hash.result().toHex()));
	}

	BoolType directory_copy_verified(StringType srcDir, StringType dstDir)
	{
		QDir src(srcDir.QStr());
		if (!src.exists())
			return false;
		QDir().mkpath(dstDir.QStr());
		QDirIterator it(srcDir.QStr(), QDir::Files, QDirIterator::Subdirectories);
		while (it.hasNext())
		{
			QString srcFile = it.next();
			QString rel = src.relativeFilePath(srcFile);
			QString dstFile = QDir(dstDir.QStr()).filePath(rel);
			QDir().mkpath(QFileInfo(dstFile).absolutePath());
			QFile::remove(dstFile);
			if (!QFile::copy(srcFile, dstFile))
				return false;
		}
		return true;
	}
}
