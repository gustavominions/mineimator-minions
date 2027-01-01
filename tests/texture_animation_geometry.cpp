#include "../CppProject/World/TextureAnimationGeometry.hpp"
#include <cassert>
#include <cstdio>

using CppProject::TextureAnimationGeometry;

int main()
{
	const auto vertical = TextureAnimationGeometry::Create(16, 32, 16, 16);
	assert(vertical && vertical->Count() == 2 && vertical->width == 16 && vertical->height == 16);
	assert(vertical->Origin(0).first == 0 && vertical->Origin(0).second == 0);
	assert(vertical->Origin(1).first == 0 && vertical->Origin(1).second == 16);
	const auto horizontal = TextureAnimationGeometry::Create(32, 16, 16, 16);
	assert(horizontal && horizontal->Count() == 2 && horizontal->Origin(1).first == 16 && horizontal->Origin(1).second == 0);
	const auto grid = TextureAnimationGeometry::Create(32, 16, 16, 8);
	assert(grid && grid->Count() == 4 && grid->width == 16 && grid->height == 8);
	for (int i = 0; i < 4; ++i)
	{
		const auto p = grid->Origin(i);
		assert(p.first == (i % 2)*16 && p.second == (i / 2)*8);
	}
	assert(grid->Origin(4) == grid->Origin(0));
	assert(grid->Origin(-1) == grid->Origin(3));
	assert(!TextureAnimationGeometry::Create(32, 16, 0, 8));
	assert(!TextureAnimationGeometry::Create(32, 16, 16, 0));
	assert(!TextureAnimationGeometry::Create(32, 16, 12, 8));
	assert(!TextureAnimationGeometry::Create(32, 16, 16, 6));
	assert(!TextureAnimationGeometry::Create(32, 16, 16.5, 8));
	assert(!TextureAnimationGeometry::Create(32, 16, 64, 8));
	assert(!TextureAnimationGeometry::Create(32, 16, 16, 32));
	assert(!TextureAnimationGeometry::Create(65536, 65536, 1, 1));
	std::puts("texture animation frame geometry passed");
}
