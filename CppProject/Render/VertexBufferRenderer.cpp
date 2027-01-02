#include "VertexBufferRenderer.hpp"

#include "AppHandler.hpp"
#include "Asset/Shader.hpp"
#include "Asset/VertexBuffer.hpp"
#include "GraphicsApiHandler.hpp"
#include "RenderPassProfile.hpp"
#include "Generated/Scripts.hpp"
#include <cmath>
#include <QOpenGLContext>

namespace CppProject
{
	static constexpr IntType MAX_BATCH_CACHE_BYTES = 256 * 1024 * 1024;

	static void ProbeCaptureFrustum(VertexBufferRenderer::SceneProbe* probe)
	{
		probe->shader=GFX->shader;probe->mode=(IntType)global::render_mode;
		probe->pointMultiview=GFX->pointMultiview;
		if(GFX->pointMultiview)probe->pointBounds=GFX->pointBounds;
		else for(int i=0;i<6;++i)probe->frustum[i]=GFX->frustum[i];
	}
	static bool ProbeFrustumMatches(const VertexBufferRenderer::SceneProbe* probe)
	{
		if(probe->shader!=GFX->shader || probe->mode!=(IntType)global::render_mode || probe->pointMultiview!=GFX->pointMultiview)return false;
		if(GFX->pointMultiview)
		{
			const auto& a=probe->pointBounds;const auto& b=GFX->pointBounds;
			return a.minPoint.x==b.minPoint.x&&a.minPoint.y==b.minPoint.y&&a.minPoint.z==b.minPoint.z&&
				a.maxPoint.x==b.maxPoint.x&&a.maxPoint.y==b.maxPoint.y&&a.maxPoint.z==b.maxPoint.z;
		}
		for(int i=0;i<6;++i)
		{
			const auto& a=probe->frustum[i];const auto& b=GFX->frustum[i];
			if(a.x!=b.x||a.y!=b.y||a.z!=b.z||a.w!=b.w)return false;
		}
		return true;
	}

	static bool ProbeFloat(Shader* shader,const char* name,float& value)
	{
		if(!shader->useBatching || !shader->batchBufferData || shader->batchBufferObjectSize<=0 ||
			shader->batchBufferObjectIndex<0 || shader->batchBufferObjectIndex>=shader->batchBufferMaxObjects)return false;
		const auto index=shader->GetUniformIndex(StringType(name));
		if(index<0 || index>=shader->uniforms.size())return false;
		const auto& uniform=shader->uniforms[index];
		if(uniform.isStatic || uniform.isArray || uniform.type!=Shader::FLOAT ||
			uniform.bufferSize!=sizeof(float) || uniform.bufferOffset<0 ||
			uint64_t(uniform.bufferOffset)+sizeof(float)>uint64_t(shader->batchBufferObjectSize))return false;
		const auto offset=uint64_t(shader->batchBufferObjectIndex)*shader->batchBufferObjectSize+uniform.bufferOffset;
		if(offset+sizeof(float)>uint64_t(shader->batchBufferSize))return false;
		memcpy(&value,shader->batchBufferData+offset,sizeof(value));
		return std::isfinite(value);
	}

	static void ProbeClassify(const VertexBuffer* buffer,Shader* shader,bool bendActive,uint64_t* all,uint64_t* rejected)
	{
		float enable=0,terrain=0,strength=0;
		bool known=ProbeFloat(shader,"uWindEnable",enable)&&ProbeFloat(shader,"uWindTerrain",terrain)&&
			ProbeFloat(shader,"uWindStrength",strength) && enable>=0 && terrain>=0 && strength>=0;
		bool wave=false,wind=false;
		if(buffer->vertexData.Data() && buffer->vertexData.Size()==buffer->numVertices)
		{
			for(IntType i=0;i<buffer->numVertices;++i)
				wave|=(buffer->vertexData.Value(i).data2 & 3u)!=0;
		}
		else known=false;
		if(known)
			wind=strength>0 && (enable>0 || (terrain>0 && wave));
		const bool flags[]={known&&!wind&&!bendActive,known&&wind,bendActive,!known,wave};
		for(std::size_t i=0;i<5;++i)
			if(flags[i])
			{
				all[i]+=buffer->numIndices;
				if(rejected)rejected[i]+=buffer->numIndices;
			}
	}

