#pragma once
#include "Asset/Surface.hpp"
#include <QDataStream>
#include <memory>
#include <vector>
#include <QThread>

namespace CppProject
{
	static void PreviewMeshCheck(bool condition, const QString& message)
	{
		if (!condition)
			throw message;
	}

	static uint32_t PreviewMeshRandom(int x, int y, int z)
	{
		uint32_t v = uint32_t(x) * 0x9e3779b9u ^ uint32_t(y) * 0x85ebca6bu ^ uint32_t(z) * 0xc2b2ae35u;
		v ^= v >> 16;
		v *= 0x7feb352du;
		v ^= v >> 15;
		v *= 0x846ca68bu;
		return v ^ (v >> 16);
	}

	static int PreviewMeshMaterial(int kind, int x, int y, int z)
	{
		const uint32_t r = PreviewMeshRandom(x, y, z);
		switch (kind)
		{
		case 0: // dense mixed solids
			return r % 100 < 3 ? 0 : (y == 0 && r % 5 == 0 ? 6 : 1 + int(r & 1));
		case 1: // terrain and shoreline
		{
			const int h = 33 + int(8 * std::sin(x * 0.08) + 7 * std::cos(z * 0.11));
			if (y < h - 3) return 1 + int(r & 1);
			if (y < h) return 2;
			if (y == h) return 5;
			if (y < 30) return 4;
			if (y < h + 5 && r % 13 == 0) return 7;
			return 0;
		}
		case 2: return r % 100 < 18 ? 1 + int(r & 1) : 0;
		case 3: return (x + y + z) & 1 ? 1 : 0;
		case 4: return int(r % 10);
		case 5: return y < 32 ? 1 : (y < 64 ? 4 : 0);
		case 9: return (x&15)<8 && (z&15)<8 ? 1 : 0;
		case 8: { const int materials[]={6,3,7,1,4,9}; return materials[y/16]; }
		case 7: return (x & 15) >= 5 && (x & 15) < 10 && (z & 15) >= 4 && (z & 15) < 9 && y >= 7 && y < 79 ? 1 : 0;
		default:
		{
			const int base = PreviewMeshMaterial(1, x, y, z);
			if (y > 25 && y < 50 && base == 0 && r % 53 == 0) return (r & 1) ? 3 : 8;
			return base;
		}
		}
	}

