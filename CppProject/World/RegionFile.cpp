#include "RegionFile.hpp"
#include "Compress.hpp"
#include "Lz4Block.hpp"

namespace CppProject
{
	static constexpr IntType maxChunkBytes = 64 * 1024 * 1024;

	bool ReadRegionChunk(const RegionRecord& record, QByteArray& data)
	{
		if (record.external || !record.data || record.size <= 0 || record.size > maxChunkBytes)
			return false;

		if (record.compression == 3)
		{
			data = QByteArray(record.data, record.size);
			return true;
		}

		if (record.compression == 4)
			return ReadLz4BlockStream(record.data, record.size, data, maxChunkBytes);

		if (record.compression != 1 && record.compression != 2)
			return false;

		return Gzip::Decompress(record.data, record.size, data, record.compression == 1, maxChunkBytes);
	}

	bool ReadRegionChunk(const RegionRecord& record, QByteArray& data, const QString& regionFile, int64_t regionX, int64_t regionZ)
	{
		if (!record.external)
			return ReadRegionChunk(record, data);

		if (regionFile.isEmpty() || record.slot < 0 || record.slot >= 1024 || record.compression < 1 || record.compression > 4 ||
			regionX < std::numeric_limits<int32_t>::min() || regionX > std::numeric_limits<int32_t>::max() ||
			regionZ < std::numeric_limits<int32_t>::min() || regionZ > std::numeric_limits<int32_t>::max())
			return false;

		int64_t chunkX = regionX * 32 + (record.slot & 31);
		int64_t chunkZ = regionZ * 32 + (record.slot >> 5);
		if (chunkX < std::numeric_limits<int32_t>::min() || chunkX > std::numeric_limits<int32_t>::max() ||
			chunkZ < std::numeric_limits<int32_t>::min() || chunkZ > std::numeric_limits<int32_t>::max())
			return false;

		QString name = QString("c.%1.%2.mcc").arg(qint64(chunkX)).arg(qint64(chunkZ));
		QFileInfo info(QDir(QFileInfo(regionFile).absolutePath()).filePath(name));
		if (!info.isFile() || info.isSymLink() || info.size() <= 0 || info.size() > maxChunkBytes)
			return false;

		QFile file(info.absoluteFilePath());
		if (!file.open(QFile::ReadOnly))
			return false;

		qint64 size = file.size();
		if (size <= 0 || size > maxChunkBytes)
			return false;

		QByteArray payload = file.read(size);
		if (payload.size() != size || file.size() != size)
			return false;

		if (record.compression == 3)
		{
			data = std::move(payload);
			return true;
		}

		if (record.compression == 4)
			return ReadLz4BlockStream(payload.constData(), payload.size(), data, maxChunkBytes);

		return Gzip::Decompress(payload.constData(), payload.size(), data, record.compression == 1, maxChunkBytes);
	}
}
