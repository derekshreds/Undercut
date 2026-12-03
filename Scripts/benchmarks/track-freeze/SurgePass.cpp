// Independent host exercise for Undercut's normal freeze, thaw and mixdown entry points.
#include "Builtins.h"
#include "Source/Engine/Engine.h"
#include "Source/Engine/Render.h"
#include "Source/Model/Freeze.h"
#include "Source/Model/FreezeHistory.h"
#include <cmath>
#include <iostream>
#include <stdexcept>

namespace
{
using namespace juce;
using namespace studio;
constexpr int sampleRate = 48000;
using Audio = AudioBuffer<float>;
void check(bool ok, const String& issue)
{
    if (!ok)
        throw std::runtime_error(issue.toStdString());
}
void success(const Result& r) { check(r.wasOk(), r.getErrorMessage()); }
void success(const String& s) { check(s.isEmpty(), s); }
Audio read(const File& f)
{
    AudioFormatManager fm;
    fm.registerBasicFormats();
    std::unique_ptr<AudioFormatReader> r(fm.createReaderFor(f));
    check(r && r->sampleRate == sampleRate && r->usesFloatingPointData && r->numChannels == 2 &&
              r->lengthInSamples < sampleRate * 60,
          "Expected a bounded stereo 48k float print");
    Audio a(2, int(r->lengthInSamples));
    check(r->read(&a, 0, a.getNumSamples(), 0, true, true), "Read WAV");
    return a;
}
void nativeParameter(AudioProcessor& p, const String& id, float value)
{
    for (auto* param : p.getParameters())
        if (auto* v = dynamic_cast<RangedAudioParameter*>(param); v && v->getParameterID() == id)
        {
            v->setValueNotifyingHost(v->convertTo0to1(value));
            return;
        }
    throw std::runtime_error("Unknown native parameter " + id.toStdString());
}
PluginSlot settings(const String& id, AudioProcessor& p)
{
    MemoryBlock bytes;
    p.getStateInformation(bytes);
    PluginSlot slot;
    slot.identifier = id;
    slot.state = bytes.toBase64Encoding();
    return slot;
}
double peakResidual(const Audio& a, const Audio& b, int limit = -1)
{
    const int n = limit < 0 ? a.getNumSamples() : limit;
    check(n <= a.getNumSamples() && n <= b.getNumSamples(), "Residual length");
    double peak = 0;
    for (int c = 0; c < 2; ++c)
        for (int i = 0; i < n; ++i)
            peak = std::max(peak, std::abs(double(a.getSample(c, i)) - b.getSample(c, i)));
    return peak;
}
Track audioTrack(const String& name, const String& file, double beats)
{
    auto t = makeTrack("audio", name, 0);
    t.gain = 1;
    Clip c;
    c.file = file;
    c.length = beats;
    c.name = name;
    t.clips = {c};
    return t;
}
Audio bounce(Engine& e, const Session& s, const String& name)
{
    const auto f = s.folder.getChildFile("Mixdowns/" + name + ".wav");
    success(e.exportAudio(s, f));
    return read(f);
}
} // namespace

