#pragma once
#include "Function/PackReloadProfile.hpp"
#include "Asset/Surface.hpp"
#include <QCryptographicHash>
#include <QByteArray>
#include <QImage>
#include <array>
#include <cstdio>

namespace CppProject::PackReloadViewProbe
{
	enum Role { Main, Second, Library, Resource, Bench, Other, Count };
	inline constexpr const char* names[]={"main","second","library","resource","bench","other"};
	struct Sample
	{
		QByteArray hash;
		int width=0,height=0,renderer=0,samples=0;
		qint64 camera=0;
		double marker=0;
		bool complete=false,varied=false;
	};
	struct Record
	{
		qint64 count=0,ns=0,captured=0,changed=0;
		Sample first,last;
	};
	inline std::array<std::array<Record,Count>,4> records{};
	inline bool capture=false;
	inline void Reset(bool takeImages)
	{
		records={};capture=takeImages;
	}
	inline bool Active(){return PackReloadProfile::enabled;}
	inline bool Matches(const Sample& a,const Sample& b)
	{
		return !a.hash.isEmpty() && !b.hash.isEmpty() && a.width==b.width && a.height==b.height && a.hash==b.hash;
	}
	inline void Observe(Role role,qint64 ns,int renderer,qint64 camera,double marker,int samples,bool complete,Surface* surface)
	{
		if(!Active())return;
		const auto& m=PackReloadProfile::milestones;
		const int row=m[2]>=0?3:m[1]>=0?2:m[0]>=0?1:0;
		auto& record=records[row][role];
		++record.count;record.ns+=ns;
		if(!capture || row<2 || !surface || surface->size.isEmpty() ||
			qint64(surface->size.width())*surface->size.height()>16000000)return;
		const QImage image=surface->ToImage();
		if(image.isNull()||image.format()!=QImage::Format_RGBA8888||image.bytesPerLine()!=4*image.width())return;
		QCryptographicHash hash(QCryptographicHash::Sha256);
		Sample next;
		next.width=image.width();next.height=image.height();next.renderer=renderer;next.camera=camera;
		next.marker=marker;next.samples=samples;next.complete=complete;
		const uchar* first=image.constBits();
		for(int y=0;y<image.height();++y)
		{
			const uchar* data=image.constScanLine(y);
			hash.addData(reinterpret_cast<const char*>(data),image.bytesPerLine());
			if(!next.varied)for(int x=0;x<image.width();++x)
				if(data[x*4]!=first[0]||data[x*4+1]!=first[1]||data[x*4+2]!=first[2]||data[x*4+3]!=first[3])
				{next.varied=true;break;}
		}
		next.hash=hash.result().toHex();
		if(record.captured==0)record.first=next;
		else if(!Matches(record.last,next))++record.changed;
		record.last=next;++record.captured;
	}
	inline void Report(int c,int trial)
	{
		for(int row=0;row<4;++row)for(int col=0;col<Count;++col)
		{
			const auto& r=records[row][col];
			std::fprintf(stderr,"PACK_VIEW_COUNT case=%d trial=%d interval=%d role=%s calls=%lld ns=%lld captured=%lld changed=%lld\n",
				c,trial,row,names[col],static_cast<long long>(r.count),static_cast<long long>(r.ns),static_cast<long long>(r.captured),static_cast<long long>(r.changed));
			if(!r.captured)continue;
			for(const auto* s:{&r.first,&r.last})
				std::fprintf(stderr,"PACK_VIEW_IMAGE case=%d trial=%d interval=%d role=%s edge=%s width=%d height=%d renderer=%d camera=%lld marker=%.9f samples=%d complete=%d varied=%d hash=%s\n",
					c,trial,row,names[col],s==&r.first?"first":"last",s->width,s->height,s->renderer,static_cast<long long>(s->camera),s->marker,s->samples,s->complete,s->varied,s->hash.constData());
		}
	}
}
