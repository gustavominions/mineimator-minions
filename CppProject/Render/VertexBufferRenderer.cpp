#include "VertexBufferRenderer.hpp"

#include "AppHandler.hpp"
#include "Asset/Shader.hpp"
#include "Asset/VertexBuffer.hpp"
#include "GraphicsApiHandler.hpp"
#include "RenderPassProfile.hpp"
#include "Generated/Scripts.hpp"
#include <QOpenGLContext>
#include <cmath>
#include <array>

namespace CppProject
{
	static constexpr IntType MAX_BATCH_CACHE_BYTES = 256 * 1024 * 1024;

	using CompactProfile=RenderPassProfile;

	static std::uint64_t CompactNs(std::chrono::steady_clock::time_point start)
	{
		return std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now()-start).count();
	}

	static IntType CompactOffset(Shader* shader,const Shader::UniformState& u,Shader::DataType type,IntType size)
	{
		if(u.isStatic || u.isArray || u.type!=type || u.bufferSize!=size || u.bufferOffset<0 ||
			shader->batchBufferObjectSize<=0 || uint64_t(u.bufferOffset)+size>uint64_t(shader->batchBufferObjectSize))return -1;
		return u.bufferOffset;
	}

	static const char* CompactSlot(Shader* shader)
	{
		if(!shader->useBatching || !shader->batchBufferData || shader->batchBufferObjectSize<=0 || shader->batchBufferSize<=0 ||
			shader->batchBufferObjectIndex<0 || shader->batchBufferObjectIndex>=shader->batchBufferMaxObjects)return nullptr;
		const auto offset=uint64_t(shader->batchBufferObjectIndex)*shader->batchBufferObjectSize;
		if(offset+shader->batchBufferObjectSize>uint64_t(shader->batchBufferSize))return nullptr;
		return shader->batchBufferData+offset;
	}

	void VertexBufferRenderer::ReleaseCompactScratch()
	{
	#if OS_WINDOWS
		if(compactD3d){releaseAndReset(compactD3d);CompactProfile::CompactAdd(CompactProfile::ScratchReleased);}
	#endif
		if(compactGl)
		{
			Mesh<Vertex>::deletedBuffers.append(compactGl);compactGl=nullptr;
			CompactProfile::CompactAdd(CompactProfile::ScratchReleased);
		}
	}

	void VertexBufferRenderer::BeginCompactRun()
	{
		const auto serial=CompactProfile::CompactSerial();
		if(!serial || serial==compactRunSerial)return;
		compactRunSerial=serial;compactRunReady=true;
		if(!CompactProfile::CompactCold())return;
		const auto started=std::chrono::steady_clock::now();
		CompactProfile::CompactAdd(CompactProfile::ResetCalls);
		if(currentBatch->numObjects || (IS_OPENGL&&!QOpenGLContext::currentContext()))
		{
			compactRunReady=false;CompactProfile::CompactAdd(CompactProfile::ResetBad);return;
		}
		CompactProfile::CompactAdd(CompactProfile::ResetEvictedBatches,activeBatches.size());
		CompactProfile::CompactAdd(CompactProfile::ResetEvictedBytes,cacheBytes);
		for(auto i=activeBatches.begin();i!=activeBatches.end();)i=DeleteCachedBatch(i);
		ReleaseCompactScratch();
		if(IS_OPENGL)
		{
			CompactProfile::CompactAdd(CompactProfile::ResetDeferredDeleted,Mesh<Vertex>::deletedBuffers.size());
			Mesh<Vertex>::CleanBuffers();
		}
		if(!activeBatches.empty() || !batchIndex.empty() || cacheBytes || compactGl
	#if OS_WINDOWS
			|| compactD3d
	#endif
			|| (IS_OPENGL&&!Mesh<Vertex>::deletedBuffers.empty()))
		{
			compactRunReady=false;CompactProfile::CompactAdd(CompactProfile::ResetBad);
		}
		CompactProfile::CompactAdd(CompactProfile::ResetNs,CompactNs(started));
	}

	bool VertexBufferRenderer::PrepareCompactSelection()
	{
		selection.prepared=true;
		selection.shader=GFX->shader;
		auto* shader=selection.shader;
		if(shader!=FindShader(ID_shader_depth_point)||global::render_mode!=e_render_mode_HIGH_LIGHT_POINT_DEPTH||
			!shader->useBatching||(!GFX->pointMultiview&&!IS_OPENGL))return false;
		selection.point=GFX->pointMultiview;
		const char* names[]={"uWindEnable","uWindTerrain","uWindStrength"};
		for(int i=0;i<3;++i)
		{
			const auto index=shader->GetUniformIndex(StringType(names[i]));
			if(index<0||index>=shader->uniforms.size())return false;
			selection.windOffset[i]=CompactOffset(shader,shader->uniforms[index],Shader::FLOAT,sizeof(float));
			if(selection.windOffset[i]<0)return false;
		}
		if(!shader->matrixState[Shader::M].active)return false;
		selection.modelOffset=CompactOffset(shader,shader->matrixState[Shader::M].uniform,Shader::MAT4,16*sizeof(float));
		if(selection.modelOffset<0)return false;
		selection.bendOffset=-1;
		if(shader->bendUniforms[0]>=0){selection.bendOffset=CompactOffset(shader,shader->uniforms[shader->bendUniforms[0]],Shader::VEC4,4*sizeof(float));if(selection.bendOffset<0)return false;}
		if(selection.point)
		{
			memcpy(selection.pointParameters,GFX->pointParameters,sizeof(selection.pointParameters));
			return selection.pass.Point(selection.pointParameters,IS_D3D11);
		}
		if(!shader->matrixState[Shader::V].active||!shader->matrixState[Shader::P].active||
			!shader->matrixState[Shader::V].uniform.isStatic||!shader->matrixState[Shader::P].uniform.isStatic)return false;
		selection.view=shader->matrixState[Shader::V].current;
		selection.projection=shader->matrixState[Shader::P].current;
		float v[16],p[16];selection.view.Copy(v);selection.projection.Copy(p);
		return selection.pass.Single(v,p);
	}

	bool VertexBufferRenderer::CompactStateMatches()const
	{
		if(!selection.valid||!selection.prepared||selection.shader!=GFX->shader||selection.point!=GFX->pointMultiview||
			global::render_mode!=e_render_mode_HIGH_LIGHT_POINT_DEPTH)return false;
		if(selection.point)return !memcmp(selection.pointParameters,GFX->pointParameters,sizeof(selection.pointParameters));
		return selection.view==GFX->shader->matrixState[Shader::V].current&&selection.projection==GFX->shader->matrixState[Shader::P].current;
	}

	bool VertexBufferRenderer::CompactReject(VertexBuffer* buffer,const Bounds& world,bool bendActive)
	{
		return !bendActive&&global::render_mode==e_render_mode_HIGH_LIGHT_POINT_DEPTH&&
			(GFX->pointMultiview||IS_OPENGL)&&buffer->boundsInfo.finitePositions&&!buffer->bounds.empty&&!GFX->IsVisible(world);
	}

	static bool CompactAAIdentity()
	{
		if(!IS_OPENGL)return false;
		auto* shader=GFX->shader;
		const auto index=shader->GetUniformIndex(StringType("uAAMatrix"));
		if(!shader->program||index<0||index>=shader->uniforms.size())return false;
		const auto& u=shader->uniforms[index];
		if(!u.isStatic||u.type!=Shader::MAT4||u.isArray||u.glLocation<0)return false;
		float aa[16];for(auto& x:aa)x=std::numeric_limits<float>::quiet_NaN();
		GFX->glGetUniformfv(shader->program->programId(),u.glLocation,aa);
		for(int i=0;i<16;++i)if(aa[i]!=(i%5==0?1.0f:0.0f))return false;
		return true;
	}

	static bool CompactBound(QOpenGLBuffer* gl,
	#if OS_WINDOWS
		ID3D11Buffer* d3d
	#else
		void*
	#endif
	)
	{
	#if OS_WINDOWS
		if(IS_D3D11)
		{
			ID3D11Buffer* bound=nullptr;DXGI_FORMAT format=DXGI_FORMAT_UNKNOWN;UINT offset=~0u;
			D3DContext->IAGetIndexBuffer(&bound,&format,&offset);
			const bool same=bound&&bound==d3d&&format==DXGI_FORMAT_R32_UINT&&offset==0;
			if(bound)bound->Release();
			return same;
		}
	#endif
		if(IS_OPENGL&&gl)
		{
			GLint bound=0;GFX->glGetIntegerv(GL_ELEMENT_ARRAY_BUFFER_BINDING,&bound);
			return GLuint(bound)==gl->bufferId();
		}
		return false;
	}

	bool VertexBufferRenderer::RestoreCompactBinding(Batch* batch)
	{
		const auto started=std::chrono::steady_clock::now();
	#if OS_WINDOWS
		if(IS_D3D11)D3DContext->IASetIndexBuffer(batch->mesh.d3dIndexBuffer,DXGI_FORMAT_R32_UINT,0);
	#endif
		if(IS_OPENGL&&(!batch->mesh.glIndexBuffer||!batch->mesh.glIndexBuffer->bind()))return false;
		const bool same=CompactBound(batch->mesh.glIndexBuffer,
	#if OS_WINDOWS
			batch->mesh.d3dIndexBuffer
	#else
			nullptr
	#endif
		);
		CompactProfile::CompactAdd(CompactProfile::RestoreNs,CompactNs(started));
		if(same)CompactProfile::CompactAdd(CompactProfile::BindingRestores);
		return same;
	}

	IntType VertexBufferRenderer::CompactDrawIndices(Batch* batch,IntType& first)
	{
		first=0;
		if(!CompactProfile::CompactCandidate()||!compactRunReady||selection.serial!=CompactProfile::CompactSerial()||!selection.valid)return 0;
		bool any=false;
		for(IntType i=0;i<batch->numObjects;++i)any|=selection.omit[i]!=0;
		if(!any)return 0;
		const auto prep=std::chrono::steady_clock::now();
		selection.valid=PrepareCompactSelection();
		auto* shader=GFX->shader;
		if(!selection.valid||!CompactStateMatches()||(!selection.point&&!CompactAAIdentity())||
			batch->numObjects<=1||batch->numObjects>shader->batchBufferMaxObjects||
			shader->batchBufferObjectIndex!=std::min<IntType>(batch->numObjects,shader->batchBufferMaxObjects-1)||
			!shader->batchBufferData||shader->batchBufferObjectSize<=0||shader->batchBufferSize<=0||
			uint64_t(batch->numObjects)*shader->batchBufferObjectSize>uint64_t(shader->batchBufferSize))return 0;
		CompactProfile::CompactAdd(CompactProfile::PrepNs,CompactNs(prep));
		const auto plan=std::chrono::steady_clock::now();
		uint64_t prefix=0,vertices=0,kept=0,removed=0,runs=0,start=0;
		bool previousKept=false;
		for(IntType i=0;i<batch->numObjects;++i)
		{
			auto* b=FindVertexBuffer(batch->objects[i]);
			if(!b||!b->valid||!b->completed||b->numVertices<=0||b->numIndices<=0||b->numIndices%3||
				!b->vertexData.Data()||b->vertexData.Size()!=b->numVertices||!b->indexData.Data()||b->indexData.Size()!=b->numIndices)
			{CompactProfile::CompactAdd(CompactProfile::InvalidSourceFallback);return 0;}
			bool omit=false;
			if(selection.omit[i]&&b->boundsInfo.finitePositions&&!b->bounds.empty)
			{
				const auto began=std::chrono::steady_clock::now();
				CompactProfile::CompactAdd(CompactProfile::ProofAttempts);CompactProfile::CompactAdd(CompactProfile::ProofIndices,b->numIndices);
				const char* slot=shader->batchBufferData+uint64_t(i)*shader->batchBufferObjectSize;
				float wind[3];bool finite=true;
				if(selection.bendOffset>=0){float bend;memcpy(&bend,slot+selection.bendOffset,sizeof(float));finite=bend==0;}
				for(int j=0;j<3;++j){memcpy(wind+j,slot+selection.windOffset[j],sizeof(float));finite&=std::isfinite(wind[j])&&wind[j]>=0;}
				if(finite&&(wind[2]==0||(wind[0]==0&&(wind[1]==0||b->boundsInfo.waveMask==0))))
				{
					float model[16];memcpy(model,slot+selection.modelOffset,sizeof(model));
					const auto& a=b->bounds.minPoint;const auto& z=b->bounds.maxPoint;
					const ShadowClipProbe::Box local={ShadowClipProbe::Range{a.x,z.x},ShadowClipProbe::Range{a.y,z.y},ShadowClipProbe::Range{a.z,z.z},ShadowClipProbe::Range{1,1}};
					omit=ShadowClipProbe::FastReject(local,model,selection.pass);
				}
				CompactProfile::CompactAdd(CompactProfile::ProofNs,CompactNs(began));
			}
			if(omit){removed+=b->numIndices;previousKept=false;}
			else{if(!previousKept){if(!runs)start=prefix;++runs;}kept+=b->numIndices;previousKept=true;}
			prefix+=b->numIndices;vertices+=b->numVertices;
		}
		CompactProfile::CompactAdd(CompactProfile::PlanNs,CompactNs(plan));
		if(prefix!=uint64_t(batch->mesh.numIndices)||vertices!=uint64_t(batch->mesh.numVertices)||kept+removed!=prefix)
		{CompactProfile::CompactAdd(CompactProfile::InvalidSourceFallback);return 0;}
		if(!removed)return 0;
		CompactProfile::CompactAdd(CompactProfile::StrictIndices,removed);CompactProfile::CompactAdd(CompactProfile::OmitMatchedIndices,removed);
		CompactProfile::CompactAdd(CompactProfile::SpanRuns,runs);
		if(!runs){CompactProfile::CompactAdd(CompactProfile::AllOmittedFallback);return 0;}
		if(runs!=1){CompactProfile::CompactAdd(CompactProfile::MultiSpanBatches);CompactProfile::CompactAdd(CompactProfile::MultiSpanPotential,removed);return 0;}
		if(start+kept>prefix||start>std::numeric_limits<uint32_t>::max()||start>std::numeric_limits<uintptr_t>::max()/sizeof(uint32_t)||kept>MAX_BATCH_INDICES)
		{CompactProfile::CompactAdd(CompactProfile::InvalidSourceFallback);return 0;}
		const bool bound=CompactBound(batch->mesh.glIndexBuffer,
	#if OS_WINDOWS
			batch->mesh.d3dIndexBuffer
	#else
			nullptr
	#endif
		);
		if(!bound){CompactProfile::CompactAdd(CompactProfile::ScratchFailures);return 0;}
		first=IntType(start);CompactProfile::CompactAdd(CompactProfile::SingleSpanBatches);
		if(first)CompactProfile::CompactAdd(CompactProfile::NonzeroOffsetDraws);
		return IntType(kept);
	}

	VertexBufferRenderer::VertexBufferRenderer()
	{
		currentBatch = new Batch;
	}

	void VertexBufferRenderer::Add(VertexBuffer* buffer)
	{
		BeginCompactRun();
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
				CompactProfile::CompactAdd(CompactProfile::DirectDraws);CompactProfile::CompactAdd(CompactProfile::DirectIndices,buffer->numIndices);
			}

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
			return;

		if(CompactProfile::CompactCandidate()&&compactRunReady)
		{
			if(!currentBatch->numObjects)
			{
				selection.serial=CompactProfile::CompactSerial();selection.prepared=false;selection.valid=true;selection.omitted=0;
			}
			if(selection.serial==CompactProfile::CompactSerial())
				selection.omit[currentBatch->numObjects]=!instanced&&CompactReject(buffer,worldBounds,bendActive);
			else selection.valid=false;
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

		// Bind the only submitted vertex buffer if batching is disabled or max triangles was exceeded
		if (currentBatch->numObjects == 1)
		{
			VertexBuffer* buffer = FindVertexBuffer(currentBatch->objects[0]);
			IntType calls = buffer->Submit(GFX->shader, currentBatch->firstMatrix);

			renderCalls += calls;

			if (calls)
			{
				trianglesSubmitted += buffer->numIndices / 3;
				CompactProfile::CompactAdd(CompactProfile::DirectDraws);CompactProfile::CompactAdd(CompactProfile::DirectIndices,buffer->numIndices);
			}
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
			CompactProfile::CompactAdd(CompactProfile::InstancedDraws);
			CompactProfile::CompactAdd(CompactProfile::InstancedIndices,uint64_t(buffer->numIndices)*currentBatch->numObjects);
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
			if(submitBatch)CompactProfile::CompactAdd(CompactProfile::CacheReused);
			if (!submitBatch)
			{
				submitBatch = currentBatch;
				submitBatch->CreateBuffers();
				CompactProfile::CompactAdd(CompactProfile::CacheCreated);

				submitBatch->cacheKey = key;
				submitBatch->cachePosition = activeBatches.insert(activeBatches.end(), submitBatch);
				batchIndex.emplace(key, submitBatch);
				cacheBytes += submitBatch->GetSizeBytes();
			}

			submitBatch->mesh.BeginUse();
			submitBatch->bendBuffer.Begin(GFX->shader, submitBatch->mesh.glVertexBuffer);
			IntType first=0;
			const IntType compact=CompactDrawIndices(submitBatch,first);
			const IntType actual=compact?compact:submitBatch->mesh.numIndices;
			GFX->shader->SubmitVertices(Shader::TRIANGLE_LIST, actual,1,first);
			if(compact)
			{
				if(!CompactBound(submitBatch->mesh.glIndexBuffer,
	#if OS_WINDOWS
					submitBatch->mesh.d3dIndexBuffer
	#else
					nullptr
	#endif
				))FATAL("original index binding changed");
				CompactProfile::CompactAdd(CompactProfile::BindingRestores);
				CompactProfile::CompactAdd(CompactProfile::CompactDraws);CompactProfile::CompactAdd(CompactProfile::CompactIndices,compact);
				CompactProfile::CompactAdd(CompactProfile::CompactRemoved,submitBatch->mesh.numIndices-compact);
				CompactProfile::CompactAdd(GFX->shader->opaquePass?CompactProfile::OpaqueCompact:CompactProfile::AlphaCompact);
			}
			CompactProfile::CompactAdd(CompactProfile::MergedDraws);
			CompactProfile::CompactAdd(CompactProfile::OriginalMergedIndices,submitBatch->mesh.numIndices);
			CompactProfile::CompactAdd(CompactProfile::ActualMergedIndices,actual);
			CompactProfile::CompactAdd(CompactProfile::MergedObjects,submitBatch->numObjects);
			if(submitBatch->bendBuffer.HasBuffer())CompactProfile::CompactAdd(CompactProfile::BendMergedDraws);
			submitBatch->bendBuffer.End(GFX->shader);
			submitBatch->mesh.EndUse();

			renderCalls++;
			trianglesSubmitted += submitBatch->mesh.numIndices / 3;
		}
		else
			GFX->shader->ResetObjects();

		// Mark as active
		if (submitBatch)
			submitBatch->isInCurrentFrame = true;

		// Reset current batch
		if (submitBatch == currentBatch)
			currentBatch = new Batch;
		else
			currentBatch->Reset();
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
