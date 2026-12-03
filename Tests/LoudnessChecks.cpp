#include "../Source/Engine/LoudnessMeter.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <memory>
#include <stdexcept>
#include <string>

namespace studio
{
namespace
{
constexpr double tau = 6.2831853071795864769;

void checkLevel(float value, double reference, const char* what)
{
    if (!std::isfinite(value) || std::abs(value - reference) > .08)
        throw std::runtime_error(std::string("Master loudness: ") + what + " read " + std::to_string(value)
                                 + ", expected " + std::to_string(reference) + " LUFS");
}
void expect(bool ok, const char* what) { if (!ok) throw std::runtime_error(std::string("Master loudness: ") + what); }

// Reference values measured by FFmpeg ebur128 on the identical stereo float
// fixture, sampled at exact 100 ms boundaries. Relative gating excludes the
// extended quiet section; both transition windows and the low-weighted bass
// section remain part of the programme.
struct Reference
{
    int rate;
    float steady, quiet, bass, mixed, quietIntegrated, finalShort, finalIntegrated;
};
constexpr std::array<Reference, 4> references {{
    {44100, -19.998f, -45.753f, -18.646f, -14.971f, -20.314f, -22.753f, -17.828f},
    {48000, -20.000f, -45.758f, -18.650f, -14.975f, -20.320f, -22.756f, -17.831f},
    {96000, -20.018f, -45.784f, -18.673f, -14.995f, -20.334f, -22.776f, -17.850f},
    {192000,-20.028f, -45.796f, -18.684f, -15.005f, -20.344f, -22.786f, -17.860f}
}};

void waveform(int hop, double time, float& l, float& r)
{
    if (hop < 30) { l = r = float(.00003 * std::sin(tau * 997. * time)); return; }
    if (hop < 70) { l = r = float(.1 * std::sin(tau * 997. * time)); return; }
    if (hop < 110)
    {
        l = float(.004 * std::sin(tau * 3800 * time));
        r = float(.003 * std::sin(tau * 4300 * time)); return;
    }
    if (hop < 145)
    {
        l = float(.22 * std::sin(tau * 65 * time));
        r = float(.045 * std::sin(tau * 3160 * time)); return;
    }
    if (hop < 175) { l = float(.175 * std::sin(tau * 760 * time) + .043 * std::sin(tau * 6850 * time)); r = -l; return; }
    l = r = 0;
}
}

namespace
{
void checkRange()
{
    constexpr int rate=48000;
    auto meter=std::make_unique<LoudnessMeter>();
    meter->prepare(rate);
    std::array<float,353> block{};
    std::uint64_t frame=0;
    auto add=[&](double seconds,float levelDb){
        const int total=int(std::llround(seconds*rate));
        const double amplitude=std::isfinite(levelDb)?std::pow(10.,levelDb/20.):0.;
        for(int offset=0;offset<total;){
            const auto n=std::min<int>(int(block.size()),total-offset);
            for(int i=0;i<n;++i)
                block[size_t(i)]=float(amplitude*std::sin(tau*1000.*double(frame+i)/rate));
            meter->push(block.data(),block.data(),n);
            frame+=std::uint64_t(n);offset+=n;
        }
    };
    add(4.,-110.);
    expect(!std::isfinite(meter->read().loudnessRange),"LRA admitted sub-gate program");
    meter->prepare(rate);frame=0;
    add(2.9,-23.f);
    expect(!std::isfinite(meter->read().loudnessRange) && !std::isfinite(meter->fileReading().loudnessRange),
           "LRA reported before a complete actual 3 s window");
    add(.1,-23.f);
    auto first=meter->read();
    expect(std::isfinite(first.loudnessRange) && std::abs(first.loudnessRange)<.001f && first.seconds==3.,
           "steady program must be valid 0 LU after 3 s");
    meter->prepare(rate);frame=0;
    add(12.,-80.f);add(12.,-55.f);add(20.,-20.f);add(20.,-30.f);
    // A fractional final slice tests the uncommitted front-end energy in
    // fileReading, while the actual programme timestamp and I remain intact.
    add(.006,-30.f);
    const auto live=meter->read();
    const auto reference=meter->integratedAtGain(.5f);
    const auto file=meter->fileReading();
    expect(std::abs(file.loudnessRange-10.f)<.22f && std::abs(file.rangeLow+30.f)<.22f &&
           std::abs(file.rangeHigh+20.f)<.22f,"LRA absolute/relative gates or quantile levels");
    expect(file.seconds==live.seconds && file.integrated==live.integrated &&
           meter->integratedAtGain(.5f)==reference && meter->read().loudnessRange==live.loudnessRange,
           "LRA file tail contaminated normal program analysis");
    expect(meter->fileReading().loudnessRange==file.loudnessRange,"LRA file finalisation must be repeatable");
    add(1.5,LoudnessMeter::unavailable);
    expect(std::abs(meter->read().loudnessRange-file.loudnessRange)<.001f,"LRA file tail differs from explicit silence");
    add(5.,LoudnessMeter::unavailable);
    const auto held=meter->read().loudnessRange;add(3.,LoudnessMeter::unavailable);
    expect(std::isfinite(held)&&meter->read().loudnessRange==held,"silence discarded the recorded range");
    meter->requestReset();
    expect(!std::isfinite(meter->read().loudnessRange)&&!std::isfinite(meter->fileReading().loudnessRange),
           "reset left stale loudness range visible");
    add(3.1,LoudnessMeter::unavailable);
    expect(!std::isfinite(meter->read().rangeHigh),"post-reset silence retained a percentile");
}
}
namespace
{
void checkNamedChannels()
{
    using Ch=LoudnessMeter::Channel;
    constexpr std::array<Ch,8> bed {Ch::left,Ch::right,Ch::centre,Ch::lfe,Ch::leftRear,Ch::rightRear,Ch::leftSurround,Ch::rightSurround};
    constexpr std::array<Ch,8> reversed {Ch::rightSurround,Ch::leftSurround,Ch::rightRear,Ch::leftRear,Ch::lfe,Ch::centre,Ch::right,Ch::left};
    constexpr std::array<Ch,5> five {Ch::left,Ch::right,Ch::centre,Ch::leftSurround,Ch::rightSurround};
    auto meter=std::make_unique<LoudnessMeter>();
    auto measure=[&](const Ch* roles,int count,Ch active,bool loudLfe)
    {
        expect(meter->prepareChannels(48000.,roles,count),"supported explicit channel layout rejected");
        constexpr int size=480, target=192000;
        std::array<std::array<float,size>,8> buffers {};
        std::array<const float*,8> planes {};
        for(int c=0;c<count;++c)planes[size_t(c)]=buffers[size_t(c)].data();
        for(int first=0;first<target;first+=size)
        {
            for(int i=0;i<size;++i)
            {
                const float tone=float(.1*std::sin(tau*1000.*double(first+i)/48000.));
                for(int c=0;c<count;++c)
                {
                    auto ch=roles[c];
                    buffers[size_t(c)][size_t(i)] = ch==Ch::lfe && loudLfe ? tone*7.f : ch==active ? tone : 0.f;
                }
            }
            meter->pushChannels(planes.data(),count,size);
        }
        return meter->fileReading();
    };
    const auto front=measure(bed.data(),8,Ch::left,false);
    const auto centre=measure(bed.data(),8,Ch::centre,false);
    const auto side=measure(bed.data(),8,Ch::leftSurround,false);
    const auto back=measure(bed.data(),8,Ch::rightRear,false);
    const auto sideLfe=measure(bed.data(),8,Ch::leftSurround,true);
    const auto permuted=measure(reversed.data(),8,Ch::leftSurround,true);
    const auto onlyLfe=measure(bed.data(),8,Ch::lfe,true);
    const auto classicSurround=measure(five.data(),5,Ch::leftSurround,false);
    expect(std::abs(side.integrated-front.integrated-10.f*std::log10(1.41f))<.003f,"BS.1770 side-channel energy weight");
    expect(std::abs(centre.integrated-front.integrated)<.001f && std::abs(back.integrated-front.integrated)<.001f,"front/center and 135-degree rear weights");
    expect(std::abs(classicSurround.integrated-side.integrated)<.001f,"sole 5.x surround pair weighting");
    expect(side.integrated==sideLfe.integrated && side.loudnessRange==sideLfe.loudnessRange &&
           side.integrated==permuted.integrated,"LFE exclusion or named plane reordering");
    expect(!std::isfinite(onlyLfe.integrated)&&!std::isfinite(onlyLfe.loudnessRange),"LFE alone affected program loudness");
    const Ch duplicate[] {Ch::left,Ch::left};
    expect(!meter->prepareChannels(48000.,duplicate,2)&&!meter->prepareChannels(48000.,nullptr,6),
           "ambiguous channel order accepted");
    expect(std::string(LoudnessMeter::channelName(Ch::lfe))=="LFE" &&
           std::string(LoudnessMeter::channelName(Ch::rightRear))=="Rrs","speaker identity reporting");
}
}
void checkLoudnessMeter()
{
    checkRange();
    checkNamedChannels();
    auto meter = std::make_unique<LoudnessMeter>();
    std::array<float, 317> left {}, right {};
    for (const auto& ref : references)
    {
        meter->prepare(ref.rate);
        for (int h = 0; h < 200; ++h)
        {
            const int length = ref.rate / 10;
            for (int pos = 0; pos < length;)
            {
                const int count = std::min<int>(length - pos, int(left.size()));
                for (int j = 0; j < count; ++j)
                {
                    const double t = double(h * length + pos + j) / ref.rate;
                    waveform(h, t, left[size_t(j)], right[size_t(j)]);
                }
                meter->push(left.data(), right.data(), count);
                pos += count;
            }
            const auto v = meter->read();
            if (h < 3) expect(v.momentary == LoudnessMeter::unavailable, "M window reported before 400 ms");
            if (h < 29) expect(v.shortTerm == LoudnessMeter::unavailable, "S window reported before 3 s");
            if (h == 29) expect(v.momentary < -90 && v.integrated == LoudnessMeter::unavailable, "absolute gate admitted a subthreshold program");
            if (h == 69) { checkLevel(v.momentary, ref.steady, "steady M"); checkLevel(v.shortTerm, ref.steady, "steady S"); }
            if (h == 109) { checkLevel(v.momentary, ref.quiet, "quiet M"); checkLevel(v.integrated, ref.quietIntegrated, "relative-gated I"); }
            if (h == 144) { checkLevel(v.momentary, ref.bass, "bass M"); checkLevel(v.shortTerm, ref.bass, "bass S"); }
            if (h == 174) checkLevel(v.momentary, ref.mixed, "antiphase stereo M");
            if (h == 199)
            {
                checkLevel(v.shortTerm, ref.finalShort, "tail S");
                checkLevel(v.integrated, ref.finalIntegrated, "program I");
                expect(v.relativeGate >= -70 && v.relativeGate < v.integrated && v.seconds == 20,
                       "gate or elapsed time was invalid");
            }
        }
        meter->requestReset();
        auto empty = meter->read();
        expect(empty.seconds == 0 && empty.integrated == LoudnessMeter::unavailable, "stopped reset did not clear UI reading");
        meter->push(left.data(), right.data(), 0);
        expect(meter->read().seconds == 0, "reset retained the previous program");
    }

    // Variable host block sizes, including a non-integral 100 ms sample count.
    constexpr int fractionalRate = 11025, total = fractionalRate * 4;
    meter->prepare(fractionalRate);
    auto stereo = std::make_unique<LoudnessMeter>(); stereo->prepare(fractionalRate);
    for (int offset = 0; offset < total;)
    {
        const auto n = std::min<int>(int(left.size()), total - offset);
        for (int j = 0; j < n; ++j) left[size_t(j)] = float(.1 * std::sin(tau * 500. * (offset + j) / fractionalRate));
        meter->push(left.data(), nullptr, n);
        for (int j = 0; j < n; ++j) stereo->push(&left[size_t(j)], &left[size_t(j)], 1);
        offset += n;
    }
    auto a = meter->read(), b = stereo->read();
    expect(a.seconds == 4 && b.seconds == 4 && std::abs(b.integrated - a.integrated - 3.0103f) < .01f,
           "mono/stereo energy or fractional-rate timing mismatch");
    meter->prepare(0);
    meter->push(left.data(), right.data(), int(left.size()));
    expect(meter->read().integrated == LoudnessMeter::unavailable, "invalid sample rate produced a measurement");
}
}
