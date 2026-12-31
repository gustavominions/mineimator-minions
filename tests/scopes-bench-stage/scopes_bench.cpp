#include "legacy_scopes.hpp"
#include "Render/RenderScopes.hpp"
#include <cassert>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <random>
#include <string>
#include <type_traits>

using CppProject::Render::AnalyzeRgbaScopes;
template<typename A, typename B> void exact(const A& a, const B& b)
{
    assert(a.densitySide == b.densitySide && a.density == b.density && a.histogram == b.histogram);
    assert(a.waveform.size() == b.waveform.size() && a.rgbRange.size() == b.rgbRange.size());
    for (std::size_t i=0;i<a.waveform.size();++i)
    {
        const auto& x=a.waveform[i]; const auto& y=b.waveform[i];
        assert(x.visiblePixels==y.visiblePixels && x.minLuma==y.minLuma && x.meanLuma==y.meanLuma && x.maxLuma==y.maxLuma);
        assert(x.meanR==y.meanR && x.meanG==y.meanG && x.meanB==y.meanB);
    }
    for(std::size_t i=0;i<a.rgbRange.size();++i)
        assert(a.rgbRange[i].minimum==b.rgbRange[i].minimum && a.rgbRange[i].maximum==b.rgbRange[i].maximum);
    const auto& x=a.vectorscope; const auto& y=b.vectorscope;
    assert(x.visiblePixels==y.visiblePixels && x.meanCb==y.meanCb && x.meanCr==y.meanCr && x.meanChroma==y.meanChroma && x.maxChroma==y.maxChroma);
    assert(x.skinToneAlignedRatio==y.skinToneAlignedRatio && x.hueSectors==y.hueSectors);
}
int main()
{
    std::mt19937 random(1234);
    for(const auto dims : std::array<std::array<int,2>,3>{{{640,360},{1920,1080},{3840,2160}}})
    for(const std::string pattern : {"blocks","gradient","random","horizontal-seam","vertical-seam","isolated-bands"})
    {
        const int w=dims[0], h=dims[1]; std::vector<std::uint8_t> rgba(std::size_t(w)*h*4);
        for(int y=0;y<h;++y)
        for(int x=0;x<w;++x)
        {
            auto *p=rgba.data()+(std::size_t(y)*w+x)*4;
            if(pattern=="random" || (pattern=="horizontal-seam" && y>=h/2) || (pattern=="vertical-seam" && x>=w/2) || (pattern=="isolated-bands" && y%17 != 0)){
                const auto v=random(); p[0]=v; p[1]=v>>8; p[2]=v>>16;
            } else if(pattern!="gradient"){
                const unsigned i=(x/32+(y/32)*37)%31; p[0]=i*37; p[1]=i*43; p[2]=i*11;
            } else {
                p[0]=x*255/(w-1); p[1]=y*255/(h-1); p[2]=(x+y)*255/(w+h-2);
            }
            p[3]=((x+y)%17)?255:0;
        }
        const bool cached=CppProject::Render::HasRepeatedScopePixels(rgba.data(),w,h);
        std::printf("native scopes adaptive %s %dx%d path=%s\n",pattern.c_str(),w,h,cached?"cached":"original");
        if(pattern=="random") assert(!cached);
        if(pattern=="blocks") assert(cached);
        auto ref=LegacyRender::AnalyzeRgbaScopes(rgba.data(),w,h,32,129,true,true);
        auto candidate=AnalyzeRgbaScopes(rgba.data(),w,h,32,129,true,true);
        exact(ref,candidate);
        exact(LegacyRender::AnalyzeRgbaScopes(rgba.data(),w,h,16),AnalyzeRgbaScopes(rgba.data(),w,h,16));
        for(int pass=0;pass<8;++pass)
        {
            bool old=(pass%4==0||pass%4==3);
            const auto start=std::chrono::steady_clock::now();
            if(old){
                auto r=LegacyRender::AnalyzeRgbaScopes(rgba.data(),w,h,32,129,true,true);
                const double ms=std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-start).count();
                exact(r,candidate); std::printf("native scopes %s %dx%d legacy ms=%.6f\n",pattern.c_str(),w,h,ms);
            }else{
                auto r=AnalyzeRgbaScopes(rgba.data(),w,h,32,129,true,true);
                const double ms=std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-start).count();
                exact(ref,r); std::printf("native scopes %s %dx%d cached ms=%.6f\n",pattern.c_str(),w,h,ms);
            }
        }
    }
    std::puts("native scopes cache preserves every output field");
}
