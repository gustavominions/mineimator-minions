#include "legacy_video.hpp"
#include "Asset/Video.hpp"
#include <QFileInfo>
#include <cassert>
#include <cstdio>
#include <cstring>
#include <vector>
extern "C" {
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
}
static void exact(const QImage& a,const QImage& b) {
    assert(!a.isNull() && a.size()==b.size() && a.format()==b.format());
    for(int y=0;y<a.height();++y)
        assert(std::memcmp(a.constScanLine(y),b.constScanLine(y),a.width()*4)==0);
}
static void exercise(const QString& path,bool raw) {
    LegacyVideo::Video a(path);
    CppProject::Video b(path);
    assert(a.valid && b.valid && a.duration==b.duration && a.hasAudio==b.hasAudio);
    for(int n:{0,5,10,60,119,120,180,239,0,5,5,220,14,14}) {
        const double seconds=(n+0.25)/120.0;
        assert(a.FrameAt(seconds)==b.FrameAt(seconds));
        assert(a.valid && b.valid && a.error==b.error);
        exact(a.image,b.image);
        if(raw) {
            const auto* pixel=b.image.constBits();
            assert(pixel[2]==(n&255) && pixel[3]==255);
        }
    }
    for(double t:{-1.0,2.0,2.0,0.0,0.75}) {
        assert(a.FrameAt(t)==b.FrameAt(t));
        assert(a.valid && b.valid && a.error==b.error);exact(a.image,b.image);
    }
}
int main(int argc,char** argv) {
    assert(argc>=2);
    assert((avcodec_version()>>16)==LIBAVCODEC_VERSION_MAJOR);
    assert((avformat_version()>>16)==LIBAVFORMAT_VERSION_MAJOR);
    const bool h264=avcodec_find_decoder(AV_CODEC_ID_H264)&&av_find_input_format("mov");
    const bool raw=avcodec_find_decoder(AV_CODEC_ID_RAWVIDEO)&&av_find_input_format("avi");
    std::printf("portable Video linked ABI Qt=%s avcodec=%u avformat=%u h264_mov=%d raw_avi=%d\n",
                qVersion(),avcodec_version(),avformat_version(),int(h264),int(raw));
    if(raw){
        exercise(QString::fromUtf8(argv[1]),true);
        std::puts("portable Video native raw AVI exact RGBA, seek and EOF");
    } else std::puts("portable Video raw AVI decoder unavailable; runtime not exercised for raw AVI");
    if(h264 && argc>=3 && QFileInfo::exists(QString::fromUtf8(argv[2]))) {
        exercise(QString::fromUtf8(argv[2]),false);
        std::puts("portable Video native H264 exact RGBA, seek and EOF");
    } else std::puts("portable Video H264 runtime not exercised");
    std::puts("portable Video compile and link contract passed");
}
