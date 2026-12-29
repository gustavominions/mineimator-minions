#include "Buffer.hpp"

#include "Generated/GmlFunc.hpp"

#include <cstring>
#include <limits>
#include <QSaveFile>

namespace CppProject
{
	Buffer::Buffer(StringType filename) : Asset(ID_Buffer)
	{
		QFile readFile(filename);
		if (readFile.open(QFile::ReadOnly))
			data = readFile.readAll();
		capacity = data.Size();
	}

	Buffer::Buffer(IntType size, BoolType grow, IntType align) : Asset(ID_Buffer)
	{
		Resize(std::max(IntType(0), size));
		this->grow = grow;
		this->align = std::max(IntType(1), align);
	}

	BoolType Buffer::WriteVar(int type, VarType var, IntType& pos)
	{
		IntType dataSize = GetDataSize(type);
		if (pos < 0 || !dataSize)
			return false;

		IntType padding = pos % align ? align - pos % align : 0;
		if (pos > std::numeric_limits<IntType>::max() - padding - dataSize)
			return false;

		IntType start = pos + padding;
		if (!EnsureWritable(start + dataSize))
			return false;

		pos = start;

		// Write bytes
		switch (type)
		{
			case buffer_u8:
			{
				uint8_t dat = (uint8_t)var.ToInt();
				memcpy(data.data + pos, &dat, sizeof(dat));
				pos++;
				break;
			}

			case buffer_s8:
			{
				data.data[pos] = (int8_t)var.ToInt();
				pos++;
				break;
			}

			case buffer_u16:
			{
				uint16_t dat = (uint16_t)var.ToInt();
				memcpy(data.data + pos, &dat, sizeof(dat));
				pos += 2;
				break;
			}

			case buffer_s16:
			{
				int16_t dat = (int16_t)var.ToInt();
				memcpy(data.data + pos, &dat, sizeof(dat));
				pos += 2;
				break;
			}

			case buffer_u32:
			{
				uint32_t dat = (uint32_t)var.ToInt();
				memcpy(data.data + pos, &dat, sizeof(dat));
				pos += 4;
				break;
			}

			case buffer_s32:
			{
				int32_t dat = (int32_t)var.ToInt();
				memcpy(data.data + pos, &dat, sizeof(dat));
				pos += 4;
				break;
			}

			case buffer_f32:
			{
				float dat = (float)var.ToReal();
				memcpy(data.data + pos, &dat, sizeof(dat));
				pos += 4;
				break;
			}

			case buffer_f64:
			{
				double dat = (double)var.ToReal();
				memcpy(data.data + pos, &dat, sizeof(dat));
				pos += 8;
				break;
			}
		}

		return true;
	}
	
	VarType Buffer::ReadVar(int type, IntType& pos)
	{
		IntType dataSize = GetDataSize(type);
		if (!dataSize || pos < 0 || pos > data.Size() - dataSize)
			return 0;

		switch (type)
		{
			case buffer_u8:
			{
				uint8_t dat;
				memcpy(&dat, data.data + pos, sizeof(dat));
				pos++;
				return VarType((IntType)dat);
			}

			case buffer_s8:
			{
				int8_t dat = data.Value(pos);
				pos++;
				return VarType((IntType)dat);
			}

			case buffer_u16:
			{
				uint16_t dat;
				memcpy(&dat, data.data + pos, sizeof(dat));
				pos += 2;
				return VarType((IntType)dat);
			}

			case buffer_s16:
			{
				int16_t dat;
				memcpy(&dat, data.data + pos, sizeof(dat));
				pos += 2;
				return VarType((IntType)dat);
			}

			case buffer_u32:
			{
				uint32_t dat;
				memcpy(&dat, data.data + pos, sizeof(dat));
				pos += 4;
				return VarType((IntType)dat);
			}

			case buffer_s32:
			{
				int32_t dat;
				memcpy(&dat, data.data + pos, sizeof(dat));
				pos += 4;
				return VarType((IntType)dat);
			}

			case buffer_f32:
			{
				float dat;
				memcpy(&dat, data.data + pos, sizeof(dat));
				pos += 4;
				return VarType((RealType)dat);
			}

			case buffer_f64:
			{
				double dat;
				memcpy(&dat, data.data + pos, sizeof(dat));
				pos += 8;
				return VarType((RealType)dat);
			}
		}

		return 0;
	}

	BoolType Buffer::EnsureWritable(IntType end)
	{
		IntType oldSize = data.Size();
		if (end <= oldSize)
			return true;
		if (!grow)
			return false;

		if (end > capacity)
		{
			IntType extra = std::max(IntType(64), capacity / 2);
			IntType next = capacity > std::numeric_limits<IntType>::max() - extra ?
				end : std::max(end, capacity + extra);
			data.Alloc(next, false);
			capacity = next;
		}

		memset(data.data + oldSize, 0, end - oldSize);
		data.size = end;
		return true;
	}

	void Buffer::Resize(IntType size, BoolType clear)
	{
		data.Alloc(size, clear);
		capacity = size;
	}

	BoolType Buffer::Save(StringType filename)
	{
		QSaveFile file(filename.QStr());
		if (!file.open(QFile::WriteOnly) ||
			file.write((const char*)data.Data(), data.Size()) != data.Size() ||
			!file.commit())
		{
			WARNING("Could not save buffer to " + filename.QStr() + ": " + file.errorString());
			return false;
		}
		return true;
	}

	IntType Buffer::GetDataSize(int type)
	{
		switch (type)
		{
			case buffer_u8:		return 1;
			case buffer_s8:		return 1;
			case buffer_u16:	return 2;
			case buffer_s16:	return 2;
			case buffer_u32:	return 4;
			case buffer_s32:	return 4;
			case buffer_f32:	return 4;
			case buffer_f64:	return 8;
		}

		return 0;
	}
}
