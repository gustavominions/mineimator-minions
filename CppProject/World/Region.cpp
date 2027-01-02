#include "World.hpp"
#include <QElapsedTimer>
#include "Schematic.hpp"
#include "RegionFile.hpp"
#include "RegionMesh.hpp"

#include "Compress.hpp"
#include "NBT.hpp"
#include "Render/Mesh.hpp"

namespace CppProject
{
	RegionLoader* Region::loader;

	Region::Region(QString filename, const QString& dimension) : filename(filename), dimName(dimension)
	{
		// Retrieve position of region from filename
		QRegularExpressionMatch match = QRegularExpression("^r\\.(-?\\d+)\\.(-?\\d+)\\.(mca|mcr)$").match(QFileInfo(filename).fileName());
		x = (IntType)match.captured(1).toInt();
		z = (IntType)match.captured(2).toInt();
		name = "Region(" + NumStr(x) + ", " + NumStr(z) + ")";
		anvilFormat = filename.endsWith(".mca");

		// Position in blocks
		pos = { x * REGION_SIZE, 0, z * REGION_SIZE };

		memset(generated, 0, sizeof(generated));
		memset(chunks, 0, sizeof(chunks));
		memset(adjacent, 0, sizeof(adjacent));
	}

	Region::~Region()
	{
		Unload();
	}

	void Region::Unload()
	{
		if (loadStatus != LOADED)
			return;

		for (MeshData& mData : meshData)
		{
			mData.numVertices = mData.mesh.numVertices = 0;
			mData.numIndices = mData.mesh.numIndices = 0;
			mData.mesh.FreeBuffers();
			mData.loaded = false;
		}

		for (Chunk* chunk : chunks)
			if (chunk)
				delete chunk;
		memset(chunks, 0, sizeof(chunks));

		if (Region* right = adjacent[RIGHT])
			right->adjacent[LEFT] = nullptr;

		if (Region* left = adjacent[LEFT])
			left->adjacent[RIGHT] = nullptr;

		if (Region* front = adjacent[FRONT])
			front->adjacent[BACK] = nullptr;

		if (Region* back = adjacent[BACK])
			back->adjacent[FRONT] = nullptr;

		loadStatus = UNLOADED;
		meshStatus = NOMESH;

		generatedAmount = 0;
		unload = false;
	}

