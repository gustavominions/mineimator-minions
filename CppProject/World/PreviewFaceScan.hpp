#pragma once
#include <cstdint>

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
}
