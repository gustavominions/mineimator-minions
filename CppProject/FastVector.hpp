#pragma once
#include "Heap.hpp"
#include <type_traits>
#include <functional>

namespace CppProject
{
	// Fast vector optimized for speed over memory usage.
	// The stored data must have 0 data as its default state.
	template <typename T> struct FastVector
	{
		FastVector(IntType size = 0)
		{
			if (size)
				heap.Alloc(size);
		}

		FastVector(const FastVector<T>& vec)
		{
			*this = vec;
		}

		inline FastVector<T>& operator=(const FastVector<T>& vec)
		{
			if (this == &vec || (!size && !vec.size))
				return *this;

			if constexpr (std::is_trivially_copyable_v<T>)
				heap.Copy(vec.heap, vec.size);
			else
			{
				DiscardTail(vec.size);
				Alloc(vec.size);
				for (IntType i = 0; i < vec.size; i++)
					heap.data[i] = vec.Value(i);
			}
			size = vec.size;

			return *this;
		}

		inline FastVector<T>& operator=(std::initializer_list<T> list)
		{
			DiscardTail(list.size());
			Alloc(list.size());
			size = 0;
			for (const T& value : list)
				Append(value);

			return *this;
		}

		inline T& operator[](IntType index)
		{
		#if DEBUG_MODE
			if (index < 0 || index >= size)
				FATAL("Heap []: Invalid index " + NumStr(index));
		#endif
			return heap.data[index];
		}

		inline const T& Value(IntType index) const
		{
		#if DEBUG_MODE
			if (index < 0 || index >= size)
				FATAL("Heap []: Invalid index " + NumStr(index));
		#endif
			return heap.data[index];
		}

		inline const T* Data() const
		{
			return heap.data;
		}

		inline IntType Size() const
		{
			return size;
		}

		inline IntType SizeInBytes() const
		{
			return size * sizeof(T);
		}

		inline void Alloc(IntType size)
		{
			if (heap.Size() < size)
				heap.Alloc(size);
		}

		inline void Resize(IntType size)
		{
			Alloc(size);

			this->size = size;
		}

		inline IntType Append(const T& value)
		{
			const T* source = &value;
			if (size >= heap.size)
			{
				IntType ownIndex = -1;
				std::less<const T*> less;
				if (heap.data && !less(source, heap.data) && less(source, heap.data + size))
					ownIndex = source - heap.data;

				heap.Alloc(std::max(IntType(1), (IntType)ceilf(heap.Size() * 1.25)));
				if (ownIndex >= 0)
					source = heap.data + ownIndex;
			}

			heap.data[size] = *source;
			
			return size++;
		}

		inline void Remove(IntType index)
		{
			heap.Erase(index);
		}

		inline void Trim()
		{
			if (heap.size > size)
				heap.Alloc(size);
		}

		inline void Reset()
		{
			// Reset without clearing data, this assumes the data has been cleared manually
			size = 0;
		}

		inline void Clear()
		{
			heap.FreeData();
			size = 0;
		}

		inline void DiscardTail(IntType count)
		{
			for (IntType i = count; i < size; i++)
			{
				if constexpr (!std::is_trivially_destructible_v<T>)
					heap.data[i].~T();
				heap.Erase(i);
			}
		}

		Heap<T> heap;
		IntType size = 0;
	};
}