#include "World/World.hpp"
#include "Asset/Object.hpp"
#include "Compress.hpp"
#include <QCryptographicHash>
#include <QElapsedTimer>
#include <QFileInfo>
#include <QMap>
#include <cstdio>
#include <exception>

namespace CppProject
{
	static void AtlasWord(QCryptographicHash& hash, uint32_t value)
	{
		const char bytes[4] = {char(value >> 24), char(value >> 16), char(value >> 8), char(value)};
		hash.addData(bytes, 4);
	}

	static void AtlasName(QCryptographicHash& hash, const QString& name)
	{
		const QByteArray bytes = name.toUtf8();
		AtlasWord(hash, uint32_t(bytes.size()));
		hash.addData(bytes);
	}

	static uint32_t AtlasPixel(uint32_t slot)
	{
		if (slot >= uint32_t(BlockStyle::previewColors.size()) ||
			slot >= PREVIEW_TEXTURE_SIZE * PREVIEW_TEXTURE_SIZE)
			throw QString("preview atlas slot outside populated colors: %1").arg(slot);
		return BlockStyle::previewImage.pixelColor(slot % PREVIEW_TEXTURE_SIZE, slot / PREVIEW_TEXTURE_SIZE).rgba();
	}

	static QByteArray PreviewAtlasSemanticDigest()
	{
		const bool details = qEnvironmentVariableIntValue("MINEIMATOR_WORLD_ATLAS_DETAILS") == 1;
		QMap<QString, uint16_t> biomes, blocks;
		for (auto it = Preview::mcBiomeIdIndexMap.constBegin(); it != Preview::mcBiomeIdIndexMap.constEnd(); ++it)
			biomes.insert(it.key().QStr(), it.value());
		for (auto it = Preview::mcBlockIdStyleIndexMap.constBegin(); it != Preview::mcBlockIdStyleIndexMap.constEnd(); ++it)
			blocks.insert(it.key().QStr(), it.value());
		if (biomes.isEmpty() || blocks.isEmpty())
			throw QString("missing preview atlas biome or block mapping");

		QCryptographicHash hash(QCryptographicHash::Sha256);
		AtlasWord(hash, uint32_t(Preview::biomeTints.size()));
		AtlasWord(hash, uint32_t(biomes.size()));
		for (auto it = biomes.constBegin(); it != biomes.constEnd(); ++it)
		{
			uint16_t index = it.value();
			if (index >= Preview::biomeTints.size())
				throw QString("preview biome index outside tint map");
			const BiomeTint& tint = Preview::biomeTints[index];
			AtlasName(hash, it.key());
			AtlasWord(hash, uint32_t(tint.grass));
			AtlasWord(hash, uint32_t(tint.foliage));
			AtlasWord(hash, uint32_t(tint.water));
			if (details)
				std::fprintf(stderr, "WORLD_ATLAS_BIOME %s %08x %08x %08x\n", qPrintable(it.key()),
					uint32_t(tint.grass), uint32_t(tint.foliage), uint32_t(tint.water));
		}
		AtlasWord(hash, uint32_t(blocks.size()));
		for (auto it = blocks.constBegin(); it != blocks.constEnd(); ++it)
		{
			uint16_t index = it.value();
			if (index >= BlockStyle::blockStyles.Size() || index >= BlockStyle::blockPreviewStates.Size())
				throw QString("preview block index outside style map");
			const BlockStyle* style = BlockStyle::blockStyles.Value(index);
			if (!style)
				throw QString("missing preview block style");
			QCryptographicHash block(QCryptographicHash::Sha256);
			AtlasName(block, it.key());
			const uint32_t flags = BlockStyle::blockPreviewStates.Value(index).value;
			const uint32_t waterlogged = World::mcBlockIdWaterloggedMap.value(StringType(it.key()), false) ? 1u : 0u;
			const uint32_t top = AtlasPixel(style->topPos), side = AtlasPixel(style->sidePos);
			AtlasWord(block, flags);
			AtlasWord(block, uint32_t(style->tint));
			AtlasWord(block, waterlogged);
			AtlasWord(block, top);
			AtlasWord(block, side);
			if (style->tint != BlockStyle::NONE)
				for (auto biome = biomes.constBegin(); biome != biomes.constEnd(); ++biome)
				{
					const uint32_t tintedTop = AtlasPixel(uint32_t(style->topPos) + biome.value());
					const uint32_t tintedSide = AtlasPixel(uint32_t(style->sidePos) + biome.value());
					AtlasName(block, biome.key());
					AtlasWord(block, tintedTop);
					AtlasWord(block, tintedSide);
					if (details)
						std::fprintf(stderr, "WORLD_ATLAS_TINT %s %s %08x %08x\n", qPrintable(it.key()),
							qPrintable(biome.key()), tintedTop, tintedSide);
				}
			const QByteArray digest = block.result();
			hash.addData(digest);
			if (details)
				std::fprintf(stderr, "WORLD_ATLAS_BLOCK %s %u %d %u %08x %08x %s\n", qPrintable(it.key()),
					flags, int(style->tint), waterlogged, top, side, digest.toHex().constData());
		}
		return hash.result().toHex();
	}

