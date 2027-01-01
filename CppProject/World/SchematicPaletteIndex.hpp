#pragma once
#include "World/World.hpp"
#include <QHash>
#include <algorithm>

namespace CppProject
{
	struct SchematicSectionPaletteIndex
	{
		static quint64 Key(const BuilderState& state)
		{
			return (quint64(state.blockId)<<17)|(quint64(state.stateId)<<1)|quint64(state.waterlogged);
		}
		IntType Add(Section* section,const BuilderState& state)
		{
			auto& palette=section->builder.palette;
			if(!ready)
			{
				if(palette.Size()<64 || ++queries<64 || section->builder.sizeTotal>SECTION_SIZE3 || palette.Size()>SECTION_SIZE3)
					return section->AddBuilderState(state);
				index.reserve(int(std::min<IntType>(section->builder.sizeTotal,palette.Size()*2)));
				for(IntType i=0;i<palette.Size();++i)
					index.insert(Key(palette.Value(i)),i);
				ready=true;
			}
			const quint64 key=Key(state);
			const auto found=index.constFind(key);
			if(found!=index.constEnd())
				return found.value();
			const IntType position=palette.Size();
			palette.Append(state);
			index.insert(key,position);
			return position;
		}
	private:
		QHash<quint64,IntType> index;
		IntType queries=0;
		bool ready=false;
	};
}