int main(int argc, char** argv)
{
    try
    {
        check(argc == 3, "SurgeFreezePass /path/to/Surge_XT.vst3 /new/output/project");
        ScopedJuceInitialiser_GUI init;
        std::cout << std::unitbuf;
        const auto cwd = File::getCurrentWorkingDirectory(), bundle = cwd.getChildFile(argv[1]),
                   folder = cwd.getChildFile(argv[2]);
        check(bundle.exists() && !folder.exists(), "Supply an existing Surge VST3 and a new output directory");
        success(createLayout(folder));
        Engine engine;
        const auto list =
            engine.scanPlugins(FileSearchPath(bundle.getParentDirectory().getFullPathName()), false);
        auto found = std::find_if(list.begin(), list.end(),
                                  [&](const auto& d) { return File(d.fileOrIdentifier) == bundle; });
        check(found != list.end() && found->name.containsIgnoreCase("Surge XT"),
              "Supplied external Surge missing");
        AudioPluginFormatManager formats;
        addDefaultFormatsToManager(formats);
        String issue;
        auto surge = formats.createPluginInstance(*found, sampleRate, 512, issue);
        check(bool(surge), issue);
        surge->setNonRealtime(true);
        surge->setRateAndBufferSizeDetails(sampleRate, 512);
        surge->prepareToPlay(sampleRate, 512);
        auto set = [&](const String& name, const String& text, std::optional<float> normalized = {})
        {
            for (auto* p : surge->getParameters())
                if (p->getName(256) == name)
                {
                    p->setValueNotifyingHost(normalized ? *normalized : p->getValueForText(text));
                    std::cout << name << " = " << p->getCurrentValueAsText() << "\n";
                    return;
                }
            throw std::runtime_error("External parameter unavailable: " + name.toStdString());
        };
        set("A Osc 1 Mute", "", 0.f);
        set("A Noise Mute", "", 0.f);
        set("A Noise Volume", "-14.0");
        Audio dummy(2, 512);
        dummy.clear();
        MidiBuffer none;
        surge->processBlock(dummy, none);
        Session s;
        s.folder = folder;
        s.name = "Scatterglass";
        s.manifestName = "Live.undercut";
        s.bpm = 120;
        s.bars = 2;
        s.renderRate = sampleRate;
        s.renderBits = 32;
        s.master = 1;
        s.exportTailSeconds = 1.;
        auto lead = makeTrack("midi", "Scatterglass lead", 0);
        lead.gain = .76f;
        lead.pan = -.16f;
        lead.instrumentPlugin = settings(found->createIdentifierString(), *surge);
        surge->releaseResources();
        surge.reset();
        Clip phrase;
        phrase.name = "Scatterglass";
        phrase.length = 8;
        const std::array<int, 9> keys{54, 61, 66, 64, 59, 62, 57, 61, 56};
        const std::array<double, 9> beats{0, .71, 1.48, 2.11, 3.27, 4.04, 5.18, 6.07, 7.16};
        for (size_t i = 0; i < keys.size(); ++i)
            phrase.notes.push_back({keys[i], beats[i], i % 3 == 0 ? .78 : .51, float(.68 + .027 * (i % 5))});
        phrase.controls = {{MidiControlType::cc, 1, 1, 12, 0.},
                           {MidiControlType::pitchBend, 1, 0, 8192, 0.},
                           {MidiControlType::pitchBend, 1, 0, 11800, 1.69},
                           {MidiControlType::pitchBend, 1, 0, 8192, 2.15},
                           {MidiControlType::channelPressure, 1, 0, 83, 3.6},
                           {MidiControlType::cc, 1, 1, 74, 4.1},
                           {MidiControlType::channelPressure, 1, 0, 15, 6.42},
                           {MidiControlType::pitchBend, 1, 0, 6900, 7.32}};
        lead.clips = {phrase};
        auto eq = createBuiltin("spectral-eq");
        nativeParameter(*eq, "phaseMode", 1);
        for (int i = 1; i <= 24; ++i)
            nativeParameter(*eq, "band" + String(i) + "_enabled", 0);
        auto band = [&](int i, float shape, float hz, float gain, float q)
        {
            String pre = "band" + String(i) + "_";
            nativeParameter(*eq, pre + "enabled", 1);
            nativeParameter(*eq, pre + "shape", shape);
            nativeParameter(*eq, pre + "hz", hz);
            nativeParameter(*eq, pre + "gain", gain);
            nativeParameter(*eq, pre + "q", q);
        };
        band(5, 2, 1550, 5, 1.1f);
        band(7, 3, 3600, -7.f, .8f);
        nativeParameter(*eq, "output", -3);
        auto spectral = settings("spectral-eq", *eq);
        lead.inserts = {spectral};
        auto carrier = audioTrack("Felt pulse", "Sources/Audio/Felt pulse.wav", 8.);
        auto writer = openWav(folder.getChildFile(carrier.clips.front().file), sampleRate, 2, 32);
        check(bool(writer), "carrier writer");
        Audio backing(2, 4 * sampleRate);
        for (int i = 0; i < backing.getNumSamples(); ++i)
        {
            double t = double(i) / sampleRate, beat = t * 2;
            double age = std::fmod(beat, .5) * .5, envelope = (1 - std::exp(-age / .008)) * std::exp(-age / .13);
            double hz = beat < 4 ? 246.94165 : 293.66477;
            float v = float(envelope * (.14 * std::sin(MathConstants<double>::twoPi * hz * t) +
                                        .05 * std::sin(MathConstants<double>::twoPi * (2 * hz) * t)));
            backing.setSample(0, i, v);
            backing.setSample(1, i, .81f * v);
        }
        check(writer->writeFromAudioSampleBuffer(backing, 0, backing.getNumSamples()), "carrier data");
        writer.reset();
        auto press = createBuiltin("compressor");
        nativeParameter(*press, "threshold", -40);
        nativeParameter(*press, "ratio", 10);
        nativeParameter(*press, "attack", 1.5);
        nativeParameter(*press, "release", 95);
        auto duck = settings("compressor", *press);
        duck.sidechainTrackId = lead.id;
        carrier.inserts = {duck};
        s.tracks = {lead, carrier};
        success(saveSession(s));
        success(engine.setSession(s));
        const auto originalValues = engine.parameters(0, -1);
        const int originalParameters = int(originalValues.size());
        check(originalParameters > 200, "Real host has no Surge");
        const auto firstLive = bounce(engine, s, "Live pass 1"), secondLive = bounce(engine, s, "Live pass 2");
        const double randomDifference = peakResidual(firstLive, secondLive);
        check(randomDifference > .00001, "Fixture failed to produce genuinely separate source performances");
        TrackFreeze print;
        success(engine.freezeTrack(s, lead.id, 1, sampleRate, 1., print));
        s.tracks[0].freeze = print;
        success(engine.installFreeze(s, lead.id));
        check(engine.parameters(0, -1).empty() && engine.parameters(0, 0).empty(), "Baked plug-in still live");
        s.manifestName = "Session.undercut";
        success(saveSession(s));
        success(freeze::verifyMedia(folder, print));
        auto frozen = bounce(engine, s, "Scatterglass - frozen");
        Session reopened;
        success(loadSession(folder.getChildFile("Session.undercut"), reopened));
        Engine unscanned;
        const auto local = unscanned.knownPlugins();
        check(std::none_of(local.begin(), local.end(), [&](const auto& d)
                           { return d.createIdentifierString() == found->createIdentifierString(); }),
              "Use a clean host catalog for the absence test");
        success(unscanned.setSession(reopened));
        auto restored = bounce(unscanned, reopened, "Reopened without Surge");
        const double restoredError = peakResidual(frozen, restored);
        check(restoredError == 0, "Missing-plugin reload changed PCM");
        auto failed = reopened;
        success(freeze::thaw(failed, 0));
        check(unscanned.setSession(failed, true, true).isNotEmpty(),
              "Missing plug-in thaw should be recoverable");
        auto replay = reopened;
        auto main = audioTrack("Printed lead", print.mainFile, 10.);
        main.gain = lead.gain;
        main.pan = lead.pan;
        auto dry = audioTrack("Sidechain feed", print.keyFile, 10.);
        dry.mute = true;
        auto liveCarrier = carrier;
        liveCarrier.inserts[0].sidechainTrackId = dry.id;
        replay.tracks = {main, liveCarrier, dry};
        replay.exportTailSeconds = 0;
        replay.bars = 3;
        replay.songEnd = 10.;
        auto reconstructed = bounce(unscanned, replay, "Independent routing reconstruction");
        const double routed = peakResidual(frozen, reconstructed);
        check(routed < .000002, "Program/dry sidechain reconstruction did not null");
        replay.tracks[1].inserts[0].sidechainTrackId = main.id;
        auto wrong = bounce(unscanned, replay, "Processed trigger control");
        const double wrongDelta = peakResidual(reconstructed, wrong);
        check(wrongDelta > .00001, "Sidechain routing control showed no change");
        auto impulseRef = replay;
        auto raw = audioTrack("Same source realization", print.keyFile, 10.);
        raw.inserts = {spectral};
        impulseRef.tracks = {raw};
        auto rebuiltMain = bounce(unscanned, impulseRef, "Same-pass EQ replay");
        auto mainPcm = read(folder.getChildFile(print.mainFile)),
             dryPcm = read(folder.getChildFile(print.keyFile));
        const double pair = peakResidual(mainPcm, rebuiltMain, mainPcm.getNumSamples() - 8192);
        check(pair < .00002, "Main and key are not from the same compensated Surge performance");
        success(engine.setSession(failed, true, true));
        const auto restoredValues = engine.parameters(0, -1);
        check(int(restoredValues.size()) == originalParameters, "Actual instrument was not restored");
        float controlError = 0;
        for (size_t i = 0; i < restoredValues.size(); ++i)
        {
            check(restoredValues[i].id == originalValues[i].id &&
                      restoredValues[i].name == originalValues[i].name,
                  "Restored parameter identity changed");
            controlError = std::max(controlError, std::abs(restoredValues[i].value - originalValues[i].value));
        }
        check(controlError < .00001f, "Reinstated Surge state differs from authored knob values");
        auto thawed = bounce(engine, failed, "Thawed expressive performance");
        check(thawed.getMagnitude(0, thawed.getNumSamples()) > .01f, "Thawed instrument is silent");
        std::cout << "Surge " << found->version << "; " << originalParameters
                  << " parameters restored, maximum normalized control difference " << controlError
                  << "; instrument state " << lead.instrumentPlugin.state.length() << " Base64 chars.\n"
                  << "Separate live renders max difference " << randomDifference
                  << "; same-pass main reprocessed from dry max " << pair
                  << "; full same-pass finite reprocessing max " << peakResidual(mainPcm, rebuiltMain)
                  << "; full frozen-to-reopened max " << restoredError << "; isolated-source/key mixer max "
                  << routed << "; wrong-key negative control max " << wrongDelta << "; print frames "
                  << print.frames << ".\n";
        return 0;
    }
    catch (const std::exception& e)
    {
        std::cerr << e.what() << "\n";
        return 1;
    }
}