	void Region::Load(const WorldBox& box, SchematicExport* schematic)
	{
		// Check region box with given selection
		WorldBox regionBox(pos + WorldVec(0, CHUNK_HEIGHT_MIN, 0), pos + WorldVec(REGION_SIZE, CHUNK_HEIGHT_MAX, REGION_SIZE));
		if (schematic && schematic->exportOnly)
		{
			regionBox.start.y = box.start.y;
			regionBox.end.y = box.end.y;
		}

		if (box.active && !box.Intersects(regionBox))
			return;

		Unload();

		memset(chunkStatus, 0, sizeof(chunkStatus));
		memset(loadedSections, 0, sizeof(loadedSections));
		memset(adjacent, 0, sizeof(adjacent));
		memset(generated, 0, sizeof(generated));

		loadProgress = loadProgressTarget = 0.0;

		QFile file(filename);
		if (!file.open(QFile::ReadOnly) || !file.size())
		{
			WARNING("Could not open " + filename);
			loadStatus = LOAD_ERROR;
			return;
		}

		const qint64 fileSize = file.size();
		if (fileSize < 8192 || uint64_t(fileSize) > std::numeric_limits<size_t>::max())
		{
			loadStatus = LOAD_ERROR;
			return;
		}

		QVector<int> selectedSlots;
		for (int i = 0; i < REGION_CHUNKS; ++i)
		{
			if (schematic)
			{
				WorldVec chunkPos = pos + WorldVec((i & 31) * SECTION_SIZE, box.start.y, (i >> 5) * SECTION_SIZE);
				if (!box.Intersects({ chunkPos, chunkPos + WorldVec(SECTION_SIZE, box.end.y - box.start.y, SECTION_SIZE) }))
					continue;
			}
			selectedSlots.append(i);
		}

		const bool sparse = schematic && selectedSlots.size() <= 128 && fileSize >= 1024 * 1024;
		QByteArray data = sparse ? file.read(8192) : file.readAll();
		if (data.size() != (sparse ? 8192 : fileSize) || file.size() != fileSize)
		{
			loadStatus = LOAD_ERROR;
			return;
		}

		QVector<QByteArray> payloads;
		if (sparse)
			payloads.resize(REGION_CHUNKS);

		auto readAt = [&](size_t offset, char* dst, size_t length) {
			return file.seek(qint64(offset)) && file.read(dst, qint64(length)) == qint64(length);
		};

		QVector<RegionRecord> records;
		int loadErrors = 0;
		for (int i : selectedSlots)
		{
			RegionRecord record;
			RegionRecord::Status status = sparse
				? ReadSparseRegionRecord(data.constData(), size_t(fileSize), i, record, payloads[i], readAt)
				: ReadRegionRecord(data.constData(), size_t(fileSize), i, record);
			switch (status)
			{
				case RegionRecord::VALID: records.append(record); break;
				case RegionRecord::INVALID: loadErrors++; break;
				case RegionRecord::EMPTY: break;
			}
		}
		if (file.size() != fileSize)
		{
			loadStatus = LOAD_ERROR;
			return;
		}

		numChunks = records.size();
		QVector<QByteArray> exportChunks;
		if (schematic)
			exportChunks.resize(numChunks);

		// Load chunks
		IntType numTimelines = 0;
		Timer tmr;
		thread_task_begin();

		#pragma OPENMP_FOR(1) reduction(+:numTimelines,loadErrors)
		for (IntType i = 0; i < numChunks; i++)
		{
			const RegionRecord& record = records.at(i);
			QByteArray chunkData;
			if (!ReadRegionChunk(record, chunkData, filename, x, z))
			{
				WARNING("Error decompressing chunk");
				chunkStatus[record.slot] = ChunkStatus::CHUNK_MESH_COPIED;
				loadErrors++;
				continue;
			}

			if (schematic && schematic->exportOnly)
			{
				exportChunks[i] = std::move(chunkData);
				continue;
			}

			Chunk* chunk = new Chunk(this, chunkData, box, record.slot);
			chunks[record.slot] = chunk;
			chunkStatus[record.slot] = ChunkStatus::CHUNK_LOADED;

			numTimelines += chunk->numTimelines;

			// Reuse decompressed source bytes for the schematic after OpenMP
			if (schematic)
			{
				if (chunk->error)
					loadErrors++;
				else
					exportChunks[i] = std::move(chunkData);
			}
		}

		thread_task_end();

		if (schematic)
		{
			if (loadErrors)
				schematic->error = "Could not read all selected chunks in " + filename;

			// NBT hash keys must not survive the OpenMP string remapping
			BoolType exportedChunks[REGION_CHUNKS] = {};
			if (schematic->error.isEmpty())
			{
				try
				{
					for (IntType i = 0; i < exportChunks.size(); i++)
					{
						QByteArray& chunkData = exportChunks[i];
						if (chunkData.isEmpty())
							continue;

						Chunk chunk(this, chunkData, box, records.at(i).slot, schematic);
						if (chunk.error)
							throw QString("Could not read chunk for schematic");

						if (schematic->exportOnly)
						{
							if (chunkStatus[chunk.regionIndex] == ChunkStatus::CHUNK_LOADED)
								throw QString("Duplicate chunk in " + filename);

							chunkStatus[chunk.regionIndex] = ChunkStatus::CHUNK_LOADED;
						}

						schematic->AddChunk(chunk);
						if (!schematic->skipIncompatible || schematic->legacy == (chunk.format < Chunk::JAVA_1_13))
							exportedChunks[chunk.regionIndex] = true;
						chunkData.clear();
					}
				}
				catch (const QString& error)
				{
					schematic->error = error;
				}
			}

			// Read entity region file
			if (schematic->error.isEmpty())
			{
				QFileInfo regionFile(filename);
				QString entitiesFile = QDir(regionFile.absolutePath()).filePath("../entities/" + regionFile.fileName());
				schematic->AddEntityRegion(entitiesFile, pos, exportedChunks);
			}

			// Export-only loads do not need builder or preview data
			if (schematic->exportOnly)
			{
				loadStatus = LOADED;

				if (!schematic->error.isEmpty())
					throw schematic->error;

				return;
			}
		}

		// Create block entity maps on main thread
		for (Chunk* chunk : chunks)
		{
			if (!chunk)
				continue;

			// Legacy (pre-flattening) region
			if (!chunk->error && chunk->format < Chunk::JAVA_1_13)
				legacy = true;

			for (BlockEntity& entity : chunk->blockEntities)
			{
				entity.map = entity.nbt->ToMap();
				delete entity.nbt;
			}
		}

		loadStatus = LOADED;

		this->numTimelines = numTimelines;

		tmr.Print(name + " read " + NumStr(records.size()) + " chunks");

		// Create meshes for preview
		if (!box.active)
		{
			GeneratePreview(FIRST);

			// Update neighbors
			if (Region* right = Find(x + 1, z, LOADED))
			{
				right->AddAdjacent(LEFT, this);
				this->AddAdjacent(RIGHT, right);
			}

			if (Region* left = Find(x - 1, z, LOADED))
			{
				left->AddAdjacent(RIGHT, this);
				this->AddAdjacent(LEFT, left);
			}

			if (Region* front = Find(x, z + 1, LOADED))
			{
				front->AddAdjacent(BACK, this);
				this->AddAdjacent(FRONT, front);
			}

			if (Region* back = Find(x, z - 1, LOADED))
			{
				back->AddAdjacent(FRONT, this);
				this->AddAdjacent(BACK, back);
			}
		}
	}

