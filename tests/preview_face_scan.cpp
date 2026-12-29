#include "../CppProject/World/PreviewFaceScan.hpp"
#include <algorithm>
#include <array>
#include <cassert>
#include <vector>

using namespace CppProject;

struct Face
{
	uint32_t blockData[6]{};
};

struct Visit
{
	unsigned d, x, y, z, data;
	bool operator==(const Visit& b) const { return d == b.d && x == b.x && y == b.y && z == b.z && data == b.data; }
};

static unsigned Signature(const Visit& v)
{
	unsigned group = v.d / 2;
	unsigned plane = group == 0 ? v.x : group == 1 ? v.y : v.z;
	unsigned row = group == 1 ? v.z : v.y;
	unsigned column = group == 0 ? v.z : v.x;
	return (group << 13) | (plane << 9) | (row << 5) | (column << 1) | (v.d & 1);
}

int main()
{
	for (int mode = 0; mode < 5; ++mode)
	for (int chunkX = 0; chunkX < 2; ++chunkX)
	for (auto xr : std::array<std::array<int, 2>, 5>{{{0,16},{1,15},{0,1},{15,16},{1,16}}})
	for (auto zr : std::array<std::array<int, 2>, 5>{{{0,16},{1,15},{0,1},{15,16},{1,16}}})
	{
		auto material = [&](int x, int y, int z) {
			if (x < 0 || x >= 32 || y < 0 || y >= 16 || z < 0 || z >= 16)
				return 0;
			if (mode == 0) return 1;
			if (mode == 1) return x < 16 ? 2 : 1;
			if (mode == 2) return 3;
			if (mode == 3) return x < 16 ? 4 : 1;
			return (x + y + z) % 2 ? 1 : 0;
		};
		auto block = [](int m) { return m == 1 || m == 2 || m == 3; };
		auto solid = [](int m) { return m == 1 || m == 3; };
		auto waterlogged = [](int m) { return m == 3 || m == 4; };
		unsigned sx = xr[1] - xr[0], sz = zr[1] - zr[0];
		std::vector<Face> faces(sx * sz * 16);
		std::vector<Visit> expected, actual;
		uint8_t directions = 0;
		for (int y = 0; y < 16; ++y)
		for (int z = zr[0]; z < zr[1]; ++z)
		for (int x = xr[0]; x < xr[1]; ++x)
		{
			int gx = x + 16 * chunkX;
			int m = material(gx, y, z);
			if (!block(m) && !waterlogged(m))
				continue;
			const int neighbor[6] = {material(gx+1,y,z), material(gx-1,y,z),
				material(gx,y+1,z), material(gx,y-1,z), material(gx,y,z+1), material(gx,y,z-1)};
			for (unsigned d = 0; d < 6; ++d)
			{
				if (solid(neighbor[d]) || (!solid(m) && ((block(neighbor[d]) && !solid(neighbor[d])) || waterlogged(neighbor[d]))))
					continue;
				uint32_t data = 64u * m + 1 + d;
				faces[y*sx*sz + (z-zr[0])*sx + x-xr[0]].blockData[d] = data;
				directions |= 1u << d;
				expected.push_back({d, unsigned(x), unsigned(y), unsigned(z), data});
			}
		}
		std::sort(expected.begin(), expected.end(), [](const Visit& a, const Visit& b) { return Signature(a) < Signature(b); });
		auto visit = [&](unsigned d, const Face& face, unsigned x, unsigned y, unsigned z) {
			actual.push_back({d, x, y, z, face.blockData[d]});
		};
		const bool boundary = mode <= 2 || (mode == 3 && chunkX == 1);
		if (boundary)
			ScanPreviewFaces<true>(faces.data(), directions, xr[0], xr[1], zr[0], zr[1], visit);
		else
			ScanPreviewFaces<false>(faces.data(), directions, xr[0], xr[1], zr[0], zr[1], visit);
		assert(expected == actual);
	}
}
