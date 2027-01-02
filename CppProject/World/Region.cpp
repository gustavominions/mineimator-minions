#include "World.hpp"
#include "Schematic.hpp"
#include "RegionFile.hpp"
#include "RegionMesh.hpp"

#include "Compress.hpp"
#include "NBT.hpp"
#include "Render/Mesh.hpp"
#include <QElapsedTimer>
#include "AppHandler.hpp"
#include <atomic>
#include <limits>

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
			for(auto* part:mData.uploadSegments)delete part;
			mData.uploadSegments.clear();mData.uploadConsolidated=false;
			mData.uploadVertexCapacity=mData.uploadIndexCapacity=0;
			mData.uploadCpuVertexCapacity=mData.uploadCpuIndexCapacity=0;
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

	static std::atomic<int> uploadBenchmarkVariant{0};
	void Region::SetUploadBenchmarkVariant(int variant)
	{
		uploadBenchmarkVariant.store(variant,std::memory_order_relaxed);
	}

	void Region::UpdateMesh()
	{
		if (updateBuffers)
			return;
		uploadMeshProfile={};
		uint64_t previousCpuCapacity=0;
		for(const auto& m:meshData)previousCpuCapacity+=uint64_t(m.uploadCpuVertexCapacity)+m.uploadCpuIndexCapacity;
		const int variant=uploadBenchmarkVariant.load(std::memory_order_relaxed);
		const bool segmented=variant!=0;
		const bool final=generatedAmount==GenerateModeAmount;

		for (uint8_t m = 0; m < MeshTypeAmount; m++)
		{
			MeshData& mData = meshData[m];
			mData.loaded = true;
			const IntType oldVertices = mData.numVertices;
			const IntType oldIndices = mData.numIndices;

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

			// Allocate new size
			Mesh<WorldVertex>* target=&mData.mesh;
			IntType baseVertex=0,baseIndex=0;
			if(segmented && !final && mData.numIndices>oldIndices)
			{
				target=new Mesh<WorldVertex>();
				mData.uploadSegments.append(target);
				baseVertex=oldVertices;baseIndex=oldIndices;
				target->numVertices=mData.numVertices-oldVertices;target->numIndices=mData.numIndices-oldIndices;
				target->vertexData.Alloc(target->numVertices,false);target->indexData.Alloc(target->numIndices,false);
				uploadMeshProfile.allocationCalls+=2;
				uploadMeshProfile.allocatedBytes+=uint64_t(target->vertexData.SizeInBytes())+target->indexData.SizeInBytes();
				mData.uploadCpuVertexCapacity+=target->vertexData.SizeInBytes();mData.uploadCpuIndexCapacity+=target->indexData.SizeInBytes();
			}
			else if(segmented && final && !mData.uploadSegments.isEmpty()&&!mData.uploadConsolidated)
			{
				mData.mesh.vertexData.Alloc(variant==3?mData.numVertices-oldVertices:mData.numVertices,false);mData.mesh.indexData.Alloc(mData.numIndices,false);
				if(variant==3)baseVertex=oldVertices;
				uploadMeshProfile.allocationCalls+=2;
				uploadMeshProfile.allocatedBytes+=uint64_t(mData.mesh.vertexData.SizeInBytes())+mData.mesh.indexData.SizeInBytes();
				IntType vo=0,io=0;
				const IntType mergeBytes=(variant==3?0:oldVertices*IntType(sizeof(WorldVertex)))+oldIndices*IntType(sizeof(uint32_t));
				const int mergeThreads=std::min(omp_get_max_threads(),4);
				QElapsedTimer mergeTimer;mergeTimer.start();
				if(variant>=2 && mergeBytes>=4*1024*1024 && mergeThreads>1)
				{
					#pragma omp parallel num_threads(mergeThreads)
					{
						const IntType lane=omp_get_thread_num(),lanes=omp_get_num_threads();
						IntType vOffset=0,iOffset=0;
						for(auto* part:mData.uploadSegments)
						{
							const IntType vStart=part->numVertices*lane/lanes,vEnd=part->numVertices*(lane+1)/lanes;
							const IntType iStart=part->numIndices*lane/lanes,iEnd=part->numIndices*(lane+1)/lanes;
							if(variant!=3&&vEnd>vStart)std::memcpy(mData.mesh.vertexData.data+vOffset+vStart,part->vertexData.Data()+vStart,size_t(vEnd-vStart)*sizeof(WorldVertex));
							uint32_t* dest=mData.mesh.indexData.data+iOffset+iStart;
							const uint32_t* source=part->indexData.Data()+iStart;
							if(iEnd>iStart)
							{
								if(!vOffset)std::memcpy(dest,source,size_t(iEnd-iStart)*sizeof(uint32_t));
								else for(IntType i=0;i<iEnd-iStart;++i)dest[i]=source[i]+uint32_t(vOffset);
							}
							vOffset+=part->numVertices;iOffset+=part->numIndices;
						}
					}
					for(auto* part:mData.uploadSegments){vo+=part->numVertices;io+=part->numIndices;}
				}
				else for(auto* part:mData.uploadSegments)
				{
					if(variant!=3)CopyRegionMeshPart(mData.mesh.vertexData.data,mData.mesh.indexData.data,part->vertexData.Data(),part->numVertices,part->indexData.Data(),part->numIndices,vo,io);
					else if(!vo)std::memcpy(mData.mesh.indexData.data+io,part->indexData.Data(),size_t(part->numIndices)*sizeof(uint32_t));
					else for(IntType i=0;i<part->numIndices;++i)mData.mesh.indexData.data[io+i]=part->indexData.Data()[i]+uint32_t(vo);
					vo+=part->numVertices;io+=part->numIndices;
				}
				uploadMeshProfile.mergeNs+=uint64_t(mergeTimer.nsecsElapsed());uploadMeshProfile.mergeBytes+=uint64_t(mergeBytes);
				for(auto* part:mData.uploadSegments){if(variant!=3)part->vertexData.FreeData();part->indexData.FreeData();}
				if(vo!=oldVertices||io!=oldIndices)throw QString("preview consolidate size mismatch");
				mData.uploadCpuVertexCapacity=mData.mesh.vertexData.SizeInBytes();mData.uploadCpuIndexCapacity=mData.mesh.indexData.SizeInBytes();
				if(variant==3)for(auto* part:mData.uploadSegments)mData.uploadCpuVertexCapacity+=part->vertexData.SizeInBytes();
				mData.uploadConsolidated=true;mData.changed=true;
			}
			else if (mData.changed && (!segmented || final) && !(variant==3&&mData.uploadConsolidated))
			{
				{
					uploadMeshProfile.prefixAtRisk+=uint64_t(mData.mesh.vertexData.SizeInBytes())+mData.mesh.indexData.SizeInBytes();
					uploadMeshProfile.allocationCalls+=2;
					mData.mesh.vertexData.Alloc(mData.numVertices, false);
					mData.mesh.indexData.Alloc(mData.numIndices, false);
					mData.uploadCpuVertexCapacity=mData.mesh.vertexData.SizeInBytes();
					mData.uploadCpuIndexCapacity=mData.mesh.indexData.SizeInBytes();
					uploadMeshProfile.allocatedBytes+=uint64_t(mData.uploadCpuVertexCapacity)+mData.uploadCpuIndexCapacity;
				}
			}

			if(variant==3&&mData.uploadConsolidated&&!baseVertex&&oldVertices&&mData.numVertices!=oldVertices)throw QString("preview final mesh already consolidated");

			// Copy chunk data to region mesh
			const IntType copyBytes = (mData.numVertices - oldVertices) * IntType(sizeof(WorldVertex)) +
				(mData.numIndices - oldIndices) * IntType(sizeof(uint32_t));
			const int copyThreads = std::min(omp_get_max_threads(), 4);
			#pragma omp parallel for schedule(static) if(copyBytes >= 4 * 1024 * 1024 && copyThreads > 1) num_threads(copyThreads)
			for (int16_t i = 0; i < REGION_CHUNKS; i++)
			{
				Chunk* chunk = chunks[i];
				if (!chunk)
					continue;

				Chunk::Mesh& chunkMesh = chunk->meshes[m];
				if (chunkMesh.indices.Size())
				{
					if(variant==3&&mData.uploadConsolidated)
					{
						std::memcpy(target->vertexData.data+chunkMesh.vertexOffset-baseVertex,chunkMesh.vertices.Data(),size_t(chunkMesh.vertices.Size())*sizeof(WorldVertex));
						for(IntType j=0;j<chunkMesh.indices.Size();++j)
							target->indexData.data[chunkMesh.indexOffset+j]=chunkMesh.indices.Data()[j]+uint32_t(chunkMesh.vertexOffset);
					}
					else CopyRegionMeshPart(target->vertexData.data, target->indexData.data,
						chunkMesh.vertices.Data(), chunkMesh.vertices.Size(), chunkMesh.indices.Data(),
						chunkMesh.indices.Size(), chunkMesh.vertexOffset-baseVertex, chunkMesh.indexOffset-baseIndex);
					chunkMesh.vertices.Clear();
					chunkMesh.indices.Clear();
				}
			}
			for (int16_t i = 0; i < REGION_CHUNKS; i++)
				if (chunks[i])
					chunkStatus[i] = ChunkStatus::CHUNK_MESH_COPIED;
		}


		// Free unused data
		for (Chunk* chunk : chunks)
			if (chunk)
				chunk->FreePreviewData();

		for(const auto& m:meshData)uploadMeshProfile.retainedBytes+=uint64_t(m.uploadCpuVertexCapacity)+m.uploadCpuIndexCapacity;
		uploadMeshProfile.peakBytes=previousCpuCapacity+uploadMeshProfile.allocatedBytes;
		meshStatus = UPDATE_BUFFERS;
	}



	static void PreviewConsolidateGpu(Region::MeshData& m,Region::UploadBenchmarkProfile& profile)
	{
		auto& mesh=m.mesh;
		const IntType totalVertex=m.numVertices*IntType(sizeof(WorldVertex)),totalIndex=m.numIndices*IntType(sizeof(uint32_t));
		const IntType suffix=mesh.vertexData.SizeInBytes();
		IntType offset=0;
#if OS_WINDOWS
		if(IS_D3D11)
		{
			D3D11_BUFFER_DESC desc={};desc.BindFlags=D3D11_BIND_VERTEX_BUFFER;desc.Usage=D3D11_USAGE_DEFAULT;desc.ByteWidth=UINT(totalVertex);
			if(FAILED(D3DDevice->CreateBuffer(&desc,nullptr,&mesh.d3dVertexBuffer))||!mesh.d3dVertexBuffer)throw QString("preview final vertex allocation failed");
			for(auto* part:m.uploadSegments)
			{
				const IntType bytes=part->numVertices*IntType(sizeof(WorldVertex));
				if(part->HasBuffers())
				{
					const D3D11_BOX box={0,0,0,UINT(bytes),1,1};
					D3DContext->CopySubresourceRegion(mesh.d3dVertexBuffer,0,UINT(offset),0,0,part->d3dVertexBuffer,0,&box);profile.deviceCopyBytes+=uint64_t(bytes);
				}
				else
				{
					const D3D11_BOX box={UINT(offset),0,0,UINT(offset+bytes),1,1};
					D3DContext->UpdateSubresource(mesh.d3dVertexBuffer,0,&box,part->vertexData.Data(),0,0);profile.cpuBytes+=uint64_t(bytes);
				}
				offset+=bytes;
			}
			if(suffix){const D3D11_BOX box={UINT(offset),0,0,UINT(offset+suffix),1,1};D3DContext->UpdateSubresource(mesh.d3dVertexBuffer,0,&box,mesh.vertexData.Data(),0,0);}
			desc.BindFlags=D3D11_BIND_INDEX_BUFFER;desc.ByteWidth=UINT(totalIndex);D3D11_SUBRESOURCE_DATA initial={mesh.indexData.Data(),0,0};
			if(FAILED(D3DDevice->CreateBuffer(&desc,&initial,&mesh.d3dIndexBuffer))||!mesh.d3dIndexBuffer)throw QString("preview final index allocation failed");
		}
		else
#endif
		if(IS_OPENGL)
		{
			mesh.glVertexBuffer=new QOpenGLBuffer(QOpenGLBuffer::VertexBuffer);
			if(!mesh.glVertexBuffer->create()||!mesh.glVertexBuffer->bind())throw QString("preview final vertex allocation failed");
			mesh.glVertexBuffer->allocate(int(totalVertex));mesh.glVertexBuffer->release();
			GLint rb=0,wb=0;GFX->glGetIntegerv(GL_COPY_READ_BUFFER_BINDING,&rb);GFX->glGetIntegerv(GL_COPY_WRITE_BUFFER_BINDING,&wb);
			GFX->glBindBuffer(GL_COPY_WRITE_BUFFER,mesh.glVertexBuffer->bufferId());
			for(auto* part:m.uploadSegments)
			{
				const IntType bytes=part->numVertices*IntType(sizeof(WorldVertex));
				if(part->HasBuffers())
				{
					GFX->glBindBuffer(GL_COPY_READ_BUFFER,part->glVertexBuffer->bufferId());GFX->glCopyBufferSubData(GL_COPY_READ_BUFFER,GL_COPY_WRITE_BUFFER,0,offset,bytes);
					profile.deviceCopyBytes+=uint64_t(bytes);
				}
				else
				{
					GFX->glBufferSubData(GL_COPY_WRITE_BUFFER,offset,bytes,part->vertexData.Data());profile.cpuBytes+=uint64_t(bytes);
				}
				offset+=bytes;
			}
			if(suffix)GFX->glBufferSubData(GL_COPY_WRITE_BUFFER,offset,suffix,mesh.vertexData.Data());
			GFX->glBindBuffer(GL_COPY_READ_BUFFER,GLuint(rb));GFX->glBindBuffer(GL_COPY_WRITE_BUFFER,GLuint(wb));
			mesh.glIndexBuffer=new QOpenGLBuffer(QOpenGLBuffer::IndexBuffer);
			if(!mesh.glIndexBuffer->create()||!mesh.glIndexBuffer->bind())throw QString("preview final index allocation failed");
			mesh.glIndexBuffer->allocate(mesh.indexData.Data(),int(totalIndex));mesh.glIndexBuffer->release();
		}
		else throw QString("preview final renderer missing");
		if(offset+suffix!=totalVertex||mesh.indexData.SizeInBytes()!=totalIndex)throw QString("preview final buffer size mismatch");
		mesh.numVertices=m.numVertices;mesh.numIndices=m.numIndices;
		m.uploadVertexCapacity=totalVertex;m.uploadIndexCapacity=totalIndex;
		profile.cpuBytes+=uint64_t(suffix)+totalIndex;profile.allocatedBytes+=uint64_t(totalVertex)+totalIndex;
		mesh.vertexData.FreeData();mesh.indexData.FreeData();
	}

	void Region::UpdateBuffers()
	{
		uploadBenchmark={};
		const int variant=uploadBenchmarkVariant.load(std::memory_order_relaxed);
		uint64_t previousCapacity=0;
		for(const auto& m:meshData)previousCapacity+=uint64_t(m.uploadVertexCapacity)+m.uploadIndexCapacity;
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
					mData.uploadCpuVertexCapacity=mData.uploadCpuIndexCapacity=0;
				}

				continue;
			}

			WorldVec boundsPos = pos + WorldVec(0, CHUNK_HEIGHT_MIN, 0);
			mData.mesh.bounds = Bounds(boundsPos, boundsPos + VecType(REGION_SIZE, CHUNK_HEIGHT_SIZE, REGION_SIZE));
			if(!mData.uploadSegments.isEmpty()&&!mData.uploadConsolidated)
			{
				for(auto* part:mData.uploadSegments)if(!part->HasBuffers())
				{
					part->bounds=mData.mesh.bounds;part->CreateBuffers(false);
					const auto vb=part->vertexData.SizeInBytes(),ib=part->indexData.SizeInBytes();
					mData.uploadVertexCapacity+=vb;mData.uploadIndexCapacity+=ib;
					uploadBenchmark.cpuBytes+=uint64_t(vb)+ib;uploadBenchmark.allocatedBytes+=uint64_t(vb)+ib;
					if(variant==3){part->vertexData.FreeData();mData.uploadCpuVertexCapacity-=vb;}
				}
			}
			else
			{
				if(variant==3&&mData.uploadConsolidated)PreviewConsolidateGpu(mData,uploadBenchmark);
				else {
				if (mData.mesh.HasBuffers())
					mData.mesh.FreeBuffers(false);
				mData.mesh.numVertices = mData.numVertices;
				mData.mesh.numIndices = mData.numIndices;
				mData.uploadVertexCapacity=mData.mesh.vertexData.SizeInBytes();
				mData.uploadIndexCapacity=mData.mesh.indexData.SizeInBytes();
				uploadBenchmark.cpuBytes+=uint64_t(mData.uploadVertexCapacity)+mData.uploadIndexCapacity;
				uploadBenchmark.allocatedBytes+=uint64_t(mData.uploadVertexCapacity)+mData.uploadIndexCapacity;
				mData.mesh.CreateBuffers(generatedAmount == GenerateModeAmount);
				}
				for(auto* part:mData.uploadSegments)delete part;
				mData.uploadSegments.clear();mData.uploadConsolidated=false;
				if(generatedAmount==GenerateModeAmount)mData.uploadCpuVertexCapacity=mData.uploadCpuIndexCapacity=0;
			}
			
			mData.changed = false;
		}

		for(const auto& m:meshData)uploadBenchmark.retainedBytes+=uint64_t(m.uploadVertexCapacity)+m.uploadIndexCapacity;
		uploadBenchmark.peakBytes=previousCapacity+uploadBenchmark.allocatedBytes;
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
