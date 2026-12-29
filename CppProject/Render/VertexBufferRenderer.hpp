#pragma once
#include "Asset/Shader.hpp"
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

		class CloudBatchScope
		{
		public:
			CloudBatchScope(VertexBufferRenderer& renderer, IntType id) : renderer(renderer), previous(renderer.cloudBuffer)
			{
				renderer.cloudBuffer = id;
			}
			~CloudBatchScope() { renderer.cloudBuffer = previous; }
			CloudBatchScope(const CloudBatchScope&) = delete;
			CloudBatchScope& operator=(const CloudBatchScope&) = delete;
		private:
			VertexBufferRenderer& renderer;
			IntType previous;
		};
		IntType cloudBuffer = 0;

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
			bool cloudInstanced = false;
		};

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
