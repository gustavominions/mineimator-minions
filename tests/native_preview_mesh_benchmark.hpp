#pragma once
#include "Asset/Surface.hpp"
#include <QDataStream>
#include <memory>
#include <vector>

namespace CppProject
{
	static void CheckPreviewVertexReuse();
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
		case 10: return 1;
		case 11: return 1+int((x+y+z)&1);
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

	static std::unique_ptr<Region> PreviewMeshRegion(const QString& name)
	{
		std::unique_ptr<Region> region(new Region(name, "overworld"));
		std::memset(region->loadedSections, 0, sizeof(region->loadedSections));
		std::memset(region->chunkStatus, 0, sizeof(region->chunkStatus));
		region->loadStatus = Region::LOADED;
		return region;
	}

	static Chunk* PreviewMeshAddChunk(Region& region, int x, int z, int kind)
	{
		const int slot = z * REGION_SIZE_CHUNKS + x;
		PreviewMeshCheck(!region.chunks[slot], "duplicate preview fixture chunk");
		QByteArray bytes = PreviewMeshChunk(int(region.x) * REGION_SIZE_CHUNKS + x, int(region.z) * REGION_SIZE_CHUNKS + z, kind);
		auto* chunk = new Chunk(&region, bytes, WorldBox(), slot);
		region.chunks[slot] = chunk;
		PreviewMeshCheck(!chunk->error && chunk->sections[-CHUNK_SECTION_MIN], "preview fixture chunk parse failed");
		return chunk;
	}

	template<typename T,typename Visitor> static void PreviewMeshVisit(const FastVector<T>& data,Visitor visit)
	{
		if(data.Size())visit(data.Data(),data.Size());
	}
	template<typename Stream,typename Visitor> static void PreviewMeshVisit(const Stream& data,Visitor visit)
	{
		data.ForEachPage(visit);
	}
	template<typename Stream> static QByteArray PreviewMeshBytes(const Stream& data)
	{
		QByteArray bytes;bytes.reserve(int(data.SizeInBytes()));
		PreviewMeshVisit(data,[&](const auto* page,IntType n){bytes.append(reinterpret_cast<const char*>(page),int(n*sizeof(*page)));});
		return bytes;
	}
	template<typename T> static IntType PreviewMeshCapacity(const FastVector<T>& data){return data.heap.SizeInBytes();}
	template<typename Stream> static IntType PreviewMeshCapacity(const Stream& data){return data.Capacity()*sizeof(data.Value(0));}

	static QVector<QByteArray> PreviewMeshSnapshot(const QVector<Chunk*>& chunks, qint64& vertices, qint64& indices)
	{
		static_assert(sizeof(WorldVertex) == 8);
		QVector<QByteArray> result;
		vertices = indices = 0;
		for (const auto* chunk : chunks)
			for (const auto& mesh : chunk->meshes)
			{
				vertices += mesh.vertices.Size();
				indices += mesh.indices.Size();
				PreviewMeshCheck(mesh.indices.Size() % 6 == 0, "preview fixture quad indices malformed");
				PreviewMeshVisit(mesh.indices,[&](const uint32_t* page,IntType n){for(IntType i=0;i<n;++i)if(page[i]>=uint32_t(mesh.vertices.Size()))throw QString("preview fixture index out of range");});
				result.append(PreviewMeshBytes(mesh.vertices));
				result.append(PreviewMeshBytes(mesh.indices));
			}
		return result;
	}

	static bool PreviewMeshMatches(const QVector<Chunk*>& chunks, const QVector<QByteArray>& expected,
		qint64& vertices, qint64& indices)
	{
		int entry = 0;
		vertices = indices = 0;
		auto equal = [&](const auto& data) {
			if (entry >= expected.size() || expected[entry].size() != data.SizeInBytes()) return false;
			bool same=true;IntType offset=0;
			PreviewMeshVisit(data,[&](const auto* page,IntType n){
				const IntType bytes=n*sizeof(*page);
				if(std::memcmp(page,expected[entry].constData()+offset,size_t(bytes))!=0)same=false;
				offset+=bytes;
			});
			++entry;return same&&offset==data.SizeInBytes();
		};
		for (const auto* chunk : chunks)
			for (const auto& mesh : chunk->meshes)
			{
				vertices += mesh.vertices.Size();
				indices += mesh.indices.Size();
				if (!equal(mesh.vertices) || !equal(mesh.indices))
					return false;
			}
		return entry == expected.size();
	}