	RealType Region::GetLoadProgress()
	{
		// Get animated progress value from sum of all chunk statuses
		if (numChunks && loadProgressTarget < 1.0)
		{
			IntType total = numChunks * ChunkStatus::CHUNK_MESH_COPIED;
			IntType progress = 0;
			for (const ChunkStatus& status : chunkStatus)
				progress += status;

			loadProgressTarget = (RealType)progress / total;
		}

		loadProgress += (loadProgressTarget - loadProgress) / 2.0;

		return loadProgress;
	}

	void Region::GeneratePreview(GenerateMode mode)
	{
		if (generated[mode])
			return;

		// Generate chunk triangles
		thread_task_begin();

		#pragma OPENMP_FOR(1)
		for (IntType i = 0; i < REGION_CHUNKS; i++)
		{
			if (chunks[i] && !chunks[i]->error)
			{
				chunks[i]->GeneratePreview(mode);
				chunkStatus[i] = ChunkStatus::CHUNK_MESH_READY;
			}
		}
		thread_task_end();

		meshStatus = UPDATE_MESH;

		generated[mode] = true;
		generatedAmount++;
	}

	void Region::UpdateMesh()
	{
		if (updateBuffers)
			return;
		previewAggregateProfile={};
		const bool profile=Chunk::PreviewTriangleProfiling();
		QElapsedTimer timer;

		for (uint8_t m = 0; m < MeshTypeAmount; m++)
		{
			MeshData& mData = meshData[m];
			mData.loaded = true;
			const IntType oldVertices = mData.numVertices;
			const IntType oldIndices = mData.numIndices;

			if(profile)timer.start();
			// Get new region mesh size and apply offsets to chunk meshes
			for (Chunk* chunk : chunks)
			{
				if (!chunk)
					continue;

				Chunk::Mesh& chunkMesh = chunk->meshes[m];
				chunkMesh.vertexOffset = mData.numVertices;
				chunkMesh.indexOffset = mData.numIndices;
				if (!chunkMesh.indices.Size())
					continue;

				mData.numVertices += chunkMesh.vertices.Size();
				mData.numIndices += chunkMesh.indices.Size();
				mData.changed = true;
			}

			if(profile)previewAggregateProfile.inventoryNs+=uint64_t(timer.nsecsElapsed());
			// Allocate new size
			if (mData.changed)
			{
				if(profile)
				{
					auto alloc=[&](auto& heap,IntType n) {
						const auto old=reinterpret_cast<uintptr_t>(heap.data);const uint64_t capacity=heap.SizeInBytes();
						timer.start();heap.Alloc(n,false);previewAggregateProfile.allocNs+=uint64_t(timer.nsecsElapsed());
						++previewAggregateProfile.allocCalls;previewAggregateProfile.requested+=uint64_t(heap.SizeInBytes());
						previewAggregateProfile.oldCapacity+=capacity;
						if(old&&old!=reinterpret_cast<uintptr_t>(heap.data)){++previewAggregateProfile.allocMoves;previewAggregateProfile.movedUsed+=capacity;}
					};
					alloc(mData.mesh.vertexData,mData.numVertices);alloc(mData.mesh.indexData,mData.numIndices);
				}
				else
				{
					mData.mesh.vertexData.Alloc(mData.numVertices, false);
					mData.mesh.indexData.Alloc(mData.numIndices, false);
				}
			}

			// Copy chunk data to region mesh
			const IntType copyBytes = (mData.numVertices - oldVertices) * IntType(sizeof(WorldVertex)) +
				(mData.numIndices - oldIndices) * IntType(sizeof(uint32_t));
			const int copyThreads = std::min(omp_get_max_threads(), 4);
			if(profile)
			{
				uint64_t vertexBytes=0,indexBytes=0,copyWorkerNs=0,clearWorkerNs=0;
				if(profile)timer.start();
				#pragma omp parallel for schedule(static) if(copyBytes >= 4 * 1024 * 1024 && copyThreads > 1) num_threads(copyThreads) reduction(+:vertexBytes,indexBytes,copyWorkerNs,clearWorkerNs)
				for (int16_t i = 0; i < REGION_CHUNKS; i++)
				{
					auto& worker=previewAggregateProfile.workers[m][omp_get_thread_num()];
					if(i==0)previewAggregateProfile.team[m]=omp_get_num_threads();
					if(!worker.iterations)worker.slotBegin=i;
					++worker.iterations;worker.slotEnd=i;
					Chunk* chunk = chunks[i];
					if (!chunk)
						continue;

					Chunk::Mesh& chunkMesh = chunk->meshes[m];
					if (chunkMesh.indices.Size())
					{
						QElapsedTimer local;
						const auto vb=uint64_t(chunkMesh.vertices.Size())*sizeof(WorldVertex),ib=uint64_t(chunkMesh.indices.Size())*sizeof(uint32_t);
						if(!worker.chunks){worker.firstSlot=i;worker.firstNs=uint64_t(timer.nsecsElapsed());}
						++worker.chunks;worker.lastSlot=i;worker.vertexBytes+=vb;worker.indexBytes+=ib;vertexBytes+=vb;indexBytes+=ib;local.start();
						CopyRegionMeshPart(mData.mesh.vertexData.data, mData.mesh.indexData.data,
							chunkMesh.vertices.Data(), chunkMesh.vertices.Size(), chunkMesh.indices.Data(),
							chunkMesh.indices.Size(), chunkMesh.vertexOffset, chunkMesh.indexOffset);
						const auto copied=uint64_t(local.nsecsElapsed());worker.copyNs+=copied;copyWorkerNs+=copied;local.start();
						chunkMesh.vertices.Clear();
						chunkMesh.indices.Clear();
						const auto cleared=uint64_t(local.nsecsElapsed());worker.clearNs+=cleared;clearWorkerNs+=cleared;worker.lastNs=uint64_t(timer.nsecsElapsed());
					}
				}
				if(profile){previewAggregateProfile.copyWallNs+=uint64_t(timer.nsecsElapsed());previewAggregateProfile.copyWorkerNs+=copyWorkerNs;previewAggregateProfile.clearWorkerNs+=clearWorkerNs;previewAggregateProfile.vertexBytes+=vertexBytes;previewAggregateProfile.indexBytes+=indexBytes;}
			}
			else
			{
				#pragma omp parallel for schedule(static) if(copyBytes >= 4 * 1024 * 1024 && copyThreads > 1) num_threads(copyThreads)
				for (int16_t i = 0; i < REGION_CHUNKS; i++)
				{
					Chunk* chunk = chunks[i];
					if (!chunk)
						continue;

					Chunk::Mesh& chunkMesh = chunk->meshes[m];
					if (chunkMesh.indices.Size())
					{
						CopyRegionMeshPart(mData.mesh.vertexData.data, mData.mesh.indexData.data,
							chunkMesh.vertices.Data(), chunkMesh.vertices.Size(), chunkMesh.indices.Data(),
							chunkMesh.indices.Size(), chunkMesh.vertexOffset, chunkMesh.indexOffset);
						chunkMesh.vertices.Clear();
						chunkMesh.indices.Clear();
					}
				}
			}
			for (int16_t i = 0; i < REGION_CHUNKS; i++)
				if (chunks[i])
					chunkStatus[i] = ChunkStatus::CHUNK_MESH_COPIED;
		}


		if(profile)timer.start();
		// Free unused data
		for (Chunk* chunk : chunks)
			if (chunk)
				chunk->FreePreviewData();

		if(profile)previewAggregateProfile.cleanupNs=uint64_t(timer.nsecsElapsed());
		meshStatus = UPDATE_BUFFERS;
	}

