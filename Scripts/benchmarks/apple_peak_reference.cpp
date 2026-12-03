// Offline macOS AU versus VST3 sample-peak benchmark. No audio device is opened.
// Build with the adjacent CMakeLists.txt and a local JUCE checkout. Pass Beacon Limiter.vst3 as argv[1].
#include "apple_offline.h"
#include <array>
#include <cmath>
#include <iomanip>
#include <iostream>
#include <juce_audio_processors/juce_audio_processors.h>
#include <juce_audio_formats/juce_audio_formats.h>
#include "../../Source/Engine/LoudnessMeter.h"
#include <stdexcept>
#include <vector>
namespace
{
using namespace juce;
using namespace apple_reference;
constexpr int total = fs * 5;
Stereo fixture()
{
    auto in = makeStereo(total);
    for (int i = 0; i < total; ++i)
    {
        float gain = 0;
        double t = (double)i / fs;
        if (t >= .5 && t < 4.5)
            gain = .25f;
        if (t >= 1.25 && t < 2.25)
            gain = std::pow(10.f, 6.f / 20.f);
        if (t >= 3.0 && t < 4.0 && (i - 3 * fs) % 6000 < 576)
            gain = std::pow(10.f, 6.f / 20.f);
        const auto x = i == 1000 ? .125f : gain * (float)std::sin(2. * MathConstants<double>::pi * 1000. * i / fs);
        in[0][i] = x;
        in[1][i] = x * .5f;
    }
    return in;
}
Stereo apple(const Stereo &in)
{
    return renderApple(in, kAudioUnitSubType_PeakLimiter, "Apple AUPeakLimiter", [](AudioUnit unit) {
        check(AudioUnitSetParameter(unit, kLimiterParam_AttackTime, kAudioUnitScope_Global, 0, .001f, 0),
              "AU attack");
        check(AudioUnitSetParameter(unit, kLimiterParam_DecayTime, kAudioUnitScope_Global, 0, .060f, 0),
              "AU decay");
        check(AudioUnitSetParameter(unit, kLimiterParam_PreGain, kAudioUnitScope_Global, 0, 0.f, 0), "AU pregain");
    });
}
double peak(const std::vector<float> &a, int first, int n)
{
    double p = 0;
    for (int i = first; i < first + n; ++i)
        p = std::max(p, std::abs((double)a[(size_t)i]));
    return p;
}
double db(double x)
{
    return 20. * std::log10(std::max(1.e-15, x));
}
int latencyOf(const Stereo &s)
{
    return (int)std::distance(s[0].begin(), std::max_element(s[0].begin(), s[0].begin() + 16000)) - 1000;
}
double harmonicDb(const std::vector<float> &a, int start)
{
    constexpr int n = 14400;
    double energy = 0, fundamental = 0;
    for (int h = 1; h <= 10; ++h)
    {
        double re = 0, im = 0;
        for (int i = 0; i < n; ++i)
        {
            const auto ph = 2. * MathConstants<double>::pi * 1000 * h * i / fs;
            re += a[start + i] * std::cos(ph);
            im += a[start + i] * std::sin(ph);
        }
        if (h == 1)
            fundamental = std::hypot(re, im);
        else
            energy += re * re + im * im;
    }
    return db(std::sqrt(energy) / fundamental);
}
Stereo beacon(const Stereo &in, const File &path, double target, bool truePeak)
{
    AudioPluginFormatManager fm;
    addDefaultFormatsToManager(fm);
    OwnedArray<PluginDescription> desc;
    for (auto *f : fm.getFormats())
        if (f->getName() == "VST3")
            f->findAllTypesForFile(desc, path.getFullPathName());
    require(desc.size() == 1 && desc[0]->name == "Beacon Limiter", "Expected Beacon Limiter VST3");
    String err;
    auto p = fm.createPluginInstance(*desc[0], fs, block, err);
    require(p != nullptr, "Beacon failed to instantiate");
    std::cout << "Beacon Limiter " << desc[0]->version << "\n";
    auto param = [&](const String &name, String physical, bool required)
    {
        for (auto *x : p->getParameters())
            if (x->getName(128).equalsIgnoreCase(name))
            {
                float norm = x->getValueForText(physical);
                x->setValueNotifyingHost(norm);
                std::cout << "  " << name << " = " << x->getText(x->getValue(), 64) << ' ' << x->getLabel()
                          << "\n";
                return;
            }
        require(!required, "Beacon parameter missing");
    };
    param("Input gain", "0", true);
    param("Ceiling", String(target, 1), true);
    param("Release", "60", true);
    param("True peak", truePeak ? "1" : "0", truePeak);
    if (truePeak)
    {
        param("Hold", "12", true);
        param("Safety margin", "0.15", true);
    }
    p->prepareToPlay(fs, block);
    auto out = in;
    const int length=(int)in[0].size();
    MidiBuffer midi;
    for (int i=0;i<length;i+=block)
    {
        int n=std::min(block,length-i);
        float *channels[]{out[0].data() + i, out[1].data() + i};
        juce::AudioBuffer<float> b(channels, 2, n);
        p->processBlock(b, midi);
    }
    p->releaseResources();
    return out;
}
void report(const char *name, const Stereo &s)
{
    int lag = latencyOf(s);
    require(lag >= 0 && lag < 10000, "Unable to align impulse");
    for (auto &ch : s)
        for (float x : ch)
            require(std::isfinite(x), "Nonfinite signal");
    std::cout << name << ": impulse delay=" << lag
              << " frames; below-threshold gain=" << db(peak(s[0], fs * .7 + lag, 4800) / .25)
              << " dB; sustained 1 kHz peak=" << db(peak(s[0], fs * 1.65 + lag, 14400))
              << " dBFS; 12ms burst peak=" << db(peak(s[0], fs * 3 + lag, fs))
              << " dBFS; steady H2..H10/fundamental=" << harmonicDb(s[0], fs * 1.65 + lag) << " dB\n";
}
void musicPair(const File& source,const File& destination,const File& plugin,double ceiling,int auLatency,int vstLatency)
{
    WavAudioFormat wav;
    std::unique_ptr<AudioFormatReader> reader(wav.createReaderFor(source.createInputStream().release(),true));
    require(reader && reader->sampleRate==fs && reader->numChannels==2 && reader->lengthInSamples>=fs && reader->lengthInSamples<int64(fs)*600,
            "Use a stereo 48 kHz WAV between one second and ten minutes.");
    const int count=(int)reader->lengthInSamples;
    juce::AudioBuffer<float> input(2,count);
    require(reader->read(&input,0,count,0,true,true),"Cannot decode audition source.");
    const auto peak=input.getMagnitude(0,count);
    require(std::isfinite(peak) && peak>1.e-7f,"Supply a non-silent program.");
    const float drive=Decibels::decibelsToGain(4.f)/peak;
    auto driven=makeStereo(count+std::max(auLatency,vstLatency)+block);
    for(int ch=0;ch<2;++ch)for(int i=0;i<count;++i)driven[ch][i]=input.getSample(ch,i)*drive;
    auto a=apple(driven),b=beacon(driven,plugin,ceiling,true);
    auto meterA=std::make_unique<studio::LoudnessMeter>();
    auto meterB=std::make_unique<studio::LoudnessMeter>();
    meterA->prepare(fs);meterB->prepare(fs);
    meterA->push(a[0].data()+auLatency,a[1].data()+auLatency,count);
    meterB->push(b[0].data()+vstLatency,b[1].data()+vstLatency,count);
    const auto common=std::min(meterA->read().integrated,meterB->read().integrated)-1.f;
    require(std::isfinite(common),"Insufficient program for a gated match.");
    auto gain=[&](const studio::LoudnessMeter& m){
        float lo=0.f,hi=1.f;
        for(int i=0;i<30;++i){auto mid=.5f*(lo+hi);if(m.integratedAtGain(mid)<common)lo=mid;else hi=mid;}
        return .5f*(lo+hi);
    };
    const auto ga=gain(*meterA),gb=gain(*meterB);
    require(!destination.exists() && destination.createDirectory().wasOk(),"Choose a new output directory.");
    auto write=[&](const char* name,const Stereo& src,int latency,float level){
        auto dest=destination.getChildFile(name);std::unique_ptr<OutputStream> os=dest.createOutputStream();
        auto w=wav.createWriterFor(os,AudioFormatWriterOptions().withNumChannels(2).withSampleRate(fs).withBitsPerSample(32).withSampleFormat(AudioFormatWriterOptions::SampleFormat::floatingPoint));
        require(bool(w),"Could not create audition WAV");
        juce::AudioBuffer<float> part(2,2048);
        for(int start=0;start<count;start+=2048){const auto n=std::min(2048,count-start);
            for(int ch=0;ch<2;++ch)part.copyFrom(ch,0,src[ch].data()+latency+start,n,level);
            require(w->writeFromAudioSampleBuffer(part,0,n),"Could not write audition WAV");}
    };
    const bool reversed=Random::getSystemRandom().nextBool();
    write(reversed?"Render Y.wav":"Render X.wav",a,auLatency,ga);write(reversed?"Render X.wav":"Render Y.wav",b,vstLatency,gb);
    StringArray notes;
    notes.add("Original local program: "+source.getFileName());notes.add("No preference has been recorded.");
    notes.add(String("Apple AUPeakLimiter = ")+(reversed?"Y":"X")+"; Beacon true peak = "+(reversed?"X":"Y"));
    notes.add("48 kHz / stereo / float32 / 128-frame host blocks. Identical input boost: "+String(Decibels::gainToDecibels(drive),3)+" dB.");
    notes.add("Apple: 1 ms attack, 60 ms decay, 0 dB pre-gain. Beacon: true peak, "+String(ceiling,1)+" dB ceiling, 12 ms hold, 60 ms release, 0.15 dB extra margin.");
    notes.add("Latency removed: Apple "+String(auLatency)+" frames; Beacon "+String(vstLatency)+" frames. Equal duration: "+String(count)+" frames.");
    notes.add("Matched program loudness: "+String(meterA->integratedAtGain(ga),4)+" / "+String(meterB->integratedAtGain(gb),4)+" LUFS.");
    require(destination.getChildFile("Answer key.txt").replaceWithText(notes.joinIntoString("\n")),"Could not save audition provenance");
}
} // namespace
int main(int argc, char **argv)
{
    juce::ScopedJuceInitialiser_GUI init;
    try
    {
        const bool musical=argc==5 && String(argv[2])=="--music";
        require(argc == 2 || (argc == 3 && String(argv[2]) == "--both") || musical,
                "Pass the path to Beacon Limiter.vst3, optionally followed by --both for true-peak calibration.");
        std::cout
            << std::fixed << std::setprecision(4)
            << "48 kHz / 128 frames / stereo float32. AUPeakLimiter attack 1 ms, decay 60 ms, pre-gain 0 dB.\n";
        auto in = fixture();
        auto ref = apple(in);
        const auto level = db(peak(ref[0], fs * 1.65 + latencyOf(ref), 14400));
        require(level >= -18.05 && level <= .05,
                "Reference steady peak is outside Beacon ceiling range; comparison unavailable");
        const double target = std::round(level * 10.) * .1;
        const File path(String::fromUTF8(argv[1]));
        auto test = beacon(in, path, target, false);
        report("Apple", ref);
        report("Beacon sample peak", test);
        std::cout << "Float fixture H2..H10/fundamental=" << harmonicDb(in[0], fs * 1.65)
                  << " dB; results below -140 dB are near the float-analysis floor.\n";
        if (argc == 3 || musical)
        {
            auto same = beacon(in, path, target, true);
            report("Beacon true peak, same ceiling", same);
            const auto observed = db(peak(same[0], fs * 1.65 + latencyOf(same), 14400));
            const double adjusted = std::clamp(std::round((target + level - observed) * 10.) * .1, -18., 0.);
            auto matched = beacon(in, path, adjusted, true);
            report("Beacon true peak, steady output calibrated", matched);
            if(musical)musicPair(File::getCurrentWorkingDirectory().getChildFile(String::fromUTF8(argv[3])),
                                  File::getCurrentWorkingDirectory().getChildFile(String::fromUTF8(argv[4])),path,adjusted,latencyOf(ref),latencyOf(matched));
        }
        std::cout << "Beacon ceiling matched to the measured sustained Apple 1 kHz peak (nearest 0.1 dB). "
                     "Independent sample-domain measurements; distinct attack/release laws. These results do not "
                     "measure true peak or subjective transparency.\n";
        return 0;
    }
    catch (const std::exception &e)
    {
        std::cerr << e.what() << "\n";
        return 1;
    }
}