	static QByteArray PreviewMeshChunk(int chunkX, int chunkZ, int kind)
	{
		QByteArray bytes;
		QDataStream out(&bytes, QIODevice::WriteOnly);
		out.setByteOrder(QDataStream::BigEndian);
		auto name = [&](const QByteArray& s) {
			out << quint16(s.size());
			if (!s.isEmpty())
				PreviewMeshCheck(out.writeRawData(s.constData(), s.size()) == s.size(), "preview fixture NBT write failed");
		};
		auto tag = [&](quint8 type, const QByteArray& key) { out << type; name(key); };
		auto integer = [&](const QByteArray& key, int v) { tag(3, key); out << qint32(v); };
		auto str = [&](const QByteArray& key, const QByteArray& v) { tag(8, key); name(v); };
		auto array = [&](const QByteArray& key, const QByteArray& data) {
			tag(7, key); out << qint32(data.size());
			PreviewMeshCheck(out.writeRawData(data.constData(), data.size()) == data.size(), "preview fixture byte array write failed");
		};
		const QByteArray ids[] = {"minecraft:air", "minecraft:stone", "minecraft:dirt", "minecraft:glass",
			"minecraft:water", "minecraft:grass_block", "minecraft:bedrock", "minecraft:oak_leaves",
			"minecraft:oak_slab", "minecraft:preview_fixture_unknown"};
		const int sections = kind==9?2:6;
		const int sectionStart=kind==9?19:0;
		tag(10, "");
		integer("DataVersion", 5009); integer("xPos", chunkX); integer("zPos", chunkZ);
		str("Status", "minecraft:full");
		tag(9, "sections"); out << quint8(10) << qint32(sections);
		for (int sy = 0; sy < sections; ++sy)
		{
			tag(1, "Y"); out << qint8(sy+sectionStart);
			std::array<uint8_t, 4096> material{};
			bool used[10] = {};
			for (int i = 0; i < 4096; ++i)
			{
				const int x = chunkX * 16 + (i & 15), y = (sy+sectionStart) * 16 + i / 256, z = chunkZ * 16 + (i / 16 & 15);
				const int id = PreviewMeshMaterial(kind, x, y, z);
				PreviewMeshCheck(id >= 0 && id < (kind == 6 ? 9 : 10), "preview fixture material outside palette");
				material[i] = uint8_t(id);
				used[id] = true;
			}
			QVector<int> palette;
			int remap[10] = {};
			for (int i = 0; i < 10; ++i)
				if (used[i])
				{
					remap[i] = palette.size();
					palette.append(i);
				}

			tag(10, "block_states"); tag(9, "palette");
			if (palette.size() == 1 && palette.first() < 8)
			{
				out << quint8(8) << qint32(1);
				name(ids[palette.first()]);
			}
			else
			{
				out << quint8(10) << qint32(palette.size());
				for (int id : palette)
				{
					str("id", ids[id]);
					if (id == 8 || id == 9)
					{
						tag(10, "properties"); str("waterlogged", "true");
						if (id == 8) str("type", "bottom");
						out << quint8(0);
					}
					out << quint8(0);
				}
			}
			if (palette.size() > 1)
			{
				tag(12, "data"); out << qint32(256);
				for (int i = 0; i < 256; ++i)
				{
					quint64 word = 0;
					for (int j = 0; j < 16; ++j)
						word |= quint64(remap[material[i * 16 + j]]) << (j * 4);
					out << word;
				}
			}
			out << quint8(0);
			tag(10, "biomes"); tag(9, "palette"); out << quint8(8) << qint32(4);
			name("minecraft:plains"); name("minecraft:forest"); name("minecraft:swamp"); name("minecraft:desert");
			tag(12, "data"); out << qint32(2) << quint64(0xe4e4e4e4e4e4e4e4ULL) << quint64(0x1b1b1b1b1b1b1b1bULL);
			out << quint8(0);
			if (kind != 5 || sy % 2)
			{
				QByteArray sky(2048, char(0)), block(2048, char(0));
				for (int i = 0; i < sky.size(); ++i)
				{
					if (kind == 4 || kind == 5 || kind == 8)
					{
						const uint32_t r = PreviewMeshRandom(chunkX * 16 + i % 16, sy * 16 + i / 128, chunkZ * 16 + i / 16);
						sky[i] = char(r);
						block[i] = char(r >> 8);
					}
					else
					{
						const int y = sy * 16 + i / 128;
						const int skyLevel = kind == 0 ? (y < 80 ? 0 : 15) : (kind == 1 || kind == 6 ? (y < 32 ? 0 : 15) : 15);
						sky[i] = char(skyLevel * 17);
					}
				}
				array("SkyLight", sky); array("BlockLight", block);
			}
			out << quint8(0);
		}
		tag(9, "block_entities"); out << quint8(10) << qint32(0) << quint8(0);
		PreviewMeshCheck(out.status() == QDataStream::Ok, "preview fixture NBT incomplete");
		return bytes;
	}


