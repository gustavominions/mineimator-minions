#pragma once
#include <cstdint>
#include <algorithm>

namespace CppProject
{
	template<bool Boundary, typename Face, typename Visit>
	inline void ScanPreviewFaces(const Face* faces, uint8_t directions, uint8_t startX, uint8_t endX,
		uint8_t startZ, uint8_t endZ, Visit visit)
	{
		const unsigned sizeX = endX - startX, sizeXZ = sizeX * (endZ - startZ);
		constexpr unsigned step = Boundary ? 15 : 1;
		const unsigned firstX = Boundary && startX ? 15 : startX;
		const unsigned firstZ = Boundary && startZ ? 15 : startZ;

		if (directions & 3)
		{
			for (unsigned x = firstX; x < endX; x += step)
			for (unsigned y = 0; y < 16; y++)
			for (unsigned z = startZ; z < endZ; z++)
			{
				const Face& face = faces[y * sizeXZ + (z - startZ) * sizeX + (x - startX)];
				if (face.blockData[0])
					visit(0, face, x, y, z);
				if (face.blockData[1])
					visit(1, face, x, y, z);
			}
		}

		if (directions & 12)
		{
			for (unsigned y = 0; y < 16; y += step)
			for (unsigned z = startZ; z < endZ; z++)
			for (unsigned x = startX; x < endX; x++)
			{
				const Face& face = faces[y * sizeXZ + (z - startZ) * sizeX + (x - startX)];
				if (face.blockData[2])
					visit(2, face, x, y, z);
				if (face.blockData[3])
					visit(3, face, x, y, z);
			}
		}

		if (directions & 48)
		{
			for (unsigned z = firstZ; z < endZ; z += step)
			for (unsigned y = 0; y < 16; y++)
			for (unsigned x = startX; x < endX; x++)
			{
				const Face& face = faces[y * sizeXZ + (z - startZ) * sizeX + (x - startX)];
				if (face.blockData[4])
					visit(4, face, x, y, z);
				if (face.blockData[5])
					visit(5, face, x, y, z);
			}
		}
	}

	struct PreviewFaceExtent
	{
		unsigned x, y, z;
	};

	template<typename Face>
	inline PreviewFaceExtent MergePreviewFaces(Face* const* sections, unsigned dir, uint32_t blockData,
		unsigned x, unsigned y, unsigned z, unsigned startX, unsigned endX, unsigned startZ, unsigned endZ,
		unsigned height)
	{
		const bool xFace = dir < 2, yFace = dir >= 2 && dir < 4;
		const unsigned sizeX = endX - startX, sizeXZ = sizeX * (endZ - startZ);
		const unsigned firstStride = xFace ? sizeX : 1;
		const unsigned firstEnd = y >= height ? 1 : std::min(16u, xFace ? endZ - z : endX - x);
		const unsigned secondEnd = y >= height ? 1 : std::min(16u, yFace ? endZ - z : height - y);

		const unsigned origin = (y & 15) * sizeXZ + (z - startZ) * sizeX + (x - startX);
		Face* section = sections[y / 16];
		unsigned d0 = 1;
		for (; d0 < firstEnd; ++d0)
		{
			uint32_t& next = section[origin + d0 * firstStride].blockData[dir];
			if (next != blockData)
				break;
			next = 0;
		}

		unsigned d1 = 1;
		for (; d1 < secondEnd; ++d1)
		{
			const unsigned rowY = y + (yFace ? 0 : d1), rowZ = z + (yFace ? d1 : 0);
			Face* row = sections[rowY / 16];
			if (!row)
				break;
			row += (rowY & 15) * sizeXZ + (rowZ - startZ) * sizeX + (x - startX);

			unsigned d2 = 0;
			for (; d2 < d0; ++d2)
				if (row[d2 * firstStride].blockData[dir] != blockData)
					break;
			if (d2 != d0)
				break;
			for (unsigned i = 0; i < d0; ++i)
				row[i * firstStride].blockData[dir] = 0;
		}

		return { xFace ? 1 : d0, yFace ? 1 : d1, xFace ? d0 : (yFace ? d1 : 1) };
	}
}
