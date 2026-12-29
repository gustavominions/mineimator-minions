#include "World/World.hpp"
#include <QCryptographicHash>
#include <QElapsedTimer>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonArray>
#include <QFileInfo>
#include <QFile>
#include <exception>
#include <array>
#include <chrono>
#include <cstdio>
#include <memory>
#include <omp.h>

namespace CppProject
{
	using Steady = std::chrono::steady_clock;
	static std::array<Steady::time_point, 4> marks;
	static bool measuring = false;

	void WorldBenchmarkMark(int stage)
	{
		if (measuring)
			marks.at(stage) = Steady::now();
	}

	static double elapsed(Steady::time_point start, Steady::time_point end)
	{
		return std::chrono::duration<double, std::milli>(end - start).count();
	}

	static QJsonObject meshDigest(const Region::MeshData& layer)
	{
		if (layer.numVertices != layer.mesh.vertexData.Size() || layer.numIndices != layer.mesh.indexData.Size())
			throw QString("mesh size mismatch");
		QCryptographicHash hash(QCryptographicHash::Sha256);
		QByteArray bytes;
		bytes.reserve(65536);
		auto word = [&](uint32_t value) {
			for (unsigned shift = 0; shift < 32; shift += 8)
				bytes.append(char((value >> shift) & 255));
			if (bytes.size() >= 65536)
			{
				hash.addData(bytes);
				bytes.clear();
			}
		};
		word(uint32_t(layer.numVertices));
		word(uint32_t(layer.numIndices));
		for (IntType i = 0; i < layer.numVertices; ++i)
		{
			const WorldVertex& vertex = layer.mesh.vertexData.Value(i);
			word(vertex.pos);
			word(vertex.data);
		}
		for (IntType i = 0; i < layer.numIndices; ++i)
		{
			const uint32_t index = layer.mesh.indexData.Value(i);
			if (index >= uint32_t(layer.numVertices))
				throw QString("mesh index mismatch");
			word(index);
		}
		hash.addData(bytes);
		return {{"vertices", qint64(layer.numVertices)}, {"indices", qint64(layer.numIndices)},
		        {"sha256", QString::fromLatin1(hash.result().toHex())}};
	}