	static QByteArray PreviewUploadRead(const QString& path)
	{
		QFile f(path);
		PreviewMeshCheck(f.open(QIODevice::ReadOnly),"preview upload source read failed");
		return f.readAll();
	}
	static void PreviewUploadWrite(const QString& path,const QByteArray& bytes)
	{
		PreviewMeshCheck(QDir().mkpath(QFileInfo(path).absolutePath()),"preview upload directory failed");
		QFile f(path);
		PreviewMeshCheck(f.open(QIODevice::WriteOnly|QIODevice::Truncate)&&f.write(bytes)==bytes.size(),"preview upload source write failed");
	}
	static QString PreviewUploadRegion(const QDir& dir,int rx,int rz,const QVector<QPoint>& chunkPositions,int kind)
	{
		QByteArray file(8192,char(0));
		for(const QPoint& slot:chunkPositions)
		{
			const QByteArray raw=PreviewMeshChunk(rx*REGION_SIZE_CHUNKS+slot.x(),rz*REGION_SIZE_CHUNKS+slot.y(),kind);
			const QByteArray packed=qCompress(raw,9).mid(4);
			const int sectors=(packed.size()+5+4095)/4096,offset=file.size()/4096;
			PreviewMeshCheck(!packed.isEmpty()&&sectors>0&&sectors<256,"preview upload region payload invalid");
			{
				QDataStream out(&file,QIODevice::ReadWrite);
				out.setByteOrder(QDataStream::BigEndian);
				PreviewMeshCheck(out.device()->seek(4*(slot.y()*REGION_SIZE_CHUNKS+slot.x())),"preview upload location seek failed");
				out<<quint32((offset<<8)|sectors);
			}
			QByteArray payload;
			QDataStream out(&payload,QIODevice::WriteOnly);out.setByteOrder(QDataStream::BigEndian);
			out<<quint32(packed.size()+1)<<quint8(2);
			payload.append(packed);payload.append(QByteArray(sectors*4096-payload.size(),char(0)));file.append(payload);
		}
		const QString path=dir.filePath(QString("dimensions/minecraft/overworld/region/r.%1.%2.mca").arg(rx).arg(rz));
		PreviewUploadWrite(path,file);
		return path;
	}
	static QStringList PreviewUploadWorld(const QDir& dir,int kind,int width)
	{
		QByteArray level;
		QDataStream out(&level,QIODevice::WriteOnly);out.setByteOrder(QDataStream::BigEndian);
		auto name=[&](const QByteArray& s){out<<quint16(s.size());if(!s.isEmpty())out.writeRawData(s.constData(),s.size());};
		auto tag=[&](quint8 type,const QByteArray& n){out<<type;name(n);};
		auto integer=[&](const QByteArray& n,int v){tag(3,n);out<<qint32(v);};
		auto str=[&](const QByteArray& n,const QByteArray& v){tag(8,n);name(v);};
		tag(10,"");tag(10,"Data");str("LevelName","native region upload");integer("version",19133);integer("DataVersion",5009);
		tag(10,"spawn");str("dimension","minecraft:overworld");tag(11,"pos");out<<qint32(3)<<qint32(224)<<qint32(70)<<qint32(224);
		tag(5,"yaw");out<<quint32(0);tag(5,"pitch");out<<quint32(0);out<<quint8(0)<<quint8(0)<<quint8(0);
		const QString levelPath=dir.filePath("level.dat");
		PreviewMeshCheck(out.status()==QDataStream::Ok&&Gzip::Compress(level,levelPath),"preview upload level NBT failed");
		QVector<QPoint> center,right,left,front,back;
		for(int z=12;z<12+width;++z)for(int x=12;x<12+width;++x)center.append(QPoint(x,z));
		for(int i=12;i<12+width;++i)
		{
			center.append(QPoint(0,i));center.append(QPoint(31,i));
			center.append(QPoint(i,0));center.append(QPoint(i,31));
			right.append(QPoint(0,i));left.append(QPoint(31,i));
			front.append(QPoint(i,0));back.append(QPoint(i,31));
		}
		for(int x:{0,31})for(int z:{0,31})center.append(QPoint(x,z));
		for(int i:{0,31})
		{
			right.append(QPoint(0,i));left.append(QPoint(31,i));
			front.append(QPoint(i,0));back.append(QPoint(i,31));
		}
		return {levelPath,PreviewUploadRegion(dir,0,0,center,kind),PreviewUploadRegion(dir,1,0,right,kind),
			PreviewUploadRegion(dir,-1,0,left,kind),PreviewUploadRegion(dir,0,1,front,kind),PreviewUploadRegion(dir,0,-1,back,kind)};
	}
	static void PreviewUploadWait()
	{
#if OS_WINDOWS
		if(IS_D3D11)
		{
			D3D11_QUERY_DESC desc={D3D11_QUERY_EVENT,0};
			ID3D11Query* query=nullptr;
			PreviewMeshCheck(SUCCEEDED(D3DDevice->CreateQuery(&desc,&query))&&query,"preview upload event query failed");
			D3DContext->End(query);D3DContext->Flush();
			QElapsedTimer deadline;deadline.start();
			BOOL complete=FALSE;HRESULT hr=S_FALSE;
			do {
				hr=D3DContext->GetData(query,&complete,sizeof(complete),0);
				if(hr==S_OK&&complete)break;
				if(FAILED(hr)||deadline.elapsed()>30000)break;
				QThread::yieldCurrentThread();
			} while(true);
			query->Release();
			PreviewMeshCheck(hr==S_OK&&complete,"preview upload GPU completion failed");
			return;
		}
#endif
		PreviewMeshCheck(IS_OPENGL,"preview upload renderer missing");
		GFX->glFinish();
	}
	static void PreviewUploadReadback(Mesh<WorldVertex>& mesh,const QByteArray& vertices,const QByteArray& indices)
	{
		if(vertices.isEmpty()&&indices.isEmpty())
		{
			PreviewMeshCheck(!mesh.HasBuffers(),"empty preview upload retained GPU buffers");
			return;
		}
		PreviewMeshCheck(mesh.HasBuffers()&&!vertices.isEmpty()&&!indices.isEmpty(),"preview upload GPU buffer missing");
#if OS_WINDOWS
		if(IS_D3D11)
		{
			auto check=[](ID3D11Buffer* buffer,const QByteArray& expected) {
				PreviewMeshCheck(buffer!=nullptr,"preview upload D3D resource missing");
				D3D11_BUFFER_DESC desc={};buffer->GetDesc(&desc);
				PreviewMeshCheck(desc.ByteWidth==UINT(expected.size()),"preview upload D3D buffer size differs");
				desc.Usage=D3D11_USAGE_STAGING;desc.BindFlags=0;desc.CPUAccessFlags=D3D11_CPU_ACCESS_READ;desc.MiscFlags=0;desc.StructureByteStride=0;
				ID3D11Buffer* staging=nullptr;
				PreviewMeshCheck(SUCCEEDED(D3DDevice->CreateBuffer(&desc,nullptr,&staging))&&staging,"preview upload staging allocation failed");
				D3DContext->CopyResource(staging,buffer);
				D3D11_MAPPED_SUBRESOURCE mapped={};
				const HRESULT hr=D3DContext->Map(staging,0,D3D11_MAP_READ,0,&mapped);
				const bool same=SUCCEEDED(hr)&&mapped.pData&&std::memcmp(mapped.pData,expected.constData(),size_t(expected.size()))==0;
				if(SUCCEEDED(hr))D3DContext->Unmap(staging,0);
				staging->Release();
				PreviewMeshCheck(same,"preview upload D3D readback differs");
			};
			check(mesh.d3dVertexBuffer,vertices);check(mesh.d3dIndexBuffer,indices);
			return;
		}
#endif
		auto check=[](QOpenGLBuffer* buffer,const QByteArray& expected) {
			PreviewMeshCheck(buffer&&buffer->bind(),"preview upload GL bind failed");
			QByteArray actual(expected.size(),char(0));
			const bool same=buffer->size()==expected.size()&&buffer->read(0,actual.data(),actual.size())&&actual==expected;
			buffer->release();
			PreviewMeshCheck(same,"preview upload GL readback differs");
		};
		check(mesh.glVertexBuffer,vertices);check(mesh.glIndexBuffer,indices);
	}
	static QVector<QByteArray> PreviewUploadSnapshot(Region& region)
	{
		QVector<QByteArray> result;
		for(const auto& m:region.meshData)
		{
			PreviewMeshCheck(m.mesh.vertexData.Size()==m.numVertices&&m.mesh.indexData.Size()==m.numIndices,"preview upload CPU dimensions differ");
			for(IntType i=0;i<m.numIndices;++i)
				PreviewMeshCheck(m.mesh.indexData.Value(i)<uint32_t(m.numVertices),"preview upload index out of range");
			result.append(QByteArray(reinterpret_cast<const char*>(m.mesh.vertexData.Data()),int(m.numVertices*sizeof(WorldVertex))));
			result.append(QByteArray(reinterpret_cast<const char*>(m.mesh.indexData.Data()),int(m.numIndices*sizeof(uint32_t))));
		}
		return result;
	}
	static void PreviewUploadCase(const char* label,int kind,int width)
	{
		QTemporaryDir fixture(QDir::tempPath()+QString("/preview-upload-%1-XXXXXX").arg(label));
		PreviewMeshCheck(fixture.isValid(),"preview upload fixture root missing");
		if(qEnvironmentVariableIntValue("MINEIMATOR_RETAIN_PREVIEW_UPLOAD")==1)fixture.setAutoRemove(false);
		const QDir dir(fixture.path());
		const QStringList files=PreviewUploadWorld(dir,kind,width);
		QVector<QByteArray> before;
		for(const QString& path:files)before.append(PreviewUploadRead(path));
		SaveInfo info{};
		PreviewMeshCheck(World::ReadSave(dir.path(),info,false),"preview upload world metadata invalid");
		World::Open(info.dimDir["overworld"],"overworld");
		PreviewMeshCheck(World::regions.size()==5&&!Region::loader->IsActive(),"preview upload world not isolated");
		Region* sequence[5]={};
		const int rx[]={0,1,-1,0,0},rz[]={0,0,0,1,-1};
		for(int i=0;i<5;++i)for(auto* r:World::regions)if(r->x==rx[i]&&r->z==rz[i])sequence[i]=r;
		for(auto* r:sequence)PreviewMeshCheck(r!=nullptr,"preview upload neighbor missing");
		auto* center=sequence[0];
		const IntType surface=surface_require(null_,320,240);
		PreviewMeshCheck(FindSurface(surface)!=nullptr,"preview upload surface missing");
		auto* preview=World::preview;
		preview->mode=Preview::DEFAULT;preview->dimension="overworld";preview->hasPlayer=false;preview->selection.active=false;preview->camAnim.length=0;
		const VecType targets[]={VecType(224,42,224),VecType(511,42,224),VecType(1,42,224),VecType(224,42,511),VecType(224,42,1)};
		QVector<QByteArray> previous;
		qint64 finalBytes=0,uploadedTotal=0,suffixTotal=0;
		for(int pass=0;pass<5;++pass)
		{
			QElapsedTimer timer;timer.start();
			sequence[pass]->Load();
			const qint64 loadNs=timer.nsecsElapsed();
			PreviewMeshCheck(sequence[pass]->loadStatus==Region::LOADED&&center->meshStatus==Region::UPDATE_MESH,"preview upload region load failed");
			timer.restart();center->UpdateMesh();const qint64 meshNs=timer.nsecsElapsed();
			PreviewMeshCheck(center->meshStatus==Region::UPDATE_BUFFERS,"preview upload center mesh failed");
			for(auto* r:World::regions)
			{
				if(r==center)continue;
				if(r->meshStatus==Region::UPDATE_MESH)r->UpdateMesh();
				if(r->meshStatus==Region::UPDATE_BUFFERS)r->UpdateBuffers();
			}
			const auto current=PreviewUploadSnapshot(*center);
			qint64 total=0,delta=0,uploaded=0,changed=0;
			for(int n=0;n<current.size();++n)
			{
				const auto& bytes=current[n];total+=bytes.size();
				if(!previous.isEmpty())PreviewMeshCheck(bytes.startsWith(previous[n]),"preview upload existing CPU prefix changed");
				delta+=bytes.size()-(previous.isEmpty()?0:previous[n].size());
				if(center->meshData[n/2].changed)uploaded+=bytes.size();
			}
			for(const auto& m:center->meshData)if(m.changed&&m.numVertices&&m.numIndices)++changed;
			PreviewMeshCheck(total>0&&delta>0&&uploaded>=delta&&changed>0,"preview upload pass did not add actual geometry");
			PreviewUploadWait();timer.restart();center->UpdateBuffers();const qint64 submitNs=timer.nsecsElapsed();
			timer.restart();PreviewUploadWait();const qint64 completionNs=timer.nsecsElapsed();
			PreviewMeshCheck(center->meshStatus==Region::READY,"preview upload GPU state not ready");
			for(int m=0;m<Region::MeshTypeAmount;++m)
				PreviewUploadReadback(center->meshData[m].mesh,current[m*2],current[m*2+1]);
			previous=current;finalBytes=total;uploadedTotal+=uploaded;suffixTotal+=delta;
			for(auto* r:World::regions)if(r->loadStatus==Region::LOADED)r->loadProgress=r->loadProgressTarget=1.0;
			preview->camTarget=targets[pass];preview->camPos=targets[pass]+VecType(61,71,57);
			auto draw=[&](const QString& suffix) {
				preview->Update(FindSurface(surface),QRect(0,0,320,240),QRect(0,0,0,0));
				const QString path=dir.filePath(QString("preview-%1-%2.png").arg(pass).arg(suffix));
				PreviewMeshCheck(surface_save(surface,StringType(path)),"preview upload PNG save failed");
				QImage image(path);
				PreviewMeshCheck(image.size()==QSize(320,240),"preview upload PNG dimensions differ");
				return image.convertToFormat(QImage::Format_RGBA8888);
			};
			draw("warm");const auto image=draw("a");
			PreviewMeshCheck(image==draw("b"),"preview upload repeated PNG differs");
			if(pass==0)
			{
				const auto existing=World::regions;
				World::regions.clear();
				const auto blank=draw("empty");
				World::regions=existing;
				PreviewMeshCheck(blank!=image,"preview upload visible geometry control failed");
			}
			std::fprintf(stderr,"PREVIEW_UPLOAD_PASS %s pass=%d generated=%d changed=%lld total=%lld delta=%lld uploaded=%lld load_ns=%lld mesh_ns=%lld submit_ns=%lld completion_ns=%lld raw_prefix=1 gpu_readback=1 pixels=1\n",
				label,pass,int(center->generatedAmount),static_cast<long long>(changed),static_cast<long long>(total),static_cast<long long>(delta),
				static_cast<long long>(uploaded),static_cast<long long>(loadNs),static_cast<long long>(meshNs),static_cast<long long>(submitNs),static_cast<long long>(completionNs));
			std::fflush(stderr);
		}
		PreviewMeshCheck(center->generatedAmount==Region::GenerateModeAmount&&suffixTotal==finalBytes,"preview upload final generation incomplete");
		for(const auto& m:center->meshData)PreviewMeshCheck(!m.mesh.vertexData.Size()&&!m.mesh.indexData.Size()&&!m.changed,"preview upload final CPU data retained");
		center->UpdateBuffers();
		for(int m=0;m<Region::MeshTypeAmount;++m)PreviewUploadReadback(center->meshData[m].mesh,previous[m*2],previous[m*2+1]);
		for(int i=0;i<files.size();++i)PreviewMeshCheck(PreviewUploadRead(files[i])==before[i],"preview upload source changed");
		QCryptographicHash sourceHash(QCryptographicHash::Sha256),geometryHash(QCryptographicHash::Sha256);
		for(const auto& bytes:before)sourceHash.addData(bytes);
		for(const auto& bytes:previous)geometryHash.addData(bytes);
		std::fprintf(stderr,"PREVIEW_UPLOAD_RESULT %s final=%lld unique=%lld uploaded=%lld source=1 final_free=1 nochange=1 source_sha=%s geometry_sha=%s\n",label,
			static_cast<long long>(finalBytes),static_cast<long long>(suffixTotal),static_cast<long long>(uploadedTotal),
			sourceHash.result().toHex().constData(),geometryHash.result().toHex().constData());
		std::fflush(stderr);surface_free(surface);World::Close();Mesh<WorldVertex>::CleanBuffers();
	}
	static bool RunNativeRegionUploadDiagnostic()
	{
		static const bool enabled=qEnvironmentVariableIntValue("MINEIMATOR_NATIVE_REGION_UPLOAD_DIAGNOSTIC")==1;
		static bool done=false;static QElapsedTimer deadline;
		if(!enabled)return false;if(done)return true;
		if(!deadline.isValid())deadline.start();
		if(deadline.elapsed()>90000){done=true;std::fprintf(stderr,"preview upload startup timeout\n");qApp->exit(1);return true;}
		if(!global::_app||!Region::loader||Region::loader->IsActive()||Region::loader->HasPause()||load_active()||
			global::_app->window_state!=""||global::mc_res==null_||!World::preview||!BlockStyle::airStyle)return true;
		const auto* mc=ObjTypeOpt(obj_resource,global::mc_res.ToInt());if(!mc||!mc->ready)return true;
		done=true;
		try {
			ScopeAny scope(global::_app->id);popup_close(scope);project_reset(scope);
			PreviewMeshCheck(!World::waterRemoved&&World::regions.isEmpty(),"preview upload requires idle unfiltered world");
			PreviewUploadCase("terrain",1,8);
			PreviewUploadCase("dense",0,4);
			PreviewUploadCase("mixed",4,4);
			std::fprintf(stderr,"PREVIEW_UPLOAD_DONE exact=1\n");std::fflush(stderr);qApp->exit(0);
		} catch(const QString& e) {
			std::fprintf(stderr,"preview upload failed: %s\n",qPrintable(e));std::fflush(stderr);qApp->exit(1);
		} catch(const std::exception& e) {
			std::fprintf(stderr,"preview upload failed: %s\n",e.what());std::fflush(stderr);qApp->exit(1);
		}
		return true;
	}
}
