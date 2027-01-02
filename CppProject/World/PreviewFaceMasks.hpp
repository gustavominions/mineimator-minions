#pragma once
#include <cstdint>
#include <cstring>

namespace CppProject
{
	constexpr uint8_t PREVIEW_FACE_MASK_SCALAR = 128;

	inline uint64_t PreviewFaceWord(const uint8_t* p)
	{
		auto load = [](const uint8_t* ptr) {
			uint64_t word;
			std::memcpy(&word, ptr, sizeof(word));
			return word;
		};
		constexpr uint64_t lanes = 0x0101010101010101ULL;
		const uint64_t center = load(p);
		const uint64_t blocks = (center >> 4) & lanes;
		const uint64_t solid = (center >> 5) & lanes;
		const uint64_t water = (center >> 6) & lanes;
		auto visible = [&](const uint8_t* neighbor, unsigned dir) {
			const uint64_t state = load(neighbor);
			return ((blocks & ~(state >> 5) &
				(solid | ~((state >> 4) | (state >> 6)))) & lanes) << dir;
		};
		return visible(p + 1, 0) | visible(p - 1, 1) |
			visible(p + 256, 2) | visible(p - 256, 3) |
			visible(p + 16, 4) | visible(p - 16, 5) |
			((water & ~blocks) << 7);
	}

	inline void PreviewFaceMasks(const uint8_t* row, uint8_t (&masks)[16])
	{
		const uint64_t lo = PreviewFaceWord(row + 1), hi = PreviewFaceWord(row + 7);
		std::memcpy(masks + 1, &lo, sizeof(lo));
		std::memcpy(masks + 7, &hi, sizeof(hi));
		masks[0] = masks[15] = PREVIEW_FACE_MASK_SCALAR;
	}
}
