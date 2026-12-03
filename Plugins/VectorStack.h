#pragma once
#include "OscillatorTables.h"
#include "VectorDrift.h"
#include "VectorFilter.h"
#include "VectorSaw.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <juce_dsp/juce_dsp.h>

namespace studio::vectorStack
{
inline constexpr std::array<float,7> detunePositions{-1.f,-.57f,-.23f,0.f,.23f,.57f,1.f};
inline constexpr std::array<float,7> panPositions{-.91f,.64f,-.32f,0.f,.32f,-.64f,.91f};
inline int oversamplingFactor(double rate) noexcept { return rate <= 64000. ? 4 : 2; }

inline std::array<float, 7> detuneLayout(float curve) noexcept
{
    auto positions = detunePositions;
    if (curve != 0.f)
    {
        const auto exponent = std::exp2(-.015f * curve);
        for (size_t i = 4; i < positions.size() - 1; ++i)
        {
            positions[i] = std::pow(positions[i], exponent);
            positions[6 - i] = -positions[i];
        }
    }
    return positions;
}
inline constexpr std::array<std::array<int,7>,3> wingSemitones{{
    {{12,24,12,0,12,24,12}},
    {{7,19,7,0,7,19,7}},
    {{12,19,7,0,7,19,12}}
}};
inline juce::StringArray wingIntervalNames() { return {"Octaves", "Fifths", "Open Fifth"}; }
inline juce::StringArray subOctaveNames() { return {"One octave down", "Played pitch"}; }
enum class HarmonySource { off, velocity, pressure, polyPressure, timbre, wheel };
inline juce::StringArray harmonySourceNames()
{
    return {"Off", "Velocity", "Channel pressure", "Poly pressure", "Timbre (CC74)", "Mod wheel"};
}
struct Controls
{
    bool enabled=false;
    float mix=.82f,phase=.8f,sub=.15f,pm=0,drive=1,outputComp=1;
    float subDirect = 0.f, subOctave = 0.f, subFadeInMs = 0.f, subStartDegrees = 0.f, wingFadeInMs = 0.f;
    float toneLowCutPole = 0.f;
    float detuneCurve = 0.f, width = 0.f;
    int ratio=2;
    std::array<float,7> pitch{},left{},right{};
    float harmony=0.f;
    std::array<float,7> harmonyPitch{};
    void setWidth(float value) noexcept
    {
        width = value;
        for (size_t i = 0; i < panPositions.size(); ++i)
        {
            const float pan = panPositions[i] * width * .01f;
            left[i] = std::sqrt(1.f - pan);
            right[i] = std::sqrt(1.f + pan);
        }
    }
    void set(float blend,float spread,float width,float start,float bottom,float angle,int harmonics,float db,
             float curve = 0.f)
    {
        mix=blend*.01f;phase=start*.01f;sub=bottom*.01f;pm=angle*.01f;ratio=harmonics;
        drive=std::exp2(db/6.020599913f);
        outputComp=1.f/std::sqrt((1.f+.32f*sub*sub+.40f*pm*pm)*(1.f+.19f*(drive-1.f)));
        detuneCurve = curve;
        const auto positions = detuneLayout(curve);
        for(size_t i=0;i<pitch.size();++i)
            pitch[i]=std::exp2(positions[i]*spread/1200.f);
        setWidth(width);
    }
    void setHarmony(float amount, int intervals, bool expressionEnabled = false) noexcept
    {
        harmony = amount * .01f;
        if (harmony == 0.f && !expressionEnabled) return;
        const auto& semitones = wingSemitones[size_t(std::clamp(intervals, 0, int(wingSemitones.size()) - 1))];
        for (size_t i = 0; i < semitones.size(); ++i)
            harmonyPitch[i] = std::exp2(float(semitones[i]) / 12.f);
    }
};
struct DecimatorDesign
{
    std::array<float,16> direct{},delayed{};
    int nDirect=0,nDelayed=0;
    DecimatorDesign()
    {
        auto filter=juce::dsp::FilterDesign<float>::designIIRLowpassHalfBandPolyphaseAllpassMethod(.075f,-90.f);
        for(int i=0;i<filter.directPath.size()&&nDirect<int(direct.size());++i)
            direct[size_t(nDirect++)]=filter.directPath.getObjectPointer(i)->coefficients[0];
        for(int i=1;i<filter.delayedPath.size()&&nDelayed<int(delayed.size());++i)
            delayed[size_t(nDelayed++)]=filter.delayedPath.getObjectPointer(i)->coefficients[0];
    }
    static const DecimatorDesign& get(){static const DecimatorDesign filter;return filter;}
};
struct HalfBand
{
    std::array<float,16> evenZ{},oddZ{};float previous=0;
    float pair(float even,float odd,const DecimatorDesign& h) noexcept
    {
        for(int i=0;i<h.nDirect;++i){const float y=h.direct[size_t(i)]*even+evenZ[size_t(i)];evenZ[size_t(i)]=even-h.direct[size_t(i)]*y;even=y;}
        for(int i=0;i<h.nDelayed;++i){const float y=h.delayed[size_t(i)]*odd+oddZ[size_t(i)];oddZ[size_t(i)]=odd-h.delayed[size_t(i)]*y;odd=y;}
        const float y=.5f*(even+previous);previous=odd;return y;
    }
};
inline float saturate(float x) noexcept
{
    x=std::clamp(x,-3.f,3.f);const float xx=x*x;
    return x*(27.f+xx)/(27.f+9.f*xx);
}
struct Ladder
{
    float z[4]{};
    float next(float input,float g,float feedback,float drive,int mode) noexcept
    {
        // Four topology-preserving integrators. Solve the direct term of the resonance loop before
        // applying the nonlinear differential current at each pole. Feedback stays smooth near cutoff.
        const float state=(1.f-g)*(z[3]+g*(z[2]+g*(z[1]+g*z[0])));
        const float g2=g*g;
        const float u=(input*(1.f+.54f*feedback)*drive-feedback*state)/(1.f+feedback*g2*g2);
        float y[4],v=saturate(u);
        for(int i=0;i<4;++i)
        {
            const float delta=g*saturate(v-z[i]);y[i]=z[i]+delta;z[i]=y[i]+delta;v=y[i];
        }
        if(mode==1)return 4.f*(y[1]-2.f*y[2]+y[3]);
        if(mode==2)return saturate(u)-4.f*y[0]+6.f*y[1]-4.f*y[2]+y[3];
        return y[3];
    }
};
using Waves=oscillators::Wavetables;
inline float lookup(const float* table,uint32_t phase) noexcept
{
    constexpr unsigned shift=32-Waves::bits;
    constexpr uint32_t mask=(1u<<shift)-1u;
    const unsigned slot=phase>>shift;
    return table[slot]+float(phase&mask)*(1.f/float(1u<<shift))*(table[slot+1]-table[slot]);
}
inline float readSaw(uint32_t phase, const Waves::Band& band) noexcept
{
    const float low = lookup(band.dark, phase);
    return low + band.blend * (lookup(band.bright, phase) - low);
}

struct ToneLowCut
{
    bool active() const noexcept { return targetMix > 0.f || mix > 0.f; }