	static QByteArray PreviewMeshDigest(const QVector<QByteArray>& snapshot)
	{
		QCryptographicHash digest(QCryptographicHash::Sha256);
		for (const QByteArray& bytes : snapshot)
		{
			quint64 size = quint64(bytes.size());
			digest.addData(reinterpret_cast<const char*>(&size), sizeof(size));
			digest.addData(bytes);
		}
		return digest.result().toHex();
	}

	static void PreviewMeshClear(const QVector<Chunk*>& chunks, bool cold)
	{
		for (auto* chunk : chunks)
			for (auto& mesh : chunk->meshes)
				if (cold)
				{
					mesh.vertices.Clear();
					mesh.indices.Clear();
				}
				else
				{
					mesh.vertices.Reset();
					mesh.indices.Reset();
				}
	}

	static void PreviewMeshBandwidth()
	{
		constexpr int count = 64 * 1024 * 1024;
		QByteArray from(count, char(23)), to(count, char(0));
		QElapsedTimer timer;
		for (int i = 0; i < 7; ++i)
		{
			from[i * 4096] = char(31 + i);
			timer.start();
			std::memcpy(to.data(), from.constData(), count);
			const qint64 ns = timer.nsecsElapsed();
			PreviewMeshCheck(to == from && ns > 0, "native bandwidth payload mismatch");
			std::fprintf(stderr, "PREVIEW_MESH_BANDWIDTH sample=%d bytes=%d ns=%lld\n", i, count, static_cast<long long>(ns));
		}
		std::fflush(stderr);
	}

	static void PreviewMeshBenchCase(int kind)
	{
		const char* names[] = {"dense", "terrain", "sparse", "checker", "mixed", "uniform"};
		const char* label = kind==11?"dense_solid":kind==10?"buried":kind==8?"uniform_materials":names[kind];
		auto region = PreviewMeshRegion("r.0.0.mca");
		QVector<Chunk*> chunks;
		for (int z = 4; z < 8; ++z)
			for (int x = 4; x < 8; ++x)
				chunks.append(PreviewMeshAddChunk(*region, x, z, kind));

		qint64 blocks = 0, mixed = 0, solid = 0, transparent = 0, wetAir = 0, hiddenBedrock = 0;
		for (const Chunk* chunk : chunks)
			for (const Section* section : chunk->sections)
			{
				if (!section || !section->preview.hasBlocks) continue;
				blocks += SECTION_SIZE3;
				if (section->preview.blockStyleIndices.Size()) mixed += SECTION_SIZE3;
				for (IntType i = 0; i < SECTION_SIZE3; ++i)
				{
					const PreviewState st = section->preview.states.Size() ? section->preview.states.Value(i) : section->preview.singleState;
					solid += st.IsBlock() && st.IsSolid();
					transparent += st.IsBlock() && !st.IsSolid();
					wetAir += !st.IsBlock() && st.IsWaterlogged();
					const auto* style = section->preview.blockStyleIndices.Size() ?
						BlockStyle::blockStyles.Value(section->preview.blockStyleIndices.Value(i)) : section->preview.singleBlockStyle;
					hiddenBedrock += section->preview.hideBedrock && style == BlockStyle::bedrockStyle;
				}
			}
		PreviewMeshCheck(blocks > 0 && ((kind == 5 || kind == 8 || kind == 10) ? mixed == 0 : mixed > 0), "preview fixture mixed or uniform input missing");
		if (kind == 4)
			PreviewMeshCheck(solid > 0 && transparent > 0 && wetAir > 0 && hiddenBedrock > 0, "preview fixture waterlogged and bedrock controls missing");
		if (kind == 5 || kind == 8)
			PreviewMeshCheck(solid > 0 && transparent > 0, "preview fixture uniform opaque and transparent controls missing");
		if(kind==8)PreviewMeshCheck(wetAir>0&&hiddenBedrock>0,"uniform wet air and bedrock controls missing");

		for (Chunk* chunk : chunks) chunk->GeneratePreview();
		qint64 expectedVertices = 0, expectedIndices = 0;
		const auto reference = PreviewMeshSnapshot(chunks, expectedVertices, expectedIndices);
		PreviewMeshCheck(expectedVertices > 0 && expectedIndices > 0, "preview fixture geometry empty");
		const QByteArray digest = PreviewMeshDigest(reference);
		qint64 vertices = 0, indices = 0;
		for (int variant = 1; variant <= 1; ++variant)
		{

			PreviewMeshClear(chunks, false);
			for (Chunk* chunk : chunks) chunk->GeneratePreview();
			PreviewMeshCheck(PreviewMeshMatches(chunks, reference, vertices, indices), "preview triangle warmup mesh differs");
		}
		std::fprintf(stderr, "PREVIEW_MESH_CASE %s chunks=%d blocks=%lld mixed=%lld solid=%lld transparent=%lld wet_air=%lld hidden_bedrock=%lld vertices=%lld indices=%lld sha=%s\n",
			label, chunks.size(), static_cast<long long>(blocks), static_cast<long long>(mixed), static_cast<long long>(solid), static_cast<long long>(transparent),
			static_cast<long long>(wetAir), static_cast<long long>(hiddenBedrock), static_cast<long long>(expectedVertices), static_cast<long long>(expectedIndices), digest.constData());
		QElapsedTimer timer;
		for (int cold = 0; cold < 2; ++cold)
			for (int trial = 1; trial <= 1; ++trial)
				for (int i = 0; i < ((kind==5||kind==8||kind==10)?36:24); ++i)
				{
					const int variant = i % 4 == 1 || i % 4 == 2 ? trial : 0;

					PreviewMeshClear(chunks, cold);
					timer.start();
					for (Chunk* chunk : chunks) chunk->GeneratePreview(Region::FIRST);
					const qint64 ns = timer.nsecsElapsed();

					uint64_t allocated=0,usedPages=0;
					for(auto* chunk:chunks)for(const auto& mesh:chunk->meshes){allocated+=uint64_t(PreviewMeshCapacity(mesh.vertices))+PreviewMeshCapacity(mesh.indices);PreviewMeshVisit(mesh.vertices,[&](const auto*,IntType){++usedPages;});PreviewMeshVisit(mesh.indices,[&](const auto*,IntType){++usedPages;});}
					std::fprintf(stderr,"PREVIEW_MESH_PAGE_CAPACITY %s cold=%d sample=%d bytes=%llu pages=%llu\n",label,cold,i,static_cast<unsigned long long>(allocated),static_cast<unsigned long long>(usedPages));
					const bool exact = PreviewMeshMatches(chunks, reference, vertices, indices);
					PreviewMeshCheck(ns > 0 && vertices == expectedVertices && indices == expectedIndices && exact,
						QString("preview mesh changed in ") + label);
					std::fprintf(stderr, "PREVIEW_MESH_SAMPLE %s cold=%d trial=%c sample=%d variant=%c ns=%lld exact=1\n",
						label, cold, char('A' + trial), i, char('A' + variant), static_cast<long long>(ns));
				}

		std::fflush(stderr);
	}