	static bool ProbeContentMesh(const VertexBuffer* source)
	{
		return source&&source->valid&&source->completed&&source->HasBuffers()&&source->numVertices>0&&source->numIndices>0&&
			!source->bendBuffer.HasBuffer()&&!source->bendData.Size()&&
			source->vertexData.Data()&&source->vertexData.Size()==source->numVertices&&
			source->indexData.Data()&&source->indexData.Size()==source->numIndices;
	}
	static bool ProbeContentSame(const VertexBuffer* a,const VertexBuffer* b,uint64_t& calls,uint64_t& bytes)
	{
		if(!ProbeContentMesh(a)||!ProbeContentMesh(b)||a->numVertices!=b->numVertices||a->numIndices!=b->numIndices)return false;
		if(a==b)return true;
		const size_t vertices=size_t(a->numVertices)*sizeof(Vertex);
		const size_t indices=size_t(a->numIndices)*sizeof(uint32_t);
		++calls;bytes+=vertices;
		if(memcmp(a->vertexData.Data(),b->vertexData.Data(),vertices))return false;
		++calls;bytes+=indices;
		return !memcmp(a->indexData.Data(),b->indexData.Data(),indices);
	}

	VertexBufferRenderer::VertexBufferRenderer()
	{
		currentBatch = new Batch;
	}

	void VertexBufferRenderer::Add(VertexBuffer* buffer)
	{
		using Profile=RenderPassProfile;
		const auto serial=Profile::SceneSerial();
		if(serial&&serial!=geometrySerial)
		{
			geometrySerial=serial;
			if(Profile::SceneCold())
			{
				const auto start=std::chrono::steady_clock::now();
				Profile::SceneIncrement(Profile::ColdResetCalls);
				if(currentBatch->numObjects||(IS_OPENGL&&!QOpenGLContext::currentContext()))Profile::SceneIncrement(Profile::ColdResetBad);
				else
				{
					Profile::SceneAdd(Profile::ColdResetBytes,cacheBytes);
					for(auto i=activeBatches.begin();i!=activeBatches.end();)i=DeleteCachedBatch(i);
					if(IS_OPENGL)Mesh<Vertex>::CleanBuffers();
					if(!activeBatches.empty()||!batchIndex.empty()||cacheBytes||(IS_OPENGL&&!Mesh<Vertex>::deletedBuffers.empty()))Profile::SceneIncrement(Profile::ColdResetBad);
				}
				Profile::SceneAdd(Profile::ColdResetNs,std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now()-start).count());
			}
		}
		// Offset faces need their original triangulation for zero-bend UV interpolation
		if (buffer->bend.zeroBuffer && buffer->bend.zeroPose)
		{
			VertexBuffer* zeroBuffer = FindVertexBuffer(buffer->bend.zeroBuffer);
			if (zeroBuffer && zeroBuffer->valid && zeroBuffer->completed && zeroBuffer->numIndices)
				buffer = zeroBuffer;
		}

		// Empty
		if (!buffer->valid || !buffer->completed || !buffer->numIndices)
			return;
		if(Profile::SceneEnabled())
			Profile::SceneLayout(sizeof(Vertex),sizeof(uint32_t),sizeof(VertexBuffer::BendVertex));

		BoolType bendActive = (buffer->bend.enabled && (!buffer->bend.zeroPose || buffer->bend.wind.x != 0));
		auto submitBend = [&]()
		{
			Shader* shader = GFX->shader;
			if (shader->bendUniforms[0] >= 0)
			{
				if (bendActive)
				{
					shader->SubmitVec4(shader->bendUniforms[0], buffer->bend.kind, buffer->bend.sharpAxis, 0, 0);
					shader->SubmitVec3(shader->bendUniforms[1], buffer->bend.angle);
					shader->SubmitVec3(shader->bendUniforms[2], buffer->bend.pivot);
					shader->SubmitVec3(shader->bendUniforms[3], buffer->bend.minimum);
					shader->SubmitVec3(shader->bendUniforms[4], buffer->bend.maximum);
					shader->SubmitVec3(shader->bendUniforms[5], buffer->bend.direction);
					shader->SubmitVec3(shader->bendUniforms[6], buffer->bend.wind);
				}
				else
					shader->SubmitVec4(shader->bendUniforms[0], 0, buffer->bend.sharpAxis, 0, 0);
			}
		};

