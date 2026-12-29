#include "Generated/Scripts.hpp"

#include "Asset/Buffer.hpp"

#include <limits>

namespace CppProject
{
	void buffer_write_string(StringType arg)
	{
		if (Buffer* buf = FindBuffer(global::buffer_current))
		{
			QString str = arg.QStr();
			IntType len = str.length();
			if (!len || buf->pos < 0 || buf->pos > std::numeric_limits<IntType>::max() - len)
				return;

			IntType end = buf->pos + len;
			if (end > buf->data.Size())
			{
				IntType size = buf->data.Size();
				IntType required = size <= std::numeric_limits<IntType>::max() - len ?
					std::max(end, size + len) : end;
				if (!buf->EnsureWritable(required))
					return;
			}

			uchar* dst = buf->data.data + buf->pos;
			for (IntType i = 0; i < len; i++)
				dst[i] = (uchar)str.at(i).unicode();
			buf->pos = end;
		}
	}
}