	static void PreviewMeshBoundaryControls(int kind)
	{
		auto center = PreviewMeshRegion("r.0.0.mca"), right = PreviewMeshRegion("r.1.0.mca"),
			left = PreviewMeshRegion("r.-1.0.mca"), front = PreviewMeshRegion("r.0.1.mca"), back = PreviewMeshRegion("r.0.-1.mca");
		center->adjacent[Region::RIGHT] = right.get(); right->adjacent[Region::LEFT] = center.get();
		center->adjacent[Region::LEFT] = left.get(); left->adjacent[Region::RIGHT] = center.get();
		center->adjacent[Region::FRONT] = front.get(); front->adjacent[Region::BACK] = center.get();
		center->adjacent[Region::BACK] = back.get(); back->adjacent[Region::FRONT] = center.get();
		QVector<Chunk*> chunks;
		const int positions[][2] = {{0,0},{31,0},{31,31},{0,31},{0,16},{31,16},{16,0},{16,31}};
		for (const auto& p : positions)
		{
			chunks.append(PreviewMeshAddChunk(*center, p[0], p[1], kind));
			if (p[0] == 0) PreviewMeshAddChunk(*left, 31, p[1], kind);
			if (p[0] == 31) PreviewMeshAddChunk(*right, 0, p[1], kind);
			if (p[1] == 0) PreviewMeshAddChunk(*back, p[0], 31, kind);
			if (p[1] == 31) PreviewMeshAddChunk(*front, p[0], 0, kind);
		}
		QVector<QByteArray> expected;
		qint64 vertices = 0, indices = 0;
		for (int mode = 0; mode < Region::GenerateModeAmount; ++mode)
		{

			PreviewMeshClear(chunks, false);
			for (auto* chunk : chunks) chunk->GeneratePreview(Region::GenerateMode(mode));
			qint64 expectedVertices = 0, expectedIndices = 0;
			expected = PreviewMeshSnapshot(chunks, expectedVertices, expectedIndices);
			std::fprintf(stderr,"PREVIEW_MESH_GATE_DIGEST boundary-%d-%d %s\n",kind,mode,PreviewMeshDigest(expected).constData());
			for (int variant = 1; variant <= 1; ++variant)
			{

				PreviewMeshClear(chunks, false);
				for (auto* chunk : chunks) chunk->GeneratePreview(Region::GenerateMode(mode));
				PreviewMeshCheck(PreviewMeshMatches(chunks, expected, vertices, indices) && vertices == expectedVertices && indices == expectedIndices &&
					vertices > 0 && indices > 0, "native preview boundary mode geometry differs or empty");
				std::fprintf(stderr, "PREVIEW_MESH_BOUNDARY kind=%d mode=%d variant=%c vertices=%lld indices=%lld exact=1\n", kind, mode, char('A' + variant),
					static_cast<long long>(vertices), static_cast<long long>(indices));
			}

		}
		std::fflush(stderr);
	}

