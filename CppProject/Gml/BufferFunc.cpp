#include "Generated/GmlFunc.hpp"
#include "Generated/Scripts.hpp"

#include "Asset/Buffer.hpp"
#include "Asset/Surface.hpp"

#include <cstring>
#include <limits>

namespace CppProject
{
	void buffer_copy(IntType src, IntType srcOffset, IntType size, IntType dst, IntType dstOffset)
	{
		Buffer* srcBuf = FindBuffer(src);
		Buffer* dstBuf = FindBuffer(dst);
		if (!srcBuf || !dstBuf || size <= 0 || srcOffset < 0 || dstOffset < 0 ||
			srcOffset > srcBuf->data.Size() - size ||
			dstOffset > std::numeric_limits<IntType>::max() - size)
			return;

		IntType end = dstOffset + size;
		if (!dstBuf->EnsureWritable(end))
			return;

		memmove(dstBuf->data.data + dstOffset, srcBuf->data.data + srcOffset, size);
	}

	IntType buffer_create(IntType size, IntType type, IntType align)
	{
		if (size < 0 || align <= 0)
			return -1;

		return (new Buffer(size, type == buffer_grow, align))->id;
	}

	IntType buffer_create_from_vertex_buffer(IntType, IntType, IntType)
	{
		// Unused
		return 0;
	}

	void buffer_delete(IntType id)
	{
		if (Buffer* buf = FindBuffer(id))
			delete buf;
	}

	void buffer_fill(IntType id, IntType offset, IntType type, VarType value, IntType size)
	{
		if (Buffer* buf = FindBuffer(id))
		{
			IntType dataSize = buf->GetDataSize(type);
			if (!dataSize || offset < 0 || size < dataSize ||
				offset > std::numeric_limits<IntType>::max() - size)
				return;

			IntType end = offset + size;
			IntType pos = offset;
			while (pos <= end - dataSize)
			{
				IntType padding = pos % buf->align ? buf->align - pos % buf->align : 0;
				if (padding > end - pos - dataSize || !buf->WriteVar(type, value, pos))
					break;
			}
		}
	}

	IntType buffer_get_size(IntType id)
	{
		if (Buffer* buf = FindBuffer(id))
			return buf->data.Size();
		
		return 0;
	}

	void buffer_get_surface(IntType buffer, IntType surface, IntType)
	{
		if (Buffer* buf = FindBuffer(buffer))
		{
			if (Surface* surf = FindSurface(surface))
			{
				if (!surf->frameBuffer || surf->size.isEmpty())
				{
					buf->Resize(0);
					buf->pos = 0;
					return;
				}

				IntType pixels = IntType(surf->size.width()) * surf->size.height();
				if (pixels > std::numeric_limits<int>::max() / 4 || !GFX)
					return;

				GFX->SubmitBatch();
				buf->Resize(pixels * 4, false);
				buf->pos = std::min(buf->pos, buf->data.Size());
				surf->frameBuffer->CopyColorData(buf->data.data);
			}
		}
	}

	IntType buffer_load(StringType file)
	{
		if (QFile::exists(file))
		{
			Buffer* buf = new Buffer(file);
			if (buf->data.Size())
				return buf->id;
			else
				delete buf;
		}
		
		return -1;
	}

	VarType buffer_peek(IntType id, IntType offset, IntType type)
	{
		if (Buffer* buf = FindBuffer(id))
			return buf->ReadVar(type, offset);
		
		return VarType();
	}

	void buffer_poke(IntType id, IntType offset, IntType type, VarType value)
	{
		if (Buffer* buf = FindBuffer(id))
			buf->WriteVar(type, value, offset);
	}

	VarType buffer_read(IntType id, IntType type)
	{
		if (Buffer* buf = FindBuffer(id))
			return buf->ReadVar(type, buf->pos);

		return VarType();
	}

	void buffer_resize(IntType id, IntType newSize)
	{
		if (Buffer* buf = FindBuffer(id))
		{
			if (newSize < 0)
				return;
			buf->Resize(newSize);
			buf->pos = std::min(buf->pos, newSize);
		}
	}

	BoolType buffer_save(IntType id, StringType file)
	{
		if (Buffer* buf = FindBuffer(id))
			return buf->Save(file);
		return false;
	}

	void buffer_seek(IntType id, IntType base, IntType offset)
	{
		if (Buffer* buf = FindBuffer(id))
		{
			IntType start;
			if (base == buffer_seek_start)
				start = 0;
			else if (base == buffer_seek_relative)
				start = buf->pos;
			else if (base == buffer_seek_end)
				start = buf->data.Size();
			else
				return;

			if (offset < -start || offset > std::numeric_limits<IntType>::max() - start)
				return;
			buf->pos = start + offset;
		}
	}

	IntType buffer_tell(IntType id)
	{
		if (Buffer* buf = FindBuffer(id))
			return buf->pos;
		
		return -1;
	}

	IntType buffer_write(IntType id, IntType type, VarType value)
	{
		if (Buffer* buf = FindBuffer(id))
			if (buf->WriteVar(type, value, buf->pos))
				return 0;
		
		return -1;
	}
}