	static void CheckPreviewAtlasCache()
	{
		static const bool enabled = qEnvironmentVariableIntValue("MINEIMATOR_WORLD_ATLAS_TEST") == 1;
		static bool done = false;
		if (!enabled || done || !global::_app || !Region::loader || load_active() ||
			global::_app->window_state != "" || global::mc_res == null_ || !World::preview || !BlockStyle::airStyle)
			return;
		obj_resource* mcRes = ObjTypeOpt(obj_resource, global::mc_res.ToInt());
		if (!mcRes || !mcRes->ready)
			return;
		done = true;
		try
		{
			QCryptographicHash hash(QCryptographicHash::Sha256);
			for (int y = 0; y < PREVIEW_TEXTURE_SIZE; y++)
				for (int x = 0; x < PREVIEW_TEXTURE_SIZE; x++)
					AtlasWord(hash, BlockStyle::previewImage.pixelColor(x, y).rgba());
			const QByteArray semantics = PreviewAtlasSemanticDigest();
			std::fprintf(stderr, "WORLD_ATLAS_CACHE %d %d %s %s\n", int(mcRes->pack_cache_loaded),
				int(BlockStyle::previewColors.size()), hash.result().toHex().constData(), semantics.constData());
			std::fflush(stderr);
		}
		catch (const QString& error)
		{
			std::fprintf(stderr, "world preview atlas check failed: %s\n", qPrintable(error));
			std::fflush(stderr);
			qApp->exit(1);
		}
	}

	static void CheckPreviewVertexReuse()
	{
		Region region("r.0.0.mca");
		QByteArray data = QByteArray::fromHex(
			"0a0000"
			"03000b4461746156657273696f6e00000e74"
			"03000478506f7300000001"
			"0300047a506f7300000001"
			"00");
		Chunk chunk(&region, data, WorldBox(), 33);
		if (chunk.error || chunk.regionPos.x != SECTION_SIZE || chunk.regionPos.z != SECTION_SIZE ||
			chunk.regionPos.y != CHUNK_HEIGHT_MIN)
			throw QString("synthetic preview chunk initialization failed");
		chunk.faceDataSizeX = 1;
		chunk.faceDataSizeXZ = 1;
		chunk.faceDataSizeTotal = SECTION_SIZE;
		chunk.vertexDataSizeX = 2;
		chunk.vertexDataSizeXZ = 4;
		chunk.vertexDataSizeTotal = SECTION_SIZE * 4;
		const WorldVec begin(0, 0, 0), end(1, SECTION_SIZE, 1);
		const uint32_t low = 17, high = (1024u << 6) | low;
		const WorldVec corners[2][4] = {
			{{0, 1, 1}, {1, 1, 1}, {1, 1, 0}, {0, 1, 0}},
			{{1, 0, 1}, {1, 0, 0}, {1, 1, 0}, {1, 1, 1}}
		};
		const unsigned triangles[] = {0, 1, 2, 2, 3, 0};
		auto check = [&](uint32_t top, uint32_t right, IntType expectedVertices)
		{
			Chunk::Mesh probe;
			Chunk::FaceData faces[SECTION_SIZE] = {};
			Chunk::VertexData vertices[SECTION_SIZE * 4] = {};
			probe.faceData[0] = faces;
			probe.vertexData[0] = vertices;
			faces[0].blockData[Chunk::TOP] = top;
			faces[0].blockData[Chunk::RIGHT] = right;
			chunk.GenerateFaceTriangles(probe, Chunk::TOP, faces[0], 0, 0, 0, begin, end);
			chunk.GenerateFaceTriangles(probe, Chunk::RIGHT, faces[0], 0, 0, 0, begin, end);
			if (probe.indices.Size() != 12)
				throw QString("preview packed key changed triangle count");
			for (unsigned face = 0; face < 2; face++)
				for (unsigned j = 0; j < 6; j++)
				{
					const uint32_t index = probe.indices.Value(face * 6 + j);
					if (index >= uint32_t(probe.vertices.Size()))
						throw QString("preview packed key index out of range");
					const WorldVertex& vertex = probe.vertices.Value(index);
					const WorldVec corner = corners[face][triangles[j]];
					const uint32_t expectedPos = (uint32_t(SECTION_SIZE + corner.x) << 20) |
						(uint32_t(corner.y) << 10) | uint32_t(SECTION_SIZE + corner.z);
					const uint32_t expectedData = face ? right : top;
					if (vertex.pos != expectedPos || vertex.data != expectedData)
						throw QString("preview packed key face %1 corner %2 expected pos/data %3/%4 got %5/%6")
							.arg(face).arg(j).arg(expectedPos).arg(expectedData).arg(vertex.pos).arg(vertex.data);
				}
			if (probe.vertices.Size() != expectedVertices)
				throw QString("preview packed key expected %1 vertices, got %2")
					.arg(qint64(expectedVertices)).arg(qint64(probe.vertices.Size()));
		};
		check(high, low, 8);
		check(high, high, 6);
		check(low, low, 6);
		std::fprintf(stderr, "preview packed vertex keys and expanded triangles verified\n");
	}