	static void PreviewMeshCrossSection()
	{
		auto region = PreviewMeshRegion("r.-2.-3.mca");
		QVector<Chunk*> chunks{PreviewMeshAddChunk(*region, 4, 4, 7)};

		chunks.first()->GeneratePreview();
		qint64 vertices = 0, indices = 0;
		const auto reference = PreviewMeshSnapshot(chunks, vertices, indices);
		qint64 crossing = 0;
		for (const auto& mesh : chunks.first()->meshes)
		{
			for (IntType i = 0; i < mesh.indices.Size(); i += 6)
			{
				unsigned low = 1024, high = 0;
				for (IntType c = 0; c < 6; ++c)
				{
					const unsigned y = (mesh.vertices.Value(mesh.indices.Value(i + c)).pos >> 10) & 1023;
					low = std::min(low, y); high = std::max(high, y);
				}
				if (high > low && low / 16 != (high - 1) / 16)
					++crossing;
			}
		}
		PreviewMeshCheck(crossing > 0, "native preview cross-section greedy span missing");
		std::fprintf(stderr,"PREVIEW_MESH_GATE_DIGEST cross %s\n",PreviewMeshDigest(reference).constData());
		for (int variant = 1; variant <= 1; ++variant)
		{

			PreviewMeshClear(chunks, false);
			chunks.first()->GeneratePreview();
			qint64 v = 0, i = 0;
			PreviewMeshCheck(PreviewMeshMatches(chunks, reference, v, i) && v == vertices && i == indices,
				"native preview cross-section greedy span differs");
			std::fprintf(stderr, "PREVIEW_MESH_CROSS variant=%c crossing_quads=%lld exact=1\n",
				char('A' + variant), static_cast<long long>(crossing));
		}
		std::fflush(stderr);
	}

	static void PreviewMeshTopCorners()
	{
		auto region=PreviewMeshRegion("r.-2.-3.mca");
		QVector<Chunk*> chunks{PreviewMeshAddChunk(*region,4,4,9)};

		chunks.first()->GeneratePreview();
		qint64 vertices=0,indices=0;
		const auto reference=PreviewMeshSnapshot(chunks,vertices,indices);
		unsigned maximumY=0;
		for(const auto& mesh:chunks.first()->meshes)
			for(IntType i=0;i<mesh.vertices.Size();++i)
				maximumY=std::max(maximumY,(mesh.vertices.Value(i).pos>>10)&1023u);
		PreviewMeshCheck(vertices>0&&indices>0&&maximumY>=CHUNK_HEIGHT_SIZE,"top corner fixture missing");
		std::fprintf(stderr,"PREVIEW_MESH_GATE_DIGEST top %s\n",PreviewMeshDigest(reference).constData());

		PreviewMeshClear(chunks,false);
		chunks.first()->GeneratePreview();
		qint64 v=0,i=0;
		PreviewMeshCheck(PreviewMeshMatches(chunks,reference,v,i)&&v==vertices&&i==indices,"top corner geometry differs");
		std::fprintf(stderr,"PREVIEW_MESH_TOP maximum_y=%u vertices=%lld indices=%lld exact=1\n",maximumY,
			static_cast<long long>(vertices),static_cast<long long>(indices));
	}
	static QByteArray PreviewMeshRead(const QString& path)
	{
		QFile f(path);
		PreviewMeshCheck(f.open(QIODevice::ReadOnly), "preview fixture file read failed");
		return f.readAll();
	}

