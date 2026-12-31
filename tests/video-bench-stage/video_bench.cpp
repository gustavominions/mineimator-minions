#include "legacy_video.hpp"
#include "Asset/Video.hpp"
#include <algorithm>
#include <cassert>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <vector>
extern "C" {
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
}

static void exact(const QImage& a, const QImage& b)
{
    assert(a.size() == b.size() && a.format() == b.format());
    for(int y=0;y<a.height();++y)
        assert(std::memcmp(a.constScanLine(y), b.constScanLine(y), a.width()*4)==0);
}
template<typename T>
double timed(const QString& path,const std::vector<double>& markers)
{
    auto start=std::chrono::steady_clock::now();
    T video(path);
    assert(video.valid);
    volatile unsigned check=0;
    for(double t:markers) {
        video.FrameAt(t);
        assert(video.valid && !video.image.isNull());
        check+=video.image.constBits()[0];
    }
    return std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-start).count();
}
int main(int argc,char** argv)
{
    assert(argc==4);
    assert(avcodec_version()==LIBAVCODEC_VERSION_INT && avformat_version()==LIBAVFORMAT_VERSION_INT);
    assert(avcodec_find_decoder(AV_CODEC_ID_H264) && avcodec_find_encoder(AV_CODEC_ID_H264));
    std::printf("pinned benchmark FFmpeg avcodec=%u avformat=%u Qt=%s\n",avcodec_version(),avformat_version(),qVersion());
    for(int i=1;i<argc;++i){
        QString path=QString::fromUtf8(argv[i]);
        std::vector<double> forward, mixed;
        for(int j=0;j<48;++j) forward.push_back(j/24.0);
        mixed=forward;
        for(double t:{0.1,0.1,0.5,1.5,1.95,0.0,2.0,2.0,-0.5,0.75,0.2}) mixed.push_back(t);
        {
            LegacyVideo::Video a(path);
            CppProject::Video b(path);
            assert(a.valid && b.valid && a.duration==b.duration && a.hasAudio==b.hasAudio);
            for(double t:mixed){
                assert(a.FrameAt(t)==b.FrameAt(t));
                assert(a.valid==b.valid && a.error==b.error && a.valid);
                exact(a.image,b.image);
            }
        }
        for(int r=0;r<4;++r)
        for(bool cached:{false,true,true,false}){
            double elapsed=cached ? timed<CppProject::Video>(path,forward) : timed<LegacyVideo::Video>(path,forward);
            std::printf("native video decode %s %s ms=%.6f\n",argv[i],cached?"deferred":"legacy",elapsed);
        }
    }
    std::puts("native Video FrameAt exact selected RGBA images and seek controls");
}
