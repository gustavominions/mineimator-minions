#pragma once
#include <algorithm>
#include <array>
#include <cmath>
#include <limits>

namespace CppProject::ShadowClipProbe
{
	struct Range { double lo, hi; };
	using Box=std::array<Range,4>;

	// The domain keeps four float factors and their 64-term sums well below overflow.
	constexpr double domain=16777216.0;
	constexpr double rounding=64.0*std::numeric_limits<float>::epsilon();
	constexpr double underflow=64.0*std::numeric_limits<float>::min();
	constexpr double reassociatedTiny=4*underflow*(4*domain)*(4*domain)*(4*domain);
	static_assert(std::numeric_limits<float>::is_iec559 && std::numeric_limits<double>::is_iec559);

	inline bool Input(double x)
	{
		return std::isfinite(x)&&std::abs(x)<=domain;
	}
	inline double Abs(Range x) { return std::max(std::abs(x.lo),std::abs(x.hi)); }
	inline Range Neg(Range x) { return {-x.hi,-x.lo}; }
	inline Range Widen(Range x,double magnitude)
	{
		const double e=rounding*magnitude+underflow;
		return {std::nextafter(x.lo-e,-std::numeric_limits<double>::infinity()),
			std::nextafter(x.hi+e,std::numeric_limits<double>::infinity())};
	}
	inline Range Scale(Range x,double k)
	{
		return Widen(k>=0?Range{x.lo*k,x.hi*k}:Range{x.hi*k,x.lo*k},Abs(x)*std::abs(k));
	}
	inline Range Add(Range a,Range b)
	{
		return Widen({a.lo+b.lo,a.hi+b.hi},Abs(a)+Abs(b));
	}
	inline bool MatrixInput(const float* m)
	{
		for(int i=0;i<16;++i)if(!Input(m[i]))return false;
		return true;
	}
	inline bool LocalInput(const Box& p)
	{
		for(const auto& x:p)if(!Input(x.lo)||!Input(x.hi)||x.lo>x.hi)return false;
		return true;
	}
	inline Box Mul(const float* m,const Box& p)
	{
		Box out{};
		for(int r=0;r<4;++r)
		{
			double lo=0,hi=0,mag=0;
			for(int c=0;c<4;++c)
			{
				const double k=m[c*4+r];
				lo+=(k>=0?p[c].lo:p[c].hi)*k;
				hi+=(k>=0?p[c].hi:p[c].lo)*k;
				mag+=std::abs(k)*Abs(p[c]);
			}
			out[r]=Widen({lo,hi},mag);
		}
		return out;
	}
	inline bool SeparatedXY(const Box& p)
	{
		return p[0].lo>p[3].hi||p[0].hi< -p[3].hi||
			p[1].lo>p[3].hi||p[1].hi< -p[3].hi;
	}
	inline bool Separated(const Box& p,bool d3d)
	{
		return SeparatedXY(p)||p[2].lo>p[3].hi||p[2].hi<(d3d?0.0:-p[3].hi);
	}

	inline std::array<double,4> AbsMul(const float* m,const std::array<double,4>& p)
	{
		std::array<double,4> out{};
		for(int r=0;r<4;++r)
			for(int c=0;c<4;++c)
				out[r]+=std::abs(double(m[c*4+r]))*p[c];
		return out;
	}

	inline bool SingleView(const Box& local,const float* model,const float* view,const float* projection)
	{
		if(!LocalInput(local)||!MatrixInput(model)||!MatrixInput(view)||!MatrixInput(projection))return false;
		Box world=Mul(model,local);
		world[3]={1,1};
		Box clip=Mul(projection,Mul(view,world));
		// Bound a reassociated finite matrix expression too. Using the absolute
		// expanded sum avoids relying on cancellation or one GPU FMA order.
		std::array<double,4> magnitude{};
		for(int i=0;i<4;++i)magnitude[i]=Abs(local[i])+1;
		auto worldMagnitude=AbsMul(model,magnitude);
		worldMagnitude[3]=1;
		auto clipMagnitude=AbsMul(projection,AbsMul(view,worldMagnitude));
		const std::array<double,4> floorBound{1,1,1,1};
		const auto floorView=AbsMul(view,floorBound);
		const auto floorClip=AbsMul(projection,floorView);
		for(int i=0;i<4;++i)
		{
			// Includes flushed tiny values in each stage and the identity AA multiply.
			const double e=4*rounding*clipMagnitude[i]+4*underflow*(floorClip[i]+1)+reassociatedTiny;
			clip[i].lo=std::nextafter(clip[i].lo-e,-std::numeric_limits<double>::infinity());
			clip[i].hi=std::nextafter(clip[i].hi+e,std::numeric_limits<double>::infinity());
		}
		return SeparatedXY(clip);
	}

	inline bool PointMultiview(const Box& local,const float* model,const float* p,bool d3d,unsigned* masks=nullptr,double* farMargin=nullptr)
	{
		if(!LocalInput(local)||!MatrixInput(model))return false;
		for(int i=0;i<12;++i)if(!Input(p[i]))return false;
		auto world=Mul(model,local);
		const Range x=Add(world[0],{-p[0],-p[0]});
		const Range y=Add(world[1],{-p[1],-p[1]});
		const Range z=Add(world[2],{-p[2],-p[2]});
		bool outside=true;
		for(int face=0;face<6;++face)
		{
			Range vx{},vy{},vz{};
			switch(face)
			{
				case 0:vx=y;vy=z;vz=x;break;
				case 1:vx=Neg(y);vy=z;vz=Neg(x);break;
				case 2:vx=Neg(x);vy=z;vz=y;break;
				case 3:vx=x;vy=z;vz=Neg(y);break;
				case 4:vx=Scale(x,p[8]);vy=Add(Scale(y,p[9]),Scale(z,p[10]));vz=Add(Scale(y,p[11]),Scale(z,p[3]));break;
				case 5:vx=Scale(x,p[8]);vy=Add(Scale(y,-p[9]),Scale(z,p[10]));vz=Add(Scale(y,p[11]),Scale(z,-p[3]));break;
			}
			Box clip={Scale(vx,p[4]),Scale(vy,p[5]),Add(Scale(vz,p[6]),{p[7],p[7]}),vz};
			for(auto& v:clip){v.lo-=reassociatedTiny;v.hi+=reassociatedTiny;}
			if(farMargin)farMargin[face]=clip[2].lo-clip[3].hi;
			if(masks)
			{
				masks[face]=(clip[0].lo>clip[3].hi?1u:0u)|(clip[0].hi< -clip[3].hi?2u:0u)|
					(clip[1].lo>clip[3].hi?4u:0u)|(clip[1].hi< -clip[3].hi?8u:0u)|
					(clip[2].lo>clip[3].hi?16u:0u)|(clip[2].hi<(d3d?0.0:-clip[3].hi)?32u:0u);
				outside&=masks[face]!=0;
			}
			else if(!Separated(clip,d3d))return false;
		}
		return outside;
	}
}