	static void PreviewMeshWrite(const QString& path, const QByteArray& data)
	{
		PreviewMeshCheck(QDir().mkpath(QFileInfo(path).absolutePath()), "preview fixture directory creation failed");
		QFile f(path);
		PreviewMeshCheck(f.open(QIODevice::WriteOnly | QIODevice::Truncate) && f.write(data) == data.size(), "preview fixture file write failed");
	}

	static QString PreviewMeshWriteWorld(const QDir& dir,int kind=6,int width=4,bool spread=false)
	{
		QByteArray level, region(8192, char(0));
		QDataStream out(&level, QIODevice::WriteOnly);
		out.setByteOrder(QDataStream::BigEndian);
		auto name = [&](const QByteArray& s) { out << quint16(s.size()); if (!s.isEmpty()) out.writeRawData(s.constData(), s.size()); };
		auto tag = [&](quint8 t, const QByteArray& n) { out << t; name(n); };
		auto integer = [&](const QByteArray& n, int v) { tag(3,n); out << qint32(v); };
		auto str = [&](const QByteArray& n, const QByteArray& v) { tag(8,n); name(v); };
		tag(10,""); tag(10,"Data"); str("LevelName","native preview mesh"); integer("version",19133); integer("DataVersion",5009);
		tag(10,"spawn"); str("dimension","minecraft:overworld");
		tag(11,"pos"); out << qint32(3) << qint32(96) << qint32(70) << qint32(96);
		tag(5,"yaw"); out << quint32(0); tag(5,"pitch"); out << quint32(0); out << quint8(0) << quint8(0) << quint8(0);
		const QString levelPath = dir.filePath("level.dat");
		PreviewMeshCheck(out.status() == QDataStream::Ok && Gzip::Compress(level, levelPath), "preview fixture level NBT failed");

		const int start=width==32?0:4;
		for (int row=0;row<width;++row)
			for (int x=start;x<start+width;++x)
			{
				const int z=spread?row*4:start+row;
				QByteArray raw = PreviewMeshChunk(x, z, kind==12?(row<2?3:5):kind);
				const QByteArray packed = qCompress(raw, 9).mid(4);
				const int sectors = (packed.size() + 5 + 4095) / 4096;
				PreviewMeshCheck(!packed.isEmpty() && sectors > 0 && sectors < 256, "preview fixture region payload invalid");
				const int slot = z * REGION_SIZE_CHUNKS + x, sector = region.size() / 4096;
				{
					QDataStream locations(&region, QIODevice::ReadWrite);
					locations.setByteOrder(QDataStream::BigEndian);
					PreviewMeshCheck(locations.device()->seek(slot * 4), "preview fixture region slot seek failed");
					locations << quint32((sector << 8) | sectors);
				}
				QByteArray payload;
				QDataStream header(&payload, QIODevice::WriteOnly); header.setByteOrder(QDataStream::BigEndian);
				header << quint32(packed.size() + 1) << quint8(2);
				payload.append(packed); payload.append(QByteArray(sectors * 4096 - payload.size(), char(0)));
				region.append(payload);
			}
		const QString path = dir.filePath("dimensions/minecraft/overworld/region/r.0.0.mca");
		PreviewMeshWrite(path, region);
		return path;
	}

