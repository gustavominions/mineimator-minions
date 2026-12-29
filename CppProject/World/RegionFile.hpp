#pragma once
#include <cstddef>
#include <cstdint>

class QByteArray;
class QString;

namespace CppProject
{
	struct RegionRecord
	{
		enum Status { EMPTY, VALID, INVALID };

		const char* data = nullptr;
		int size = 0, slot = 0;
		uint8_t compression = 0;
		bool external = false;
	};

	struct RegionLocation
	{
		size_t offset;
		uint32_t capacity;
	};

	inline RegionRecord::Status ReadRegionLocation(const char* data, size_t size, int slot, RegionLocation& location)
	{
		if (!data || size < 8192 || slot < 0 || slot >= 1024)
			return RegionRecord::INVALID;

		const uint8_t* header = reinterpret_cast<const uint8_t*>(data + slot * 4);
		uint32_t sector = (uint32_t(header[0]) << 16) | (uint32_t(header[1]) << 8) | header[2];
		if (!sector && !header[3])
			return RegionRecord::EMPTY;

		uint64_t offset = uint64_t(sector) * 4096;
		if (sector < 2 || !header[3] || offset > size - 5)
			return RegionRecord::INVALID;

		location = { size_t(offset), uint32_t(header[3]) * 4096 - 4 };
		return RegionRecord::VALID;
	}

	inline RegionRecord::Status ReadRegionRecordHeader(const char* data, size_t size, int slot, const RegionLocation& location, RegionRecord& record)
	{
		const uint8_t* chunk = reinterpret_cast<const uint8_t*>(data);
		uint32_t length = (uint32_t(chunk[0]) << 24) | (uint32_t(chunk[1]) << 16) | (uint32_t(chunk[2]) << 8) | chunk[3];
		if (!length || length > size - location.offset - 4 || length > location.capacity)
			return RegionRecord::INVALID;

		uint8_t compression = chunk[4] & 127;
		bool external = (chunk[4] & 128) != 0;
		if (compression < 1 || compression > 4 || external != (length == 1))
			return RegionRecord::INVALID;

		record.data = nullptr;
		record.size = int(length - 1);
		record.slot = slot;
		record.compression = compression;
		record.external = external;
		return RegionRecord::VALID;
	}

	inline RegionRecord::Status ReadRegionRecord(const char* data, size_t size, int slot, RegionRecord& record)
	{
		RegionLocation location;
		RegionRecord::Status status = ReadRegionLocation(data, size, slot, location);
		if (status != RegionRecord::VALID)
			return status;

		status = ReadRegionRecordHeader(data + location.offset, size, slot, location, record);
		if (status == RegionRecord::VALID && !record.external)
			record.data = data + location.offset + 5;
		return status;
	}

	template<typename Buffer, typename ReadAt>
	RegionRecord::Status ReadSparseRegionRecord(const char* header, size_t size, int slot, RegionRecord& record, Buffer& payload, ReadAt readAt)
	{
		RegionLocation location;
		RegionRecord::Status status = ReadRegionLocation(header, size, slot, location);
		if (status != RegionRecord::VALID)
			return status;

		char prefix[5];
		if (!readAt(location.offset, prefix, sizeof(prefix)))
			return RegionRecord::INVALID;
		status = ReadRegionRecordHeader(prefix, size, slot, location, record);
		if (status != RegionRecord::VALID || record.external)
			return status;

		payload.resize(record.size);
		if (!readAt(location.offset + 5, payload.data(), size_t(record.size)))
			return RegionRecord::INVALID;

		record.data = payload.data();
		return RegionRecord::VALID;
	}

	bool ReadRegionChunk(const RegionRecord& record, QByteArray& data);
	bool ReadRegionChunk(const RegionRecord& record, QByteArray& data, const QString& regionFile, int64_t regionX, int64_t regionZ);
}
