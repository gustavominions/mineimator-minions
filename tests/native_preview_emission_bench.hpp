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
		const int sections = 6;
		tag(10, "");
		integer("DataVersion", 5009); integer("xPos", chunkX); integer("zPos", chunkZ);
		str("Status", "minecraft:full");
		tag(9, "sections"); out << quint8(10) << qint32(sections);
		for (int sy = 0; sy < sections; ++sy)
		{
			tag(1, "Y"); out << qint8(sy);
			std::array<uint8_t, 4096> material{};
			bool used[10] = {};
			for (int i = 0; i < 4096; ++i)
			{
				const int x = chunkX * 16 + (i & 15), y = sy * 16 + i / 256, z = chunkZ * 16 + (i / 16 & 15);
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
					if (kind == 4 || kind == 5)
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
				for (IntType i = 0; i < mesh.indices.Size(); ++i)
					if (mesh.indices.Value(i) >= uint32_t(mesh.vertices.Size()))
						throw QString("preview fixture index out of range");
				result.append(QByteArray(reinterpret_cast<const char*>(mesh.vertices.Data()), int(mesh.vertices.SizeInBytes())));
				result.append(QByteArray(reinterpret_cast<const char*>(mesh.indices.Data()), int(mesh.indices.SizeInBytes())));
			}
		return result;
	}

	static bool PreviewMeshMatches(const QVector<Chunk*>& chunks, const QVector<QByteArray>& expected,
		qint64& vertices, qint64& indices)
	{
		int entry = 0;
		vertices = indices = 0;
		auto equal = [&](const void* data, IntType bytes) {
			if (entry >= expected.size() || expected[entry].size() != bytes) return false;
			const bool same = !bytes || std::memcmp(data, expected[entry].constData(), size_t(bytes)) == 0;
			++entry;
			return same;
		};
		for (const auto* chunk : chunks)
			for (const auto& mesh : chunk->meshes)
			{
				vertices += mesh.vertices.Size();
				indices += mesh.indices.Size();
				if (!equal(mesh.vertices.Data(), mesh.vertices.SizeInBytes()) ||
					!equal(mesh.indices.Data(), mesh.indices.SizeInBytes()))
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


	static QByteArray PreviewEmissionSemantic(const QVector<Chunk*>& chunks)
	{
		QCryptographicHash digest(QCryptographicHash::Sha256);
		auto word = [&](uint32_t v) {
			const char bytes[4] = {char(v >> 24),char(v >> 16),char(v >> 8),char(v)};
			digest.addData(bytes,4);
		};
		for (const auto* chunk : chunks)
			for (const auto& mesh : chunk->meshes)
			{
				word(uint32_t(mesh.vertices.Size()));
				word(uint32_t(mesh.indices.Size()));
				for (IntType i = 0; i < mesh.vertices.Size(); ++i)
				{
					const auto& v = mesh.vertices.Value(i);
					const unsigned slot = v.data >> 6;
					PreviewMeshCheck(slot < unsigned(BlockStyle::previewColors.size()) &&
						slot < PREVIEW_TEXTURE_SIZE * PREVIEW_TEXTURE_SIZE, "preview atlas slot invalid");
					word(v.pos); word(v.data & 63);
					word(BlockStyle::previewImage.pixelColor(slot % PREVIEW_TEXTURE_SIZE, slot / PREVIEW_TEXTURE_SIZE).rgba());
				}
				for (IntType i = 0; i < mesh.indices.Size(); ++i) word(mesh.indices.Value(i));
			}
		return digest.result().toHex();
	}

	static void PreviewEmissionCase(int kind)
	{
		const char* names[] = {"dense", "terrain", "sparse", "checker", "mixed", "uniform"};
		auto region = PreviewMeshRegion("r.0.0.mca");
		QVector<Chunk*> chunks;
		for (int z = 4; z < 8; ++z)
			for (int x = 4; x < 8; ++x)
				chunks.append(PreviewMeshAddChunk(*region,x,z,kind));
		for (auto* chunk : chunks) chunk->GeneratePreview();
		qint64 vertices=0,indices=0;
		const auto expected=PreviewMeshSnapshot(chunks,vertices,indices);
		PreviewMeshCheck(vertices>0 && indices>0,"preview mesh empty");
		const QByteArray raw=PreviewMeshDigest(expected), semantic=PreviewEmissionSemantic(chunks);
		std::fprintf(stderr,"PREVIEW_EMISSION_CASE %s vertices=%lld indices=%lld raw=%s semantic=%s\n",
			names[kind], static_cast<long long>(vertices), static_cast<long long>(indices), raw.constData(),semantic.constData());
		PreviewMeshClear(chunks,false);
		for (auto* chunk : chunks) chunk->GeneratePreview();
		qint64 v=0,i=0;
		PreviewMeshCheck(PreviewMeshMatches(chunks,expected,v,i),"preview warmup differs");
		QElapsedTimer timer;
		for(int cold=0;cold<2;++cold)
			for(int sample=0;sample<(kind==5?36:12);++sample)
			{
				PreviewMeshClear(chunks,cold);
				timer.start();
				for(auto* chunk:chunks)chunk->GeneratePreview();
				const qint64 ns=timer.nsecsElapsed();
				PreviewMeshCheck(ns>0 && PreviewMeshMatches(chunks,expected,v,i)&&v==vertices&&i==indices,"preview output differs");
				std::fprintf(stderr,"PREVIEW_EMISSION_SAMPLE %s cold=%d sample=%d ns=%lld exact=1\n",
					names[kind],cold,sample,static_cast<long long>(ns));
			}
		std::fflush(stderr);
	}
	static bool RunNativePreviewEmissionBenchmark()
	{
		static const bool enabled=qEnvironmentVariableIntValue("MINEIMATOR_NATIVE_PREVIEW_EMISSION_BENCHMARK")==1;
		static bool done=false; static QElapsedTimer deadline;
		if(!enabled)return false;
		if(done)return true;
		if(!deadline.isValid())deadline.start();
		if(deadline.elapsed()>90000){done=true;std::fprintf(stderr,"native emission startup timeout\n");qApp->exit(1);return true;}
		if(!global::_app||!Region::loader||Region::loader->IsActive()||Region::loader->HasPause()||
			load_active()||global::_app->window_state!=""||global::mc_res==null_||!World::preview||!BlockStyle::airStyle)return true;
		const auto* mc=ObjTypeOpt(obj_resource,global::mc_res.ToInt());
		if(!mc||!mc->ready)return true;
		done=true;
		try {
			ScopeAny scope(global::_app->id); popup_close(scope);project_reset(scope);
			PreviewMeshCheck(!World::waterRemoved&&World::regions.isEmpty(),"native preview benchmark not idle");
			CheckPreviewVertexReuse();
			PreviewMeshBandwidth();
			for(int k=0;k<6;++k)PreviewEmissionCase(k);
			std::fprintf(stderr,"PREVIEW_EMISSION_RESULT exact=1\n");std::fflush(stderr);qApp->exit(0);
		}
		catch(const QString& e){std::fprintf(stderr,"native preview emission failed: %s\n",qPrintable(e));std::fflush(stderr);qApp->exit(1);}
		catch(const std::exception& e){std::fprintf(stderr,"native preview emission failed: %s\n",e.what());std::fflush(stderr);qApp->exit(1);}
		return true;
	}
}
