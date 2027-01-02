#pragma once
#include "Asset/Shader.hpp"
#include "ShadowClipFastProbe.hpp"
#include "Asset/VertexBuffer.hpp"
#include "Type/MatrixType.hpp"
#include <list>
#include <unordered_map>
#include <string>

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

		struct SceneProbe
		{
			uint64_t serial=0,observed=0,rejectedObjects=0,rejectedVertices=0,rejectedIndices=0,deformedObjects=0,deformedIndices=0;
			uint64_t classes[5]={},rejectedClasses[5]={};
			uint64_t clipAttempted=0,clipStrict=0,fastStrict=0,fastOverlap=0;
			ShadowClipProbe::FastPass fastPass;
			IntType fastWindOffset[3]={-1,-1,-1},fastModelOffset=-1;
			uint64_t sampleSerial=0;
			unsigned sampleCount=0;
			bool samplePointValid=false;
			float samplePoint[12]={};
			std::string sampleLine;
			bool clipMode=false;
			float clipView[16]={},clipProjection[16]={},clipPoint[12]={};
			Shader* shader=nullptr;
			IntType mode=0;
			bool pointMultiview=false;
			VecType frustum[6];
			Bounds pointBounds;
		} sceneProbe;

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
