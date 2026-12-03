#include "../Plugins/Meridian.h"
#include "../Plugins/MeridianState.h"
#include <cmath>
#include <filesystem>
#include <juce_cryptography/juce_cryptography.h>
#include <stdexcept>
#include <thread>

namespace studio
{
namespace
{
using namespace juce;
using namespace meridian;
void insist(bool ok, const String &why)
{
    if (!ok)
        throw std::runtime_error(("Meridian: " + why).toStdString());
}
void checked(Result r) { insist(r.wasOk(), r.getErrorMessage()); }
void knob(Processor &p, const String &id, float value)
{
    auto *v = p.state.getParameter(id);
    insist(v != nullptr, id);
    v->setValueNotifyingHost(v->convertTo0to1(value));
}
std::shared_ptr<Sample> source(int n, int ch = 1, double hz = 48000.)
{
    auto s = std::make_shared<Sample>();
    s->name = "Test performance";
    s->sampleRate = hz;
    s->pcm.setSize(ch, n);
    for (int c = 0; c < ch; ++c)
        for (int i = 0; i < n; ++i)
            s->pcm.setSample(c, i, float((i % 31) - 15) * float(c + 1) / 64.f);
    return s;
}
std::shared_ptr<Sample> constant(float x, int n = 4096)
{
    auto s = source(n);
    for (int i = 0; i < n; ++i)
        s->pcm.setSample(0, i, x);
    return s;
}
void transparent(Processor &p)
{
    PadSettings neutral;
    neutral.velocity = 0;
    neutral.attack = 0;
    neutral.sustain = 100;
    neutral.release = 2;
    for (int i = 0; i < 16; ++i)
        p.setPadSettings(i, neutral);
    knob(p, "masterGain", 0);
    knob(p, "keyboardMode", 0);
}
struct Event
{
    int at;
    MidiMessage message;
};
MidiMessage on(int p, int v = 127) { return MidiMessage::noteOn(1, firstNote + p, uint8_t(v)); }
AudioBuffer<float> play(AudioProcessor &p, int count, const std::vector<Event> &written,
                        const std::vector<int> &blocks = {64}, double rate = 48000.)
{
    const int maximum = *std::max_element(blocks.begin(), blocks.end());
    p.setRateAndBufferSizeDetails(rate, maximum);
    p.prepareToPlay(rate, maximum);
    const int outputs = p.getTotalNumOutputChannels();
    AudioBuffer<float> out(outputs, count);
    out.clear();
    for (int at = 0, step = 0; at < count; ++step)
    {
        const int n = std::min(blocks[size_t(step) % blocks.size()], count - at);
        MidiBuffer midi;
        for (const auto &e : written)
            if (e.at >= at && e.at < at + n)
                midi.addEvent(e.message, e.at - at);
        AudioBuffer<float> audio(outputs, n);
        audio.clear();
        p.processBlock(audio, midi);
        for (int c = 0; c < outputs; ++c)
            out.copyFrom(c, at, audio, c, 0, n);
        at += n;
    }
    return out;
}
double differ(const AudioBuffer<float> &a, const AudioBuffer<float> &b)
{
    double worst = 0;
    for (int c = 0; c < a.getNumChannels(); ++c)
        for (int i = 0; i < a.getNumSamples(); ++i)
            worst = std::max(worst, std::abs(double(a.getSample(c, i)) - b.getSample(c, i)));
    return worst;
}

constexpr SustainLoop testLoop{800, 3000, 200};
constexpr int testTrimStart = 51, testFrames = 6000, loopPeriod = 2000;

Kit loopFixture(bool loop, bool pitched = false)
{
    auto sample = source(testFrames, 2);
    sample->name = pitched ? "Held pitched body" : "Held seam ramp";
    for (int i = 0; i < testFrames; ++i)
    {
        const auto phase = MathConstants<double>::twoPi * 240. * i / 48000.;
        const auto l = pitched ? float(.3 * std::sin(phase)) : .15f + .00005f * i;
        const auto r = pitched ? float(.21 * std::sin(phase + .3)) : -.08f - .00004f * i;
        sample->pcm.setSample(0, i, l);
        sample->pcm.setSample(1, i, r);
    }
    Layer layer{sample, 1, 127, testTrimStart, -1};
    if (loop) layer.loop = testLoop;
    Kit kit;
    kit.name = "Sustain loop test";
    kit.pads[0] = {"Held", {std::move(layer)}};
    return kit;
}

void checkSustainLoop()
{
    Processor p;
    transparent(p);
    const auto fixture = loopFixture(true);
    const auto& source = fixture.pads[0].layers[0].sample->pcm;
    checked(p.setKit(fixture));
    const auto oneShot = play(p,10000,{{0,on(0)}});
    checked(p.setKit(loopFixture(false)));
    MemoryBlock old;
    p.getStateInformation(old);
    insist(differ(oneShot,play(p,10000,{{0,on(0)}})) == 0. && oneShot.getMagnitude(6500,1000) == 0.,
           "A sustain loop changed one-shot output");
    checked(p.setKit(fixture));
    knob(p,padID(0,"gate"),1);
    knob(p,padID(0,"release"),80);
    insist(p.getTailLengthSeconds() >= 5. && std::isfinite(p.getTailLengthSeconds()), "Loop release tail was understated");
    constexpr int firstJoin = testLoop.endFrame - testTrimStart;
    const auto held = play(p,14000,{{0,on(0)}},{113,17,257});
    insist(differ(held,play(p,14000,{{0,on(0)}},{37})) == 0. &&
               held.getSample(0,firstJoin) == source.getSample(0,testLoop.startFrame + testLoop.crossfadeFrames) &&
               held.getSample(1,firstJoin+4*loopPeriod) == source.getSample(1,testLoop.startFrame+testLoop.crossfadeFrames),
           "A sustained gate did not repeat both channels through the overlap");
    float seam = 0.f;
    for (int i = firstJoin - testLoop.crossfadeFrames; i < firstJoin + 20; ++i)
        seam = std::max(seam,std::abs(held.getSample(0,i)-held.getSample(0,i-1)));
    insist(seam < .001f &&
               std::abs(source.getSample(0,testLoop.endFrame-1)-source.getSample(0,testLoop.startFrame+testLoop.crossfadeFrames)) > .09f,
           "The overlap left an audible step at the loop seam");

    const int off = firstJoin + loopPeriod + 110;
    const int tail = off + testLoop.endFrame + 100 - (testLoop.startFrame + testLoop.crossfadeFrames + 110);
    const auto released = play(p,15000,{{0,on(0)},{off,MidiMessage::noteOff(1,firstNote)}});
    const auto releaseGain = 1.f - float(tail - off) / 3840.f;
    insist(std::abs(released.getSample(0,tail)-source.getSample(0,testLoop.endFrame+100)*releaseGain)<1.e-4f &&
               released.getMagnitude(off+3900,1000) == 0.f,
           "Note-off did not leave the loop for the sample tail with the existing release");
    const int atJoin = firstJoin + loopPeriod - 19;
    const auto releasedInJoin = play(p,15000,{{0,on(0)},{atJoin,MidiMessage::noteOff(1,firstNote)}});
    insist(releasedInJoin.getSample(0,atJoin) == held.getSample(0,atJoin) &&
               std::abs(releasedInJoin.getSample(0,atJoin+19)-releasedInJoin.getSample(0,atJoin+18)) < .001f &&
               releasedInJoin.getMagnitude(atJoin+3900,1000) == 0.f,
           "A note released inside the overlap snapped or stayed held");

    const int pedalUp = firstJoin + 3 * loopPeriod + 192;
    const auto pedalled = play(p,15000,{{0,on(0)},{300,MidiMessage::controllerEvent(1,64,127)},
                                        {500,MidiMessage::noteOff(1,firstNote)},
                                        {pedalUp,MidiMessage::controllerEvent(1,64,0)}},{71});
    for (int i=0;i<pedalUp;++i)
        insist(held.getSample(0,i) == pedalled.getSample(0,i), "Sustain pedal did not keep the loop held");
    insist(pedalled.getMagnitude(pedalUp+3900,1000) == 0.f,"Pedal release retained a looping voice");

    knob(p,padID(0,"reverse"),1);
    const auto reverse = play(p,14000,{{0,on(0)}});
    const int backJoin = testFrames-testLoop.startFrame;
    insist(reverse.getSample(0,backJoin) == source.getSample(0,testLoop.endFrame-testLoop.crossfadeFrames-1) &&
               std::abs(reverse.getSample(0,backJoin)-reverse.getSample(0,backJoin-1)) < .001f &&
               reverse.getMagnitude(10000,1000)>.12f, "Reverse Gate did not retain a smooth repeating body");
    knob(p,padID(0,"reverse"),0);

    MemoryBlock portable;
    p.getStateInformation(portable);
    insist(static_cast<const char*>(old.getData())[8] == 2 &&
               static_cast<const char*>(portable.getData())[8] == 3 &&
               validateState(portable.getData(),portable.getSize()).wasOk(),
           "A loop-free state left v2 or the versioned loop failed validation");
    Processor clone;
    clone.setStateInformation(portable.getData(),int(portable.getSize()));
    const auto loop = clone.snapshot()->pads[0].layers[0].loop;
    insist(loop && loop->startFrame == 800 && loop->endFrame == 3000 && loop->crossfadeFrames == 200 &&
               differ(held,play(clone,14000,{{0,on(0)}},{33,103})) == 0.,
           "Portable state changed an authored loop or its audio");
    clone.setStateInformation(old.getData(),int(old.getSize()));
    insist(!clone.snapshot()->pads[0].layers[0].loop &&
               differ(oneShot,play(clone,10000,{{0,on(0)}})) == 0.,
           "Version 2 recall retained active loop state");
    auto broken = fixture;
    broken.pads[0].layers[0].loop->crossfadeFrames = 2000;
    const auto revision = clone.revision();
    insist(clone.setKit(broken).failed() && clone.revision()==revision,"Invalid loop bounds replaced the kit");
    meridian::detail::Ids checksumIDs;
    checked(meridian::detail::checkKit(fixture,checksumIDs,{}));
    std::array<float,meridian::detail::parameterCount> controls{};
    meridian::detail::encode(broken,checksumIDs,controls,0,portable);
    insist(validateState(portable.getData(),portable.getSize()).failed(),
           "Invalid overlap passed state validation with a matching checksum");

    checked(p.setKit(loopFixture(true,true)));
    knob(p,"keyboardMode",1);
    knob(p,"sourcePad",0);
    knob(p,"rootNote",60);
    for (auto key : {60,72})
    {
        const auto rendered = play(p,20000,{{0,MidiMessage::noteOn(1,key,.85f)}},{51,317},44100.);
        int crossings = 0;
        for (int i=10001;i <= 18820;++i)
            if (rendered.getSample(0,i-1)<=0.f && rendered.getSample(0,i)>0.f) ++crossings;
        insist(crossings == (key == 60 ? 48 : 96) && rendered.getRMSLevel(0,10000,8000) > .19f,
               "Held chromatic sample did not sustain its pitch after the source would end");
    }
}

Kit slideFixture()
{
    constexpr double tau = MathConstants<double>::twoPi;
    auto sample = source(9600, 2);
    sample->name = "Looped low bass";
    for (int i = 0; i < sample->pcm.getNumSamples(); ++i)
    {
        const auto phase = tau * i / 750.;
        const auto attack = i < 1152 ? .16 * std::sin(tau * 1293. * i / 48000.) *
            std::exp(-240. * i / 48000.) * (1. - i / 1152.) : 0.;
        sample->pcm.setSample(0, i, float(.46 * std::sin(phase) + .096 * std::sin(3. * phase) + attack));
        sample->pcm.setSample(1, i, float(.45 * std::sin(phase) + .077 * std::sin(3. * phase + .19) + attack));
    }
    Kit kit;
    kit.name = "Chromatic bass fixture";
    Layer layer{sample, 1, 127, 147, 9500};
    layer.loop = SustainLoop{1500, 6300, 300};
    kit.pads[0] = {"Held bass", {layer}};
    return kit;
}

void slideSetup(Processor &p, bool enabled, float milliseconds)
{
    transparent(p);
    PadSettings settings;
    settings.gate = true;
    settings.attack = 10;
    settings.release = 128;
    settings.velocity = 0;
    p.setPadSettings(0, settings);
    knob(p, "keyboardMode", 1);
    knob(p, "sourcePad", 0);
    knob(p, "rootNote", 60);
    knob(p, "chromaticLegato", enabled ? 1.f : 0.f);
    knob(p, "chromaticGlideMs", milliseconds);
}

std::vector<Event> slideNotes(double rate)
{
    const auto frame = [rate](double seconds) { return roundToInt(seconds * rate); };
    return {{frame(.012), MidiMessage::noteOn(1, 60, uint8_t(110))},
            {frame(.232), MidiMessage::noteOn(1, 72, uint8_t(98))},
            {frame(.462), MidiMessage::noteOff(1, 72)},
            {frame(.685), MidiMessage::noteOff(1, 60)}};
}

double measuredPitch(const AudioBuffer<float> &audio, double rate, double start, double stop)
{
    double first = -1., last = 0.;
    int count = 0;
    for (int i = roundToInt(start * rate); i < roundToInt(stop * rate); ++i)
    {
        const auto a = audio.getSample(0, i-1), b = audio.getSample(0, i);
        if (a <= 0.f && b > 0.f)
        {
            last = i - 1 - double(a) / (b - a);
            if (first < 0.) first = last;
            ++count;
        }
    }
    return count > 1 ? rate * (count - 1) / (last - first) : 0.;
}

void checkChromaticLegato()
{
    Processor p;
    auto *legato = p.state.getParameter("chromaticLegato");
    auto *glide = p.state.getParameter("chromaticGlideMs");
    insist(legato && glide && legato == p.getParameters()[196] && glide == p.getParameters()[197] &&
               legato->getVersionHint() == 2 && glide->getVersionHint() == 2 &&
               legato->getDefaultValue() == 0.f && glide->getDefaultValue() == 0.f &&
               legato->getText(1.f, 40) == "Mono legato" && glide->isAutomatable(),
           "Chromatic play controls moved prior parameter identities");
    const auto kit = slideFixture();
    checked(p.setKit(kit));
    for (const double rate : {48000., 96000.})
    {
        const auto frame = [rate](double seconds) { return roundToInt(seconds * rate); };
        auto notes = slideNotes(rate);
        slideSetup(p, true, 120.f);
        const auto bounce = [&](const std::vector<Event> &score, const std::vector<int> &blocks = {512}) {
            return play(p, frame(.98), score, blocks, rate);
        };
        const auto slides = bounce(notes);
        const auto base = measuredPitch(slides, rate, .121, .218);
        const auto rising = measuredPitch(slides, rate, .258, .314);
        const auto high = measuredPitch(slides, rate, .381, .447);
        const auto descent = measuredPitch(slides, rate, .484, .54);
        const auto low = measuredPitch(slides, rate, .60, .674);
        insist(std::abs(base - 64.) < .08 && rising > 78. && rising < 105. &&
                   std::abs(high - 128.) < .15 && descent > 85. && descent < 120. && std::abs(low - 64.) < .08,
               "Legato pitch did not slide/fall back with the authored timing (" + String(base, 2) + ", " +
               String(rising, 2) + ", " + String(high, 2) + ", " + String(descent, 2) + ", " + String(low, 2) + " Hz)");
        insist(differ(slides, bounce(notes, {31, 97, 255, 33, 509})) == 0. &&
                   slides.getRMSLevel(0, frame(.366), frame(.07)) > .27f &&
                   slides.getMagnitude(frame(.815), frame(.10)) == 0.f,
               "The loop lost its held body, release or partition independence");
        const auto uninterrupted = bounce({notes.front()});
        for (int i = 0; i <= notes[1].at; ++i)
            insist(slides.getSample(0, i) == uninterrupted.getSample(0, i), "Overlapping note restarted the sample");
        for (const auto event : {notes[1].at, notes[2].at})
            insist(std::abs(slides.getSample(0, event) - slides.getSample(0, event-1)) < .018f,
                   "A legato note edge broke phase continuity");

        auto pedal = notes;
        pedal.insert(pedal.begin()+3, {frame(.62), MidiMessage::controllerEvent(1, 64, 127)});
        pedal.push_back({frame(.82), MidiMessage::controllerEvent(1, 64, 0)});
        const auto heldByPedal = bounce(pedal);
        auto lateOff = notes;
        lateOff.back().at = frame(.82);
        insist(differ(heldByPedal, bounce(lateOff)) == 0. && heldByPedal.getMagnitude(frame(.955), frame(.022)) == 0.,
               "Sustain pedal broke a held legato loop or release");
        auto doubled = notes;
        doubled.insert(doubled.begin()+2, {frame(.334), MidiMessage::noteOn(1, 72, uint8_t(98))});
        doubled.insert(doubled.begin()+3, {frame(.420), MidiMessage::noteOff(1,72)});
        insist(differ(slides, bounce(doubled)) == 0., "Repeated input for a held note altered the glide or released early");

        const std::vector<Event> second{{frame(.15), MidiMessage::noteOn(2, 55, uint8_t(105))},
                                        {frame(.39), MidiMessage::pitchWheel(2, 11606)},
                                        {frame(.43), MidiMessage::noteOn(2, 63, uint8_t(89))},
                                        {frame(.58), MidiMessage::noteOff(2, 63)},
                                        {frame(.73), MidiMessage::controllerEvent(2, 123, 0)},
                                        {frame(.76), MidiMessage::noteOff(2, 55)}};
        auto together = notes;
        together.insert(together.end(), second.begin(), second.end());
        const auto total = bounce(together), other = bounce(second);
        for (int c = 0; c < 2; ++c)
            for (int i = 0; i < total.getNumSamples(); ++i)
                insist(std::abs(double(total.getSample(c, i)) - slides.getSample(c, i) - other.getSample(c, i)) < 7.e-8,
                       "Held notes, bend or all notes off affected another channel");
        insist(other.getMagnitude(frame(.745), frame(.1)) == 0.f, "All notes off left stale channel notes");

        slideSetup(p, true, 0.f);
        const auto snapped = bounce(notes);
        insist(std::abs(measuredPitch(snapped, rate, .245, .32) - 128.) < .15 &&
                   differ(snapped, slides) > .4,
               "Zero glide did not retune the still-running sample immediately");
        slideSetup(p, false, 120.f);
        const auto poly = bounce(notes);
        slideSetup(p, false, 0.f);
        insist(differ(poly, bounce(notes)) == 0. && differ(slides, poly) > .3,
               "Disabled legato changed polyphonic playback or active legato was inaudible");
        knob(p, "keyboardMode", 0.f);
        knob(p, "chromaticLegato", 1.f);
        const auto drums = bounce({{0, on(0)}, {frame(.18), on(0)}});
        knob(p, "chromaticLegato", 0.f);
        insist(differ(drums, bounce({{0, on(0)}, {frame(.18), on(0)}})) == 0.,
               "Chromatic legato affected Pad mode");
    }

    slideSetup(p, false, 0.f);
    MemoryBlock original;
    p.getStateInformation(original);
    slideSetup(p, true, 120.f);
    MemoryBlock portable;
    p.getStateInformation(portable);
    insist(static_cast<const uint8_t *>(original.getData())[8] == 3 &&
               static_cast<const uint8_t *>(portable.getData())[8] == 4 &&
               validateState(portable.getData(), portable.getSize()).wasOk(),
           "Neutral loop state changed schema or active legato state did not validate");
    Processor restored;
    restored.setStateInformation(portable.getData(), int(portable.getSize()));
    const auto sample = restored.snapshot()->pads[0].layers.front();
    insist(sample.loop && sample.loop->crossfadeFrames == 300 && sample.startFrame == 147 &&
               sample.endFrame == 9500 && differ(sample.sample->pcm, kit.pads[0].layers[0].sample->pcm) == 0. &&
               restored.state.getParameter("chromaticLegato")->getValue() == 1.f &&
               differ(play(restored, 47040, slideNotes(48000.), {91, 337}),
                      play(p, 47040, slideNotes(48000.), {512})) == 0.,
           "Portable legato kit lost trim, loop, PCM or playback state");
    restored.setStateInformation(original.getData(), int(original.getSize()));
    MemoryBlock rebound;
    restored.getStateInformation(rebound);
    insist(rebound == original && restored.state.getParameter("chromaticGlideMs")->getValue() == 0.f &&
               restored.state.getParameter("chromaticLegato")->getValue() == 0.f,
           "Neutral legacy state changed bytes or inherited a new setting");
}
} // namespace
void checkMeridian()
{
    using namespace juce;
    using namespace meridian;
    checkSustainLoop();
    checkChromaticLegato();
    Processor p;
    insist(p.getNumPrograms() >= 3 && p.getNumPrograms() == int(factoryKits().size()), "factory programs");
    for (int program = 0; program < p.getNumPrograms(); ++program)
    {
        p.setCurrentProgram(program);
        auto kit = p.snapshot();
        insist(kit && kit->name == p.getProgramName(program), "factory names");
        for (const auto &pad : kit->pads)
            insist(!pad.layers.empty(), "empty factory pad");
        auto audio = play(p, 12000, {{31, on(0, 119)}, {1900, on(1, 83)}});
        insist(audio.getMagnitude(0, 12000) > .01f, "silent factory kit");
        MemoryBlock state;
        p.getStateInformation(state);
        insist(state.getSize() < 50000 && validateState(state.getData(), state.getSize()).wasOk(),
               "factory reference state");
    }
    auto original = source(2048, 2);
    Kit kit;
    kit.name = "Sliced signal";
    kit.pads[0] = {"Left", {{original, 1, 127, 19, 112}}};
    kit.pads[1] = {"Right", {{original, 1, 127, 112, 193}}};
    checked(p.setKit(kit));
    transparent(p);
    std::vector<Event> hits{{17, on(0)}, {110, on(1)}};
    auto result = play(p, 220, hits, {1, 31, 7, 48});
    for (int c = 0; c < 2; ++c)
        for (int i = 0; i < 220; ++i)
        {
            float expected = i >= 17 && i < 191 ? original->pcm.getSample(c, i - 17 + 19) : 0.f;
            if (result.getSample(c, i) != expected)
                insist(false,
                       "source-rate slice failed at frame " + String(i) + " channel " + String(c) + ": " +
                           String(result.getSample(c, i), 9) + " expected " + String(expected, 9) + " tune " +
                           String(p.state.getRawParameterValue(padID(0, "tune"))->load(), 12) + " gain " +
                           String(p.state.getRawParameterValue(padID(0, "gain"))->load(), 12) + " master " +
                           String(p.state.getRawParameterValue("masterGain")->load(), 12));
        }
    knob(p, padID(0, "reverse"), 1);
    auto reversed = play(p, 100, {{3, on(0)}});
    for (int i = 0; i < 93; ++i)
        insist(reversed.getSample(0, i + 3) == original->pcm.getSample(0, 111 - i), "reverse boundary");
    knob(p, padID(0, "reverse"), 0);
    MemoryBlock state;
    p.getStateInformation(state);
    insist(state.getSize() < 24000, "two slices duplicated the embedded audio");
    Processor restored;
    restored.setStateInformation(state.getData(), int(state.getSize()));
    auto again = play(restored, 220, hits, {11, 127, 2});
    insist(differ(result, again) == 0 &&
               restored.snapshot()->pads[0].layers[0].sample == restored.snapshot()->pads[1].layers[0].sample,
           "opaque state did not share its embedded source or restore exact PCM");
    auto damaged = state;
    static_cast<uint8_t *>(damaged.getData())[53] ^= 0x7f;
    auto rev = restored.revision();
    restored.setStateInformation(damaged.getData(), int(damaged.getSize()));
    insist(validateState(damaged.getData(), damaged.getSize()).failed() && restored.revision() == rev &&
               differ(result, play(restored, 220, hits)) == 0,
           "corrupt state changed the instrument");
    auto bad = kit;
    bad.pads[0].layers[0].startFrame = 6000;
    insist(p.setKit(std::move(bad)).failed(), "invalid trim accepted");
    insist(p.replaceLayers(0, {}, p.revision() - 1).failed(), "stale layer edit accepted");
    auto one = constant(.125f), two = constant(.25f), three = constant(.5f), four = constant(.75f);
    Kit rr;
    rr.pads[0].layers = {{one, 1, 62, 0, 4}, {two, 1, 62, 0, 4}, {three, 70, 127, 0, 4}, {four, 70, 127, 0, 4}};
    checked(p.setKit(rr));
    auto rotated =
        play(p, 64, {{0, on(0, 40)}, {8, on(0, 110)}, {16, on(0, 40)}, {24, on(0, 110)}, {32, on(0, 65)}});
    for (auto pair : {std::pair<int, float>{0, .125f}, {8, .5f}, {16, .25f}, {24, .75f}, {32, 0.f}})
        insist(rotated.getSample(0, pair.first) == pair.second, "velocity switching, gap or round robin");
    Kit held;
    held.pads[0].layers = {{one}};
    held.pads[1].layers = {{two}};
    checked(p.setKit(held));
    knob(p, padID(0, "gate"), 1);
    auto pedal = play(p, 450,
                      {{0, on(0)},
                       {8, MidiMessage::controllerEvent(1, 64, 127)},
                       {24, MidiMessage::noteOff(1, 36)},
                       {160, MidiMessage::controllerEvent(1, 64, 0)}});
    insist(pedal.getSample(0, 150) == .125f && pedal.getSample(0, 215) > .02f && pedal.getSample(0, 265) == 0,
           "gated damper release");
    knob(p, padID(0, "choke"), 3);
    knob(p, padID(1, "choke"), 3);
    auto choke = play(p, 390, {{0, on(0)}, {190, on(1)}});
    insist(choke.getSample(0, 190) == .375f && choke.getSample(0, 240) > .26f &&
               choke.getSample(0, 330) == .25f,
           "choke decay");
    transparent(p);
    std::vector<Event> crowded;
    for (int k = 0; k < 48; ++k)
        crowded.push_back({k * 5, on(0)});
    auto busy = play(p, 320, crowded, {13, 19, 64});
    insist(p.activeVoices() == maxVoices && std::isfinite(busy.getMagnitude(0, 320)),
           "voice limit, steal or non-finite mix");
    auto fill = [&](double hz)
    {
        auto s = std::make_shared<Sample>();
        s->sampleRate = 48000;
        s->name = "Calibration";
        s->pcm.setSize(1, 32000);
        for (int i = 0; i < 32000; ++i)
            s->pcm.setSample(0, i, .55f * float(std::sin(MathConstants<double>::twoPi * hz * i / 48000)));
        return s;
    };
    auto rms = [&](double freq)
    {
        Kit tone;
        tone.pads[0].layers = {{fill(freq)}};
        checked(p.setKit(tone));
        knob(p, padID(0, "tune"), 12);
        auto signal = play(p, 12000, {{0, on(0)}}, {37, 64, 105});
        return signal.getRMSLevel(0, 256, 11520);
    };
    auto inBand = rms(3000), rejected = rms(18000);
    insist(inBand > .37f && rejected / inBand < .00035f, "transposition anti-alias rejection");
    Kit tonal;
    tonal.pads[5].layers = {{fill(440)}};
    checked(p.setKit(tonal));
    transparent(p);
    knob(p, "keyboardMode", 1);
    knob(p, "sourcePad", 5);
    knob(p, "rootNote", 60);
    knob(p, padID(5, "gate"), 1);
    auto melodic = play(p, 6800,
                        {{0, MidiMessage::noteOn(2, 72, uint8_t(116))},
                         {0, MidiMessage::noteOn(3, 60, uint8_t(101))},
                         {3000, MidiMessage::noteOff(2, 72)},
                         {5400, MidiMessage::noteOff(3, 60)}},
                        {19, 127, 48});
    auto fit = [&](double pitch, int begin, int n)
    {
        double re = 0, im = 0;
        for (int i = 0; i < n; ++i)
        {
            double ph = i * MathConstants<double>::twoPi * pitch / 48000.;
            auto x = melodic.getSample(0, begin + i);
            re += x * std::cos(ph);
            im += x * std::sin(ph);
        }
        return std::hypot(re, im) * 2. / n;
    };
    insist(fit(440, 300, 2400) > .52 && fit(880, 300, 2400) > .52 && fit(440, 3900, 1200) > .52 &&
               fit(880, 3900, 1200) < .005 && melodic.getMagnitude(0, 5570, 900) == 0,
           "chromatic pitch tracking or independent gate release");
    // A float WAVE read by the normal importer and subsequently embedded remains playable with the file gone.
    auto path = File(String::fromUTF8(std::filesystem::temp_directory_path().u8string().c_str()))
                    .getChildFile("Meridian test " + Uuid().toString() + ".wav");
    {
        std::unique_ptr<OutputStream> os = path.createOutputStream();
        auto w = WavAudioFormat().createWriterFor(
            os, AudioFormatWriterOptions().withNumChannels(2).withSampleRate(48000).withBitsPerSample(24));
        insist(bool(w), "sample import fixture");
        insist(w->writeFromAudioSampleBuffer(original->pcm, 0, original->pcm.getNumSamples()), "fixture write");
    }
    std::shared_ptr<const Sample> imported;
    checked(Processor::readSample(path, imported));
    insist(path.deleteFile(), "sample fixture cleanup");
    insist(imported->pcm.getNumChannels() == 2 &&
               imported->pcm.getNumSamples() == original->pcm.getNumSamples() &&
               differ(imported->pcm, original->pcm) < 2.e-7,
           "imported waveform");
    transparent(p);
    checked(p.setKit(held));
    auto buses = p.getBusesLayout();
    buses.outputBuses.set(1, AudioChannelSet::stereo());
    insist(p.setBusesLayout(buses), "aux layout");
    knob(p, padID(0, "output"), 1);
    auto aux = play(p, 96, {{0, on(0)}});
    insist(aux.getMagnitude(0, 0, 96) == 0 && aux.getSample(2, 12) == .125f, "separate aux output");
    buses.outputBuses.set(1, AudioChannelSet::disabled());
    insist(p.setBusesLayout(buses), "disable aux");
    insist(play(p, 96, {{0, on(0)}}).getSample(0, 12) == .125f, "disabled aux did not fall back to Main");
    std::atomic<bool> failed{false};
    p.prepareToPlay(48000, 64);
    std::thread audio(
        [&]
        {
            AudioBuffer<float> b(2, 64);
            MidiBuffer m;
            m.ensureSize(128);
            for (int i = 0; i < 500; ++i)
            {
                m.clear();
                if (i % 7 == 0)
                    m.addEvent(on(0), 0);
                p.processBlock(b, m);
                if (!std::isfinite(b.getMagnitude(0, 64)))
                    failed = true;
            }
        });
    for (int i = 0; i < 75; ++i)
    {
        auto k = held;
        k.pads[0].layers[0].sample = i % 2 ? one : two;
        if (p.setKit(std::move(k)).failed())
            failed = true;
    }
    audio.join();
    insist(!failed, "concurrent publication/retirement");
}
} // namespace studio
