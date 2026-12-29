#pragma once
#include "Common.hpp"
#include <QByteArray>
#include <limits>
#include <new>

namespace CppProject
{
	// Heap storage wrapper
	template <typename T> struct Heap
	{
		Heap(IntType initialSize = 0)
		{
			if (initialSize)
				Alloc(initialSize);
		};

		Heap(const Heap<T>& other)
		{
			Copy(other, other.size);
		}

		~Heap()
		{
			free(data);
		}

		inline Heap<T>& operator=(const Heap<T>& heap)
		{
			Copy(heap, heap.size);
			return *this;
		}

		inline Heap<T>& operator=(const QByteArray& byteArray)
		{
			Copy(byteArray, byteArray.size());
			return *this;
		}

		inline T& operator[](IntType index)
		{
		#if DEBUG_MODE
			if (index < 0 || index >= size)
				FATAL("Heap []: Invalid index " + NumStr(index));
		#endif
			return data[index];
		}

		inline const T& Value(IntType index) const
		{
		#if DEBUG_MODE
			if (index < 0 || index >= size)
				FATAL("Heap []: Invalid index " + NumStr(index));
		#endif
			return data[index];
		}

		inline const T* Data() const
		{
			return data;
		}

		inline IntType Size() const
		{
			return size;
		}

		inline IntType SizeInBytes() const
		{
			return size * sizeof(T);
		}

		inline void Copy(const Heap<T>& heap, IntType size, IntType srcOffset = 0, IntType dstOffset = 0)
		{
			IntType newSize = std::max(this->size, dstOffset + size);
			if (newSize > this->size)
				Alloc(newSize);
			
			if (size > 0)
				memmove(data + dstOffset, heap.Data() + srcOffset, size * sizeof(T));
			
			this->size = newSize;
		}

		inline void Copy(const QByteArray& byteArray, IntType size, IntType srcOffset = 0, IntType dstOffset = 0)
		{
			IntType newSize = std::max(this->size, dstOffset + size);
			if (newSize > this->size)
				Alloc(newSize);
			
			if (size > 0)
				memcpy(data + dstOffset, byteArray.constData() + srcOffset, size * sizeof(T));
			
			this->size = newSize;
		}

		inline void Alloc(IntType size, BoolType clear = true)
		{
			if (size < 0 || size > std::numeric_limits<IntType>::max() / IntType(sizeof(T)) ||
				uint64_t(size) > std::numeric_limits<size_t>::max() / sizeof(T))
				throw std::bad_array_new_length();

			if (!size)
			{
				FreeData();
				return;
			}

			size_t sizeBytes = this->size * sizeof(T);
			size_t newSizeBytes = size * sizeof(T);

			T* allocated = (T*)realloc(data, newSizeBytes);
			if (!allocated)
				throw std::bad_alloc();
			data = allocated;

			if (size > this->size && clear)
				memset(data + this->size, 0, newSizeBytes - sizeBytes);
			
			this->size = size;
		}

		inline void Write(IntType index, const T& value)
		{
			data[index] = value;
		}

		inline void Erase(IntType index)
		{
			memset(data + index, 0, sizeof(T));
		}

		inline void Reset()
		{
			size = 0;
		}

		inline void FreeData()
		{
			free(data);
			
			data = nullptr;
			size = 0;
		}

		T* data = nullptr;
		IntType size = 0;
	};
}