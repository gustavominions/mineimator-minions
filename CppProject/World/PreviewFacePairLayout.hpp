#pragma once
#include <cstdint>

namespace CppProject
{
	struct PreviewFacePair
	{
		uint32_t blockData[2];
	};

	struct PreviewFacePairLayout
	{
		unsigned sizeX, sizeZ, sizeXZ, total;

		PreviewFacePairLayout(unsigned x, unsigned z)
			: sizeX(x), sizeZ(z), sizeXZ(x*z), total(sizeXZ*16) {}

		unsigned Index(unsigned axis, unsigned x, unsigned y, unsigned z) const
		{
			if (axis == 0) return (x*16+y)*sizeZ+z;
			if (axis == 1) return total+y*sizeXZ+z*sizeX+x;
			return 2*total+(z*16+y)*sizeX+x;
		}
	};

	template<bool Boundary, typename Visit>
	inline void ScanPreviewFacePairs(const PreviewFacePair* faces, uint8_t directions, unsigned startX, unsigned endX,
		unsigned startZ, unsigned endZ, Visit visit)
	{
		const PreviewFacePairLayout layout(endX-startX,endZ-startZ);
		constexpr unsigned step=Boundary?15:1;
		const unsigned firstX=Boundary&&startX?15:startX, firstZ=Boundary&&startZ?15:startZ;

		if (directions&3)
			for(unsigned x=firstX;x<endX;x+=step)
			for(unsigned y=0;y<16;++y)
			{
				const auto* row=faces+layout.Index(0,x-startX,y,0);
				for(unsigned z=startZ;z<endZ;++z,++row)
				{
					if(row->blockData[0])visit(0,row->blockData[0],x,y,z);
					if(row->blockData[1])visit(1,row->blockData[1],x,y,z);
				}
			}
		if (directions&12)
			for(unsigned y=0;y<16;y+=step)
			for(unsigned z=startZ;z<endZ;++z)
			{
				const auto* row=faces+layout.Index(1,0,y,z-startZ);
				for(unsigned x=startX;x<endX;++x,++row)
				{
					if(row->blockData[0])visit(2,row->blockData[0],x,y,z);
					if(row->blockData[1])visit(3,row->blockData[1],x,y,z);
				}
			}
		if (directions&48)
			for(unsigned z=firstZ;z<endZ;z+=step)
			for(unsigned y=0;y<16;++y)
			{
				const auto* row=faces+layout.Index(2,0,y,z-startZ);
				for(unsigned x=startX;x<endX;++x,++row)
				{
					if(row->blockData[0])visit(4,row->blockData[0],x,y,z);
					if(row->blockData[1])visit(5,row->blockData[1],x,y,z);
				}
			}
	}
}
