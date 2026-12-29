#pragma once
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <type_traits>

namespace CppProject
{
	template <typename Vertex> inline void CopyRegionMeshPart(Vertex* vertices, uint32_t* indices,
		const Vertex* sourceVertices, size_t vertexCount, const uint32_t* sourceIndices, size_t indexCount,
		size_t vertexOffset, size_t indexOffset)
	{
		static_assert(std::is_trivially_copyable_v<Vertex>);
		if (vertexCount)
			std::memcpy(vertices + vertexOffset, sourceVertices, vertexCount * sizeof(Vertex));
		if (!indexCount)
			return;

		uint32_t* dst = indices + indexOffset;
		const uint32_t offset = uint32_t(vertexOffset);
		if (!offset)
			std::memcpy(dst, sourceIndices, indexCount * sizeof(uint32_t));
		else
			for (size_t i = 0; i < indexCount; i++)
				dst[i] = sourceIndices[i] + offset;
	}
}