	static void PreviewMeshPagedRegion(const char* label,int kind,int width=8,bool spread=false)
	{
		QTemporaryDir fixture(QDir::tempPath()+QString("/preview-aggregate-%1-XXXXXX").arg(label));
		PreviewMeshCheck(fixture.isValid(),"allocation fixture root failed");
		if(qEnvironmentVariableIntValue("MINEIMATOR_RETAIN_PREVIEW_MESH")==1)fixture.setAutoRemove(false);
		const QDir dir(fixture.path());const QString path=PreviewMeshWriteWorld(dir,kind,width,spread);
		const QByteArray source=PreviewMeshRead(path),level=PreviewMeshRead(dir.filePath("level.dat"));
		QCryptographicHash hash(QCryptographicHash::Sha256);hash.addData(level);hash.addData(source);const auto sourceSha=hash.result().toHex();
		SaveInfo info{};PreviewMeshCheck(World::ReadSave(dir.path(),info,false),"allocation fixture metadata failed");
		QVector<QByteArray> reference;
		for(int i=0;i<8;++i)
		{
			PreviewMeshCheck(PreviewMeshRead(path)==source,"allocation source changed before load");
			World::Open(info.dimDir["overworld"],"overworld");
			PreviewMeshCheck(World::regions.size()==1&&!Region::loader->IsActive(),"allocation fixture not isolated");
			auto* region=World::regions.first();region->profileLoad=(i%4==1||i%4==2);QElapsedTimer timer;timer.start();
			region->Load();const auto loadNs=timer.nsecsElapsed();
			uint64_t allocated=0,usedPages=0;
			for(auto* chunk:region->chunks)if(chunk)for(const auto& mesh:chunk->meshes){allocated+=uint64_t(PreviewMeshCapacity(mesh.vertices))+PreviewMeshCapacity(mesh.indices);PreviewMeshVisit(mesh.vertices,[&](const auto*,IntType){++usedPages;});PreviewMeshVisit(mesh.indices,[&](const auto*,IntType){++usedPages;});}
			timer.restart();region->UpdateMesh();const auto aggregateNs=timer.nsecsElapsed();
			PreviewMeshCheck(region->loadStatus==Region::LOADED&&region->meshStatus==Region::UPDATE_BUFFERS&&region->numChunks==width*width,"allocation fixture load failed");
			QVector<QByteArray> raw;uint64_t vertices=0,indices=0;
			for(const auto& m:region->meshData)
			{
				vertices+=m.numVertices;indices+=m.numIndices;
				raw.append(QByteArray(reinterpret_cast<const char*>(m.mesh.vertexData.Data()),int(m.numVertices*sizeof(WorldVertex))));
				raw.append(QByteArray(reinterpret_cast<const char*>(m.mesh.indexData.Data()),int(m.numIndices*sizeof(uint32_t))));
			}
			PreviewMeshCheck(vertices&&indices&&allocated>=vertices*8+indices*4,"allocation fixture geometry empty");
			if(!i)reference=raw;else PreviewMeshCheck(reference==raw,"allocation fixture aggregate geometry differs");
			PreviewMeshCheck(PreviewMeshRead(path)==source&&PreviewMeshRead(dir.filePath("level.dat"))==level,"allocation fixture source changed");
			std::fprintf(stderr,"PREVIEW_MESH_PAGED_REGION %s sample=%d load_ns=%lld aggregate_ns=%lld vertices=%llu indices=%llu allocated=%llu pages=%llu source=%s geometry=%s\n",label,i,static_cast<long long>(loadNs),static_cast<long long>(aggregateNs),static_cast<unsigned long long>(vertices),static_cast<unsigned long long>(indices),static_cast<unsigned long long>(allocated),static_cast<unsigned long long>(usedPages),sourceSha.constData(),PreviewMeshDigest(raw).constData());std::fflush(stderr);
			if(region->profileLoad)
			{
				const auto& p=region->loadProfile;const auto& q=p.total;
				const uint64_t values[]={p.openNs,p.readNs,p.scanNs,p.loadNs,p.postNs,p.previewNs,p.fileBytes,p.maxWorkerNs,p.activeWorkers,q.chunks,q.compressed,q.inflated,q.decompressNs,q.constructNs,q.nbtNs,q.sectionNs,q.lightNs,q.paletteNs,q.biomeNs,q.sections,q.stateBytes,q.skyBytes,q.blockBytes,q.indexBytes};
				std::fprintf(stderr,"PREVIEW_MESH_LOAD_PROFILE %s sample=%d",label,i);
				for(uint64_t n:values)std::fprintf(stderr," %llu",static_cast<unsigned long long>(n));
				std::fprintf(stderr,"\n");std::fflush(stderr);
			}
			World::Close();
		}
	}