	void Region::UpdateBuffers()
	{
		updateBuffers = true;

		// Create/Update OpenGL buffers, must be done on main thread so this is split from UpdateMesh()
		for (uint8_t m = 0; m < MeshTypeAmount; m++)
		{
			MeshData& mData = meshData[m];
			if (!mData.changed)
			{
				// The final boundary pass may finish without adding geometry
				if (generatedAmount == GenerateModeAmount)
				{
					mData.mesh.vertexData.FreeData();
					mData.mesh.indexData.FreeData();
				}

				continue;
			}

			// Release old GPU buffers
			if (mData.mesh.HasBuffers())
				mData.mesh.FreeBuffers(false);

			// Free CPU data if mesh is fully generated
			mData.mesh.numVertices = mData.numVertices;
			mData.mesh.numIndices = mData.numIndices;
			
			WorldVec boundsPos = pos + WorldVec(0, CHUNK_HEIGHT_MIN, 0);
			mData.mesh.bounds = Bounds(boundsPos, boundsPos + VecType(REGION_SIZE, CHUNK_HEIGHT_SIZE, REGION_SIZE));
			
			mData.mesh.CreateBuffers(generatedAmount == GenerateModeAmount);
			
			mData.changed = false;
		}

		meshStatus = READY;
		updateBuffers = false;
	}

