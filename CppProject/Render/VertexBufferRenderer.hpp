#pragma once
#include "Asset/Shader.hpp"
#include "ShadowClipFastProbe.hpp"
#include "Asset/VertexBuffer.hpp"
#include "Type/MatrixType.hpp"
#include <list>
#include <unordered_map>

#define MAX_BATCH_OBJECTS 1024
#define MAX_BATCH_TRIANGLES 20000
#define MAX_BATCH_INDICES MAX_BATCH_TRIANGLES * 3

namespace CppProject
{
	struct VertexBuffer;

	// Stores a batch of vertex buffers and submits them to the GPU when needed.
	// Cached batches are retained across frames that reuse viewport surfaces.
	struct VertexBufferRenderer
	{
		VertexBufferRenderer();

		// Adds an object to the queue with the current uniform settings.
		void Add(VertexBuffer* buffer);

		// Submits all the queued objects for rendering.
		void SubmitBatch();

		// Evicts unused batches when the cache exceeds its memory budget.
		void EndFrame();

		// Flush pending draws and remove cached batches before a source buffer changes or is destroyed.
		void Invalidate(IntType buffer);

		struct Batch;
		using BatchList = std::list<Batch*>;

		// A list of objects to be rendered.
		struct Batch
		{
			~Batch();

			// Returns whether the batch matches another.
			bool operator==(const Batch& other) const;

			uint64_t Hash() const;

			// Reset the batch for continued usage.
			void Reset();

			// Creates and binds vertex and index buffers.
			void CreateBuffers();

			// Returns the batch size in bytes.
			IntType GetSizeBytes() const;

			IntType objects[MAX_BATCH_OBJECTS];
			Matrix firstMatrix;
			BatchList::iterator cachePosition;
			uint64_t cacheKey = 0;
			IntType numObjects = 0;
			Mesh<> mesh;
			VertexBuffer::BendBuffer bendBuffer;
			Bounds bounds;
			bool isInCurrentFrame = false;
			bool isInstanced = false;
		};

		struct CompactSelection
		{
			uint64_t serial=0;
			Shader* shader=nullptr;
			bool prepared=false,valid=false,point=false;
			IntType windOffset[3]={-1,-1,-1},modelOffset=-1,bendOffset=-1;
			Matrix view,projection;
			float pointParameters[12]={};
			ShadowClipProbe::FastPass pass;
			uint8_t omit[MAX_BATCH_OBJECTS];
			IntType omitted=0;
		};
		CompactSelection selection;
		uint64_t compactRunSerial=0;
		bool compactRunReady=false;
		QOpenGLBuffer* compactGl=nullptr;
	#if OS_WINDOWS
		ID3D11Buffer* compactD3d=nullptr;
	#endif
		void BeginCompactRun();
		void ReleaseCompactScratch();
		bool PrepareCompactSelection();
		bool CompactStateMatches() const;
		bool CompactReject(VertexBuffer* buffer,const Bounds& world,bool bendActive);
		IntType CompactDrawIndices(Batch* batch,IntType& first);
		bool RestoreCompactBinding(Batch* batch);

		Batch* currentBatch = nullptr;
		Batch* submitBatch = nullptr;

		BatchList activeBatches;
		std::unordered_multimap<uint64_t, Batch*> batchIndex;
		BatchList::iterator DeleteCachedBatch(BatchList::iterator position);
		IntType cacheBytes = 0;

		IntType renderCalls = 0;
		IntType batchesCreated = 0;
		IntType batchesCopied = 0;
		IntType trianglesSubmitted = 0;
	};
}