	static void CheckPlayerOrder(const QString& root)
	{
		SaveInfo info;
		if (!World::ReadSave(QDir(root).filePath("player-order"), info) || !info.hasPlayer ||
			info.playerDim != "overworld" || info.playerPos.x != 25 || info.playerPos.y != 71.5 ||
			info.playerPos.z != 5 || info.playerRot.x != 10 || info.playerRot.y != 150)
			throw QString("multiplayer preview did not choose newest player");
		if (!World::ReadSave(QDir(root).filePath("player-order"), info, false) || info.hasPlayer)
			throw QString("player metadata loaded without request");
		if (!World::ReadSave(QDir(root).filePath("player-embedded"), info) || !info.hasPlayer ||
			info.playerDim != "the_nether" || info.playerPos.x != 3 || info.playerPos.y != 65.5 ||
			info.playerPos.z != 5 || info.playerRot.x != -5 || info.playerRot.y != 90)
			throw QString("embedded local player did not retain precedence");
		std::fprintf(stderr, "newest multiplayer record and embedded player precedence verified\n");
	}

	void RunWorldLifecycleTest()
	{
		CheckPreviewAtlasCache();
		static const QString root = qEnvironmentVariable("MINEIMATOR_WORLD_LIFECYCLE_FIXTURE");
		static QElapsedTimer deadline;
		static int phase = 0;
		static IntType resourceCount = 0;
		if (root.isEmpty() || phase < 0 || phase >= 7)
			return;
		auto fail = [&](const QString& message)
		{
			std::fprintf(stderr, "world lifecycle phase %d failed: %s\n", phase, qPrintable(message));
			std::fflush(stderr);
			phase = -1;
			qApp->exit(1);
		};
		auto advance = [&](const char* message)
		{
			std::fprintf(stderr, "world lifecycle phase %d: %s\n", phase, message);
			std::fflush(stderr);
			phase++;
		};
		if (!deadline.isValid())
			deadline.start();
		auto reportStartup = [&]()
		{
			const bool appReady = global::_app != nullptr;
			const bool loaderReady = Region::loader != nullptr;
			const bool previewReady = World::preview != nullptr;
			const obj_resource* resource = global::mc_res == null_ ? nullptr :
				ObjTypeOpt(obj_resource, global::mc_res.ToInt());
			std::fprintf(stderr,
				"world lifecycle startup: elapsed=%lld app=%d loader=%d preview=%d load_active=%d resource=%d ready=%d state=%s asset_stage=%s\n",
				static_cast<long long>(deadline.elapsed()), int(appReady), int(loaderReady),
				int(previewReady), int(appReady && load_active()), int(resource != nullptr),
				int(resource && resource->ready > 0),
				appReady ? qPrintable(global::_app->window_state.QStr()) : "-",
				qPrintable(StringType(global::load_assets_stage).QStr()));
			std::fflush(stderr);
		};
		static qint64 nextStartupReport = 0;
		if (phase == 0 && deadline.elapsed() >= nextStartupReport)
		{
			reportStartup();
			nextStartupReport = deadline.elapsed() + 5000;
		}
		if (deadline.elapsed() > 90000)
		{
			reportStartup();
			if (global::_app && Region::loader)
				std::fprintf(stderr, "state=%s active=%d pending=%d regions=%d path=%s\n",
					qPrintable(global::_app->window_state.QStr()), int(Region::loader->IsActive()),
					int(Region::loader->HasPause()), int(World::regions.size()),
					qPrintable(World::currentRegionsDir.absolutePath()));
			fail("timeout");
			return;
		}
		if (!global::_app || !Region::loader || load_active())
			return;

		const QString output = QDir(root).filePath("selection.schem");
		ScopeAny scope(global::_app->id);
		auto begin = [&](const char* dimension)
		{
			world_import_begin(scope, true, null_);
			world_import_select_world(scope, StringType(root), StringType(dimension), false);
		};
		auto ready = [&](const QString& suffix)
		{
			return Region::loader->IsActive() &&
				!Region::loader->HasPause() &&
				World::currentRegionsDir.absolutePath() == QDir(root).filePath(suffix) &&
				World::regions.size() == 1 &&
				World::preview->mode == Preview::DEFAULT;
		};
		auto select = [&]
		{
			World::preview->selection = WorldBox(WorldVec(0, 64, 0), WorldVec(16, 80, 16));
		};
		auto closed = [&]
		{
			return !Region::loader->IsActive() && !Region::loader->HasPause() &&
				World::regions.isEmpty() && global::_app->window_state == "";
		};

		try
		{
			switch (phase)
			{
				case 0:
				{
					if (global::_app->window_state != "")
						return;
					CheckPreviewVertexReuse();
					CheckPlayerOrder(root);
					popup_close(scope);
					project_reset(scope);
					const QString folder = QDir(root).filePath("project");
					QDir().mkpath(folder);
					global::_app->project_name = StringType("world-lifecycle");
					global::_app->project_folder = StringType(folder);
					global::_app->project_file = StringType(QDir(folder).filePath("world-lifecycle.miproject"));
					begin("overworld");
					advance("requested overworld");
					break;
				}

				case 1:
					if (ready("region"))
					{
						Region* region = World::regions.first();
						Section* stone = region->loadedSections[(64 / SECTION_SIZE - CHUNK_SECTION_MIN) * REGION_SECTIONS_XZ];
						if (!stone || stone->preview.blockStyleIndices.Size() || stone->preview.states.Size() != SECTION_SIZE3)
							{ fail("uniform stone preview lost varying light"); return; }
						const PreviewState stoneFirst = stone->GetPreviewState({0, 0, 0}, Region::FIRST);
						const PreviewState stoneSecond = stone->GetPreviewState({2, 0, 0}, Region::FIRST);
						const PreviewState airFirst = stone->GetPreviewState({16, 0, 0}, Region::FIRST);
						const PreviewState airSecond = stone->GetPreviewState({18, 0, 0}, Region::FIRST);
						if (!stoneFirst.IsBlock() || !stoneSecond.IsBlock() || stoneFirst.GetLight() != 3 || stoneSecond.GetLight() != 4 ||
							airFirst.IsBlock() || airSecond.IsBlock() || airFirst.GetLight() != 3 || airSecond.GetLight() != 4)
							{ fail("uniform material preview lookup lost local or neighboring light"); return; }
						std::fprintf(stderr, "uniform stone and neighboring air light verified\n");
						const IntType base = (64 / SECTION_SIZE - CHUNK_SECTION_MIN) * REGION_SECTIONS_XZ;
						for (IntType slot : {2, 4})
						{
							Section* lava = region->loadedSections[base + slot];
							Section* mixed = region->loadedSections[base + slot + 1];
							if (!lava || !mixed || lava->preview.blockStyleIndices.Size() || mixed->preview.blockStyleIndices.Size() != SECTION_SIZE3)
								{ fail("lava fixture preview sections missing or wrong palette"); return; }
							const PreviewState lavaState = lava->GetPreviewState({0, 0, 0}, Region::FIRST);
							const PreviewState mixedState = mixed->GetPreviewState({0, 0, 0}, Region::FIRST);
							const PreviewState mixedStone = mixed->GetPreviewState({15, 15, 15}, Region::FIRST);
							if (!lavaState.IsBlock() || lavaState.GetLight() != 15 || mixedState.value != lavaState.value ||
								!mixedStone.IsBlock() || mixedStone.GetLight() != 0)
								{ fail("lava preview emission differs between uniform and packed palettes"); return; }
						}
						std::fprintf(stderr, "uniform and packed lava preview emission verified\n");

						select();
						World::preview->exportFilename = output;
						World::preview->exportBox = World::preview->selection;
						Region::loader->Pause(RegionLoader::PauseAction::Export);
						advance("overworld preview ready; export requested");
					}
					break;

				case 2:
					if (ready("region") && World::preview->exportFilename.isEmpty())
					{
						if (!QFileInfo(output).isFile() || QFileInfo(output).size() == 0)
							{ fail("selection not exported"); return; }
						world_import_select_world(scope, StringType(root), StringType("the_nether"), false);
						world_import_select_world(scope, StringType(root), StringType("overworld"), false);
						world_import_cancel();
						advance("export verified; superseded dimension selection and cancel requested");
					}
					break;

				case 3:
					if (closed())
					{
						begin("the_nether");
						advance("cancel completed; requested nether");
					}
					break;

				case 4:
					if (ready("DIM-1/region"))
					{
						Section* uniform = World::regions.first()->loadedSections[(64 / SECTION_SIZE - CHUNK_SECTION_MIN) * REGION_SECTIONS_XZ];
						if (!uniform || uniform->preview.blockStyleIndices.Size() || uniform->preview.states.Size() ||
							uniform->GetPreviewState({0, 0, 0}, Region::FIRST).GetLight() != 15)
							{ fail("uniform light preview did not retain the compact path"); return; }
						select();
						resourceCount = Object::GetAll(ID_obj_resource).size();
						world_import_confirm();
						advance("nether preview ready; confirm requested");
					}
					break;

				case 5:
					if (closed())
					{
						if (Object::GetAll(ID_obj_resource).size() <= resourceCount)
							{ fail("import resource not created"); return; }
						obj_resource* imported = nullptr;
						for (IntType id : Object::GetAll(ID_obj_resource))
						{
							obj_resource* resource = ObjTypeOpt(obj_resource, id);
							if (resource && resource->type.ToInt() == e_res_type_FROM_WORLD &&
								resource->world_regions_dir.QStr() == QDir(root).filePath("DIM-1/region"))
							{
								imported = resource;
								break;
							}
						}
						if (!imported)
							{ fail("nether world resource not found"); return; }
						const QString folder = StringType(global::_app->project_folder).QStr();
						const QString snapshot = QDir(folder).filePath(imported->filename.ToStr().QStr());
						const QFileInfo info(snapshot);
						static QString previousStatus;
						const QString status = QString("ready=%1 history_loaded=%2 file=%3 bytes=%4 stage=%5")
							.arg(int(imported->ready)).arg(int(imported->loaded))
							.arg(info.absoluteFilePath()).arg(info.size())
							.arg(imported->load_stage.QStr());
						if (status != previousStatus)
						{
							std::fprintf(stderr, "world lifecycle import: %s\n", qPrintable(status));
							std::fflush(stderr);
							previousStatus = status;
						}
						if (!info.absoluteFilePath().startsWith(QDir(root).absolutePath() + "/"))
							{ fail("snapshot path is outside the disposable fixture"); return; }
						if (!imported->ready || !info.isFile() || info.size() == 0)
							return;
						QByteArray snapshotData;
						if (!Gzip::Decompress(snapshot, snapshotData))
							{ fail("could not decode committed world snapshot"); return; }
						if (!snapshotData.contains("minecraft:netherrack"))
							{ fail("nether world snapshot missing selected block"); return; }
						begin("overworld");
						advance("import confirmed; reopened overworld");
					}
					break;

				case 6:
					if (Region::loader->IsActive() && World::currentRegionsDir.absolutePath() == QDir(root).filePath("region"))
					{
						std::fprintf(stderr, "world lifecycle checks passed\n");
						std::fflush(stderr);
						advance("exit with active world loader");
						qApp->exit(0);
					}
					break;
			}
		}
		catch (const QString& error)
		{
			fail(error);
		}
		catch (const std::exception& error)
		{
			fail(QString::fromUtf8(error.what()));
		}
	}
}