    void prepare(float cutoffPole, bool starting) noexcept
    {
        targetMix = cutoffPole > 0.f ? 1.f : 0.f;
        if (cutoffPole > 0.f)
            targetPole = cutoffPole;
        if (starting || mix == 0.f)
        {
            filters = {};
            setPole(targetPole);
        }
        if (starting)
            mix = targetMix;
    }

    void advance(float coefficient) noexcept
    {
        const auto approach = [coefficient](float from, float to) {
            const float difference = to - from;
            const float next = from + coefficient * difference;
            return std::abs(difference) < 1.e-6f || next == from ? to : next;
        };
        if (mix != targetMix)
            mix = approach(mix, targetMix);
        if (pole != targetPole)
            setPole(approach(pole, targetPole));
    }

    float correction(int channel, float tone) noexcept
    {
        const auto filtered = filters[size_t(channel)].next(tone, a1, a2, a3, damping, 2);
        return mix * (filtered - tone);
    }

    void mirrorLeftHistory() noexcept { filters[1] = filters[0]; }

private:
    void setPole(float value) noexcept
    {
        pole = value;
        a1 = 1.f / (1.f + pole * (pole + damping));
        a2 = pole * a1;
        a3 = pole * a2;
    }

    static constexpr float damping = 1.41421356237f;
    std::array<vectorFilter::StateVariable, 2> filters{};
    float pole = 0.f, targetPole = 0.f, a1 = 1.f, a2 = 0.f, a3 = 0.f;
    float mix = 0.f, targetMix = 0.f;
};

struct Voice
{
    std::array<uint32_t,7> phases{},steps{};
    std::array<Waves::Band,7> bands{};
    std::array<Waves::Band,7> movingBands{}, movingHarmonyBands{};
    std::array<uint32_t,7> harmonyPhases{}, harmonySteps{};
    std::array<Waves::Band,7> harmonyBands{};
    std::array<float,7> tunedPitch{}, tunedHarmony{};
    Ladder ladder[2];
    vectorFilter::ExtraPoles steepFilter;
    ToneLowCut toneLowCut;
    Controls smooth{}; bool targetReady=false, harmonyReady=false, curvedPitch=false;
    HalfBand first[2],second[2];
    uint32_t subPhase=0,subStep=0,playedSubStep=0,carrierStep=0;
    uint32_t subFadeSamples = 0, subFadeRemaining = 0;
    float subFadeScale = 0.f;
    uint32_t wingFadeSamples = 0, wingFadeRemaining = 0;
    float wingFadeScale = 0.f;
    float directMix = 0.f, subOctave = 0.f, subSmoothing = 0.f;
    float playedSubHeadroom = 1.f;
    double subFullIncrement = 0., subIncrementLimit = 0.;
    float previousCore[2]{},g=.1f,k=0,pmIndex=0,pmDc=0;
    double tunedHz = 0., tunedRate = 0.;
    bool harmonicTuned = false, tunedSplit = false;
    bool linkedHistory = true, balancedWings = false;
    int oversample=4;
    void start(uint32_t seed, uint64_t elapsed, double hz, double rate, float spread,
               float subFadeInMs = 0.f, float subStartDegrees = 0.f, float wingFadeInMs = 0.f) noexcept
    {
        double freeTime=double(elapsed)*hz/rate;
        for(size_t i=0;i<phases.size();++i)
        {
            seed^=seed<<13;seed^=seed>>17;seed^=seed<<5;
            double angle=freeTime*(1.+detunePositions[i]*.009)+double(seed)/4294967296.;
            double phase=(angle-std::floor(angle))*spread;
            phases[i]=uint32_t(uint64_t(phase*4294967296.));
        }
        // Latch the sub's start independently of the evolving saw phases.
        subPhase = uint32_t(std::llround(subStartDegrees * (4294967296. / 360.)));
        subFadeSamples = subFadeRemaining = uint32_t(std::llround(.001 * subFadeInMs * rate * oversamplingFactor(rate)));
        subFadeScale = subFadeSamples > 0 ? 1.f / float(subFadeSamples) : 0.f;
        wingFadeSamples = wingFadeRemaining = uint32_t(std::llround(.001 * wingFadeInMs * rate * oversamplingFactor(rate)));
        wingFadeScale = wingFadeSamples > 0 ? 1.f / float(wingFadeSamples) : 0.f;
    }
    void prepare(const Waves& waves,const Controls& target,double hz,double cutoff,double damping,double rate,int n,
                 bool steep = false, bool morph = false, bool split = false) noexcept
    {
        if (target.toneLowCutPole > 0.f || toneLowCut.active())
            toneLowCut.prepare(target.toneLowCutPole, !targetReady);
        if(!targetReady)
        {
            smooth=target;targetReady=true;curvedPitch=target.detuneCurve!=0.f;
            directMix = target.subDirect;
            subOctave = target.subOctave;
        }
        else
        {
            const float move=float(-std::expm1(-n/(.006*rate)));
            auto update=[&](float& v,float goal){v=std::abs(v-goal)<1.e-6f?goal:v+move*(goal-v);};
            update(smooth.mix,target.mix);update(smooth.sub,target.sub);update(smooth.pm,target.pm);
            update(smooth.drive,target.drive);update(smooth.outputComp,target.outputComp);smooth.ratio=target.ratio;
            smooth.subDirect = target.subDirect;
            smooth.subOctave = target.subOctave;
            if (curvedPitch || target.detuneCurve != 0.f)
            {
                // Moving a pair together keeps its average in cents on the centre pitch throughout the glide.
                curvedPitch = target.detuneCurve != 0.f;
                for (size_t i = 4; i < smooth.pitch.size(); ++i)
                {
                    const auto before = smooth.pitch[i];
                    update(smooth.pitch[i], target.pitch[i]);
                    if (smooth.pitch[i] == before)
                        smooth.pitch[i] = target.pitch[i];
                    const bool moving = smooth.pitch[i] != target.pitch[i];
                    smooth.pitch[6 - i] = moving ? 1.f / smooth.pitch[i] : target.pitch[6 - i];
                    curvedPitch |= moving;
                }
            }
            else
                for (size_t i = 0; i < smooth.pitch.size(); ++i)
                    update(smooth.pitch[i], target.pitch[i]);
            for (size_t i = 0; i < smooth.left.size(); ++i)
            {
                update(smooth.left[i],target.left[i]);
                update(smooth.right[i],target.right[i]);
            }
            const bool wasHarmonizing = smooth.harmony > 0.f;
            update(smooth.harmony, target.harmony);
            if (wasHarmonizing)
                for (size_t i = 0; i < smooth.harmonyPitch.size(); ++i)
                    update(smooth.harmonyPitch[i], target.harmonyPitch[i]);
            else
                smooth.harmonyPitch = target.harmonyPitch;
        }
        const auto& c=smooth;
        balancedWings = linkedHistory && c.left == c.right;
        oversample=oversamplingFactor(rate);
        const double internal=rate*oversample,unit=4294967296./internal;
        const auto step = [rate, unit](double f) {
            return f > 0 && f < .485 * rate ? uint32_t(std::llround(f * unit)) : 0u;
        };
        if (hz != tunedHz || rate != tunedRate || c.pitch != tunedPitch || tunedSplit != split)
        {
            if (rate != tunedRate)
            {
                subSmoothing = float(-std::expm1(-1. / (.004 * internal)));
                subIncrementLimit = .485 * rate * unit;
            }
            tunedHz = hz;
            tunedRate = rate;
            tunedPitch = c.pitch;
            tunedSplit = split;
            harmonicTuned = false;
            for(size_t i=0;i<phases.size();++i)
            {
                const double f=hz*c.pitch[i];steps[i]=step(f);
                bands[i]=waves.extendedBand(0,std::min(1023.,.47*rate/std::max(1.,f)));
                if (split) movingBands[i] = waves.extendedBand(0, .47 * rate / (f + vectorSaw::edgeMotionHz));
            }
            subStep = step(.5 * hz);
            playedSubStep = step(hz);
            subFullIncrement = hz * unit;
            playedSubHeadroom = float(std::clamp((subIncrementLimit - subFullIncrement) / (.035 * subIncrementLimit), 0., 1.));
            carrierStep = step(hz);
        }
        if (c.harmony > 0.f)
        {
            if (!harmonyReady)
            {
                harmonyPhases = phases;
                harmonyReady = true;
            }
            if (!harmonicTuned || c.harmonyPitch != tunedHarmony)
            {
                tunedHarmony = c.harmonyPitch;
                harmonicTuned = true;
                for (size_t i = 0; i < harmonyPhases.size(); ++i)
                {
                    if (i == 3) continue;
                    const auto frequency = hz * c.pitch[i] * c.harmonyPitch[i];
                    harmonySteps[i] = step(frequency);
                    if (harmonySteps[i])
                    {
                        harmonyBands[i] = waves.extendedBand(0, std::min(1023., .47 * rate / std::max(1., frequency)));
                        if (split) movingHarmonyBands[i] = waves.extendedBand(0, .47 * rate / (frequency + vectorSaw::edgeMotionHz));
                    }
                }
            }
        }
        // Limit PM sideband occupancy as pitch or modulator ratio increases.
        const double available=std::max(0.,(.45*rate/std::max(1.,hz)-1.)/c.ratio-.7);
        pmIndex=float(std::min(available,4.2*c.pm*c.pm+.12*c.pm));
        pmDc=0;
        if(c.ratio==1 && pmIndex>0)
        {
            // mean(cos(x + beta*sin(x))) = -J1(beta). The bounded beta range
            // converges quickly, and this runs once per control span, not per sample.
            double term=.5*pmIndex,sum=term,factor=-.25*pmIndex*pmIndex;
            for(int j=1;j<=9;++j){term*=factor/(j*(j+1));sum+=term;}pmDc=float(-sum);
        }
        const float warp=float(std::tan(juce::MathConstants<double>::pi*std::min(cutoff,.46*rate)/internal));
        g=warp/(1.f+warp);k=std::clamp(float((2.-damping)/1.9*3.80),0.f,3.80f);
        steepFilter.prepare(steep, warp, morph);
    }
    std::array<float,2> next(const Waves& waves,const Controls& c,const DecimatorDesign& h,float coreL,float coreR,float wet,int filterType,
                             float noise = 0.f, float steep = 0.f, double drift = 1.,
                             const vectorFilter::Drive* drive = nullptr, float morph = 0.f,
                             float spacingBefore = 0.f, float spacingAfter = 0.f) noexcept
    {
        if (linkedHistory && (!balancedWings || coreL != coreR))
        {
            // The right filter and decimator histories are identical to the left until the
            // stereo inputs split. Materialize them before consuming the first different sample.
            ladder[1] = ladder[0];
            steepFilter.mirrorLeftHistory();
            toneLowCut.mirrorLeftHistory();
            first[1] = first[0];
            second[1] = second[0];
            linkedHistory = false;
        }
        return linkedHistory ? nextChannels<1>(waves,c,h,coreL,coreR,wet,filterType,noise,steep,drift,drive,morph,spacingBefore,spacingAfter)
                             : nextChannels<2>(waves,c,h,coreL,coreR,wet,filterType,noise,steep,drift,drive,morph,spacingBefore,spacingAfter);
    }
  private:
    template <int channels>
    std::array<float,2> nextChannels(const Waves& waves,const Controls& c,const DecimatorDesign& h,float coreL,float coreR,
                                    float wet,int filterType,float noise,float steep,double drift,
                                    const vectorFilter::Drive* drive,float morph,float spacingBefore,float spacingAfter) noexcept
    {
        const bool driven = drive && drive->active();
        const bool cutTone = toneLowCut.active();
        float high[2][4]{};const float inv=1.f/oversample;
        for(int s=0;s<oversample;++s)
        {
            // Interpolate within the oversampled path so an automated edge never jumps at a host sample boundary.
            const float t=float(s+1)*inv;
            const auto split = vectorSaw::prepare(waves, spacingBefore + (spacingAfter - spacingBefore) * t);
            float wingGain = 1.f;
            if (wingFadeRemaining > 0)
            {
                // Clock the unison and harmony oscillators through the fade so they open on their running phase.
                const auto progress = float(wingFadeSamples - wingFadeRemaining) * wingFadeScale;
                wingGain = progress * progress * (3.f - 2.f * progress);
                --wingFadeRemaining;
            }
            float stackL=0,stackR=0;const auto center=phases[3];
            for(size_t i=0;i<phases.size();++i)
            {
                if(!steps[i])continue;
                const auto phase=phases[i];phases[i]+=vectorDrift::advanceStep(steps[i],drift);
                const auto saw = vectorSaw::apply(waves, phase, split, bands[i], movingBands[i], readSaw);
                if(i==3){stackL+=.70f*saw;if constexpr(channels==2)stackR+=.70f*saw;}
                else
                {
                    // Wavetable saws carry -2/pi of the first sine partial. Remove that partial
                    // from every detuned wing so their phase cannot erase the tuned centre.
                    float wing=.172f*(saw+.6366197724f*lookup(waves.sine.data(),phase));
                    if (c.harmony > 0.f && harmonySteps[i])
                    {
                        const auto position = harmonyPhases[i];
                        harmonyPhases[i] += vectorDrift::advanceStep(harmonySteps[i], drift);
                        const float harmonic = .172f * vectorSaw::apply(waves, position, split, harmonyBands[i],
                                                                      movingHarmonyBands[i], readSaw);
                        // The alternate wing keeps its own first partial. Only the unison wing
                        // shares the tuned centre's frequency and needs that partial removed.
                        wing += c.harmony * (harmonic - wing);
                    }
                    if (wingGain != 1.f) wing *= wingGain;
                    stackL+=wing*c.left[i];if constexpr(channels==2)stackR+=wing*c.right[i];
                }
            }
            float body=0;
            // Slide the routing and octave changes without resetting the sub's phase.
            const auto slew = [this](float& actual, float goal) {
                if (actual == goal) return;
                const float difference = goal - actual;
                const float next = actual + subSmoothing * difference;
                actual = std::abs(difference) <= .00001f || next == actual ? goal : next;
            };
            slew(directMix, c.subDirect);
            slew(subOctave, c.subOctave);
            auto subIncrement = subStep;
            float subHeadroom = 1.f;
            if (subOctave == 1.f)
            {
                subIncrement = playedSubStep;
                subHeadroom = playedSubHeadroom;
            }
            else if (subOctave > 0.f)
            {
                const double moving = subFullIncrement * (.5 + .5 * subOctave);
                subHeadroom = float(std::clamp((subIncrementLimit - moving) / (.035 * subIncrementLimit), 0., 1.));
                subIncrement = subHeadroom > 0.f ? uint32_t(std::llround(moving)) : 0u;
            }
            if(subIncrement)
            {
                body=c.sub*.78f*lookup(waves.sine.data(),subPhase);
                if (subHeadroom != 1.f) body *= subHeadroom;
                subPhase+=subIncrement;
            }
            if (subFadeRemaining > 0)
            {
                const float progress = float(subFadeSamples - subFadeRemaining) * subFadeScale;
                body *= progress * progress * (3.f - 2.f * progress);
                --subFadeRemaining;
            }
            const auto centeredSub = (.48f * body) * c.mix;
            const auto protectedSub = driven ? centeredSub : 0.f;
            const auto directSub = directMix != 0.f ? directMix * centeredSub : 0.f;
            if(carrierStep&&c.pm>0)
            {
                const float mod=lookup(waves.sine.data(),center*uint32_t(c.ratio));
                const auto offset=int64_t(mod*pmIndex*683565275.58);
                // A cosine carrier remains in quadrature with the tuned saw's sine fundamental.
                // Even a moving PM index cannot directly cancel the central bass pitch.
                body+=.70f*c.pm*(lookup(waves.sine.data(),center+uint32_t(offset)+0x40000000u)-pmDc);
            }
            if (cutTone)
                toneLowCut.advance(subSmoothing);
            for(int ch=0;ch<channels;++ch)
            {
                const float src=ch?coreR:coreL;
                const float clean=previousCore[ch]+(src-previousCore[ch])*t;
                const float generator=.48f*((ch?stackR:stackL)+body);
                const float tonal=clean+c.mix*(generator-clean);
                float dry=noise==0.f?tonal:tonal+noise;
                // Apply only the filtered difference from the oscillators. The centered
                // sine and noise keep their existing routing into and around the ladder.
                if (cutTone)
                    dry += toneLowCut.correction(ch, tonal - centeredSub);
                const auto filterInput = directSub == 0.f
                    ? (driven ? drive->oversampled(dry - protectedSub) + protectedSub : dry)
                    : (driven ? drive->oversampled(dry - protectedSub) + (protectedSub - directSub) : dry - directSub);
                auto filtered=ladder[ch].next(filterInput,g,k,c.drive,filterType)*c.outputComp;
                if (steep > 0.f || morph > 0.f)
                    filtered = steepFilter.next(ch, filtered, filterType, steep, morph);
                high[ch][s] = directSub == 0.f ? dry + wet * (filtered - dry)
                                               : dry + wet * (filtered + directSub - dry);
            }
        }
        previousCore[0]=coreL;previousCore[1]=coreR;
        std::array<float,2> output;
        for(int ch=0;ch<channels;++ch)
        {
            float l=first[ch].pair(high[ch][0],high[ch][1],h);
            output[size_t(ch)]=oversample==4?second[ch].pair(l,first[ch].pair(high[ch][2],high[ch][3],h),h):l;
        }
        if constexpr (channels == 1) output[1] = output[0];
        return output;
    }
};
}