		if (!buffer->batching)
		{
			SubmitBatch();

			submitBend();

			// Submit vertex buffer directly
			IntType calls = buffer->Submit(GFX->shader, GFX->matrixM);
			renderCalls += calls;
			if (calls)
			{
				trianglesSubmitted += buffer->numIndices / 3;
				if(Profile::SceneEnabled())Profile::SceneDraw(Profile::DirectDraws,1,buffer->numVertices,buffer->numIndices,buffer->bendBuffer.HasBuffer());
			}
			else Profile::SceneIncrement(Profile::DirectNotSubmitted);

			return;
		}

		bool instanced = (
			GFX->shader->useBatching &&
			GFX->shader->vertexFormat == Shader::VERTEX_BUFFER &&
			buffer->numIndices >= MAX_BATCH_INDICES
		);

		// Keep batch boundaries stable even when the next large buffer is culled
		if (currentBatch->numObjects &&
			(currentBatch->isInstanced != instanced ||
			(instanced && currentBatch->objects[0] != buffer->id) ||
			(!instanced && currentBatch->mesh.numIndices + buffer->numIndices >= MAX_BATCH_INDICES)))
		{
			SubmitBatch();
		}

		Bounds worldBounds;
		worldBounds.AddBounds(buffer->bounds, GFX->matrixM);

		if (instanced && !GFX->IsVisible(worldBounds))
		{
			Profile::SceneCulled(Profile::InstanceCulledObjects,1,buffer->numVertices,buffer->numIndices);
			return;
		}

		if(!instanced&&Profile::SceneCandidate())
		{
			const auto serial=Profile::SceneSerial();
			if(!currentBatch->numObjects)
			{
				sceneProbe.serial=serial;
				ProbeCaptureFrustum(&sceneProbe);
				sceneProbe.observed=sceneProbe.rejectedObjects=sceneProbe.rejectedVertices=sceneProbe.rejectedIndices=sceneProbe.deformedObjects=sceneProbe.deformedIndices=0;
				for(int i=0;i<5;++i)sceneProbe.classes[i]=sceneProbe.rejectedClasses[i]=0;
			}
			if(sceneProbe.serial==serial&&!ProbeFrustumMatches(&sceneProbe))
				sceneProbe.serial=0;
			if(sceneProbe.serial==serial)
			{
				++sceneProbe.observed;
				const bool rejected=!GFX->IsVisible(worldBounds);
				ProbeClassify(buffer,GFX->shader,bendActive,sceneProbe.classes,rejected?sceneProbe.rejectedClasses:nullptr);
				if(rejected)
				{
					++sceneProbe.rejectedObjects;
					sceneProbe.rejectedVertices+=buffer->numVertices;
					sceneProbe.rejectedIndices+=buffer->numIndices;
					if(bendActive || global::shader_uniform_wind > IntType(0) || global::shader_uniform_wind_terrain > IntType(0))
					{
						++sceneProbe.deformedObjects;sceneProbe.deformedIndices+=buffer->numIndices;
					}
				}
			}
		}

		submitBend();

		// Append new object
		currentBatch->objects[currentBatch->numObjects] = buffer->id;
		currentBatch->isInstanced = instanced;
		if (!currentBatch->numObjects)
			currentBatch->firstMatrix = GFX->matrixM;
		currentBatch->bounds.AddBounds(worldBounds);
		currentBatch->mesh.numVertices += buffer->numVertices;
		currentBatch->mesh.numIndices += buffer->numIndices;
		currentBatch->numObjects++;

