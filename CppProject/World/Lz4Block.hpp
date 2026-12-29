#pragma once
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <utility>
#include "lz4.h"
#define XXH_INLINE_ALL
#include "common/xxhash.h"

namespace CppProject
{
	inline uint32_t Lz4BlockRead32(const uint8_t* p)
	{
		return uint32_t(p[0]) | uint32_t(p[1]) << 8 | uint32_t(p[2]) << 16 | uint32_t(p[3]) << 24;
	}

	template<class Buffer>
	bool ReadLz4BlockStream(const char* source, size_t size, Buffer& output, size_t maxBytes)
	{
		if (!source || size > maxBytes || maxBytes > 0x7fffffff)
			return false;

		const auto* p = reinterpret_cast<const uint8_t*>(source);
		Buffer decoded;
		while (size >= 21)
		{
			if (std::memcmp(p, "LZ4Block", 8) != 0)
				return false;

			const unsigned method = p[8] & 0xf0;
			const unsigned limit = 1u << (10 + (p[8] & 15));
			const uint32_t compressed = Lz4BlockRead32(p + 9);
			const uint32_t original = Lz4BlockRead32(p + 13);
			const uint32_t checksum = Lz4BlockRead32(p + 17);
			p += 21;
			size -= 21;

			if (method != 0x10 && method != 0x20)
				return false;

			if (!compressed || !original)
			{
				if (method != 0x10 || compressed || original || checksum || size)
					return false;
				output = std::move(decoded);
				return true;
			}

			const size_t offset = decoded.size();
			if (original > limit || compressed > size || original > maxBytes - offset ||
				(method == 0x10 && compressed != original))
				return false;

			decoded.resize(offset + original);
			char* dest = decoded.data() + offset;
			if (method == 0x10)
				std::memcpy(dest, p, original);
			else if (LZ4_decompress_safe(reinterpret_cast<const char*>(p), dest, int(compressed), int(original)) != int(original))
				return false;

			const uint32_t hash = XXH32(dest, original, 0x9747b28c);
			if (checksum != hash && checksum != (hash & 0x0fffffff))
				return false;

			p += compressed;
			size -= compressed;
		}
		return false;
	}
}
