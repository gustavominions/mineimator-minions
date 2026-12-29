#include "World/RegionMesh.hpp"
#include <cassert>
#include <vector>

using namespace CppProject;

struct Vertex { uint32_t pos, data; };

int main()
{
	std::vector<Vertex> vertices(8192);
	std::vector<uint32_t> indices(12288);
	for (size_t offset : { size_t(0), size_t(4096) })
	{
		std::vector<Vertex> source(4096);
		std::vector<uint32_t> faces(6144);
		for (size_t i = 0; i < source.size(); i++)
			source[i] = { uint32_t(i + offset), uint32_t(i * 13) };
		for (size_t i = 0; i < faces.size(); i++)
			faces[i] = uint32_t(i % source.size());

		CopyRegionMeshPart(vertices.data(), indices.data(), source.data(), source.size(),
			faces.data(), faces.size(), offset, offset * 3 / 2);
	}
	for (size_t i = 0; i < vertices.size(); i++)
	{
		assert(vertices[i].pos == i);
		assert(vertices[i].data == (i % 4096) * 13);
	}
	for (size_t i = 0; i < indices.size(); i++)
		assert(indices[i] == (i % 6144) % 4096 + (i / 6144) * 4096);

	CopyRegionMeshPart<Vertex>(nullptr, nullptr, nullptr, 0, nullptr, 0, 0, 0);
}
