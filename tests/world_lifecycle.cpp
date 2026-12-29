#include "World/World.hpp"
#include "Asset/Object.hpp"
#include "Compress.hpp"
#include <QElapsedTimer>
#include <QFileInfo>
#include <cstdio>
#include <exception>

namespace CppProject
{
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

	void RunWorldLifecycleTest()
	{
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
		if (deadline.elapsed() > 90000)
		{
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
						const PreviewState omittedTop = stone->GetPreviewState({0, 16, 0}, Region::FIRST);
						const PreviewState omittedBottom = stone->GetPreviewState({0, -1, 0}, Region::FIRST);
						const PreviewState omittedNeighbor = region->GetPreviewState({16, 80, 0}, Region::FIRST);
						const PreviewState missingChunk = region->GetPreviewState({6 * SECTION_SIZE, 80, 0}, Region::FIRST);
						const PreviewState missingEdge = region->GetPreviewState({REGION_SIZE - 1, 80, 0}, Region::FIRST);
						const PreviewState above = region->GetPreviewState({0, CHUNK_HEIGHT_MAX, 0}, Region::FIRST);
						const PreviewState below = region->GetPreviewState({0, CHUNK_HEIGHT_MIN - 1, 0}, Region::FIRST);
						const PreviewState darkAir(false, false, false, 0), solid(true, true, false, 0), litAir(false, false, false, 15);
						if (omittedTop.value != darkAir.value || omittedBottom.value != darkAir.value ||
							omittedNeighbor.value != darkAir.value || missingChunk.value != solid.value ||
							missingEdge.value != solid.value || above.value != litAir.value || below.value != solid.value)
							{ fail("omitted section or missing chunk preview semantics changed"); return; }
						for (IntType slot = 0; slot < 6; ++slot)
						{
							const Chunk* chunk = region->chunks[slot];
							if (!chunk || chunk->error)
								{ fail("expected fixture chunk missing"); return; }
							const Section* empty = nullptr;
							IntType sections = 0;
							for (IntType i = 0; i < CHUNK_SECTIONS; ++i)
							{
								const Section* lookup = region->loadedSections[i * REGION_SECTIONS_XZ + slot];
								if (!lookup || lookup->chunk != chunk)
									{ fail("preview section lookup lost chunk ownership"); return; }
								if (i == 64 / SECTION_SIZE - CHUNK_SECTION_MIN)
								{
									if (lookup != chunk->sections[i])
										{ fail("actual section lookup changed"); return; }
									sections++;
								}
								else
								{
									if (chunk->sections[i] || lookup->preview.hasBlocks || lookup->preview.states.Size() ||
										lookup->preview.singleState.value != darkAir.value || (empty && lookup != empty))
										{ fail("omitted sections not shared within chunk"); return; }
									empty = lookup;
								}
							}
							if (sections != 1 || !empty)
								{ fail("fixture expected one material and one shared empty section"); return; }
						}
						std::fprintf(stderr, "omitted section lookup shares one owned dark air section per chunk\n");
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
