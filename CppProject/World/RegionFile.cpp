#include "RegionFile.hpp"
#include "Compress.hpp"

namespace CppProject
{
	bool ReadRegionChunk(const RegionRecord& record, QByteArray& data)
	{
		constexpr IntType maxChunkBytes = 64 * 1024 * 1024;
		if (!record.data || record.size <= 0 || record.size > maxChunkBytes)
			return false;

		if (record.compression == 3)
		{
			data = QByteArray(record.data, record.size);
			return true;
		}

		if (record.compression != 1 && record.compression != 2)
			return false;

		return Gzip::Decompress(record.data, record.size, data, record.compression == 1, maxChunkBytes);
	}
}