		bool submit = GFX->shader->SubmitObject();
		if (submit ||
			currentBatch->numObjects >= MAX_BATCH_OBJECTS ||
			(!instanced && currentBatch->mesh.numIndices >= MAX_BATCH_INDICES))
		{
			SubmitBatch();
		}
	}

	void VertexBufferRenderer::SubmitBatch()
	{
		if (!currentBatch->numObjects || !GFX->shader || !GFX->shader->IsLoaded())
			return;

		submitBatch = nullptr;
		using Profile=RenderPassProfile;

		// Bind the only submitted vertex buffer if batching is disabled or max triangles was exceeded
		if (currentBatch->numObjects == 1)
		{
			VertexBuffer* buffer = FindVertexBuffer(currentBatch->objects[0]);
			IntType calls = buffer->Submit(GFX->shader, currentBatch->firstMatrix);

			renderCalls += calls;

			if (calls)
			{
				trianglesSubmitted += buffer->numIndices / 3;
				if(Profile::SceneEnabled())Profile::SceneDraw(Profile::DirectDraws,1,buffer->numVertices,buffer->numIndices,buffer->bendBuffer.HasBuffer());
			}
			else Profile::SceneIncrement(Profile::DirectNotSubmitted);
		}
		else if (currentBatch->isInstanced)
		{
			// Re-use the same mesh for all visible instances
			VertexBuffer* buffer = FindVertexBuffer(currentBatch->objects[0]);
			buffer->BeginUse();
			buffer->bendBuffer.Begin(GFX->shader, buffer->glVertexBuffer);

			GFX->shader->SubmitVertices(Shader::TRIANGLE_LIST, buffer->numIndices, currentBatch->numObjects);
			buffer->bendBuffer.End(GFX->shader);
			buffer->EndUse();

			renderCalls++;
			trianglesSubmitted += buffer->numIndices / 3 * currentBatch->numObjects;
			if(Profile::SceneEnabled())Profile::SceneDraw(Profile::InstancedDraws,currentBatch->numObjects,
				uint64_t(buffer->numVertices)*currentBatch->numObjects,uint64_t(buffer->numIndices)*currentBatch->numObjects,buffer->bendBuffer.HasBuffer());
		}
		else if (GFX->IsVisible(currentBatch->bounds))
		{
			const auto count=currentBatch->numObjects;
			const auto vertices=currentBatch->mesh.numVertices;
			const auto indices=currentBatch->mesh.numIndices;
			const bool matched=Profile::SceneCandidate()&&sceneProbe.serial==Profile::SceneSerial()&&sceneProbe.observed==uint64_t(count)&&ProbeFrustumMatches(&sceneProbe);
			bool eligible=false;
			VertexBuffer* source=nullptr;
			if(Profile::SceneCandidate())
			{
				const auto start=std::chrono::steady_clock::now();
				const auto* shader=GFX->shader;
				source=FindVertexBuffer(currentBatch->objects[0]);
				eligible=matched&&ProbeContentMesh(source)&&shader->useBatching&&shader->vertexFormat==Shader::VERTEX_BUFFER&&
					shader->batchBufferData&&shader->batchBufferObjectSize>0&&shader->batchBufferMaxObjects>0&&
					count<=shader->batchBufferMaxObjects&&shader->batchBufferObjectIndex==std::min(count,shader->batchBufferMaxObjects-1)&&
					sceneProbe.classes[0]==uint64_t(indices)&&sceneProbe.classes[4]==0&&
					uint64_t(source->numVertices)*count==uint64_t(vertices)&&uint64_t(source->numIndices)*count==uint64_t(indices);
				for(IntType i=0;eligible&&i<source->numVertices;++i)eligible=(source->vertexData.Value(i).data2>>16)==0;
				for(IntType i=0;eligible&&i<source->numIndices;++i)eligible=uint64_t(source->indexData.Value(i))<uint64_t(source->numVertices);
				uint64_t calls=0,bytes=0;
				for(IntType i=1;eligible&&i<count;++i)eligible=ProbeContentSame(source,FindVertexBuffer(currentBatch->objects[i]),calls,bytes);
				Profile::SceneAdd(Profile::ContentCompareCalls,calls);
				Profile::SceneAdd(Profile::ContentCompareRequestedBytes,bytes);
				Profile::SceneAdd(Profile::ContentProbeNs,std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now()-start).count());
			}
			if(eligible)
			{
				source->BeginUse();
				source->bendBuffer.Begin(GFX->shader,source->glVertexBuffer);
				GFX->shader->SubmitVertices(Shader::TRIANGLE_LIST,source->numIndices,count);
				source->bendBuffer.End(GFX->shader);
				source->EndUse();
				Profile::SceneIncrement(Profile::NativeContentDraws);
				Profile::SceneAdd(Profile::NativeContentObjects,count);
				Profile::SceneAdd(Profile::NativeContentVertices,source->numVertices);
				Profile::SceneAdd(Profile::NativeContentIndices,source->numIndices);
				Profile::SceneAdd(Profile::ContentEligibleDuplicateVertices,uint64_t(vertices)-source->numVertices);
				Profile::SceneAdd(Profile::ContentEligibleDuplicateIndices,uint64_t(indices)-source->numIndices);
				Profile::SceneDraw(Profile::MergedDraws,count,vertices,indices,false);
				Profile::SceneClassified(sceneProbe.classes,sceneProbe.rejectedClasses);
				Profile::SceneRejected(sceneProbe.rejectedObjects,sceneProbe.rejectedVertices,sceneProbe.rejectedIndices,false,sceneProbe.deformedObjects,sceneProbe.deformedIndices);
				renderCalls++;
				trianglesSubmitted+=indices/3;
			}
			else
			{
			uint64_t key = currentBatch->Hash();
			auto matches = batchIndex.equal_range(key);
			for (auto match = matches.first; match != matches.second; ++match)
			{
				Batch* frameBatch = match->second;
				if (*currentBatch == *frameBatch)
				{
					submitBatch = frameBatch;
					activeBatches.splice(activeBatches.end(), activeBatches, frameBatch->cachePosition);
					break;
				}
			}

			const bool profileMerged=Profile::SceneEnabled();
			const bool created=submitBatch==nullptr;
			const auto createStart=profileMerged&&created?std::chrono::steady_clock::now():std::chrono::steady_clock::time_point{};
			// Use the current batch
			if (!submitBatch)
			{
				submitBatch = currentBatch;
				submitBatch->CreateBuffers();

				submitBatch->cacheKey = key;
				submitBatch->cachePosition = activeBatches.insert(activeBatches.end(), submitBatch);
				batchIndex.emplace(key, submitBatch);
				cacheBytes += submitBatch->GetSizeBytes();
			}

			if(profileMerged&&created)
			{
				Profile::SceneIncrement(Profile::MergedCreated);
				Profile::SceneAdd(Profile::MergedCreateNs,std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now()-createStart).count());
			}

			submitBatch->mesh.BeginUse();
			submitBatch->bendBuffer.Begin(GFX->shader, submitBatch->mesh.glVertexBuffer);
			GFX->shader->SubmitVertices(Shader::TRIANGLE_LIST, submitBatch->mesh.numIndices);
			submitBatch->bendBuffer.End(GFX->shader);
			submitBatch->mesh.EndUse();

			renderCalls++;
			trianglesSubmitted += submitBatch->mesh.numIndices / 3;
			if(Profile::SceneEnabled())Profile::SceneDraw(Profile::MergedDraws,currentBatch->numObjects,submitBatch->mesh.numVertices,submitBatch->mesh.numIndices,submitBatch->bendBuffer.HasBuffer());
			if(Profile::SceneCandidate())
			{
				if(sceneProbe.serial==Profile::SceneSerial() && sceneProbe.observed==uint64_t(currentBatch->numObjects) && ProbeFrustumMatches(&sceneProbe))
				{
					Profile::SceneClassified(sceneProbe.classes,sceneProbe.rejectedClasses);
					Profile::SceneRejected(sceneProbe.rejectedObjects,sceneProbe.rejectedVertices,
						sceneProbe.rejectedIndices,submitBatch->bendBuffer.HasBuffer(),sceneProbe.deformedObjects,sceneProbe.deformedIndices);
				}
				else Profile::SceneIncrement(Profile::UnmatchedMerged);
			}
			}
		}
		else
		{
			Profile::SceneCulled(Profile::UnionCulledObjects,currentBatch->numObjects,currentBatch->mesh.numVertices,currentBatch->mesh.numIndices);
			GFX->shader->ResetObjects();
		}

		// Mark as active
		if (submitBatch)
			submitBatch->isInCurrentFrame = true;

		// Reset current batch
		if (submitBatch == currentBatch)
			currentBatch = new Batch;
		else
			currentBatch->Reset();
		sceneProbe.serial=sceneProbe.observed=sceneProbe.rejectedObjects=sceneProbe.rejectedVertices=sceneProbe.rejectedIndices=sceneProbe.deformedObjects=sceneProbe.deformedIndices=0;
	}

	void VertexBufferRenderer::EndFrame()
	{
		SubmitBatch();

		// Retain batches across idle viewport frames and evict the oldest unused entries first
		for (auto b = activeBatches.begin(); b != activeBatches.end();)
		{
			Batch* batch = *b;
			if (!batch->isInCurrentFrame && cacheBytes > MAX_BATCH_CACHE_BYTES)
				b = DeleteCachedBatch(b);
			else
			{
				batch->isInCurrentFrame = false;
				++b;
			}
		}

		if (batchesCreated)
			batchesCreated = 0;

		if (batchesCopied)
			batchesCopied = 0;
	}

	void VertexBufferRenderer::Invalidate(IntType buffer)
	{
		// Submit queued geometry while the source buffer is still valid
		if (std::find(currentBatch->objects, currentBatch->objects + currentBatch->numObjects, buffer) !=
			currentBatch->objects + currentBatch->numObjects)
			SubmitBatch();

		for (auto b = activeBatches.begin(); b != activeBatches.end();)
		{
			Batch* batch = *b;
			if (std::find(batch->objects, batch->objects + batch->numObjects, buffer) == batch->objects + batch->numObjects)
				++b;
			else
				b = DeleteCachedBatch(b);
		}
	}

	VertexBufferRenderer::BatchList::iterator VertexBufferRenderer::DeleteCachedBatch(BatchList::iterator position)
	{
		Batch* batch = *position;
		auto matches = batchIndex.equal_range(batch->cacheKey);
		for (auto match = matches.first; match != matches.second; ++match)
		{
			if (match->second == batch)
			{
				batchIndex.erase(match);
				break;
			}
		}

		cacheBytes -= batch->GetSizeBytes();
		if (submitBatch == batch)
			submitBatch = nullptr;

		delete batch;
		return activeBatches.erase(position);
	}

	VertexBufferRenderer::Batch::~Batch()
	{
		mesh.FreeBuffers();
		bendBuffer.Free();
	}

	bool VertexBufferRenderer::Batch::operator==(const Batch& other) const
	{
		if (numObjects != other.numObjects ||
			mesh.numVertices != other.mesh.numVertices ||
			mesh.numIndices != other.mesh.numIndices)
			return false;

		for (IntType i = 0; i < numObjects; i++)
			if (objects[i] != other.objects[i])
				return false;

		return true;
	}

	uint64_t VertexBufferRenderer::Batch::Hash() const
	{
		uint64_t key = 14695981039346656037ull;
		for (IntType i = 0; i < numObjects; i++)
			key = (key ^ uint64_t(objects[i])) * 1099511628211ull;

		key = (key ^ uint64_t(mesh.numVertices)) * 1099511628211ull;
		return (key ^ uint64_t(mesh.numIndices)) * 1099511628211ull;
	}

	void VertexBufferRenderer::Batch::Reset()
	{
		numObjects = 0;
		isInstanced = false;
		bounds.Reset();

		mesh.numVertices = mesh.numIndices = 0;
		mesh.FreeBuffers();
		bendBuffer.Free();
	}

	void VertexBufferRenderer::Batch::CreateBuffers()
	{
		mesh.vertexData.Alloc(mesh.numVertices);
		mesh.indexData.Alloc(mesh.numIndices);

		BoolType hasBends = false;
		for (IntType i = 0; i < numObjects; i++)
			hasBends |= (FindVertexBuffer(objects[i])->bendData.Size() > 0);

		Heap<VertexBuffer::BendVertex> batchBendData;
		if (hasBends)
			batchBendData.Alloc(mesh.numVertices);

		IntType vertexOffset = 0, indexOffset = 0;
		for (IntType objIndex = 0; objIndex < numObjects; objIndex++)
		{
			VertexBuffer* objMesh = FindVertexBuffer(objects[objIndex]);
			if (!objMesh->vertexData.Size())
				continue;

			// Copy vertices and assign object index
			memcpy(&mesh.vertexData[vertexOffset], objMesh->vertexData.Data(), objMesh->numVertices * sizeof(Vertex));
			for (IntType v = 0; v < objMesh->numVertices; v++)
				mesh.vertexData[vertexOffset + v].SetObjectIndex(objIndex);

			if (hasBends && objMesh->bendData.Size())
				memcpy(&batchBendData[vertexOffset], objMesh->bendData.Data(), objMesh->numVertices * sizeof(VertexBuffer::BendVertex));

			// Copy indices and apply vertex offset
			for (IntType i = 0; i < objMesh->numIndices; i++)
				mesh.indexData[indexOffset + i] = objMesh->indexData.Value(i) + vertexOffset;

			vertexOffset += objMesh->numVertices;
			indexOffset += objMesh->numIndices;
		}

		mesh.CreateBuffers();
		if (hasBends)
			bendBuffer.Create(batchBendData);

		VB->batchesCreated++;
	}

	IntType VertexBufferRenderer::Batch::GetSizeBytes() const
	{
		return sizeof(Batch) +
			mesh.numVertices * (sizeof(Vertex) + (bendBuffer.HasBuffer() ? sizeof(VertexBuffer::BendVertex) : 0)) +
			mesh.numIndices * sizeof(uint32_t);
	}
}
