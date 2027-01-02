#include "VertexBufferRenderer.hpp"

#include "AppHandler.hpp"
#include "Asset/Shader.hpp"
#include "Asset/VertexBuffer.hpp"
#include "GraphicsApiHandler.hpp"
#include "RenderPassProfile.hpp"
#include "Generated/Scripts.hpp"
#include "ShadowClipIntervalProbe.hpp"
#include <cmath>

namespace CppProject
{
	static constexpr IntType MAX_BATCH_CACHE_BYTES = 256 * 1024 * 1024;

	static void ProbeCaptureFrustum(VertexBufferRenderer::SceneProbe* probe)
	{
		probe->shader=GFX->shader;probe->mode=(IntType)global::render_mode;
		probe->pointMultiview=GFX->pointMultiview;
		probe->clipMode=GFX->shader==FindShader(ID_shader_depth_point) && global::render_mode==e_render_mode_HIGH_LIGHT_POINT_DEPTH &&
			(GFX->pointMultiview || IS_OPENGL);
		if(probe->clipMode)
		{
			if(GFX->pointMultiview)memcpy(probe->clipPoint,GFX->pointParameters,sizeof(probe->clipPoint));
			else if(GFX->shader->matrixState[Shader::V].active && GFX->shader->matrixState[Shader::P].active &&
				GFX->shader->matrixState[Shader::V].uniform.isStatic && GFX->shader->matrixState[Shader::P].uniform.isStatic)
			{
				GFX->shader->matrixState[Shader::V].current.Copy(probe->clipView);
				GFX->shader->matrixState[Shader::P].current.Copy(probe->clipProjection);
			}
			else probe->clipMode=false;
		}
		if(GFX->pointMultiview)probe->pointBounds=GFX->pointBounds;
		else for(int i=0;i<6;++i)probe->frustum[i]=GFX->frustum[i];
	}
	static bool ProbeFrustumMatches(const VertexBufferRenderer::SceneProbe* probe)
	{
		if(probe->shader!=GFX->shader || probe->mode!=(IntType)global::render_mode || probe->pointMultiview!=GFX->pointMultiview)return false;
		if(probe->clipMode)
		{
			if(GFX->pointMultiview)
			{
				if(memcmp(probe->clipPoint,GFX->pointParameters,sizeof(probe->clipPoint)))return false;
			}
			else
			{
				float v[16],p[16];GFX->shader->matrixState[Shader::V].current.Copy(v);GFX->shader->matrixState[Shader::P].current.Copy(p);
				if(memcmp(v,probe->clipView,sizeof(v)) || memcmp(p,probe->clipProjection,sizeof(p)))return false;
			}
		}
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

	static bool ProbeClassify(const VertexBuffer* buffer,Shader* shader,bool bendActive,uint64_t* all,uint64_t* rejected)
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
		return flags[0];
	}

	static bool ProbeClipStrict(const VertexBuffer* buffer,const VertexBufferRenderer::SceneProbe& probe)
	{
		using namespace ShadowClipProbe;
		auto* shader=GFX->shader;
		if(!probe.clipMode || !shader->matrixState[Shader::M].active || !shader->useBatching || !shader->batchBufferData ||
			shader->batchBufferObjectIndex<0 || shader->batchBufferObjectIndex>=shader->batchBufferMaxObjects ||
			shader->batchBufferObjectSize<=0 || shader->batchBufferSize<=0 || !buffer->vertexData.Data() ||
			buffer->numVertices<=0 || buffer->vertexData.Size()!=buffer->numVertices)return false;
		const auto& u=shader->matrixState[Shader::M].uniform;
		if(u.isStatic || u.isArray || u.type!=Shader::MAT4 || u.bufferSize!=16*sizeof(float) || u.bufferOffset<0 ||
			uint64_t(u.bufferOffset)+16*sizeof(float)>uint64_t(shader->batchBufferObjectSize))return false;
		const auto offset=uint64_t(shader->batchBufferObjectIndex)*shader->batchBufferObjectSize+u.bufferOffset;
		if(offset+16*sizeof(float)>uint64_t(shader->batchBufferSize))return false;
		float model[16];memcpy(model,shader->batchBufferData+offset,sizeof(model));
		Box bounds={Range{domain,-domain},Range{domain,-domain},Range{domain,-domain},Range{1,1}};
		for(IntType i=0;i<buffer->numVertices;++i)
		{
			const auto& v=buffer->vertexData.Value(i);
			const float xyz[]={v.x,v.y,v.z};
			for(int axis=0;axis<3;++axis)
			{
				if(!Input(xyz[axis]))return false;
				bounds[axis].lo=std::min(bounds[axis].lo,double(xyz[axis]));
				bounds[axis].hi=std::max(bounds[axis].hi,double(xyz[axis]));
			}
		}
		if(probe.pointMultiview)return PointMultiview(bounds,model,probe.clipPoint,IS_D3D11);
		if(!shader->matrixState[Shader::V].active || !shader->matrixState[Shader::P].active ||
			!shader->matrixState[Shader::V].uniform.isStatic || !shader->matrixState[Shader::P].uniform.isStatic)return false;
		return SingleView(bounds,model,probe.clipView,probe.clipProjection);
	}