	void Region::AddAdjacent(Direction direction, Region* region)
	{
		adjacent[direction] = region;

		switch (direction)
		{
			case RIGHT:
			{
				GeneratePreview(RIGHT_EDGE);

				if (adjacent[BACK])
					GeneratePreview(RIGHT_BACK_CORNER);

				if (adjacent[FRONT])
					GeneratePreview(RIGHT_FRONT_CORNER);
				
				break;
			}

			case LEFT:
			{
				GeneratePreview(LEFT_EDGE);

				if (adjacent[BACK])
					GeneratePreview(LEFT_BACK_CORNER);

				if (adjacent[FRONT])
					GeneratePreview(LEFT_FRONT_CORNER);
				
				break;
			}

			case FRONT:
			{
				GeneratePreview(FRONT_EDGE);

				if (adjacent[LEFT])
					GeneratePreview(LEFT_FRONT_CORNER);

				if (adjacent[RIGHT])
					GeneratePreview(RIGHT_FRONT_CORNER);
				
				break;
			}

			case BACK:
			{
				GeneratePreview(BACK_EDGE);

				if (adjacent[LEFT])
					GeneratePreview(LEFT_BACK_CORNER);

				if (adjacent[RIGHT])
					GeneratePreview(RIGHT_BACK_CORNER);
				
				break;
			}
		}
	}

	PreviewState Region::GetPreviewState(const WorldVec& pos, GenerateMode mode)
	{
		// Outside height bounds
		if (pos.y >= CHUNK_HEIGHT_MAX)
			return { false, false, false, 15 }; // Fully lit air
		
		if (pos.y < CHUNK_HEIGHT_MIN)
			return { true, true, false, 0 }; // Solid

		if (mode != GenerateMode::FIRST)
		{
			// Wrap right/left
			if (pos.x >= REGION_SIZE)
			{
				if (adjacent[RIGHT])
					return adjacent[RIGHT]->GetPreviewState({ 0, pos.y, pos.z }, mode);
				
				WARNING("Region: IsSolid out of bounds");
			}
			
			if (pos.x < 0)
			{
				if (adjacent[LEFT])
					return adjacent[LEFT]->GetPreviewState({ REGION_SIZE - 1, pos.y, pos.z}, mode);
				
				WARNING("Region: IsSolid out of bounds");
			}

			// Wrap front/back
			if (pos.z >= REGION_SIZE)
			{
				if (adjacent[FRONT])
					return adjacent[FRONT]->GetPreviewState({ pos.x, pos.y, 0 }, mode);
				
				WARNING("Region: IsSolid out of bounds");
			}
			
			if (pos.z < 0)
			{
				if (adjacent[BACK])
					return adjacent[BACK]->GetPreviewState({ pos.x, pos.y, REGION_SIZE - 1 }, mode);
				
				WARNING("Region: IsSolid out of bounds");
			}
		}
		
		// Find section
		uint16_t sectionIndex = ((pos.y >> 4) - CHUNK_SECTION_MIN) * REGION_SECTIONS_XZ + (pos.z >> 4) * REGION_SIZE_CHUNKS + (pos.x >> 4);
		Section* section = loadedSections[sectionIndex];
		if (!section || section->chunk->error)
			return { true, true, false, 0 }; // Solid

		// Find style in section
		uint16_t blockIndex = (pos.y & SECTION_SIZEM1) * SECTION_SIZE2 + (pos.z & SECTION_SIZEM1) * SECTION_SIZE + (pos.x & SECTION_SIZEM1); // YZX order
		if (section->preview.states.Size())
			return section->preview.states.Value(blockIndex);
		else
			return section->preview.singleState;
	}

	Region* Region::Find(IntType x, IntType z, LoadStatus loadStatus)
	{
		for (Region* region : World::regions)
			if (region->x == x && region->z == z && region->loadStatus == loadStatus)
				return region;

		return nullptr;
	}
}
