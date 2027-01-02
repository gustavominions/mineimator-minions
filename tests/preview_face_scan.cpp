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

static PreviewFaceExtent ScalarMerge(Face* const* sections, unsigned dir, uint32_t key,
	unsigned x, unsigned y, unsigned z, unsigned startX, unsigned endX, unsigned startZ, unsigned endZ,
	unsigned height)
{
	const unsigned sizeX = endX - startX, sizeXZ = sizeX * (endZ - startZ);
	const bool xFace = dir < 2, yFace = dir >= 2 && dir < 4;
	auto match = [&](unsigned a, unsigned b, unsigned c, uint32_t*& value) {
		if (a < startX || c < startZ || a == endX || c == endZ || b >= height || !sections[b / 16])
			return false;
		value = &sections[b / 16][(b & 15) * sizeXZ + (c - startZ) * sizeX + a - startX].blockData[dir];
		return *value == key;
	};
	unsigned first = 1;
	for (; first < 16; ++first)
	{
		uint32_t* v = nullptr;
		if (!match(x + (xFace ? 0 : first), y, z + (xFace ? first : 0), v))
			break;
		*v = 0;
	}
	unsigned second = 1;
	for (; second < 16; ++second)
	{
		uint32_t* row[16];
		unsigned i = 0;
		for (; i < first; ++i)
			if (!match(x + (xFace ? 0 : i), y + (yFace ? 0 : second),
				z + (xFace ? i : 0) + (yFace ? second : 0), row[i]))
				break;
		if (i != first)
			break;
		for (unsigned j = 0; j < i; ++j)
			*row[j] = 0;
	}
	return { xFace ? 1 : first, yFace ? 1 : second, xFace ? first : (yFace ? second : 1) };
}

static bool CheckGreedyMerge()
{
	uint32_t rng = 0x33561bc9;
	auto next = [&] {
		rng ^= rng << 13; rng ^= rng >> 17; rng ^= rng << 5;
		return rng;
	};
	const std::array<std::array<unsigned, 2>, 5> ranges{{{0,16},{1,15},{0,1},{15,16},{1,16}}};
	bool crossed = false, top = false;
	for (auto xr : ranges)
	for (auto zr : ranges)
	for (unsigned mode = 0; mode < 5; ++mode)
	{
		const unsigned sizeX = xr[1] - xr[0], sizeZ = zr[1] - zr[0];
		const unsigned size = sizeX * sizeZ * 16;
		std::array<std::vector<Face>, 5> old, indexed;
		Face* op[5]{}, *np[5]{};
		for (unsigned s = 0; s < 5; ++s)
		{
			if (mode == 4 && s == 2)
				continue;
			old[s].resize(size);
			for (unsigned y = 0; y < 16; ++y)
			for (unsigned z = 0; z < sizeZ; ++z)
			for (unsigned x = 0; x < sizeX; ++x)
			for (unsigned d = 0; d < 6; ++d)
			{
				auto& value = old[s][(y * sizeZ + z) * sizeX + x].blockData[d];
				if (mode == 0) value = 1;
				else if (mode == 1) value = (x + z + y + s) % 2 ? 0 : 129;
				else if (mode == 2) value = next() % 7 ? next() % 4 + 1 : 0;
				else if (mode == 3) value = (s * 16 + y >= 7 && s * 16 + y < 59) ? 65 : 0;
				else value = next() % 3;
			}
			indexed[s] = old[s];
			op[s] = old[s].data();
			np[s] = indexed[s].data();
		}
		struct Quad { unsigned d, x, y, z, key; PreviewFaceExtent size; };
		std::vector<Quad> a, b;
		for (unsigned s = 0; s < 5; ++s)
		{
			if (!op[s])
				continue;
			ScanPreviewFaces<false>(op[s], 63, xr[0], xr[1], zr[0], zr[1],
				[&](unsigned d, const Face& face, unsigned x, unsigned y, unsigned z) {
					const unsigned key = face.blockData[d], Y = s * 16 + y;
					auto extent = ScalarMerge(op, d, key, x, Y, z, xr[0], xr[1], zr[0], zr[1], 64);
					a.push_back({d, x, Y, z, key, extent});
				});
			ScanPreviewFaces<false>(np[s], 63, xr[0], xr[1], zr[0], zr[1],
				[&](unsigned d, const Face& face, unsigned x, unsigned y, unsigned z) {
					const unsigned key = face.blockData[d], Y = s * 16 + y;
					auto extent = MergePreviewFaces(np, d, key, x, Y, z, xr[0], xr[1], zr[0], zr[1], 64);
					b.push_back({d, x, Y, z, key, extent});
				});
		}
		if (a.size() != b.size())
			return false;
		for (unsigned i = 0; i < a.size(); ++i)
		{
			const auto& l = a[i]; const auto& r = b[i];
			if (l.d != r.d || l.x != r.x || l.y != r.y || l.z != r.z || l.key != r.key ||
				l.size.x != r.size.x || l.size.y != r.size.y || l.size.z != r.size.z)
				return false;
			crossed |= l.y / 16 != (l.y + l.size.y - 1) / 16;
			if (l.y >= 64)
			{
				if (l.size.x != 1 || l.size.y != 1 || l.size.z != 1)
					return false;
				top = true;
			}
		}
		for (unsigned s = 0; s < 5; ++s)
			for (unsigned i = 0; i < old[s].size(); ++i)
				for (unsigned d = 0; d < 6; ++d)
					if (old[s][i].blockData[d] != indexed[s][i].blockData[d])
						return false;
	}
	return crossed && top;
}

int main()
{
	if (!CheckGreedyMerge())
		return 1;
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