	static bool ProbeClipState(const VertexBufferRenderer::SceneProbe& probe)
	{
		if(probe.pointMultiview)return true;
		auto* shader=GFX->shader;
		const auto index=shader->GetUniformIndex(StringType("uAAMatrix"));
		if(!IS_OPENGL || !shader->program || index<0 || index>=shader->uniforms.size())return false;
		const auto& u=shader->uniforms[index];
		if(!u.isStatic || u.type!=Shader::MAT4 || u.isArray || u.glLocation<0)return false;
		float aa[16];for(auto& x:aa)x=std::numeric_limits<float>::quiet_NaN();
		GFX->glGetUniformfv(shader->program->programId(),u.glLocation,aa);
		for(int i=0;i<16;++i)if(aa[i]!=(i%5==0?1.0f:0.0f))return false;
		return true;
	}

	VertexBufferRenderer::VertexBufferRenderer()
	{
		currentBatch = new Batch;
	}

	void VertexBufferRenderer::Add(VertexBuffer* buffer)
	{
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
		using Profile=RenderPassProfile;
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

		if(!instanced&&Profile::SceneEnabled())
		{
			const auto serial=Profile::SceneSerial();
			if(!currentBatch->numObjects)
			{
				sceneProbe.serial=serial;
				ProbeCaptureFrustum(&sceneProbe);
				sceneProbe.observed=sceneProbe.rejectedObjects=sceneProbe.rejectedVertices=sceneProbe.rejectedIndices=sceneProbe.deformedObjects=sceneProbe.deformedIndices=0;
				for(int i=0;i<5;++i)sceneProbe.classes[i]=sceneProbe.rejectedClasses[i]=0;
				sceneProbe.clipAttempted=sceneProbe.clipStrict=0;
			}
			if(sceneProbe.serial==serial&&!ProbeFrustumMatches(&sceneProbe))
				sceneProbe.serial=0;
			if(sceneProbe.serial==serial)
			{
				++sceneProbe.observed;
				const bool rejected=!GFX->IsVisible(worldBounds);
				const bool rigid=ProbeClassify(buffer,GFX->shader,bendActive,sceneProbe.classes,rejected?sceneProbe.rejectedClasses:nullptr);
				if(rejected && rigid && sceneProbe.clipMode)
				{
					const auto started=std::chrono::steady_clock::now();
					const bool strict=ProbeClipStrict(buffer,sceneProbe);
					const auto ns=std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now()-started).count();
					Profile::SceneClipAttempt(buffer->numIndices,ns);
					sceneProbe.clipAttempted+=buffer->numIndices;
					if(strict)sceneProbe.clipStrict+=buffer->numIndices;
				}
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

			submitBatch->mesh.BeginUse();
			submitBatch->bendBuffer.Begin(GFX->shader, submitBatch->mesh.glVertexBuffer);
			GFX->shader->SubmitVertices(Shader::TRIANGLE_LIST, submitBatch->mesh.numIndices);
			submitBatch->bendBuffer.End(GFX->shader);
			submitBatch->mesh.EndUse();

			renderCalls++;
			trianglesSubmitted += submitBatch->mesh.numIndices / 3;
			if(Profile::SceneEnabled())Profile::SceneDraw(Profile::MergedDraws,currentBatch->numObjects,submitBatch->mesh.numVertices,submitBatch->mesh.numIndices,submitBatch->bendBuffer.HasBuffer());
			if(Profile::SceneEnabled())
			{
				if(sceneProbe.serial==Profile::SceneSerial() && sceneProbe.observed==uint64_t(currentBatch->numObjects) && ProbeFrustumMatches(&sceneProbe))
				{
					Profile::SceneClassified(sceneProbe.classes,sceneProbe.rejectedClasses);
					if(sceneProbe.clipAttempted)
					{
						const auto began=std::chrono::steady_clock::now();
						const bool stateKnown=!sceneProbe.clipStrict || ProbeClipState(sceneProbe);
						const auto ns=std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now()-began).count();
						Profile::SceneClipMatched(sceneProbe.clipAttempted,sceneProbe.clipStrict,stateKnown,ns);
					}
					Profile::SceneRejected(sceneProbe.rejectedObjects,sceneProbe.rejectedVertices,
						sceneProbe.rejectedIndices,submitBatch->bendBuffer.HasBuffer(),sceneProbe.deformedObjects,sceneProbe.deformedIndices);
				}
				else Profile::SceneIncrement(Profile::UnmatchedMerged);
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
