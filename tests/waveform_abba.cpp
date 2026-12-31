#include <algorithm>
#include <cassert>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <random>
#include <vector>
using IntType = long long;
using RealType = double;
constexpr int STREAM_AUDIO_CHANNELS = 2;
constexpr int sample_max = 32767;
constexpr IntType peakSize = 441;
struct Peaks : std::vector<double> { void append(double v) { push_back(v); } };
struct Result { Peaks waveformMax, waveformMin; };
template<bool Fast> Result scan(const std::vector<int16_t>& pcm, const std::vector<size_t>& chunks) {
    Result decoded;
    IntType peakSamples = 0;
    int16_t peakMax = 0, peakMin = 0;
    size_t i = 0, chunk = 0;
    while (i < pcm.size() / 2) {
        const IntType outSamples = std::min(chunks[chunk++ % chunks.size()], pcm.size()/2-i);
        const auto* convertedData = pcm.data() + i * 2;
        if constexpr (Fast) {
				const int16_t* data = (const int16_t*)convertedData;
				for (IntType remaining = outSamples; remaining > 0;)
				{
					const IntType span = std::min(remaining, peakSize - peakSamples);
					int16_t low = peakMin, high = peakMax;
					for (IntType channel = 0; channel < span * STREAM_AUDIO_CHANNELS; ++channel)
					{
						low = std::min(low, data[channel]);
						high = std::max(high, data[channel]);
					}
					peakMin = low;
					peakMax = high;
					data += span * STREAM_AUDIO_CHANNELS;
					remaining -= span;
					peakSamples += span;
					if (peakSamples == peakSize)
					{
						decoded.waveformMax.append((RealType)peakMax / sample_max);
						decoded.waveformMin.append((RealType)peakMin / sample_max);

						peakSamples = 0;
						peakMax = 0;
						peakMin = 0;
					}
				}

        } else {
				const int16_t* data = (const int16_t*)convertedData;
				for (IntType sample = 0; sample < outSamples; sample++)
				{
					int16_t channel1 = data[sample * STREAM_AUDIO_CHANNELS];
					int16_t channel2 = data[sample * STREAM_AUDIO_CHANNELS + 1];
					
					peakMax = std::max(peakMax, std::max(channel1, channel2));
					peakMin = std::min(peakMin, std::min(channel1, channel2));
					
					if (++peakSamples == peakSize)
					{
						decoded.waveformMax.append((RealType)peakMax / sample_max);
						decoded.waveformMin.append((RealType)peakMin / sample_max);
						
						peakSamples = 0;
						peakMax = 0;
						peakMin = 0;
					}
				}

        }
        i += outSamples;
    }
    decoded.waveformMax.append(peakSamples ? (RealType)peakMax / sample_max : 0);
    decoded.waveformMin.append(peakSamples ? (RealType)peakMin / sample_max : 0);
    return decoded;
}
bool equal(const Result& a, const Result& b) {
    return a.waveformMax == b.waveformMax && a.waveformMin == b.waveformMin;
}
int main() {
    std::mt19937 rng(1234);
    for (size_t count : {0,1,2,439,440,441,442,443,881,882,883,8193,65539}) {
        std::vector<int16_t> pcm(count*2);
        for (int kind=0;kind<4;++kind) {
            for (size_t j=0;j<pcm.size();++j) {
                int16_t v = int16_t(rng());
                pcm[j] = kind==0 ? v : kind==1 ? int16_t(std::max(0,int(v))) : kind==2 ? int16_t(std::min(0,int(v))) : 0;
            }
            if (count>17 && kind==0) { pcm[1]=-32768; pcm[31]=32767; }
            for (auto chunks : { std::vector<size_t>{1}, std::vector<size_t>{2,439,441,443,1024,9,8193},
                                 std::vector<size_t>{4096}, std::vector<size_t>{441}, std::vector<size_t>{440,442} }) {
                assert(equal(scan<false>(pcm,chunks),scan<true>(pcm,chunks)));
            }
        }
    }
    std::vector<int16_t> pcm(2*(44100*120+17));
    for (auto& v : pcm) v = int16_t(rng());
    const std::vector<size_t> chunks{1024, 1536, 941, 2048, 1760, 17, 3, 4096};
    const auto expected=scan<false>(pcm,chunks);
    for(bool fast : {false,true,true,false,false,true,true,false}) {
        const auto start=std::chrono::steady_clock::now();
        const auto got=fast ? scan<true>(pcm,chunks) : scan<false>(pcm,chunks);
        const auto ms=std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-start).count();
        assert(equal(got,expected));
        std::fprintf(stderr,"waveform kernel %s %.6f ms\n",fast?"candidate":"original",ms);
    }
    std::puts("waveform kernel exact across stereo bounds, zero centered signs and partitions");
}
