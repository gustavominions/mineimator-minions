#include "World.hpp"
#include "Schematic.hpp"
#include "RegionFile.hpp"
#include "RegionMesh.hpp"

#include "Compress.hpp"
#include "NBT.hpp"
#include "Render/Mesh.hpp"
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

	static IntType PreviewAppendCapacity(IntType old,IntType required,IntType align,bool grow,bool final)
	{
		const IntType maximum=std::numeric_limits<int>::max();
		if(required<=0||required>maximum)throw QString("preview append buffer exceeds API size");
		if(required<=old)return old;
		if(!grow||final)return required;
		const IntType basis=old?old:required;
		const IntType extra=basis/4;
		const IntType rounded=extra-(extra%align);
		if(rounded>maximum-basis)return required;
		return std::max(required,basis+rounded);
	}

	template<typename T> static void PreviewReserveCpu(Heap<T>& heap,IntType elements,IntType& capacity,bool final,bool initial,Region::UploadMeshProfile& profile)
	{
		if(elements<=0||elements>std::numeric_limits<int>::max()/IntType(sizeof(T)))throw QString("preview CPU append buffer exceeds API size");
		const IntType required=elements*IntType(sizeof(T));
		const IntType target=PreviewAppendCapacity(capacity,required,sizeof(T),true,final);
		if(target>capacity)
		{
			profile.prefixAtRisk+=uint64_t(heap.SizeInBytes());++profile.allocationCalls;
			heap.Alloc(target/sizeof(T),false);
			capacity=target;profile.allocatedBytes+=uint64_t(target);
			if(initial&&target>required)
			{
				std::memset(reinterpret_cast<char*>(heap.data)+required,0,size_t(target-required));
				profile.zeroPaddingBytes+=uint64_t(target-required);
			}
		}
		heap.size=elements;
	}
	void Region::UpdateMesh()
	{
		if (updateBuffers)
			return;
		uploadMeshProfile={};
		uint64_t previousCpuCapacity=0;
		for(const auto& m:meshData)previousCpuCapacity+=uint64_t(m.uploadCpuVertexCapacity)+m.uploadCpuIndexCapacity;
		const bool reserved=uploadBenchmarkVariant.load(std::memory_order_relaxed)!=0;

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
			if (mData.changed)
			{
				if(reserved && (generatedAmount!=GenerateModeAmount || oldVertices || oldIndices))
				{
					const bool final=generatedAmount==GenerateModeAmount,initial=!mData.uploadVertexCapacity&&!mData.uploadIndexCapacity;
					PreviewReserveCpu(mData.mesh.vertexData,mData.numVertices,mData.uploadCpuVertexCapacity,final,initial,uploadMeshProfile);
					PreviewReserveCpu(mData.mesh.indexData,mData.numIndices,mData.uploadCpuIndexCapacity,final,initial,uploadMeshProfile);
				}
				else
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
					CopyRegionMeshPart(mData.mesh.vertexData.data, mData.mesh.indexData.data,
						chunkMesh.vertices.Data(), chunkMesh.vertices.Size(), chunkMesh.indices.Data(),
						chunkMesh.indices.Size(), chunkMesh.vertexOffset, chunkMesh.indexOffset);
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



#if OS_WINDOWS
	static void PreviewAppendD3D(ID3D11Buffer*& buffer,UINT bind,const void* data,IntType oldSize,IntType size,IntType& capacity,
		IntType target,Region::UploadBenchmarkProfile& profile)
	{
		if(size<oldSize||oldSize<0||capacity<oldSize||((oldSize||capacity)&&!buffer))throw QString("preview append D3D invalid prefix");
		if(target>capacity)
		{
			D3D11_BUFFER_DESC desc={};
			desc.BindFlags=bind;desc.ByteWidth=UINT(target);desc.Usage=D3D11_USAGE_DEFAULT;
			ID3D11Buffer* next=nullptr;
			if(FAILED(D3DDevice->CreateBuffer(&desc,nullptr,&next))||!next)throw QString("preview append D3D allocation failed");
			if(oldSize)
			{
				const D3D11_BOX box={0,0,0,UINT(oldSize),1,1};
				D3DContext->CopySubresourceRegion(next,0,0,0,0,buffer,0,&box);
				profile.deviceCopyBytes+=uint64_t(oldSize);
			}
			if(buffer)buffer->Release();buffer=next;capacity=target;
			profile.allocatedBytes+=uint64_t(target);
		}
		if(size>oldSize)
		{
			const D3D11_BOX box={UINT(oldSize),0,0,UINT(size),1,1};
			D3DContext->UpdateSubresource(buffer,0,&box,static_cast<const char*>(data)+oldSize,0,0);
			profile.cpuBytes+=uint64_t(size-oldSize);
		}
	}
#endif

	static void PreviewAppendGL(QOpenGLBuffer*& buffer,QOpenGLBuffer::Type type,const void* data,IntType oldSize,IntType size,
		IntType& capacity,IntType target,Region::UploadBenchmarkProfile& profile)
	{
		if(size<oldSize||oldSize<0||capacity<oldSize||((oldSize||capacity)&&!buffer))throw QString("preview append GL invalid prefix");
		if(target>capacity)
		{
			auto* next=new QOpenGLBuffer(type);
			if(!next->create()||!next->bind()){delete next;throw QString("preview append GL allocation failed");}
			next->allocate(int(target));next->release();
			if(oldSize)
			{
				GLint readBinding=0,writeBinding=0;
				GFX->glGetIntegerv(GL_COPY_READ_BUFFER_BINDING,&readBinding);
				GFX->glGetIntegerv(GL_COPY_WRITE_BUFFER_BINDING,&writeBinding);
				GFX->glBindBuffer(GL_COPY_READ_BUFFER,buffer->bufferId());
				GFX->glBindBuffer(GL_COPY_WRITE_BUFFER,next->bufferId());
				GFX->glCopyBufferSubData(GL_COPY_READ_BUFFER,GL_COPY_WRITE_BUFFER,0,0,oldSize);
				GFX->glBindBuffer(GL_COPY_READ_BUFFER,GLuint(readBinding));
				GFX->glBindBuffer(GL_COPY_WRITE_BUFFER,GLuint(writeBinding));
				profile.deviceCopyBytes+=uint64_t(oldSize);
			}
			if(buffer)Mesh<WorldVertex>::deletedBuffers.append(buffer);buffer=next;capacity=target;
			profile.allocatedBytes+=uint64_t(target);
		}
		if(size>oldSize)
		{
			if(!buffer->bind())throw QString("preview append GL suffix bind failed");
			buffer->write(int(oldSize),static_cast<const char*>(data)+oldSize,int(size-oldSize));
			buffer->release();profile.cpuBytes+=uint64_t(size-oldSize);
		}
	}

	static void PreviewAppendBuffers(Region::MeshData& m,bool grow,bool final,Region::UploadBenchmarkProfile& profile)
	{
		auto& mesh=m.mesh;
		const IntType oldVertex=mesh.numVertices*IntType(sizeof(WorldVertex)),oldIndex=mesh.numIndices*IntType(sizeof(uint32_t));
		const IntType vertexBytes=mesh.vertexData.SizeInBytes(),indexBytes=mesh.indexData.SizeInBytes();
		if(vertexBytes<=0||indexBytes<=0||vertexBytes<oldVertex||indexBytes<oldIndex)throw QString("preview append invalid byte inventory");
		const bool initial=!mesh.HasBuffers();
		const IntType vertexTarget=initial?(final?vertexBytes:m.uploadCpuVertexCapacity):PreviewAppendCapacity(m.uploadVertexCapacity,vertexBytes,sizeof(WorldVertex),grow,final);
		const IntType indexTarget=initial?(final?indexBytes:m.uploadCpuIndexCapacity):PreviewAppendCapacity(m.uploadIndexCapacity,indexBytes,sizeof(uint32_t),grow,final);
		if(initial&&(oldVertex||oldIndex||m.uploadVertexCapacity||m.uploadIndexCapacity))
			throw QString("preview append missing old buffers");
		if(initial)
		{
			if(vertexTarget<vertexBytes||indexTarget<indexBytes||vertexTarget>m.uploadCpuVertexCapacity||indexTarget>m.uploadCpuIndexCapacity)
				throw QString("preview append initial CPU/GPU capacity differs");
			mesh.numVertices=m.numVertices;mesh.numIndices=m.numIndices;
			const IntType vertexLogical=mesh.vertexData.size,indexLogical=mesh.indexData.size;
			mesh.vertexData.size=vertexTarget/sizeof(WorldVertex);
			mesh.indexData.size=indexTarget/sizeof(uint32_t);
			try { mesh.CreateBuffers(false); }
			catch(...) {mesh.vertexData.size=vertexLogical;mesh.indexData.size=indexLogical;throw;}
			mesh.vertexData.size=vertexLogical;mesh.indexData.size=indexLogical;
			m.uploadVertexCapacity=vertexTarget;m.uploadIndexCapacity=indexTarget;
			profile.cpuBytes+=uint64_t(vertexTarget)+indexTarget;
			profile.allocatedBytes+=uint64_t(vertexTarget)+indexTarget;
			profile.paddingBytes+=uint64_t(vertexTarget-vertexBytes)+(indexTarget-indexBytes);
		}
		else
		{
#if OS_WINDOWS
			if(IS_D3D11)
			{
				PreviewAppendD3D(mesh.d3dVertexBuffer,D3D11_BIND_VERTEX_BUFFER,mesh.vertexData.Data(),oldVertex,vertexBytes,m.uploadVertexCapacity,vertexTarget,profile);
				PreviewAppendD3D(mesh.d3dIndexBuffer,D3D11_BIND_INDEX_BUFFER,mesh.indexData.Data(),oldIndex,indexBytes,m.uploadIndexCapacity,indexTarget,profile);
			}
			else
#endif
			if(IS_OPENGL)
			{
				PreviewAppendGL(mesh.glVertexBuffer,QOpenGLBuffer::VertexBuffer,mesh.vertexData.Data(),oldVertex,vertexBytes,m.uploadVertexCapacity,vertexTarget,profile);
				PreviewAppendGL(mesh.glIndexBuffer,QOpenGLBuffer::IndexBuffer,mesh.indexData.Data(),oldIndex,indexBytes,m.uploadIndexCapacity,indexTarget,profile);
			}
			else throw QString("preview append renderer missing");
			mesh.numVertices=m.numVertices;mesh.numIndices=m.numIndices;
		}
		if(final){mesh.vertexData.FreeData();mesh.indexData.FreeData();m.uploadCpuVertexCapacity=m.uploadCpuIndexCapacity=0;}
	}

	void Region::UpdateBuffers()
	{
		uploadBenchmark={};
		uint64_t previousCapacity=0;
		for(const auto& m:meshData)previousCapacity+=uint64_t(m.uploadVertexCapacity)+m.uploadIndexCapacity;
		const int variant=uploadBenchmarkVariant.load(std::memory_order_relaxed);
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
			if(variant && (generatedAmount!=GenerateModeAmount || mData.mesh.HasBuffers()))
				PreviewAppendBuffers(mData,true,generatedAmount==GenerateModeAmount,uploadBenchmark);
			else
			{
				if (mData.mesh.HasBuffers())
					mData.mesh.FreeBuffers(false);
				mData.mesh.numVertices = mData.numVertices;
				mData.mesh.numIndices = mData.numIndices;
				mData.uploadVertexCapacity=mData.mesh.vertexData.SizeInBytes();
				mData.uploadIndexCapacity=mData.mesh.indexData.SizeInBytes();
				uploadBenchmark.cpuBytes+=uint64_t(mData.uploadVertexCapacity)+mData.uploadIndexCapacity;
				uploadBenchmark.allocatedBytes+=uint64_t(mData.uploadVertexCapacity)+mData.uploadIndexCapacity;
				mData.mesh.CreateBuffers(generatedAmount == GenerateModeAmount);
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