	static QJsonObject previewMeshDiagnostic(const Region& region)
	{
	    QJsonArray styles, chunks;
	    const uint16_t plains = Preview::mcBiomeIdIndexMap.value(StringType("plains"), 0);
	    auto colorAt = [](uint32_t tex) {
	        if (tex >= uint32_t(BlockStyle::previewColors.size()) || tex >= PREVIEW_TEXTURE_SIZE * PREVIEW_TEXTURE_SIZE)
	            throw QString("preview atlas position outside palette");
	        const QColor pixel = BlockStyle::previewImage.pixelColor(int(tex % PREVIEW_TEXTURE_SIZE), int(tex / PREVIEW_TEXTURE_SIZE));
	        if (pixel.rgba() != BlockStyle::previewColors[int(tex)].rgba())
	            throw QString("preview atlas pixel mismatch");
	        return qint64(pixel.rgba());
	    };
	    for (const char* name : {"stone", "dirt", "grass_block", "air", "sand", "water"})
	    {
	        const auto index = Preview::filteredMcBlockIdStyleIndexMap.value(StringType(name), 0);
	        const auto* style = BlockStyle::blockStyles.Value(index);
	        const uint16_t biome = style->tint ? plains : 0;
	        styles.append(QJsonObject{{"name", QString::fromLatin1(name)}, {"index", int(index)},
	            {"flags", int(BlockStyle::blockPreviewStates.Value(index).value)},
	            {"top", int(style->topPos)}, {"side", int(style->sidePos)},
	            {"tint", int(style->tint)}, {"biome", int(biome)},
	            {"top_rgba", colorAt(style->topPos + biome)}, {"side_rgba", colorAt(style->sidePos + biome)}});
	    }
	    auto digest = [&](const Chunk::Mesh& mesh) {
	        QCryptographicHash expanded(QCryptographicHash::Sha256), positions(QCryptographicHash::Sha256), lights(QCryptographicHash::Sha256);
	        QByteArray bytes;
	        bytes.reserve(65536);
	        auto word = [&](uint32_t value) {
	            for (unsigned shift = 0; shift < 32; shift += 8)
	                bytes.append(char((value >> shift) & 255));
	            if (bytes.size() >= 65536) { expanded.addData(bytes); bytes.clear(); }
	        };
	        uint64_t highAtlas = 0;
	        for (IntType j = 0; j < mesh.vertices.Size(); j++)
	            highAtlas += (mesh.vertices.Value(j).data >> 6) >= 1024;
	        for (IntType j = 0; j < mesh.indices.Size(); j++)
	        {
	            const uint32_t index = mesh.indices.Value(j);
	            if (index >= uint32_t(mesh.vertices.Size()))
	                throw QString("preview chunk index mismatch");
	            const WorldVertex& v = mesh.vertices.Value(index);
	            word(v.pos);
	            word(uint32_t(colorAt(v.data >> 6)));
	            word(v.data & 63);
	            char posBytes[4];
	            for (unsigned shift = 0; shift < 32; shift += 8)
	                posBytes[shift / 8] = char((v.pos >> shift) & 255);
	            positions.addData(posBytes, 4);
	            const char light = char(v.data & 63);
	            lights.addData(&light, 1);
	        }
	        expanded.addData(bytes);
	        return QJsonObject{{"vertices", qint64(mesh.vertices.Size())}, {"indices", qint64(mesh.indices.Size())},
	            {"high_atlas_vertices", qint64(highAtlas)},
	            {"expanded_positions", QString::fromLatin1(positions.result().toHex())},
	            {"expanded_lights", QString::fromLatin1(lights.result().toHex())},
	            {"expanded_rgba_light", QString::fromLatin1(expanded.result().toHex())}};
	    };
	    for (Chunk* chunk : region.chunks)
	        if (chunk)
	        {
	            int sections = 0;
	            for (Section* section : chunk->sections)
	                sections += section != nullptr;
	            chunks.append(QJsonObject{{"x", qint64(chunk->x)}, {"z", qint64(chunk->z)}, {"allocated_sections", sections},
	                {"opaque", digest(chunk->meshes[Region::DEFAULT])},
	                {"transparent", digest(chunk->meshes[Region::TRANSPARENT])}});
	        }
	    return QJsonObject{{"plains", int(plains)}, {"atlas_colors", BlockStyle::previewColors.size()}, {"section_size_bytes", int(sizeof(Section))}, {"styles", styles}, {"chunks", chunks}};
	}

