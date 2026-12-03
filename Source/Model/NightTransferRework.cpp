#include "NightTransferRework.h"
#include "DeviceSlots.h"
#include "FactorySound.h"
#include "MidiFiles.h"
#include "ProductionNotes.h"
#include "PublishFile.h"
#include "VectorModulation.h"
#include <juce_audio_formats/juce_audio_formats.h>
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>

namespace studio
{
namespace
{
using namespace juce;
using factorySound::patch;
constexpr double bpm = 128., beatSeconds = 60. / bpm, rate = 48000., tau = MathConstants<double>::twoPi;
constexpr auto bank = "Sources/Audio/Night Transfer - Minimal Mix";
enum class Phase { perimeter, lock, pressure, service, air, reroute, contact, exit };
struct Section { Phase phase; const char* name; int bars; uint32 colour; };
constexpr Section form[]{
    {Phase::perimeter, "Perimeter", 8, 0xff759eaa}, {Phase::lock, "Lock", 16, 0xff81bcae},
    {Phase::pressure, "Pressure", 16, 0xff7bb7cf}, {Phase::service, "Service Loop", 16, 0xffa698c3},
    {Phase::air, "Midnight Air", 16, 0xffa685b5}, {Phase::reroute, "Re-entry", 8, 0xffd1a580},
    {Phase::contact, "Contact", 24, 0xff80ceb6}, {Phase::exit, "Empty Platform", 8, 0xff819eaf}
};

struct Noise
{
    std::uint32_t state;
    double next()
    {
        state ^= state << 13;
        state ^= state >> 17;
        state ^= state << 5;
        return double(state)/2147483648. - 1.;
    }
};
struct Pole
{
    explicit Pole(double hz) : step(1.-std::exp(-tau*hz/rate)) {}
    double low(double sample) { memory += step*(sample-memory); return memory; }
    double high(double sample) { return sample-low(sample); }
    double memory = 0., step;
};
AudioBuffer<float> boot()
{
    AudioBuffer<float> out(1, roundToInt(.353*rate));
    Noise noise{0x82dae43bu}; Pole high(1790.), low(9700.);
    for (int i = 0; i < out.getNumSamples(); ++i)
    {
        const auto t = i/rate;
        const auto phase = tau*(48.6*t + 126.*.027*(1.-std::exp(-t/.027)) + 252.*.0042*(1.-std::exp(-t/.0042)));
        const auto weight = .95*std::exp(-t/.075) + .32*std::exp(-t/.023);
        const auto thump = std::sin(phase)*weight;
        const auto snap = .18*high.high(noise.next())*std::exp(-t/.0042);
        const auto foot = .09*std::sin(tau*(88.*t + .42*(1.-std::exp(-t/.011))))*std::exp(-t/.045);
        out.setSample(0, i, float(low.low(std::tanh((thump+snap+foot)*1.7))*std::min(1., i/19.)));
    }
    return out;
}
AudioBuffer<float> underside(const AudioBuffer<float>& kick)
{
    AudioBuffer<float> out(1, roundToInt(.61*rate));
    const int first = roundToInt(.036*rate), second = roundToInt(.128*rate), third = roundToInt(.231*rate);
    auto tap = [&](int frame) {
        return frame >= 0 && frame < kick.getNumSamples() ? kick.getSample(0, frame) : 0.f;
    };
    Pole body(93.), high(34.), polish(123.);
    for (int i = 0; i < out.getNumSamples(); ++i)
    {
        const auto t = i/rate;
        const auto input = .70*tap(i-first) + .41*tap(i-second) - .33*tap(i-third);
        out.setSample(0, i, float(polish.low(high.high(body.low(input)))*std::exp(-t/.33)));
    }
    return out;
}
AudioBuffer<float> clap(int character)
{
    AudioBuffer<float> out(2, roundToInt(.293*rate));
    Noise mid{0x557cc39bu+std::uint32_t(character)*43u}, side{0x71b953ffu+std::uint32_t(character)*19u};
    Pole high[]{Pole(992.),Pole(1180.)}, low[]{Pole(6910.),Pole(5840.)};
    constexpr std::array<double,3> taps{0.,.0082,.0215};
    for (int i = 0; i < out.getNumSamples(); ++i)
    {
        const double t = i/rate, core = mid.next(), width = side.next();
        for (int channel = 0; channel < 2; ++channel)
        {
            double env = 0.;
            for (size_t j = 0; j < taps.size(); ++j)
            {
                const auto age = t-taps[j] - (j == 1 ? channel*.00085 + character*.0008 : 0.);
                if (age >= 0.)
                    env += std::min(1., age/.00075)*std::exp(-age/(j == 2 ? .064 : .006));
            }
            const auto sample = high[channel].high(low[channel].low(.76*core+(channel ? -.24 : .24)*width));
            out.setSample(channel, i, float(std::tanh(1.2*sample*env)));
        }
    }
    return out;
}
AudioBuffer<float> hats(bool open)
{
    AudioBuffer<float> out(2, roundToInt((open ? .307 : .109)*rate));
    Noise noise{open ? 0xaa533c27u : 0xaa4782bau};
    Pole high[]{Pole(5600.),Pole(6250.)}, low[]{Pole(13800.),Pole(12700.)};
    for (int i = 0; i < out.getNumSamples(); ++i)
    {
        const double t = i/rate;
        const auto rings = .33*std::sin(tau*1901.2*t)*std::sin(tau*4510.1*t) +
                           .24*std::sin(tau*5173.2*t)*std::sin(tau*2917.8*t);
        const auto core = noise.next();
        const auto env = std::min(1.,t/.0007)*(.75*std::exp(-t/(open ? .086 : .021))+.38*std::exp(-t/.0058));
        for (int channel = 0; channel < 2; ++channel)
        {
            const auto airy = rings + .52*core + .21*noise.next();
            out.setSample(channel, i, float(low[channel].low(high[channel].high(airy))*env));
        }
    }
    return out;
}
AudioBuffer<float> shaker(int character)
{
    AudioBuffer<float> out(2, roundToInt(.146*rate));
    Noise noise{0x931b5d71u+std::uint32_t(character)*1537u};
    Pole high[]{Pole(4200.),Pole(5250.)}, low[]{Pole(11300.),Pole(12100.)};
    for (int i = 0; i < out.getNumSamples(); ++i)
    {
        const auto t = i/rate;
        const auto bounce = t > .016 ? .34*std::exp(-(t-.016)/.031) : 0.;
        const auto shape = std::min(1.,t/.0036) * (std::exp(-t/(character ? .043 : .028)) + bounce);
        const auto mid = noise.next();
        for (int channel = 0; channel < 2; ++channel)
            out.setSample(channel, i, float(low[channel].low(high[channel].high(.66*mid+.34*noise.next()))*shape));
    }
    return out;
}
AudioBuffer<float> relay()
{
    AudioBuffer<float> out(1, roundToInt(.129*rate));
    Noise noise{0x2217f602u}; Pole edge(1410.);
    for (int i = 0; i < out.getNumSamples(); ++i)
    {
        const double t = i/rate;
        const double frame = .62*std::sin(tau*432.*t)*std::exp(-t/.023)
            + .26*std::sin(tau*1163.9*t)*std::exp(-t/.011)
            + .13*std::sin(tau*2306.2*t)*std::exp(-t/.006);
        const double click = .36*edge.high(noise.next())*std::exp(-t/.0067);
        out.setSample(0, i, float(std::tanh(1.25*(click+frame))*std::min(1.,t/.00064)));
    }
    return out;
}
AudioBuffer<float> vent()
{
    AudioBuffer<float> out(2, roundToInt(2.*beatSeconds*rate));
    Noise mid{0x5b71639au}, side{0x02151ef8u};
    Pole hp[]{Pole(210.),Pole(290.)}, rasp[]{Pole(1010.),Pole(1310.)}, crown[]{Pole(5200.),Pole(5620.)};
    for (int i = 0; i < out.getNumSamples(); ++i)
    {
        const auto phase = double(i)/out.getNumSamples(), core = mid.next(), width = side.next();
        const auto swell = std::pow(phase,2.3)*std::min(1.,(1.-phase)*14.);
        for (int ch = 0; ch < 2; ++ch)
        {
            const auto breath = hp[ch].high(.72*core+(ch ? width : -width)*.28);
            const auto ring = .14 + .86*phase;
            const auto texture = (1.-ring)*rasp[ch].low(breath) + ring*crown[ch].low(breath);
            out.setSample(ch, i, float(texture*swell));
        }
    }
    return out;
}

Result collect(const File& folder, const char* name, AudioBuffer<float> audio, float target)
{
    const auto peak = audio.getMagnitude(0, audio.getNumSamples());
    if (!(peak > 0.f) || !std::isfinite(peak))
        return Result::fail("Could not create the source " + String(name));
    audio.applyGain(target/peak);
    for (int channel = 0; channel < audio.getNumChannels(); ++channel)
        audio.applyGainRamp(channel, audio.getNumSamples()-192, 192, 1.f, 0.f);
    const auto file = folder.getChildFile(String(name) + ".wav");
    TemporaryFile pending(file);
    std::unique_ptr<OutputStream> stream = pending.getFile().createOutputStream();
    auto writer = WavAudioFormat().createWriterFor(stream, AudioFormatWriterOptions().withSampleRate(rate)
        .withNumChannels(audio.getNumChannels()).withBitsPerSample(24));
    if (!writer || !writer->writeFromAudioSampleBuffer(audio, 0, audio.getNumSamples()) || !writer->flush())
        return Result::fail("Could not write " + file.getFileName());
    writer.reset();
    return publishNewFile(pending.getFile(), file) ? Result::ok() : Result::fail("Could not collect " + file.getFileName());
}
Result kit(const File& folder)
{
    if (auto r = folder.createDirectory(); r.failed()) return r;
    auto kick = boot();
    auto depth = underside(kick);
    if (auto r = collect(folder,"Floor kick",std::move(kick),.94f); r.failed()) return r;
    if (auto r = collect(folder,"Undertow",std::move(depth),.81f); r.failed()) return r;
    if (auto r = collect(folder,"Dust clap A",clap(0),.78f); r.failed()) return r;
    if (auto r = collect(folder,"Dust clap B",clap(1),.75f); r.failed()) return r;
    if (auto r = collect(folder,"Open foil",hats(true),.73f); r.failed()) return r;
    if (auto r = collect(folder,"Closed foil",hats(false),.65f); r.failed()) return r;
    if (auto r = collect(folder,"Dry shaker A",shaker(0),.77f); r.failed()) return r;
    if (auto r = collect(folder,"Dry shaker B",shaker(1),.74f); r.failed()) return r;
    if (auto r = collect(folder,"Relay hit",relay(),.69f); r.failed()) return r;
    return collect(folder,"Arcing vent",vent(),.79f);
}

Track strip(const char* type, const char* name, uint32 tint, float gain)
{
    auto track = makeTrack(type, name, 0);
    track.colour = Colour(tint);
    track.gain = gain;
    return track;
}
void voice(Track& track, PluginSlot slot)
{
    track.instrument = slot.identifier;
    track.instrumentPlugin = std::move(slot);
}
void place(Track& track, const char* sample, double at, double seconds, float gain, double fade = .01,
           double offset = 0.)
{
    Clip clip;
    clip.name = sample;
    clip.file = String(bank) + "/" + sample + ".wav";
    clip.beat = at;
    clip.length = seconds/beatSeconds;
    clip.offset = offset;
    clip.gain.trimDb = gain;
    clip.gain.fadeOut.start = seconds-fade;
    clip.gain.fadeOut.end = seconds;
    track.clips.push_back(std::move(clip));
}

struct Pulse { int step; int pitch; int velocity; double length; };
constexpr Pulse groove[]{
    {2,35,116,.30},{6,35,97,.25},{9,35,112,.19},{11,35,88,.18},{14,35,119,.36},
    {18,35,109,.30},{21,35,98,.23},{25,35,115,.20},{28,35,101,.36},{31,36,76,.15}
};
constexpr Pulse answer[]{
    {2,35,113,.42},{7,35,89,.13},{10,35,114,.29},{14,35,109,.22},
    {18,35,117,.34},{23,35,104,.15},{26,35,115,.31},{29,38,71,.21}
};
constexpr Pulse bare[]{
    {2,35,111,.36},{10,35,102,.28},{14,35,116,.26},{18,35,108,.39},{26,35,111,.29}
};
template <size_t N>
void pattern(Clip& clip, const Pulse (&hits)[N], double pos, bool cut, int pair)
{
    for (const auto& hit : hits)
    {
        if (cut && hit.step >= 26) continue;
        const int pitch = hit.pitch == 38 && pair%4 != 3 ? 35 : hit.pitch;
        const auto drift = hit.step % 2 ? .021 + (pair%3)*.006 : 0.;
        clip.notes.push_back({pitch, pos + hit.step*.25 + drift, hit.length, hit.velocity/127.f,
                              1, float(hit.velocity/160.)});
    }
}
void automation(std::vector<Point>& lane, double time, float value, Interpolation curve = Interpolation::linear)
{
    if (!lane.empty() && lane.back().beat == time)
        lane.back() = {time,value,curve};
    else lane.push_back({time,value,curve});
}
Clip phrase(const Section& section, int start)
{
    Clip result;
    result.name = section.name;
    result.beat = 4.*start;
    result.length = 4.*section.bars;
    return result;
}

void drums(Phase scene, int local, int count, double at, Track& kick, Track& rumble, Track& claps,
           Track& foil, Track& shakes, Track& taps, Track& sweep, Track& grit)
{
    const bool breakdown = scene == Phase::air;
    const bool lateIntro = scene == Phase::perimeter && local >= 4;
    const bool end = local == count-1;
    const bool gap = end && (scene == Phase::pressure || scene == Phase::service || scene == Phase::reroute);
    const bool roll = scene == Phase::lock || scene == Phase::pressure || scene == Phase::contact;
    const bool tail = scene == Phase::exit && local >= 6;
    if (!breakdown && !tail)
    {
        for (int quarter = 0; quarter < (gap ? 2 : 4); ++quarter)
        {
            if (scene == Phase::reroute && local < 2 && quarter%2) continue;
            place(kick,"Floor kick",at+quarter,.353,quarter%4 == 3 ? -.7f : 0.f);
            if ((roll || (scene == Phase::service && local < 8)) && (local%4 != 2 || quarter != 3))
                place(rumble,"Undertow",at+quarter+.095,.48,quarter%2 ? -1.5f : -.6f,.036);
        }
    }
    if (breakdown && local>=8 && local<14 && local%2==0)
        place(kick,"Floor kick",at,.265,-13.f,.037);

    if ((!breakdown && scene != Phase::perimeter && !tail) || lateIntro)
    {
        place(claps,local%4 == 1 ? "Dust clap B" : "Dust clap A",at+1.016,.264,-.8f,.018);
        if (!gap && (local%8 != 4 || scene != Phase::service))
            place(claps,local%2 ? "Dust clap A" : "Dust clap B",at+3.010,.276,0.f,.019);
        if (local%8==5 && roll)
            place(claps,"Dust clap B",at+3.79,.105,-13.5f,.026);
    }

    const bool bright = (roll && (scene != Phase::lock || local >= 8)) || scene == Phase::reroute;
    if ((!breakdown || local > 11) && (scene != Phase::perimeter || local>=2) && !tail)
    {
        for (int quarter = 0; quarter < (gap ? 2 : 4); ++quarter)
        {
            const bool open = bright && ((quarter+local)%3 != 0);
            const auto timing = (quarter%2 ? .487 : .511) + (local%3-1)*.004;
            place(foil,open ? "Open foil" : "Closed foil",at+quarter+timing,open ? .203 : .098,
                  (quarter%4==3 ? -1.2f : -3.f)-(breakdown ? 8.f : 0.f),open ? .045 : .012);
        }
        if (local%2 && !gap)
            place(foil,"Closed foil",at+2.791,.067,-11.4f,.015);
    }

    if (roll || lateIntro || (scene == Phase::service && local < 9))
    {
        constexpr double shuffle[]{.289,.781,1.28,1.773,2.275,2.776,3.272,3.786};
        for (size_t i = 0; i < std::size(shuffle); ++i)
        {
            if (gap && i >= 4) break;
            if ((local+i)%7 == 5 || (scene == Phase::lock && local<4 && i%2==0)) continue;
            const bool accent = (local+i)%3 == 0;
            place(shakes,i%2 ? "Dry shaker B" : "Dry shaker A",
                  at+shuffle[i]+((local+int(i))%5-2)*.0035,.11,accent ? -4.f : -9.7f,.023);
        }
    }

    if ((roll || scene == Phase::service) && local%2==0)
    {
        place(taps,"Relay hit",at+1.279,.105,local%4 ? -5.2f : -7.6f,.015);
        if (!gap && local%4==2) place(taps,"Relay hit",at+3.771,.07,-10.f,.013);
    }
    if (scene == Phase::reroute && local>=6)
        for (int i = 0; i < (gap ? 4 : 8); ++i)
            place(taps,"Relay hit",at+i*.5+(i%2?.015:0.),.081,-14.f+.67f*i,.014);
    if (end && scene != Phase::exit)
        place(sweep,"Arcing vent",at+2.,2.*beatSeconds,scene == Phase::reroute ? -2.8f : -7.6f,.037);
    if (gap)
        place(grit,"Arcing vent",at+3.375,.22,-11.5f,.05,.62);
}
}

juce::Result makeNightTransferRework(const juce::File& folder, Session& result)
{
    using namespace juce;
    if (folder.exists() && (!folder.isDirectory() || folder.getNumberOfChildFiles(File::findFilesAndDirectories) > 0))
        return Result::fail("Choose an empty folder for Night Transfer - Minimal Mix.");
    Session s;
    s.name = "Night Transfer - Minimal Mix";
    s.folder = folder;
    s.bpm = bpm;
    s.bars = 112;
    s.songEnd = 448.;
    s.loopStart = 320.;
    s.loopEnd = 384.;
    s.exportTailSeconds = 2.8;
    s.master = .90f;
    if (auto r = createLayout(folder); r.failed()) return r;
    if (auto r = kit(folder.getChildFile(bank)); r.failed()) return r;

    auto bass = strip("midi","Rail bass",0xff79cbb1,1.32f);
    auto contact = strip("midi","Filtered contact",0xff9aa8da,.70f);
    auto kick = strip("audio","Floor kick",0xffe1aa78,.61f);
    auto rumble = strip("audio","Undertow",0xff77ac91,.20f);
    auto claps = strip("audio","Dust claps",0xffdc9ca1,.40f);
    auto foil = strip("audio","Foil hats",0xff99bfcc,.31f);
    auto shaker = strip("audio","Skew shakers",0xffbfc88a,.25f);
    auto taps = strip("audio","Relay taps",0xffc9aa8d,.26f);
    auto sweep = strip("audio","Vent air",0xff8b9fc0,.26f);
    auto grit = strip("audio","Splices",0xffab8aad,.18f);
    auto rhythm = strip("group","Rhythm bus",0xffd1ad86,.90f);
    auto low = strip("group","Low end",0xff85c4a3,2.20f);
    auto texture = strip("group","Texture bus",0xff9dacc3,2.14f);
    auto room = strip("return","Small concrete room",0xffa48cc4,.57f);
    auto echo = strip("return","Duct echo",0xff9b9acc,.61f);

    voice(bass,patch("vector","Stack / Rubber Relay",{{"oscAShape",2},{"oscALevel",88},{"oscAUnison",1},
        {"stackMix",51},{"stackDetune",4.1f},{"stackWidth",0},{"stackPhase",15},{"stackSub",24},
        {"stackPM",16},{"stackRatio",2},{"stackDrive",10},{"cutoff",216},{"resonance",32},{"envAmount",27},
        {"ampAttack",3.2f},{"ampDecay",144},{"ampSustain",76},{"ampRelease",52},{"filterDecay",119},
        {"filterSustain",13},{"glideTime",34},{"output",-5.3f}}));
    constexpr auto layerB = vectorMod::targetCount;
    voice(contact,patch("vector","Stack / Slow Bloom",{{"oscAShape",0},{"oscALevel",55},{"oscAUnison",2},
        {"oscADetune",5.6f},{"oscAWidth",30},{"oscBShape",3},{"oscBTune",-12},{"oscBLevel",19},
        {"stackMix",44},{"stackDetune",11.6f},{"stackWidth",77},{"stackPhase",70},{"stackSub",0},
        {"stackPM",7},{"stackRatio",2},{"stackDrive",5.6f},{"cutoff",510},{"resonance",35},{"envAmount",24},
        {"ampAttack",39},{"ampDecay",372},{"ampSustain",52},{"ampRelease",296},{"filterAttack",81},
        {"filterDecay",292},{"filterSustain",39},{"layerBLevel",25},{"oscCShape",0},{"oscCLevel",44},
        {"oscCUnison",3},{"oscCDetune",15.3f},{"oscCWidth",94},{"oscDShape",3},{"oscDLevel",0},
        {"layerBCutoff",920},{"layerBAmpAttack",147},{"layerBAmpRelease",568},{"lfoRate",.27f},
        {"lfoPitch",.21f},{"lfoFilter",.9f},{"voiceLfoRate",.30f},{"route1Source",vectorMod::lfo2},
        {"route1Target",layerB+vectorMod::pan},{"route1Depth",5.7f},{"delayMix",0},{"output",-4.6f}}));
    if (bass.instrumentPlugin.state.isEmpty() || contact.instrumentPlugin.state.isEmpty())
        return Result::fail("Could not prepare the Minimal Mix instruments.");

    std::vector<Point> bassCut, bassPM, midCut, upperCut, echoCurve;
    int first = 0;
    for (const auto& section : form)
    {
        const auto phase = section.phase;
        SongSection marker;
        marker.name = section.name;
        marker.beat = 4.*first;
        marker.colour = Colour(section.colour);
        s.sections.push_back(std::move(marker));
        auto lowNotes = phrase(section,first), touchNotes = phrase(section,first);
        for (int local = 0; local < section.bars; ++local)
        {
            const double at = 4.*(first+local), pos = 4.*local;
            drums(phase,local,section.bars,at,kick,rumble,claps,foil,shaker,taps,sweep,grit);
            if (local%2) continue;
            const int pair = local/2;
            const bool end = local+2 == section.bars;
            const bool full = phase == Phase::pressure || phase == Phase::contact;
            if (phase != Phase::air && (phase != Phase::perimeter || local >= 4) &&
                (phase != Phase::reroute || local >= 2) && (phase != Phase::exit || local < 6))
            {
                if (phase == Phase::perimeter || phase == Phase::exit || (phase == Phase::service && local >= 8))
                    pattern(lowNotes,bare,pos,end,pair);
                else if (pair%2)
                    pattern(lowNotes,answer,pos,end && phase != Phase::contact,pair);
                else
                    pattern(lowNotes,groove,pos,false,pair);
            }
            if (phase == Phase::air && local >= 8 && pair%2 == 0)
                lowNotes.notes.push_back({35,pos+2.5,.82,.52f,1,.33f});

            if (phase == Phase::air && pair%2 == 0)
            {
                touchNotes.notes.push_back({47,pos+.05,6.7,.61f,1,.38f});
                if (pair == 2 || pair == 6)
                    touchNotes.notes.push_back({54,pos+1.17,5.45,.46f,1,.43f});
            }
            else if ((full && pair%2 == 1 && !end) || (phase == Phase::service && pair%2 == 0) ||
                     (phase == Phase::reroute && pair == 2) || (phase == Phase::perimeter && pair == 1))
            {
                touchNotes.notes.push_back({47,pos+2.76,.78,.68f,1,.37f});
                if (phase == Phase::contact && pair%4 == 3)
                    touchNotes.notes.push_back({54,pos+3.04,.38,.45f,1,.28f});
            }

            const float base = full ? 232.f + float(pair%3)*30 : phase == Phase::reroute ?
                160.f + float(local)*15 : phase == Phase::service ? 174.f : 205.f;
            automation(bassCut,at,base);
            automation(bassCut,at+1.75,base*1.31f);
            automation(bassCut,at+2.51,base*.86f,Interpolation::bezier);
            automation(bassCut,at+5.25,base*1.19f);
            automation(bassCut,at+7.4,base*(pair%2 ? 1.68f : .93f),Interpolation::bezier);
            automation(bassPM,at,full ? 23.f + (pair%4)*2.f : 14.f + (pair%3)*1.8f);
            const float filter = phase == Phase::air ? 440.f+float(local)*29 :
                phase == Phase::contact ? 720.f : phase == Phase::reroute ? 535.f+float(local)*54 : 490.f;
            automation(midCut,at,filter,Interpolation::bezier);
            automation(midCut,at+4.5,filter*(pair%2 ? 1.26f : .85f),Interpolation::bezier);
            automation(upperCut,at,filter*1.68f,Interpolation::bezier);
            automation(echoCurve,at,.055f);
            automation(echoCurve,at+2.5,(phase == Phase::air || (full && pair%2)) ? .27f : .10f,
                       Interpolation::bezier);
            automation(echoCurve,at+4.7,.085f);
        }
        if (!lowNotes.notes.empty()) bass.clips.push_back(std::move(lowNotes));
        if (!touchNotes.notes.empty()) contact.clips.push_back(std::move(touchNotes));
        first += section.bars;
    }

    for (auto* t : {&kick,&claps,&foil,&shaker,&taps}) t->outputId = rhythm.id;
    for (auto* t : {&bass,&rumble}) t->outputId = low.id;
    for (auto* t : {&contact,&sweep,&grit}) t->outputId = texture.id;
    foil.pan = -.12f;
    shaker.pan = .21f;
    taps.pan = -.24f;
    auto addIfAvailable = [](std::vector<PluginSlot>& rack, PluginSlot device) {
        if (device.state.isEmpty()) return false;
        rack.push_back(std::move(device));
        return true;
    };
    contact.inserts.push_back(patch("eq","",{{"bass",-14},{"bassHz",256},{"mid",-1.2f},{"midHz",1290},{"q",.78f}}));
    const bool hasChorus = addIfAvailable(contact.postFx, patch("chorus","",{
        {"rate",.29f},{"depth",2.8f},{"time",17.f},{"spread",83},{"lowCut",254},{"tone",6200},{"mix",15},{"trim",0}}));
    const bool hasFlanger = addIfAvailable(foil.postFx, patch("flanger","",{
        {"rate",.18f},{"depth",1.5f},{"time",2.7f},{"spread",60},{"feedback",26},{"polarity",0},{"mix",17},{"trim",0}}));
    const bool hasCrusher = addIfAvailable(grit.postFx, patch("crusher","",{
        {"bits",11},{"rate",9600},{"drive",2},{"tone",4100},{"mix",20},{"trim",0},{"smooth",20}}));
    const bool hasEcho = addIfAvailable(echo.inserts, patch("echo","Quarter throw",{
        {"feedback",27},{"lowCut",290},{"highCut",3500},{"mix",100}}));
    low.inserts = {patch("compressor","",{{"threshold",-24},{"ratio",4.5f},{"attack",2.3f},{"release",112},{"mix",71}})};
    low.inserts.front().sidechainTrackId = kick.id;
    rhythm.inserts = {patch("compressor","",{{"threshold",-14.5f},{"ratio",1.77f},{"attack",23},{"release",98},{"mix",52}})};
    texture.inserts = {patch("compressor","",{{"threshold",-24},{"ratio",3.6f},{"attack",7.2f},{"release",130},{"mix",52}})};
    texture.inserts.front().sidechainTrackId = kick.id;
    room.inserts = {patch("reverb","Tight drum room")};
    claps.sends.push_back({room.id,.13f,false,true,{}});
    taps.sends.push_back({room.id,.16f,false,true,{}});
    sweep.sends.push_back({room.id,.19f,false,true,{}});
    contact.sends.push_back({hasEcho ? echo.id : room.id,.055f,false,true,std::move(echoCurve)});
    contact.automation = {{0,.84f},{128,.94f},{222,.90f},{224,1.11f},{250,1.12f},{280,.97f},
                          {288,.95f},{320,1.10f},{379,1.14f},{415,.89f},{448,.37f}};
    if (!factorySound::lane(bass,bass.instrumentPlugin,"cutoff",bassCut) ||
        !factorySound::lane(bass,bass.instrumentPlugin,"stackPM",bassPM) ||
        !factorySound::lane(contact,contact.instrumentPlugin,"cutoff",midCut) ||
        !factorySound::lane(contact,contact.instrumentPlugin,"layerBCutoff",upperCut))
        return Result::fail("Could not bind a Minimal Mix filter lane.");

    s.masterInserts = {patch("compressor","",{{"threshold",-13.5f},{"ratio",1.44f},{"attack",29},
                                            {"release",126},{"mix",43}})};
    s.masterPostFx = {patch("limiter","",{{"drive",4.2f},{"truePeak",1},{"ceiling",-1.1f},{"release",87}})};
    s.tracks = {std::move(bass),std::move(contact),std::move(kick),std::move(rumble),std::move(claps),
        std::move(foil),std::move(shaker),std::move(taps),std::move(sweep),std::move(grit),
        std::move(rhythm),std::move(low),std::move(texture),std::move(room)};
    if (hasEcho) s.tracks.push_back(std::move(echo));
    const auto midi = folder.getChildFile("Sources/MIDI");
    if (auto r = exportMidiArrangement(s,midi.getChildFile("Night Transfer - Minimal Mix - score.mid")); r.failed()) return r;
    for (int i = 0; i < 2; ++i)
        if (auto r = exportMidi(s,i,midi.getChildFile(s.tracks[size_t(i)].name+".mid")); r.failed()) return r;

    std::vector<productionNotes::Lesson> lessons{
        {"Hear the room fill","Floor kick defines the grid. The two shaker prints and late closed hats give the same bar different accents.",
         9,24,{"Floor kick","Foil hats","Skew shakers"},"Skew shakers",-1,{}},
        {"Leave the low end room to move","The Rail bass stays close to B while unequal gates and a short slide change the pressure. Floor kick keys the Low end compressor. Undertow is a filtered print of the same kick at three delays.",
         25,40,{"Floor kick","Rail bass","Low end"},"Low end",0,"release"},
        {"Use timbre instead of a lead","Filtered contact plays infrequent midrange touches. Its center stays steady while a quieter layer opens and moves around the stereo field. Inspect or bypass the written cutoff movement.",
         41,49,{"Rail bass","Filtered contact","Relay taps"},"Filtered contact",-1,"cutoff"},
        {"Take layers away","The breakdown releases the kick pattern so a held low-mid tone and a few delayed fragments can carry the time. Ghost kicks return before the full beat.",
         57,72,{"Filtered contact","Vent air","Floor kick"},"Filtered contact",-1,"layerBCutoff"},
        {"Make the return with space","The Relay hits briefly become more frequent. The last two quarter beats open up before Contact, when the main groove returns with brighter bass pressure.",
         75,84,{"Relay taps","Vent air","Rail bass"},"Rail bass",-1,"stackPM"},
        {"Place a little room around the drums","The smaller Halo room gets dust claps, relay hits and vent air. Keeping that return quiet puts the room behind the beat.",
         81,96,{"Dust claps","Relay taps","Small concrete room"},"Small concrete room",0,{}}
    };
    if (hasEcho)
        lessons.push_back({"Delay the answer","The Duct echo receives short sends from Filtered contact. Quarter-note repeats cross from left to right. The low cut leaves the bass and kick in the center.",
                           79,90,{"Filtered contact","Duct echo","Rail bass"},"Duct echo",0,"width"});
    if (hasChorus)
        lessons.push_back({"Move the edges of the synth","A little chorus moves the Filtered contact tails. Its low cut leaves the center of the sound and the bass alone.",
                           57,68,{"Filtered contact","Vent air"},"Filtered contact",postSlot(0),"mix"});
    if (hasFlanger)
        lessons.push_back({"Vary the foil color","The slower flanger changes the hat texture as the groove repeats. Its wet blend keeps the original attack in place.",
                           81,96,{"Foil hats","Skew shakers","Floor kick"},"Foil hats",postSlot(0),"mix"});
    if (hasCrusher)
        lessons.push_back({"Texture in a gap","Splices takes a sliver of the vent recording. A little sample-rate reduction roughens its noise before the kick returns.",
                           39,41,{"Splices","Vent air","Floor kick"},"Splices",postSlot(0),"rate"});
    if (auto r = productionNotes::publish(s,
        "A 128 BPM minimal techno reconstruction of Night Transfer. The floor kick, mono bass and offset percussion carry the arrangement. Short filtered gestures, air, and silence shape the transitions.",
        lessons); r.failed()) return r;
    if (auto r = saveSession(s); r.failed()) return r;
    result = std::move(s);
    return Result::ok();
}
} // namespace studio
