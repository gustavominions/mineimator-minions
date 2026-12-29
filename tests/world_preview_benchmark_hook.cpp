#include "World/World.hpp"
#include <QCryptographicHash>
#include <QElapsedTimer>
#include <QJsonDocument>
#include <QJsonObject>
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
		try
		{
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
					const QJsonObject result{{"sample", sample}, {"chunks", expected}, {"fixture_sha256", fixtureHash},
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
