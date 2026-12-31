#include "Render/HdrExrWriter.hpp"
#include "legacy_exr.hpp"
#include <algorithm>
#include <cassert>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <limits>
#include <vector>
#include <utility>
using namespace CppProject;

template<class T, class A, class B>
void compare(const char* label, int w, int h, const std::vector<T>& src, A a, B b)
{
    const auto oracle=a(src.data(),w,h);
    assert(!oracle.empty() && oracle==b(src.data(),w,h));
    std::vector<double> oldTimes,newTimes;
    for(bool direct:{false,true,true,false,true,false,false,true})
    {
        const auto begin=std::chrono::steady_clock::now();
        auto result=direct?b(src.data(),w,h):a(src.data(),w,h);
        const auto end=std::chrono::steady_clock::now();
        assert(result==oracle);
        auto t=std::chrono::duration<double,std::milli>(end-begin).count();
        (direct?newTimes:oldTimes).push_back(t);
        std::printf("native exr cpu %s %dx%d %s ms=%.6f bytes=%zu capacity=%zu\n",label,w,h,direct?"direct":"legacy",t,result.size(),result.capacity());
    }
    auto median=[](std::vector<double> v){std::sort(v.begin(),v.end());return (v[1]+v[2])*0.5;};
    std::printf("native exr cpu median %s %dx%d old=%.6f new=%.6f\n",label,w,h,median(oldTimes),median(newTimes));
}
int main()
{
    assert(Render::EncodeLinearFloatRgbaExr(nullptr,1,1).empty());
    assert(Render::EncodeLinearHalfRgbaExr(nullptr,1,1).empty());
    assert(Render::EncodeLinearRgbaExr(nullptr,1,1).empty());
    const float f=1;
    assert(Render::EncodeLinearFloatRgbaExr(&f,134217728,1).empty());
    std::vector<std::uint16_t> half(65536);
    for(unsigned i=0;i<half.size();++i)half[i]=static_cast<std::uint16_t>(i);
    assert(LegacyExr::EncodeLinearHalfRgbaExr(half.data(),256,64)==Render::EncodeLinearHalfRgbaExr(half.data(),256,64));
    std::vector<std::uint8_t> bytes(1024);
    for(unsigned i=0;i<256;++i)for(unsigned c=0;c<4;++c)bytes[i*4+c]=static_cast<std::uint8_t>(i+c*17);
    assert(LegacyExr::EncodeLinearRgbaExr(bytes.data(),16,16)==Render::EncodeLinearRgbaExr(bytes.data(),16,16));
    for(auto size:{std::pair<int,int>{1280,720},{1920,1080},{3840,2160}})
    {
        int w=size.first,h=size.second;
        std::size_t count=static_cast<std::size_t>(w)*h*4;
        {
            std::vector<float> src(count);
            std::uint32_t rng=7;
            for(auto& d:src){rng=rng*1664525u+1013904223u;d=float(int(rng%65536)-32768)/4096.f;}
            src[0]=-0.0f;src[1]=std::numeric_limits<float>::infinity();src[2]=std::numeric_limits<float>::quiet_NaN();src[3]=std::numeric_limits<float>::denorm_min();
            compare("float",w,h,src,LegacyExr::EncodeLinearFloatRgbaExr,Render::EncodeLinearFloatRgbaExr);
        }
        {
            std::vector<std::uint16_t> src(count);
            std::uint32_t rng=7;
            for(auto& d:src){rng=rng*1664525u+1013904223u;d=static_cast<std::uint16_t>(rng>>16);}
            compare("half",w,h,src,LegacyExr::EncodeLinearHalfRgbaExr,Render::EncodeLinearHalfRgbaExr);
        }
        {
            std::vector<std::uint8_t> src(count);
            std::uint32_t rng=7;
            for(auto& d:src){rng=rng*1664525u+1013904223u;d=static_cast<std::uint8_t>(rng>>24);}
            compare("srgb",w,h,src,LegacyExr::EncodeLinearRgbaExr,Render::EncodeLinearRgbaExr);
        }
    }
    std::puts("native exr direct encoding byte-exact across all formats and image sizes");
}