	static void PreviewMeshWorldComparison()
	{
		QTemporaryDir directory(QDir::tempPath() + QString("/preview-mesh-XXXXXX"));
		PreviewMeshCheck(directory.isValid(), "preview fixture world root missing");
		if (qEnvironmentVariableIntValue("MINEIMATOR_RETAIN_PREVIEW_MESH") == 1)
			directory.setAutoRemove(false);
		const QDir dir(directory.path());
		const QString path = PreviewMeshWriteWorld(dir);
		const QByteArray original = PreviewMeshRead(path), level = PreviewMeshRead(dir.filePath("level.dat"));
		SaveInfo info{};
		PreviewMeshCheck(World::ReadSave(directory.path(), info, false) && info.dimDir.contains("overworld"), "preview fixture world metadata invalid");
		QVector<QByteArray> reference;
		QImage referenceImage;
		QByteArray referenceExport;
		QElapsedTimer timer;
		const IntType surface = surface_require(null_, 320, 240);
		PreviewMeshCheck(FindSurface(surface) != nullptr, "native preview surface missing");
		for (int trial = 1; trial <= 1; ++trial)
		for (int i = 0; i < 8; ++i)
		{
			const int variant = i % 4 == 1 || i % 4 == 2 ? trial : 0;
			const bool first = trial == 1 && i == 0;
			const QString suffix = QString("%1-%2").arg(QChar(char('A' + trial))).arg(i);

			World::Open(info.dimDir["overworld"], "overworld");
			PreviewMeshCheck(World::regions.size() == 1 && !Region::loader->IsActive(), "world preview fixture is not isolated");
			auto* region = World::regions.first();
			timer.start();
			region->Load();
			region->UpdateMesh();
			const qint64 ns = timer.nsecsElapsed();
			PreviewMeshCheck(region->loadStatus == Region::LOADED && region->meshStatus == Region::UPDATE_BUFFERS &&
				region->numChunks == 16 && ns > 0, "world region preview did not load all chunks");
			QVector<QByteArray> geometry;
			qint64 vertexCount = 0, indexCount = 0;
			for (const auto& mesh : region->meshData)
			{
				vertexCount += mesh.numVertices;
				indexCount += mesh.numIndices;
				geometry.append(QByteArray(reinterpret_cast<const char*>(mesh.mesh.vertexData.Data()), int(mesh.numVertices * sizeof(WorldVertex))));
				geometry.append(QByteArray(reinterpret_cast<const char*>(mesh.mesh.indexData.Data()), int(mesh.numIndices * sizeof(uint32_t))));
			}
			PreviewMeshCheck(vertexCount > 0 && indexCount > 0, "world preview region geometry empty");
			if (first) {reference = geometry;std::fprintf(stderr,"PREVIEW_MESH_GATE_DIGEST world %s\n",PreviewMeshDigest(reference).constData());}
			else PreviewMeshCheck(geometry == reference, "actual region aggregate mesh differs");

			auto* preview = World::preview;
			preview->mode = Preview::DEFAULT; preview->dimension = "overworld";
			preview->hasPlayer = false; preview->selection.active = false; preview->camAnim.length = 0;
			preview->camPos = VecType(157, 113, 153); preview->camTarget = VecType(96, 42, 96);
			region->loadProgress = region->loadProgressTarget = 1.0;
			auto draw = [&](const QString& label) {
				preview->Update(FindSurface(surface), QRect(0,0,320,240), QRect(0,0,0,0));
				const QString png = dir.filePath(label + ".png");
				PreviewMeshCheck(surface_save(surface, StringType(png)), "actual preview PNG save failed");
				QImage image(png);
				PreviewMeshCheck(image.size() == QSize(320,240), "actual preview PNG dimensions differ");
				return image.convertToFormat(QImage::Format_RGBA8888);
			};
			draw("warm-" + suffix);
			const auto image = draw("preview-" + suffix);
			PreviewMeshCheck(region->meshStatus == Region::READY && region->meshData[0].mesh.HasBuffers() &&
				region->meshData[1].mesh.HasBuffers(), "actual preview GPU mesh missing");
			if (first)
			{
				referenceImage = image;
				World::regions.clear();
				const auto empty = draw("empty");
				World::regions.append(region);
				PreviewMeshCheck(empty != image, "native preview PNG positive geometry control failed");
			}
			else PreviewMeshCheck(image == referenceImage, "actual world preview PNG differs");
			World::Close();
			const QString exportPath = dir.filePath("export-" + suffix + ".schem");
			World::ExportLocalSchematic(directory.path(), "overworld", WorldBox({64, 0, 64}, {80, 16, 80}), exportPath);
			QByteArray exported;
			PreviewMeshCheck(Gzip::Decompress(StringType(exportPath), exported) && !exported.isEmpty(), "actual world selection export missing");
			NbtStream stream(exported); stream.stripNamespace = false;
			NbtCompound document(stream);
			NbtCompound* schematic = document.Compound("Schematic");
			PreviewMeshCheck(schematic->Short("Width") == 16 && schematic->Short("Height") == 16 && schematic->Short("Length") == 16,
				"actual world selection export dimensions differ");
			auto* blocks = schematic->Compound("Blocks");
			auto* palette = blocks->Compound("Palette");
			const auto& data = blocks->ByteArray("Data");
			PreviewMeshCheck(data.Size() == 4096 && palette->Int("minecraft:stone") != palette->Int("minecraft:dirt"),
				"actual world selection export palette or grid size differs");
			for (int y = 0; y < 16; ++y)
			for (int z = 0; z < 16; ++z)
			for (int x = 0; x < 16; ++x)
			{
				const int material = PreviewMeshMaterial(6, x + 64, y, z + 64);
				PreviewMeshCheck(material == 1 || material == 2, "actual world selection fixture material differs");
				PreviewMeshCheck(uint8_t(data.Value(y * 256 + z * 16 + x)) ==
					palette->Int(material == 1 ? "minecraft:stone" : "minecraft:dirt"), "actual world selection exported coordinates differ");
			}
			if (first) referenceExport = exported;
			const QByteArray archiveSha = QCryptographicHash::hash(PreviewMeshRead(exportPath), QCryptographicHash::Sha256).toHex();
			const QByteArray nbtSha = QCryptographicHash::hash(exported, QCryptographicHash::Sha256).toHex();
			PreviewMeshCheck(PreviewMeshRead(path) == original && PreviewMeshRead(dir.filePath("level.dat")) == level, "native source world changed");
			std::fprintf(stderr, "PREVIEW_MESH_WORLD trial=%c sample=%d variant=%c ns=%lld vertices=%lld indices=%lld geometry=1 pixels=1 coordinates=1 source=1 raw_equal=%d archive_sha=%s nbt_sha=%s\n",
				char('A' + trial), i, char('A' + variant), static_cast<long long>(ns), static_cast<long long>(vertexCount), static_cast<long long>(indexCount),
				int(exported == referenceExport), archiveSha.constData(), nbtSha.constData());
			std::fflush(stderr);
		}
		surface_free(surface);
	}

