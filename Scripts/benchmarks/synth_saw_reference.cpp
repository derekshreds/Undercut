// Host the supplied release VST3s off-line. See README in this directory for archive isolation and A/B leveling.
#include <cmath>
#include <iomanip>
#include <iostream>
#include <juce_audio_formats/juce_audio_formats.h>
#include <juce_audio_processors/juce_audio_processors.h>
#include <juce_dsp/juce_dsp.h>
namespace
{
using namespace juce;
constexpr int fs = 48000, block = 128, order = 16, fftSize = 1 << order;
void check(bool ok, const String &why)
{
    if (!ok)
        throw std::runtime_error(why.toStdString());
}
std::unique_ptr<AudioProcessor> load(AudioPluginFormatManager &fm, const File &file, const String &name)
{
    OwnedArray<PluginDescription> infos;
    for (auto *f : fm.getFormats())
        if (f->getName() == "VST3")
            f->findAllTypesForFile(infos, file.getFullPathName());
    check(infos.size() == 1 && infos[0]->name == name, "Expected " + name + " at " + file.getFullPathName());
    std::cout << name << " VST3 " << infos[0]->version << ", class hash " << infos[0]->uniqueId
              << ", manufacturer " << infos[0]->manufacturerName << "\n";
    String error;
    auto p = fm.createPluginInstance(*infos[0], fs, block, error);
    check(p != nullptr, error);
    p->disableNonMainBuses();
    return p;
}
AudioProcessorParameter &param(AudioProcessor &p, const String &name)
{
    for (auto *x : p.getParameters())
        if (x->getName(256) == name)
            return *x;
    throw std::runtime_error(("Missing " + p.getName() + " parameter: " + name).toStdString());
}
void verify(AudioProcessor &p, const String &name, const String &text)
{
    auto &x = param(p, name);
    auto v = x.getText(x.getValue(), 128);
    check(v == text, name + " expected " + text + ", found " + v);
}
void norm(AudioProcessor &p, const String &name, float x) { param(p, name).setValueNotifyingHost(x); }
// Both hosts expose their envelope times as text, sometimes switching between milliseconds and seconds.
double milliseconds(const String &text)
{
    auto s = text.trim().toLowerCase();
    return s.getDoubleValue() * (s.endsWith("s") && !s.endsWith("ms") ? 1000. : 1.);
}
void timeControl(AudioProcessor &p, const String &name, double target)
{
    auto &x = param(p, name);
    float low = 0, high = 1;
    for (int i = 0; i < 24; ++i)
    {
        float mid = .5f * (low + high);
        if (milliseconds(x.getText(mid, 128)) < target)
            low = mid;
        else
            high = mid;
    }
    x.setValueNotifyingHost(high);
    auto display = x.getText(x.getValue(), 128);
    check(std::abs(milliseconds(display) - target) < .2, name + " did not match in milliseconds: " + display);
    std::cout << name << " = " << display << "\n";
}
void prepareSurge(AudioProcessor &p)
{
    verify(p, "Scene Mode", "Single");
    verify(p, "A Osc 1 Type", "Classic");
    verify(p, "A Osc 1 Shape", "0.00 %");
    verify(p, "A Osc 1 Unison Voices", "1 voice");
    verify(p, "A Osc Drift", "0.00 %");
    verify(p, "A Osc 1 Sub Mix", "0.00 %");
    verify(p, "A Osc 1 Sync", "0.00 semitones");
    verify(p, "A Osc 1 Mute", "Off");
    for (auto n : {"A Osc 2 Mute", "A Osc 3 Mute", "A Noise Mute", "A Ring Modulation 1x2 Mute",
                   "A Ring Modulation 2x3 Mute"})
        verify(p, n, "On");
    for (auto n : {"A Filter 1 Type", "A Filter 2 Type", "A Waveshaper Type"})
        verify(p, n, "Off");
    for (auto *x : p.getParameters())
        if (x->getName(128).startsWith("FX ") && x->getName(128).endsWith(" FX Type"))
            verify(p, x->getName(128), "Off");
    norm(p, "A Osc 1 Retrigger", 1);
    verify(p, "A Osc 1 Retrigger", "On");
    timeControl(p, "A Amp EG Attack", 5.);
    timeControl(p, "A Amp EG Release", 40.);
    verify(p, "A Amp EG Sustain", "100.00 %");
}
void prepareVector(AudioProcessor &p, bool extended)
{
    p.setCurrentProgram(0);
    norm(p, "Oscillator bandwidth", extended ? 1.f : 0.f);
    verify(p, "Oscillator bandwidth", extended ? "Extended" : "Smooth");
    std::cout << "Vector oscillator bandwidth: " << (extended ? "Extended" : "Smooth") << "\n";
    for (auto n :
         {"Osc A wave", "Osc A additional unison voices", "Osc A voices", "Osc A detune", "Osc A width",
          "Osc B level", "Layer B level", "LFO filter depth", "LFO pitch depth", "Delay mix", "Arpeggiator order"})
        norm(p, n, 0);
    norm(p, "Layer A level", 1);
    norm(p, "Osc A level", 1);
    norm(p, "Layer A filter bypass", 1);
    norm(p, "Layer B filter bypass", 1);
    norm(p, "Amplitude sustain", 1);
    timeControl(p, "Amplitude attack", 5.);
    timeControl(p, "Amplitude release", 40.);
    verify(p, "Osc A wave", "Saw");
    verify(p, "Osc A voices", "1");
    check(param(p, "Layer A filter bypass").getValue() == 1.f, "Vector filter not bypassed");
}
AudioBuffer<float> render(AudioProcessor &p, int frames, const MidiBuffer &events)
{
    AudioBuffer<float> out(2, frames);
    out.clear();
    AudioBuffer<float> scratch(2, block);
    MidiBuffer midi;
    midi.ensureSize(2048);
    // Explicit MIDI panic plus a quarter-second of silence eliminates tails from the preceding fixture.
    midi.addEvent(MidiMessage::allSoundOff(1), 0);
    midi.addEvent(MidiMessage::allNotesOff(1), 0);
    for (int i = 0; i < 96; ++i)
    {
        scratch.clear();
        p.processBlock(scratch, midi);
        midi.clear();
    }
    for (int i = 0; i < frames; i += block)
    {
        int n = std::min(block, frames - i);
        AudioBuffer<float> chunk(out.getArrayOfWritePointers(), 2, i, n);
        midi.clear();
        midi.addEvents(events, i, n, -i);
        p.processBlock(chunk, midi);
    }
    for (int c = 0; c < 2; ++c)
        for (int i = 0; i < frames; ++i)
            check(std::isfinite(out.getSample(c, i)), "nonfinite audio");
    return out;
}
double db(double amplitude) { return 20. * std::log10(std::max(1.e-15, amplitude)); }
double window(int i)
{
    const double a = 2 * MathConstants<double>::pi * i / (fftSize - 1);
    return .35875 - .48829 * std::cos(a) + .14128 * std::cos(2 * a) - .01168 * std::cos(3 * a);
}
double band(const float *signal, double hz)
{
    double re = 0, im = 0;
    for (int i = 0; i < fftSize; ++i)
    {
        double x = signal[i] * window(i), angle = MathConstants<double>::twoPi * (hz / fs) * i;
        re += x * std::cos(angle);
        im += x * std::sin(angle);
    }
    return std::hypot(re, im);
}
double measuredPitch(const float *s, double expected)
{
    double lo = expected - 1., hi = expected + 1.;
    for (int i = 0; i < 17; ++i)
    {
        double a = lo + (hi - lo) / 3, b = hi - (hi - lo) / 3;
        if (band(s, a) > band(s, b))
            hi = b;
        else
            lo = a;
    }
    return .5 * (lo + hi);
}
double residual(const float *s, double hz)
{
    std::vector<float> a(fftSize * 2);
    for (int i = 0; i < fftSize; ++i)
        a[(size_t)i] = (float)(s[i] * window(i));
    dsp::FFT fft(order);
    fft.performFrequencyOnlyForwardTransform(a.data(), true);
    double unexpected = 0, first = 0;
    for (int k = 16; k < fftSize / 2; ++k)
    {
        double bin = hz * fftSize / fs;
        int harm = (int)std::llround(k / bin);
        double power = (double)a[(size_t)k] * a[(size_t)k];
        if (harm > 0 && std::abs(k - harm * bin) <= 8.)
        {
            if (harm == 1)
                first += power;
        }
        else
            unexpected += power;
    }
    return 10. * std::log10(std::max(1.e-25, unexpected / first));
}
void spectral(AudioProcessor &p, const String &title)
{
    const int keys[]{96, 102, 108, 113}, harmonics[]{23, 16, 11, 8};
    std::cout << title
              << " saw spectral tests at 48 kHz (dBc relative to fundamental); lower residual includes "
                 "deterministic spurs, noise and analysis leakage.\n";
    for (int test = 0; test < 4; ++test)
    {
        int note = keys[test], harm = harmonics[test];
        MidiBuffer m;
        m.addEvent(MidiMessage::noteOn(1, note, 1.f), 2947);
        m.addEvent(MidiMessage::noteOff(1, note), 90147);
        auto a = render(p, 96000, m);
        const auto *s = a.getReadPointer(0, 18000);
        const auto expected = MidiMessage::getMidiNoteInHertz(note);
        const double hz = measuredPitch(s, expected), fold = std::abs(fs - harm * hz), f0 = band(s, hz);
        check(f0 > 50, "inaudible fundamental");
        std::vector<float> reference(fftSize);
        for (int i = 0; i < fftSize; ++i)
            for (int h = 1; h * hz < fs * .5; ++h)
                reference[(size_t)i] -= (float)(std::sin(MathConstants<double>::twoPi * hz * h * i / fs) / h);
        const int upperPartial = (int)std::floor(.40 * fs / hz);
        std::cout << " key " << note << "; f0 " << hz << " Hz; in-band H" << upperPartial << " at "
                  << upperPartial * hz << " Hz=" << db(band(s, upperPartial * hz) / f0) << " dBc (ideal saw "
                  << db(1. / upperPartial) << "); h" << harm << " folded to " << fold << " Hz; selected fold "
                  << db(band(s, fold) / f0) << " dBc; off-harmonic energy " << residual(s, hz)
                  << " dBc; corresponding ideal-saw floors "
                  << db(band(reference.data(), fold) / band(reference.data(), hz)) << ", "
                  << residual(reference.data(), hz) << " dBc\n";
    }
}
void timing(AudioProcessor &p, const String &name)
{
    int zero = -1;
    std::cout << name
              << " onset check: absolute first sample > -60 dB relative to its own steady peak; relative shifts "
                 "factor out envelope/phase response.\n";
    for (int offset : {0, 19, 63, 91, 127})
    {
        MidiBuffer m;
        m.addEvent(MidiMessage::noteOn(1, 69, 1.f), 2048 + offset);
        m.addEvent(MidiMessage::noteOff(1, 69), 18000);
        auto a = render(p, 25600, m);
        float threshold = a.getMagnitude(8000, 6000) * .001f;
        int first = 0;
        while (first < a.getNumSamples() && std::abs(a.getSample(0, first)) < threshold)
            ++first;
        check(first >= 2048 && first < 2400, "unexpected sound before note or missed note");
        if (offset == 0)
            zero = first;
        std::cout << "  MIDI offset " << offset << "; first audio " << first << "; observed shift " << first - zero
                  << "; relative error " << first - zero - offset << " frames\n";
    }
}
void phrase(AudioProcessor &p, const File &dst)
{
    MidiBuffer m;
    const int pitches[]{50, 57, 62, 65, 64, 60, 57, 53, 55, 62, 67, 69, 72, 67, 64, 62};
    for (int i = 0; i < 16; ++i)
    {
        const int start = 3073 + i * 16480 + (i % 2 ? 37 : 0);
        m.addEvent(MidiMessage::noteOn(1, pitches[i], 1.f), start);
        m.addEvent(MidiMessage::noteOff(1, pitches[i]), start + (i % 4 == 3 ? 15103 : 12231));
    }
    auto a = render(p, 288000, m);
    TemporaryFile temp(dst);
    std::unique_ptr<OutputStream> stream = temp.getFile().createOutputStream();
    auto w = WavAudioFormat().createWriterFor(
        stream,
        AudioFormatWriterOptions().withSampleRate(fs).withBitsPerSample(32).withNumChannels(2).withSampleFormat(
            AudioFormatWriterOptions::SampleFormat::floatingPoint));
    check(w && w->writeFromAudioSampleBuffer(a, 0, a.getNumSamples()) && w->flush(), "failed writing phrase");
    w.reset();
    check(temp.overwriteTargetFileWithTemporary(), "failed committing phrase");
}
} // namespace
int main(int argc, char **argv)
{
    juce::ScopedJuceInitialiser_GUI gui;
    try
    {
        check(argc == 4 || (argc == 5 && String(argv[4]) == "--smooth"),
              "Pass Surge XT.vst3, Vector Poly.vst3 and an output directory, optionally --smooth for the legacy "
              "bandwidth");
        const juce::File out(juce::String::fromUTF8(argv[3]));
        check(out.createDirectory().wasOk(), "output folder");
        AudioPluginFormatManager fm;
        addDefaultFormatsToManager(fm);
        auto surge = load(fm, File(String::fromUTF8(argv[1])), "Surge XT");

        auto vector = load(fm, File(String::fromUTF8(argv[2])), "Vector Poly");

        surge->setRateAndBufferSizeDetails(fs, block);
        vector->setRateAndBufferSizeDetails(fs, block);
        surge->prepareToPlay(fs, block);
        vector->prepareToPlay(fs, block);
        std::cout << std::fixed << std::setprecision(4);
        prepareSurge(*surge);
        prepareVector(*vector, argc == 4);
        timing(*surge, "Surge XT");
        timing(*vector, "Vector Poly");
        spectral(*surge, "Surge XT");
        spectral(*vector, "Vector Poly");
        phrase(*surge, out.getChildFile("Surge raw.wav"));
        phrase(*vector, out.getChildFile("Vector raw.wav"));
        surge->releaseResources();
        vector->releaseResources();
        return 0;
    }
    catch (const std::exception &e)
    {
        std::cerr << e.what() << "\n";
        return 1;
    }
}
