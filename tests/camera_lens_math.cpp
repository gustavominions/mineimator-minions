#include "Render/CameraLensMath.hpp"
#include <cassert>
#include <limits>
#include <initializer_list>

using namespace CppProject::CameraLens;

int main()
{
	assert(VerticalFov(24, 24) == 53.13010);
	assert(VerticalFov(35, 24) == 37.84929);
	assert(VerticalFov(50, 24) == 26.99147);
	assert(VerticalFov(85, 24) == 16.07142);
	assert(VerticalFov(135, 24) == 10.15922);
	for (double sensor : {12.0, 24.0, 36.0})
		for (double focal : {18.0, 24.0, 35.0, 50.0, 85.0, 135.0, 200.0})
		{
			const auto vertical = VerticalFov(focal, sensor);
			assert(vertical && ValidFov(*vertical));
			const auto equivalent = EquivalentFocal(*vertical, sensor);
			assert(equivalent && std::abs(*equivalent - focal) / focal < 2e-6);
			for (double aspect : {0.5, 1.0, 16.0 / 9.0, 2.39})
			{
				const auto horizontal = HorizontalFov(*vertical, aspect);
				assert(horizontal);
				if (aspect == 1.0)
					assert(std::abs(*horizontal - *vertical) < 1e-12);
				else
					assert((*horizontal > *vertical) == (aspect > 1.0));
				assert(std::abs(std::tan(*horizontal * Pi / 360.0) /
					std::tan(*vertical * Pi / 360.0) - aspect) < 1e-12);
			}
		}
	assert(!VerticalFov(0, 24) && !VerticalFov(50, 0));
	assert(!VerticalFov(-1, 24) && !VerticalFov(0.0001, 24) && !VerticalFov(100000, 24));
	assert(!VerticalFov(std::numeric_limits<double>::infinity(), 24));
	assert(!VerticalFov(50, std::numeric_limits<double>::quiet_NaN()));
	assert(!EquivalentFocal(0, 24) && !EquivalentFocal(171, 24) && !EquivalentFocal(45, -1));
	assert(!HorizontalFov(45, 0) && !HorizontalFov(45, std::numeric_limits<double>::infinity()));
}
