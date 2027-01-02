#pragma once
#include "ShadowClipIntervalProbe.hpp"

namespace CppProject::ShadowClipProbe
{
	struct Plane
	{
		std::array<double,4> c{}, magnitude{};
	};
	struct FastPass
	{
		Plane faces[6][6]{};
		int faceCount=0, planeCount=0;

		bool Single(const float* view,const float* projection)
		{
			faceCount=planeCount=0;
			if(!MatrixInput(view)||!MatrixInput(projection))return false;
			for(int i=0;i<4;++i)
			{
				const int axis=i/2;
				const double direction=i%2?-1:1;
				auto& p=faces[0][i];p={};
				for(int c=0;c<4;++c)
				{
					for(int r=0;r<4;++r)
					{
						const double axisValue=projection[r*4+axis],wValue=projection[r*4+3],v=view[c*4+r];
						p.c[c]+=(direction*axisValue-wValue)*v;
						p.magnitude[c]+=(std::abs(axisValue)+std::abs(wValue))*std::abs(v);
					}
				}
			}
			faceCount=1;planeCount=4;
			return true;
		}
		bool Point(const float* p,bool d3d)
		{
			faceCount=planeCount=0;
			for(int i=0;i<12;++i)if(!Input(p[i]))return false;
			const double face[6][3][3]={
				{{0,1,0},{0,0,1},{1,0,0}},
				{{0,-1,0},{0,0,1},{-1,0,0}},
				{{-1,0,0},{0,0,1},{0,1,0}},
				{{1,0,0},{0,0,1},{0,-1,0}},
				{{p[8],0,0},{0,p[9],p[10]},{0,p[11],p[3]}},
				{{p[8],0,0},{0,-p[9],p[10]},{0,p[11],-p[3]}}
			};
			for(int f=0;f<6;++f)
				for(int i=0;i<6;++i)
				{
					const int axis=i/2;
					const double direction=i%2?-1:1;
					const double scale=p[4+axis];
					const double w=(d3d&&i==5)?0:1;
					auto& plane=faces[f][i];
					plane.c[3]=axis==2?direction*p[7]:0;
					plane.magnitude[3]=std::abs(plane.c[3]);
					for(int c=0;c<3;++c)
					{
						plane.c[c]=direction*scale*face[f][axis][c]-w*face[f][2][c];
						plane.magnitude[c]=std::abs(scale)*std::abs(face[f][axis][c])+w*std::abs(face[f][2][c]);
						plane.c[3]-=plane.c[c]*p[c];
						plane.magnitude[3]+=plane.magnitude[c]*std::abs(double(p[c]));
					}
				}
			faceCount=6;planeCount=6;
			return true;
		}
	};

	inline bool FastReject(const Box& local,const float* model,const FastPass& pass,unsigned* masks=nullptr,double* farMargin=nullptr)
	{
		if(!pass.faceCount || !LocalInput(local) || !MatrixInput(model))return false;
		std::array<double,3> center{},extent{},magnitude{};
		for(int r=0;r<3;++r)
		{
			center[r]=model[12+r];
			magnitude[r]=std::abs(double(model[12+r]));
			for(int c=0;c<3;++c)
			{
				const double k=model[c*4+r],a=std::abs(k);
				center[r]+=k*(local[c].lo+local[c].hi)*0.5;
				extent[r]+=a*(local[c].hi-local[c].lo)*0.5;
				magnitude[r]+=a*(Abs(local[c])+1);
			}
			extent[r]+=rounding*magnitude[r]+underflow;
		}
		bool allOutside=true;
		for(int face=0;face<pass.faceCount;++face)
		{
			bool outside=false;
			if(masks)masks[face]=0;
			for(int plane=0;plane<pass.planeCount;++plane)
			{
				const auto& p=pass.faces[face][plane];
				double lower=p.c[3],absSum=p.magnitude[3];
				for(int c=0;c<3;++c)
				{
					lower+=p.c[c]*center[c]-std::abs(p.c[c])*extent[c];
					absSum+=p.magnitude[c]*(magnitude[c]+1);
				}
				// Bounds the expanded signed clip expression independent of float
				// association/FMA and includes possible FTZ in all four factors.
				const double margin=lower-(4*rounding*absSum+reassociatedTiny);
				if(farMargin&&plane==4)farMargin[face]=margin;
				if(margin>0)
				{
					outside=true;
					if(masks)masks[face]|=1u<<plane;
					else break;
				}
			}
			if(masks)allOutside&=outside;
			else if(!outside)return false;
		}
		return allOutside;
	}
}
