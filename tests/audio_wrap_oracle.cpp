#include "Library/AudioClipTiming.hpp"

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <random>

using namespace CppProject;

static int64_t legacy(const AudioClipWindow& window, int64_t offset)
{
    if (offset < window.first || offset >= window.last)
        return -1;
    double source = (window.progress + double(offset)) * window.pitch;
    if (source >= double(window.samples))
        source = std::fmod(source, double(window.samples));
    if (!(source >= 0 && source < double(window.samples)))
        return -1;
    return static_cast<int64_t>(source);
}

static uint64_t checks = 0;

static void check(int64_t samples, double progress, double pitch = 1, int64_t offset = 0)
{
    AudioClipWindow window{0, 4, samples, progress, pitch};
    const int64_t expected = legacy(window, offset);
    const int64_t actual = window.SourceSample(offset);
    if (expected != actual)
    {
        std::fprintf(stderr, "audio wrap mismatch p=%lld progress=%.17g pitch=%.17g offset=%lld expected=%lld actual=%lld\n",
            static_cast<long long>(samples), progress, pitch, static_cast<long long>(offset),
            static_cast<long long>(expected), static_cast<long long>(actual));
        std::exit(1);
    }
    ++checks;
}

int main()
{
    NativeAudioWrapMeasure = true;
    for (int64_t samples = 1; samples <= 257; ++samples)
        for (int64_t n = 0; n <= samples * 32; ++n)
            check(samples, n * 0.25);
    const int64_t periods[] = {0, -1, 1, 2, 3, 7, 257, 2205, 44100, 100000003,
        (int64_t(1) << 31)-1, (int64_t(1) << 52)-1, int64_t(1) << 52,
        (int64_t(1) << 53)-1, int64_t(1) << 53, (int64_t(1) << 53)+1,
        std::numeric_limits<int64_t>::max()};
    const double infinity = std::numeric_limits<double>::infinity();
    const double nan = std::numeric_limits<double>::quiet_NaN();
    const double edges[] = {-infinity, -0x1p63, -1.0, -0.0, 0.0,
        std::numeric_limits<double>::denorm_min(), 0.5, 1.0, 1.5, 2.0,
        0x1p52, 0x1p53, 0x1p62, 0x1p63, 0x1p64,
        std::numeric_limits<double>::max(), infinity, nan};
    for (int64_t p : periods)
    {
        for (double x : edges)
        {
            check(p, x);
            check(p, std::nextafter(x, -infinity));
            check(p, std::nextafter(x, infinity));
        }
        for (double q : {0.0, 1.0, 2.0, 3.0, 17.0, 1234567.0, 0x1p32, 0x1p52})
        {
            const double x = double(p) * q;
            check(p, x);
            check(p, std::nextafter(x, -infinity));
            check(p, std::nextafter(x, infinity));
        }
    }
    std::mt19937_64 random(9124523);
    const double pitches[] = {0.5, 0.7, 1.0, 1.125, 1.25, 1.5, 1.9999, 2.0, 3.01, -1.0, 0.0, infinity, nan};
    for (int i = 0; i < 2000000; ++i)
    {
        double progress;
        const uint64_t bits = random();
        std::memcpy(&progress, &bits, sizeof(progress));
        const int64_t p = i % 3 == 0 ? periods[random() % (sizeof(periods) / sizeof(*periods))] :
            i % 3 == 1 ? int64_t(random() % 1000000000) + 1 : int64_t(random() & 0x7fffffffffffffffull);
        check(p, progress, pitches[random() % (sizeof(pitches) / sizeof(*pitches))], int64_t(random() % 6) - 1);
    }
    if (!NativeAudioWrapInteger || !NativeAudioWrapFloat)
        return 1;
    std::printf("native audio wrap oracle: %llu exact old/new cases; integer=%llu fallback=%llu\n",
        static_cast<unsigned long long>(checks), static_cast<unsigned long long>(NativeAudioWrapInteger),
        static_cast<unsigned long long>(NativeAudioWrapFloat));
}