	void RunWorldLifecycleTest()
	{
		static bool done = false;
		static const QString path = qEnvironmentVariable("MINEIMATOR_WORLD_BENCHMARK_FIXTURE");
		static const int expected = qEnvironmentVariableIntValue("MINEIMATOR_WORLD_BENCHMARK_CHUNKS");
		static QElapsedTimer deadline;
		if (done || path.isEmpty())
			return;
		if (!deadline.isValid())
			deadline.start();
		if (deadline.elapsed() > 180000)
		{
			done = true;
			std::fprintf(stderr, "world benchmark startup timeout\n");
			qApp->exit(1);
			return;
		}
		if (!global::_app || !Region::loader || load_active() || global::_app->window_state != "" ||
		    global::mc_res == null_ || global::_app->bench_settings == null_ || !World::preview || !BlockStyle::airStyle)
			return;
		obj_resource* mcRes = ObjTypeOpt(obj_resource, global::mc_res.ToInt());
		if (!mcRes || !mcRes->ready)
			return;
		done = true;
		if (qEnvironmentVariableIntValue("MINEIMATOR_WORLD_BENCHMARK_PREWARM") == 1)
		{
			std::fprintf(stderr, "WORLD_BENCH_WARMUP %d\n", int(mcRes->pack_cache_loaded));
			qApp->exit(0);
			return;
		}
		try
		{
			if (!mcRes->pack_cache_loaded)
				throw QString("benchmark expected warmed pack cache");
			if (Region::loader->IsActive() || Region::loader->HasPause() || !World::regions.isEmpty() ||
			    global::_app->setting_world_filter_enabled || expected <= 0 || !QFileInfo(path).isFile())
				throw QString("world benchmark requires an idle unfiltered editor and fixture");
			World::ApplyFilter();
			// warm the OS file cache outside measured phases
			QFile warm(path);
			if (!warm.open(QIODevice::ReadOnly))
				throw QString("fixture read failed");
			QByteArray input = warm.readAll();
			if (input.size() != warm.size())
				throw QString("fixture read incomplete");
			const QString fixtureHash = QString::fromLatin1(QCryptographicHash::hash(input, QCryptographicHash::Sha256).toHex());
			warm.close();
			input.clear();
			const int repeats = 3;
			QJsonObject referenceOpaque, referenceTransparent;
			for (int sample = -1; sample < repeats; ++sample)
			{
				auto region = std::make_unique<Region>(path);
				marks.fill(Steady::time_point{});
				measuring = true;
				const auto totalBegin = Steady::now();
				region->Load();
				const auto loadEnd = Steady::now();
				measuring = false;
				if (region->loadStatus != Region::LOADED || region->numChunks != expected ||
				    region->meshStatus != Region::UPDATE_MESH || !region->generated[Region::FIRST] ||
				    region->generatedAmount != 1)
					throw QString("world benchmark load incomplete");
				for (Chunk* chunk : region->chunks)
					if (chunk && chunk->error)
						throw QString("world benchmark chunk error");
				for (int stage = 0; stage < int(marks.size()); ++stage)
					if (marks[stage] == Steady::time_point{} || (stage && marks[stage] < marks[stage - 1]))
						throw QString("world benchmark timing markers missing");
				if (sample == -1)
				{
				    const auto diagnostic = previewMeshDiagnostic(*region);
				    std::fprintf(stderr, "WORLD_BENCH_DETAIL %s\n", QJsonDocument(diagnostic).toJson(QJsonDocument::Compact).constData());
				    std::fflush(stderr);
				}
				const auto mergeBegin = Steady::now();
				region->UpdateMesh();
				const auto mergeEnd = Steady::now();
				if (region->meshStatus != Region::UPDATE_BUFFERS)
					throw QString("world benchmark CPU mesh incomplete");
				const auto opaque = meshDigest(region->meshData[Region::DEFAULT]);
				const auto transparent = meshDigest(region->meshData[Region::TRANSPARENT]);
				if (opaque["indices"].toDouble() <= 0 || transparent["indices"].toDouble() <= 0)
					throw QString("world benchmark fixture missing geometry layer");
				if (sample == -1)
				{
					referenceOpaque = opaque;
					referenceTransparent = transparent;
				}
				else
				{
					if (referenceOpaque != opaque || referenceTransparent != transparent)
						throw QString("world benchmark mesh digest changed");
					const QJsonObject result{{"sample", sample}, {"pack_cache_loaded", true}, {"chunks", expected}, {"fixture_sha256", fixtureHash},
						{"omp_max_threads", omp_get_max_threads()},
						{"file_and_records_ms", elapsed(marks[0], marks[1])},
						{"decode_parse_ms", elapsed(marks[1], marks[2])},
						{"first_mesh_ms", elapsed(marks[2], marks[3])},
						{"load_ms", elapsed(totalBegin, loadEnd)}, {"merge_ms", elapsed(mergeBegin, mergeEnd)},
						{"opaque", opaque}, {"transparent", transparent}};
					std::fprintf(stderr, "WORLD_BENCH %s\n", QJsonDocument(result).toJson(QJsonDocument::Compact).constData());
					std::fflush(stderr);
				}
				region.reset();
				if (Region::loader->IsActive() || Region::loader->HasPause() || !World::regions.isEmpty())
					throw QString("world benchmark state changed");
			}
			qApp->exit(0);
		}
		catch (const QString& error)
		{
			measuring = false;
			std::fprintf(stderr, "world benchmark failed: %s\n", qPrintable(error));
			qApp->exit(1);
		}
		catch (const std::exception& error)
		{
			measuring = false;
			std::fprintf(stderr, "world benchmark failed: %s\n", error.what());
			qApp->exit(1);
		}
	}
}