	static bool RunNativePreviewMeshBenchmark()
	{
		static const bool enabled = qEnvironmentVariableIntValue("MINEIMATOR_NATIVE_PREVIEW_MESH_BENCHMARK") == 1;
		static bool done = false;
		static QElapsedTimer deadline;
		if (!enabled) return false;
		if (done) return true;
		if (!deadline.isValid()) deadline.start();
		if (deadline.elapsed() > 90000)
		{
			done = true; std::fprintf(stderr, "native preview mesh benchmark startup timeout\n"); qApp->exit(1); return true;
		}
		if (!global::_app || !Region::loader || Region::loader->IsActive() || Region::loader->HasPause() ||
			load_active() || global::_app->window_state != "" || global::mc_res == null_ || !World::preview || !BlockStyle::airStyle)
			return true;
		const auto* mc = ObjTypeOpt(obj_resource, global::mc_res.ToInt());
		if (!mc || !mc->ready) return true;
		done = true;
		try
		{
			ScopeAny scope(global::_app->id);
			popup_close(scope); project_reset(scope);
			PreviewMeshCheck(!World::waterRemoved && World::regions.isEmpty(), "native preview benchmark requires unfiltered idle world");
			CheckPreviewVertexReuse();
			PreviewMeshBandwidth();
			for (int kind = 0; kind < 6; ++kind) PreviewMeshBenchCase(kind);
			PreviewMeshBenchCase(8);PreviewMeshBenchCase(10);PreviewMeshBenchCase(11);
			PreviewMeshBoundaryControls(4);
			PreviewMeshBoundaryControls(5);
			PreviewMeshBoundaryControls(8);
			PreviewMeshCrossSection();
			PreviewMeshTopCorners();
			PreviewMeshWorldComparison();
			PreviewMeshPagedRegion("terrain",1);PreviewMeshPagedRegion("dense",0);PreviewMeshPagedRegion("checker",3);PreviewMeshPagedRegion("mixed",4);
			PreviewMeshPagedRegion("sparse",2);PreviewMeshPagedRegion("uniform",5);PreviewMeshPagedRegion("full_uniform",5,32);
			PreviewMeshPagedRegion("spread_checker",3,8,true);PreviewMeshPagedRegion("spread_mixed",4,8,true);
			PreviewMeshPagedRegion("weighted",12);

			std::fprintf(stderr, "PREVIEW_MESH_RESULT exact=1\n"); std::fflush(stderr);
			qApp->exit(0);
		}
		catch (const QString& error)
		{
			std::fprintf(stderr, "native preview mesh benchmark failed: %s\n", qPrintable(error)); std::fflush(stderr); qApp->exit(1);
		}
		catch (const std::exception& error)
		{
			std::fprintf(stderr, "native preview mesh benchmark failed: %s\n", error.what()); std::fflush(stderr); qApp->exit(1);
		}
		return true;
	}
}
