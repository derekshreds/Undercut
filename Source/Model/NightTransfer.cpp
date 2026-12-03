#include "NightTransfer.h"
#include "FactorySound.h"
#include "MidiFiles.h"
#include "ProductionNotes.h"
#include "PublishFile.h"
#include "VectorModulation.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <juce_audio_formats/juce_audio_formats.h>

namespace studio
{
namespace
{
using namespace juce;
using factorySound::patch;
constexpr double bpm = 124., beat = 60. / bpm, rate = 48000., tau = MathConstants<double>::twoPi;
constexpr auto audioPath = "Sources/Audio/Night Transfer";

enum class Passage { entry, signal, firstDrop, strip, breakdown, build, finalDrop, outro };
struct Section
{
    Passage passage;
    const char* name;
    int bars;
    uint32 colour;
};
constexpr Section form[] {
    {Passage::entry, "Platform Lights", 8, 0xff8baab9}, {Passage::signal, "Signal", 16, 0xff88c8af},
    {Passage::firstDrop, "Points", 16, 0xff70b7cf}, {Passage::strip, "Red Ahead", 8, 0xffd78d87},
    {Passage::breakdown, "Between Stations", 16, 0xffad9ac8}, {Passage::build, "Green Again", 8, 0xffa8c278},
    {Passage::finalDrop, "Night Transfer", 24, 0xff76d3c5}, {Passage::outro, "Last Car", 8, 0xff9caec5}
};

struct Noise
{
    std::uint32_t state;
    double next()
    {
        state ^= state << 13;
        state ^= state >> 17;
        state ^= state << 5;
        return double(state) / 2147483648. - 1.;
    }
};
struct Pole
{
    explicit Pole(double hz) : step(1. - std::exp(-tau * hz / rate)) {}
    double low(double input) { memory += step * (input - memory); return memory; }
    double high(double input) { return input - low(input); }
    double step, memory = 0.;
};
Result collectWave(const File& folder, const char* name, AudioBuffer<float> audio, float peak)
{
    const auto count = audio.getNumSamples();
    const auto measured = audio.getMagnitude(0, count);
    if (!(measured > 0.f) || !std::isfinite(measured))
        return Result::fail("Empty Night Transfer source " + String(name));
    audio.applyGain(peak / measured);
    for (int ch = 0; ch < audio.getNumChannels(); ++ch)
        audio.applyGainRamp(ch, count - 288, 288, 1.f, 0.f);
    const auto destination = folder.getChildFile(String(name) + ".wav");
    TemporaryFile pending(destination);
    std::unique_ptr<OutputStream> stream = pending.getFile().createOutputStream();
    auto writer = WavAudioFormat().createWriterFor(stream, AudioFormatWriterOptions().withSampleRate(rate)
        .withBitsPerSample(24).withNumChannels(audio.getNumChannels()));
    if (!writer || !writer->writeFromAudioSampleBuffer(audio, 0, count) || !writer->flush())
        return Result::fail("Could not write " + destination.getFileName());
    writer.reset();
    return publishNewFile(pending.getFile(), destination) ? Result::ok()
        : Result::fail("Could not collect " + destination.getFileName());
}
AudioBuffer<float> kickSource()
{
    AudioBuffer<float> out(1, roundToInt(.386 * rate));
    Noise noise{0xa35874b1u};
    Pole edge(2560.), smooth(10400.);
    for (int i = 0; i < out.getNumSamples(); ++i)
    {
        const double t = i / rate;
        const double pitch = 50.2*t + 120.*.024*(1.-std::exp(-t/.024)) + 188.*.0034*(1.-std::exp(-t/.0034));
        const double body = std::sin(tau*pitch) * (.88*std::exp(-t/.098) + .38*std::exp(-t/.020));
        const double tap = (edge.high(noise.next())*.19 + .17*std::sin(tau*293.*t))*std::exp(-t/.0047);
        out.setSample(0, i, float(smooth.low(std::tanh(1.58*(body+tap))) * jmin(1., i/18.)));
    }
    return out;
}
AudioBuffer<float> clapSource()
{
    AudioBuffer<float> out(2, roundToInt(.37 * rate));
    Noise shared{0x9d12c263u}, left{0xfa73b214u}, right{0x845cc92du};
    Pole upper[] {Pole(5600.), Pole(6400.)}, lower[] {Pole(740.), Pole(840.)};
    constexpr std::array<double,4> taps{0., .008, .018, .030};
    for (int i = 0; i < out.getNumSamples(); ++i)
    {
        const double t = i/rate, mono = shared.next();
        for (int ch = 0; ch < 2; ++ch)
        {
            double envelope = 0.;
            for (size_t k = 0; k < taps.size(); ++k)
            {
                const auto age = t - taps[k] - (ch && k % 2 ? .00084 : 0.);
                if (age >= 0.)
                    envelope += jmin(1., age/.00095) * std::exp(-age/(k == taps.size()-1 ? .078 : .007));
            }
            const double noise = .68*mono + .32*(ch ? right.next() : left.next());
            const auto sample = lower[ch].high(upper[ch].low(noise)) * envelope;
            out.setSample(ch, i, float(std::tanh(sample*2.4)));
        }
    }
    return out;
}
AudioBuffer<float> hatSource(bool open)
{
    AudioBuffer<float> out(2, roundToInt((open ? .36 : .12) * rate));
    Noise mono{0x0edab3acu}, extra{0x64b82fb7u};
    Pole bottom[] {Pole(5720.), Pole(6070.)}, top[] {Pole(14600.), Pole(13200.)};
    for (int i = 0; i < out.getNumSamples(); ++i)
    {
        const double t = i/rate;
        const double bell = std::sin(tau*3847.1*t)*std::sin(tau*2173.8*t) +
                            .6*std::sin(tau*5163.4*t)*std::sin(tau*2311.6*t);
        const auto air = mono.next();
        const double envelope = jmin(1., t/.0008) * (.79*std::exp(-t/(open ? .094 : .023)) + .28*std::exp(-t/.007));
        for (int ch = 0; ch < 2; ++ch)
        {
            const auto shaped = top[ch].low(bottom[ch].high(.50*air + .32*bell + .18*extra.next()));
            out.setSample(ch, i, float(shaped*envelope));
        }
    }
    return out;
}
AudioBuffer<float> knockSource()
{
    AudioBuffer<float> out(1, roundToInt(.17 * rate));
    Noise noise{0x87b3385eu}; Pole edge(1720.);
    for (int i = 0; i < out.getNumSamples(); ++i)
    {
        const double t = i/rate;
        const double wood = .56*std::sin(tau*616.6*t)*std::exp(-t/.021) +
                            .23*std::sin(tau*977.2*t)*std::exp(-t/.011) +
                            .12*std::sin(tau*1459.2*t)*std::exp(-t/.007);
        out.setSample(0, i, float(std::tanh(1.25*(wood+.32*edge.high(noise.next())*std::exp(-t/.005))) *
                                  jmin(1., t/.0007)));
    }
    return out;
}

Result writeKit(const File& folder, const PluginSlot& lead)
{
    if (auto r = folder.createDirectory(); r.failed()) return r;
    if (auto r = collectWave(folder, "Axle kick", kickSource(), .92f); r.failed()) return r;
    if (auto r = collectWave(folder, "Concrete clap", clapSource(), .79f); r.failed()) return r;
    if (auto r = collectWave(folder, "Rail hat", hatSource(false), .68f); r.failed()) return r;
    if (auto r = collectWave(folder, "Open rail", hatSource(true), .73f); r.failed()) return r;
    if (auto r = collectWave(folder, "Buffer knock", knockSource(), .67f); r.failed()) return r;

    auto synth = createBuiltin("vector");
    MemoryBlock state;
    if (!synth || !state.fromBase64Encoding(lead.state) || state.isEmpty())
        return Result::fail("Could not load the Signal saw for its transition print.");
    constexpr int blockSize = 256;
    synth->setStateInformation(state.getData(), int(state.getSize()));
    synth->setRateAndBufferSizeDetails(rate, blockSize);
    synth->prepareToPlay(rate, blockSize);
    AudioBuffer<float> print(2, roundToInt(2.*beat*rate));
    AudioBuffer<float> block(2, blockSize);
    const int release = roundToInt(.46*beat*rate);
    constexpr int keys[]{71, 78};
    for (int position = 0; position < print.getNumSamples(); position += blockSize)
    {
        const int count = jmin(blockSize, print.getNumSamples()-position);
        AudioBuffer<float> view(block.getArrayOfWritePointers(), 2, count);
        view.clear();
        MidiBuffer events;
        if (position == 0)
            for (auto key : keys)
                events.addEvent(MidiMessage::noteOn(1, key, juce::uint8(94)), 0);
        if (release >= position && release < position+count)
            for (auto key : keys)
                events.addEvent(MidiMessage::noteOff(1, key), release-position);
        synth->processBlock(view, events);
        for (int ch = 0; ch < 2; ++ch) print.copyFrom(ch, position, view, ch, 0, count);
    }
    synth->releaseResources();
    // The swell is the first dyad from the lead voice, with the printed release reversed.
    for (int ch = 0; ch < 2; ++ch)
    {
        auto* samples = print.getWritePointer(ch);
        std::reverse(samples, samples+print.getNumSamples());
        Pole high(330.), low(6600.);
        for (int i = 0; i < print.getNumSamples(); ++i)
        {
            const auto phase = double(i) / print.getNumSamples();
            samples[i] = float(low.low(high.high(samples[i])) * std::pow(phase, .8));
        }
    }
    return collectWave(folder, "Reversed signal", std::move(print), .69f);
}

Track strip(const char* type, const char* name, uint32 colour, float gain)
{
    auto t = makeTrack(type, name, 0);
    t.colour = Colour(colour);
    t.gain = gain;
    return t;
}
void voice(Track& track, PluginSlot instrument)
{
    track.instrument = instrument.identifier;
    track.instrumentPlugin = std::move(instrument);
}
void place(Track& track, const char* sample, double start, double seconds, float trim, double fade)
{
    Clip clip;
    clip.name = sample;
    clip.file = String(audioPath) + "/" + sample + ".wav";
    clip.beat = start;
    clip.length = seconds/beat;
    clip.gain.trimDb = trim;
    if (fade > 0.)
    {
        clip.gain.fadeOut.start = seconds-fade;
        clip.gain.fadeOut.end = seconds;
    }
    track.clips.push_back(std::move(clip));
}

void drumBar(Passage scene, int local, int bars, double start, Track& kick, Track& clap,
             Track& hats, Track& knocks, Track& reverse)
{
    const bool outsideDrums = scene == Passage::breakdown || (scene == Passage::entry && local < 4) ||
                              (scene == Passage::outro && local >= 6);
    const bool halfBuild = scene == Passage::build && local < 4;
    const bool turnaround = local == bars-1 && (scene == Passage::firstDrop || scene == Passage::build ||
                                               scene == Passage::strip || scene == Passage::finalDrop);
    if (!outsideDrums)
    {
        for (int quarter = 0; quarter < (turnaround ? 2 : 4); ++quarter)
            if (!halfBuild || quarter % 2 == 0)
                place(kick, "Axle kick", start+quarter, .386, quarter % 2 ? -.32f : 0.f, .011);
        if (scene != Passage::entry && (!halfBuild || local >= 2))
            for (int quarter : {1,3})
                if (quarter < 2 || !turnaround)
                    place(clap, "Concrete clap", start+quarter+.011, .34, quarter == 1 ? -1.6f : -.3f, .018);
    }
    const bool groove = (scene != Passage::entry || local >= 2) && (scene != Passage::breakdown || local >= 10) &&
                        (scene != Passage::outro || local < 6);
    if (groove)
    {
        for (int q = 0; q < (turnaround ? 2 : 4); ++q)
        {
            const bool opens = (scene == Passage::firstDrop || scene == Passage::finalDrop ||
                                (scene == Passage::signal && local >= 8)) && (q == 1 || q == 3);
            const float accent = q % 2 ? -1.8f : -4.7f;
            place(hats, opens ? "Open rail" : "Rail hat", start+q+.5, opens ? .21 : .098,
                  accent+(outsideDrums ? -6.2f : 0.f), opens ? .040 : .011);
        }
        if (!turnaround && local % 2 == 1 && scene != Passage::breakdown)
            place(hats, "Rail hat", start+2.78, .074, -12.f, .012);
    }
    if (scene == Passage::signal || scene == Passage::firstDrop || scene == Passage::strip || scene == Passage::finalDrop)
    {
        place(knocks, "Buffer knock", start+(local%2 ? 1.775 : .77), .135, local%2 ? -6.8f : -8.5f, .016);
        if (!turnaround && local % 4 == 2)
            place(knocks, "Buffer knock", start+3.27, .11, -5.1f, .015);
    }
    if (scene == Passage::breakdown && local >= 8 && local < 14)
    {
        place(kick, "Axle kick", start, .33, -16.f+(local-8)*.7f, .046);
        if (local >= 10) place(kick, "Axle kick", start+2., .26, -20.f, .042);
    }
    if (scene == Passage::build && local >= 5)
        for (double q = 0.; q < (turnaround ? 2. : 4.); q += local >= 6 ? .25 : .5)
            place(clap, "Concrete clap", start+q, .088, float(-18.+(local-5)*2.5+q*1.5), .024);
    if (local == bars-1 && scene != Passage::outro)
        place(reverse, "Reversed signal", start+2., 2.*beat, scene == Passage::build ? -1.f : -6.f, .009);
}

struct ColourChord { int root; std::array<int,4> notes; };
constexpr ColourChord changes[]{
    {35,{62,66,69,73}}, // Bm9
    {33,{61,64,66,69}}, // Dmaj9/A
    {31,{59,62,66,69}}, // Gmaj9
    {28,{59,62,66,67}}, // Em9
    {28,{62,66,67,71}}, // Em9 with a moving upper voicing
    {30,{61,64,66,71}}  // F#7sus4
};
struct Hit { int step, duration, pitch, velocity; };
constexpr Hit lowA[]{{2,2,0,112},{6,2,0,99},{10,3,0,118},{15,1,7,69},
                     {18,4,0,115},{23,1,12,76},{26,2,0,110},{30,2,0,93}};
constexpr Hit lowB[]{{2,4,0,117},{7,1,0,83},{10,2,0,110},{13,2,7,91},
                     {18,2,0,111},{22,4,0,117},{27,1,12,79},{30,2,2,90}};
constexpr Hit lowSpace[]{{2,4,0,105},{10,2,0,111},{18,3,0,105},{26,3,0,111}};
constexpr Hit signalA[]{{3,2,73,87},{6,2,74,101},{9,5,78,118},{16,2,76,93},{21,3,74,105},{27,4,71,106}};
constexpr Hit signalB[]{{2,3,73,96},{7,4,78,114},{13,2,81,96},{18,5,76,109},{26,4,74,101}};
constexpr Hit signalLift[]{{3,2,73,93},{6,3,74,103},{10,6,78,120},{18,3,81,115},{23,3,78,103},{28,4,83,112}};
constexpr Hit signalGhost[]{{6,3,74,79},{11,4,78,95},{23,6,71,88}};

template <size_t N>
void notes(Clip& clip, const Hit (&pattern)[N], double start, int offset, bool swing, bool cut, bool doubleLead = false)
{
    for (const auto& hit : pattern)
    {
        if (cut && hit.step >= 22) continue;
        const double at = start + hit.step*.25 + (swing && hit.step%2 ? .028 : 0.);
        const double length = hit.duration*.25 - (hit.duration <= 1 ? .069 : .090);
        clip.notes.push_back({offset+hit.pitch, at, length, hit.velocity/127.f, 1, float(hit.velocity / 150.)});
        if (doubleLead && (hit.step == 10 || hit.step == 28))
            clip.notes.push_back({offset+hit.pitch-12, at, length*.94, .49f, 1, .3f});
    }
}
Clip phrase(const Section& section, int globalBar)
{
    Clip clip;
    clip.name = section.name;
    clip.beat = 4.*globalBar;
    clip.length = 4.*section.bars;
    return clip;
}
void append(Track& track, Clip clip)
{
    if (!clip.notes.empty()) track.clips.push_back(std::move(clip));
}
void point(std::vector<Point>& lane, double at, float value)
{
    if (!lane.empty() && lane.back().beat == at) lane.back().value = value;
    else lane.push_back({at, value, Interpolation::bezier, .26f, .78f});
}
}

juce::Result makeNightTransfer(const juce::File& folder, Session& result)
{
    using namespace juce;
    if (folder.exists() && (!folder.isDirectory() || folder.getNumberOfChildFiles(File::findFilesAndDirectories) > 0))
        return Result::fail("Choose an empty folder for Night Transfer.");
    Session session;
    session.name = "Night Transfer";
    session.folder = folder;
    session.bpm = bpm;
    session.bars = 104;
    session.songEnd = 416.;
    session.loopStart = 288.;
    session.loopEnd = 352.;
    session.exportTailSeconds = 2.8;
    session.master = .92f;
    if (auto r = createLayout(folder); r.failed()) return r;

    auto bass = strip("midi","Undercarriage",0xff72c4a4,1.22f);
    auto lead = strip("midi","Signal saw",0xff78ccd1,1.07f);
    auto glass = strip("midi","Wire glass",0xffa0b9e7,.72f);
    auto cloud = strip("midi","Carriage light",0xffc09ade,.70f);
    auto kick = strip("audio","Axle kick",0xffe3b18a,.62f);
    auto clap = strip("audio","Concrete clap",0xffc390a1,.48f);
    auto hats = strip("audio","Rail hats",0xff9cbed0,.26f);
    auto knocks = strip("audio","Buffer knocks",0xffdfaa7c,.28f);
    auto reverse = strip("audio","Signal trace",0xff9da5cd,.36f);
    auto drums = strip("group","Track bed",0xffcaaa8c,.87f);
    auto harmony = strip("group","Harmonic bus",0xff8bb7bc,1.88f);
    auto low = strip("group","Sub bus",0xff91c9a6,2.05f);
    auto station = strip("return","Station plate",0xffb39abf,.69f);

    voice(bass,patch("vector","Stack / Rubber Relay",{{"stackMix",67},{"stackDetune",4.8f},{"stackWidth",4},
        {"stackSub",37},{"stackPM",26},{"stackRatio",2},{"stackDrive",8.2f},{"cutoff",279},{"resonance",33},
        {"envAmount",25},{"ampAttack",3},{"ampDecay",187},{"ampSustain",77},{"ampRelease",61},
        {"filterDecay",147},{"filterSustain",13},{"glideTime",38},{"output",-5.4f}}));
    voice(lead,patch("vector","Stack / Aurora Ceiling",{{"stackMix",76},{"stackDetune",14.4f},{"stackWidth",74},
        {"stackPhase",72},{"stackSub",5},{"stackPM",11},{"stackRatio",2},{"stackDrive",6.2f},{"oscAUnison",3},
        {"oscALevel",76},{"oscADetune",7.2f},{"oscAWidth",61},{"oscBShape",2},{"oscBTune",12},{"oscBLevel",18},
        {"cutoff",1850},{"resonance",27},{"envAmount",15},{"ampAttack",15},{"ampDecay",298},{"ampSustain",63},
        {"ampRelease",177},{"filterAttack",26},{"filterDecay",295},{"filterSustain",31},{"delayTime",float(beat*750.)},
        {"delayMix",12},{"delayFeedback",25},{"lfoRate",.33f},{"lfoFilter",.42f},{"output",-5.4f}}));
    voice(glass,patch("vector","Touch / Glass answer",{{"oscAShape",2},{"oscALevel",72},{"oscBShape",3},{"oscBTune",12},
        {"oscBLevel",22},{"oscCShape",3},{"oscCTune",19},{"oscCLevel",40},{"layerBLevel",26},{"cutoff",2820},
        {"ampAttack",4},{"ampDecay",182},{"ampSustain",29},{"ampRelease",229},{"delayTime",float(beat*750.)},
        {"delayFeedback",29},{"delayMix",19},{"output",-9.f}}));
    constexpr auto layerB = vectorMod::targetCount;
    voice(cloud,patch("vector","Stack / Slow Bloom",{{"stackMix",59},{"stackDetune",17.8f},{"stackWidth",93},
        {"stackPhase",94},{"stackSub",0},{"stackPM",4},{"oscAShape",0},{"oscALevel",66},{"oscAUnison",2},
        {"oscADetune",6.8f},{"oscAWidth",54},{"oscBLevel",15},{"oscBShape",2},{"oscBTune",12},
        {"oscCShape",0},{"oscCLevel",53},{"oscCUnison",5},{"oscCDetune",20.6f},{"oscCWidth",100},
        {"oscDShape",3},{"oscDTune",12},{"oscDLevel",26},{"layerBLevel",44},{"layerBCutoff",3450},
        {"layerBAmpAttack",290},{"layerBAmpSustain",71},{"layerBAmpRelease",928},{"cutoff",1760},
        {"envAmount",18},{"ampAttack",118},{"ampRelease",712},{"filterAttack",274},{"filterSustain",56},
        {"delayTime",float(beat*750.)},{"delayMix",7},{"lfoRate",.18f},{"lfoFilter",.7f},{"voiceLfoRate",.26f},
        {"route1Source",vectorMod::lfo2},{"route1Target",layerB+vectorMod::pan},{"route1Depth",5.1f},
        {"route2Source",vectorMod::random},{"route2Target",layerB+vectorMod::finePitch},{"route2Depth",2.2f},
        {"output",-7.4f}}));
    for (const auto* t : {&bass,&lead,&glass,&cloud})
        if (t->instrumentPlugin.state.isEmpty()) return Result::fail("Missing Night Transfer patch for " + t->name);
    if (auto r = writeKit(folder.getChildFile(audioPath), lead.instrumentPlugin); r.failed()) return r;

    std::vector<Point> bassCut, bassPm, leadCut, leadThrow, cloudAir;
    int firstBar = 0;
    for (const auto& section : form)
    {
        const auto scene = section.passage;
        SongSection marker;
        marker.name = section.name;
        marker.beat = 4.*firstBar;
        marker.colour = Colour(section.colour);
        session.sections.push_back(std::move(marker));
        auto lowNotes = phrase(section, firstBar), sawNotes = phrase(section, firstBar);
        auto answerNotes = phrase(section, firstBar), cloudNotes = phrase(section, firstBar);
        for (int local = 0; local < section.bars; ++local)
        {
            const double absolute = 4.*(firstBar+local), bar = 4.*local;
            drumBar(scene, local, section.bars, absolute, kick, clap, hats, knocks, reverse);
            if (local % 2) continue;
            const int pair = local/2;
            const bool end = local+2 == section.bars;
            const bool finalDrop = scene == Passage::finalDrop;
            const bool drop = scene == Passage::firstDrop || finalDrop;
            const int chordIndex = finalDrop && pair % 4 == 3 ? 5 : scene == Passage::breakdown && pair >= 4 ?
                (pair%4 == 2 ? 4 : pair%4 == 3 ? 5 : pair%4) : pair%4;
            const auto& chord = changes[chordIndex];
            const bool rolled = (scene == Passage::entry && local >= 4) || scene == Passage::signal || drop ||
                                scene == Passage::strip || (scene == Passage::build && local >= 4) ||
                                (scene == Passage::outro && local < 6);
            if (rolled)
            {
                if (scene == Passage::strip || scene == Passage::outro || (end && drop))
                    notes(lowNotes, lowSpace, bar, chord.root, true, end);
                else if (pair % 2)
                    notes(lowNotes, lowB, bar, chord.root, true, end && scene == Passage::build);
                else
                    notes(lowNotes, lowA, bar, chord.root, true, false);
            }

            if (drop)
            {
                if (finalDrop && pair % 4 == 2) notes(sawNotes, signalLift, bar, 0, false, false, true);
                else if (pair % 2) notes(sawNotes, signalB, bar, 0, true, end);
                else notes(sawNotes, signalA, bar, 0, true, false);
            }
            else if ((scene == Passage::signal && pair >= 4) || scene == Passage::build)
                notes(sawNotes, signalGhost, bar, 0, false, end);
            else if (scene == Passage::breakdown && pair % 2 == 0)
            {
                sawNotes.notes.push_back({78,bar+1.,2.5,.64f,1,.5f});
                sawNotes.notes.push_back({pair == 6 ? 73 : 74,bar+4.75,2.25,.52f,1,.42f});
            }

            if ((drop && pair%2) || scene == Passage::breakdown || scene == Passage::entry || scene == Passage::outro)
            {
                answerNotes.notes.push_back({chord.notes[2]+12,bar+.75,.32,.58f,1,.33f});
                answerNotes.notes.push_back({chord.notes[3]+12,bar+3.51,.73,.68f,1,.6f});
                if (!end && pair%2 == 0)
                    answerNotes.notes.push_back({chord.notes[1]+12,bar+6.25,.58,.60f,1,.4f});
            }

            if (scene == Passage::entry || scene == Passage::breakdown || scene == Passage::strip ||
                scene == Passage::build || (drop && local >= 4 && local < section.bars-2) ||
                (scene == Passage::outro && local >= 4))
            {
                const bool sustained = scene == Passage::breakdown || scene == Passage::entry || scene == Passage::outro;
                for (size_t index = 0; index < chord.notes.size(); ++index)
                {
                    const auto start = bar + (sustained ? .018*index : .5 + .014*index);
                    const auto length = sustained ? 7.66-.018*index : scene == Passage::strip ? 2.32 : 3.27;
                    cloudNotes.notes.push_back({chord.notes[index], start, length, .50f+float(index)*.038f,1,.57f});
                }
            }

            const float cut = finalDrop ? 390.f : scene == Passage::build ? 150.f + 40.f*local : 278.f;
            point(bassCut, absolute, cut);
            point(bassCut, absolute+2.25, cut*1.43f);
            point(bassCut, absolute+5.5, cut*.72f);
            point(bassCut, absolute+7.45, cut*(pair%2 ? 1.52f : .97f));
            point(bassPm, absolute, finalDrop ? 37.f : 21.f+float(pair%4)*4.6f);
            const float saw = finalDrop ? 3050.f : drop ? 2450.f : scene == Passage::build ?
                1180.f + local*215.f : scene == Passage::breakdown ? 1090.f+local*66.f : 1480.f;
            point(leadCut, absolute, saw);
            point(leadCut, absolute+3.5, saw*(pair%2 ? 1.46f : 1.21f));
            point(leadCut, absolute+7.5, saw*.87f);
            point(leadThrow, absolute, scene == Passage::breakdown ? .22f : .105f);
            point(leadThrow, absolute+7.4, pair%2 ? .29f : .11f);
            const float air = scene == Passage::breakdown ? 2800.f+local*154.f : scene == Passage::build ?
                3390.f+local*213.f : finalDrop ? 4270.f : 3420.f;
            point(cloudAir, absolute, air);
        }
        append(bass,std::move(lowNotes));
        append(lead,std::move(sawNotes));
        append(glass,std::move(answerNotes));
        append(cloud,std::move(cloudNotes));
        firstBar += section.bars;
    }

    for (auto* track : {&kick,&clap,&hats,&knocks}) track->outputId = drums.id;
    for (auto* track : {&lead,&glass,&cloud,&reverse}) track->outputId = harmony.id;
    bass.outputId = low.id;
    hats.pan = -.10f;
    knocks.pan = .19f;
    glass.pan = .13f;
    lead.inserts = {patch("eq","",{{"bass",-12},{"bassHz",220},{"mid",-2.4f},{"midHz",3180},{"q",1.1f}})};
    glass.inserts = {patch("eq","",{{"bass",-17},{"bassHz",420},{"air",-1.6f},{"airHz",8500}})};
    cloud.inserts = {patch("eq","",{{"bass",-15},{"bassHz",314},{"mid",-1.8f},{"midHz",870},{"q",.74f}})};
    low.inserts = {patch("compressor","",{{"threshold",-23},{"ratio",4.0f},{"attack",3.1f},{"release",124},{"mix",69}})};
    harmony.inserts = {patch("compressor","",{{"threshold",-23},{"ratio",2.9f},{"attack",6.3f},{"release",148},{"mix",57}})};
    drums.inserts = {patch("compressor","",{{"threshold",-15},{"ratio",1.65f},{"attack",24},{"release",80},{"mix",55}})};
    low.inserts.front().sidechainTrackId = harmony.inserts.front().sidechainTrackId = kick.id;
    station.inserts = {patch("reverb","Vocal plate")};
    lead.sends.push_back({station.id,.105f,false,true,std::move(leadThrow)});
    glass.sends.push_back({station.id,.27f,false,true,{}});
    cloud.sends.push_back({station.id,.18f,false,true,{}});
    clap.sends.push_back({station.id,.075f,false,true,{}});
    reverse.sends.push_back({station.id,.20f,false,true,{}});
    cloud.automation = {{0,.66f},{32,.56f},{187,.48f},{192,1.04f},{223,1.14f},
                        {255,.78f},{284,.55f},{288,.63f},{316,.74f},{372,.53f},{400,.75f},{415,.35f}};
    lead.automation = {{0,1.05f},{96,1.22f},{191,1.00f},{245,.81f},{280,.94f},
                       {288,1.29f},{357,1.22f},{378,1.10f}};
    if (!factorySound::lane(bass,bass.instrumentPlugin,"cutoff",bassCut) ||
        !factorySound::lane(bass,bass.instrumentPlugin,"stackPM",bassPm) ||
        !factorySound::lane(lead,lead.instrumentPlugin,"cutoff",leadCut) ||
        !factorySound::lane(cloud,cloud.instrumentPlugin,"layerBCutoff",cloudAir))
        return Result::fail("Could not bind a Night Transfer synthesis lane.");
    session.masterInserts = {patch("compressor","",{{"threshold",-13.7f},{"ratio",1.46f},{"attack",28},
                                                   {"release",122},{"mix",45}})};
    session.masterPostFx = {patch("limiter","",{{"drive",4.1f},{"truePeak",1},{"ceiling",-1.1f},{"release",120}})};
    session.tracks = {std::move(bass),std::move(lead),std::move(glass),std::move(cloud),std::move(kick),std::move(clap),
                      std::move(hats),std::move(knocks),std::move(reverse),std::move(drums),std::move(harmony),
                      std::move(low),std::move(station)};
    const auto midi = folder.getChildFile("Sources/MIDI");
    if (auto r = exportMidiArrangement(session, midi.getChildFile("Night Transfer - score.mid")); r.failed()) return r;
    for (int i = 0; i < 4; ++i)
        if (auto r = exportMidi(session, i, midi.getChildFile(session.tracks[size_t(i)].name+".mid")); r.failed())
            return r;
    if (auto r = productionNotes::publish(session,
        "A late-night progressive house arrangement in B minor. A syncopated saw exchanges phrases with glass plucks over a rolling mono bass. The kit and reversed transition were made in Undercut.",
        {
            {"Find the pocket","The kick keeps the quarter-note grid. Undercarriage holds a longer G or E answer below the hook and places its short pickups slightly behind the grid. Compare the rhythm with the bass cutoff lane on.",
             9,16,{"Axle kick","Undercarriage","Rail hats"},"Undercarriage",-1,"cutoff"},
            {"Let the answer arrive late","Signal saw enters away from the first kick. The next bar leaves a gap for Wire glass. The level of Station plate rises at the tail of every other phrase.",
             25,40,{"Signal saw","Wire glass","Station plate"},"Signal saw",-1,"cutoff"},
            {"Turn the hook into a transition",juce::String::fromUTF8(u8"Signal trace is a reversed B–F-sharp dyad printed from the Signal saw. Its filtered tail pulls into Between Stations before the drums drop away."),
             47,50,{"Signal trace","Signal saw","Carriage light"},"Signal trace",-1,{}},
            {"Open the upper layer","Carriage light has a steady saw core and a quieter layer with wider detune and a slower envelope. Layer B cutoff rises across Between Stations while the bass and drums make space.",
             49,64,{"Carriage light","Wire glass","Station plate"},"Carriage light",-1,"layerBCutoff"},
            {"Make room for the downbeat","Axle kick keys the Sub bus compressor. Solo the kick and bass together, then bypass the compressor to compare the space between the hits.",
             73,80,{"Axle kick","Undercarriage","Sub bus"},"Sub bus",0,"release"},
            {"Change the answer on the return","The upper line briefly doubles down an octave. F-sharp sus replaces the earlier E-minor turnaround, pulling the harmony home to B before Last Car.",
             81,96,{"Signal saw","Undercarriage","Carriage light"},"Signal saw",-1,"stackDrive"}
        }); r.failed()) return r;
    if (auto r = saveSession(session); r.failed()) return r;
    result = std::move(session);
    return Result::ok();
}
}
