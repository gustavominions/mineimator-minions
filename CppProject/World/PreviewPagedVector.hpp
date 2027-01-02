#pragma once
#include "Heap.hpp"
#include <memory>
#include <vector>
#include <type_traits>

namespace CppProject
{
	template<typename T> struct PreviewPagedVector
	{
		static_assert(std::is_trivially_copyable_v<T>);
		Heap<T> heap;
		IntType size=0;

		T* Reserve(IntType count,IntType initial)
		{
			if(write && remaining>=count)
				return write;

			if(!heap.Size())
			{
				heap.Alloc(std::max(count,initial),false);
				totalCapacity=heap.Size();
				write=heap.data;remaining=heap.Size();
				return write;
			}
			if(!write)
			{
				totalCapacity=heap.Size();
				write=heap.data;remaining=heap.Size();
				if(remaining>=count)return write;
			}

			if(!active)firstUsed=heap.Size()-remaining;
			else pages[active-1]->used=pages[active-1]->heap.Size()-remaining;

			if(active==IntType(pages.size()))
			{
				const IntType limit=std::numeric_limits<IntType>::max()/IntType(sizeof(T));
				if(totalCapacity>limit-count)throw std::bad_array_new_length();
				const IntType target=std::max(initial,totalCapacity>limit/2?limit:totalCapacity*2);
				const IntType next=std::max(count,target-totalCapacity);
				auto page=std::make_unique<Page>();
				page->heap.Alloc(next,false);
				pages.emplace_back(std::move(page));
				totalCapacity+=next;
			}

			auto& page=*pages[active++];
			write=page.heap.data;remaining=page.heap.Size();
			return write;
		}

		void Commit(IntType count)
		{
			write+=count;remaining-=count;size+=count;
		}

		IntType Size() const {return size;}
		IntType SizeInBytes() const {return size*sizeof(T);}
		IntType Capacity() const {return totalCapacity;}

		template<typename Visit> void ForEachPage(Visit visit) const
		{
			if(!size)return;
			const IntType first=active?firstUsed:heap.Size()-remaining;
			if(first)visit(heap.Data(),first);
			for(IntType n=0;n<active;++n)
			{
				const auto& page=*pages[n];
				const IntType count=n+1==active?page.heap.Size()-remaining:page.used;
				if(count)visit(page.heap.Data(),count);
			}
		}

		const T& Value(IntType index) const
		{
			const IntType first=active?firstUsed:heap.Size()-remaining;
			if(index<first)return heap.Value(index);
			index-=first;
			for(IntType n=0;n<active;++n)
			{
				const auto& page=*pages[n];
				const IntType count=n+1==active?page.heap.Size()-remaining:page.used;
				if(index<count)return page.heap.Value(index);
				index-=count;
			}
			throw QString("invalid preview page index");
		}

		void Reset()
		{
			size=active=firstUsed=0;
			write=heap.data;remaining=heap.Size();
		}

		void Clear()
		{
			std::vector<std::unique_ptr<Page>>{}.swap(pages);heap.FreeData();totalCapacity=0;Reset();
		}

	private:
		struct Page {Heap<T> heap;IntType used=0;};
		std::vector<std::unique_ptr<Page>> pages;
		T* write=nullptr;
		IntType remaining=0,totalCapacity=0,firstUsed=0,active=0;
	};
}
