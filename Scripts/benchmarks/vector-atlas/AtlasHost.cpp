// Independent external VST3 host. No Undercut processor or modulation code is linked.
#include <juce_audio_processors/juce_audio_processors.h>
#include <algorithm>
#include <cmath>
#include <chrono>
#include <complex>
#include <thread>
#if JUCE_WINDOWS
#include <windows.h>
#endif
#include <fstream>
#include <iomanip>
#include <iostream>
#include <random>
#include <stdexcept>
namespace
{
using namespace juce;
constexpr int rate = 48000, block = 128;
void check(bool yes, const String &why)
{
    if (!yes)
        throw std::runtime_error(why.toStdString());
}
AudioProcessorParameter &param(AudioProcessor &p, const String &name)
{
    for (auto *a : p.getParameters())
        if (a->getName(128) == name)
            return *a;
    throw std::runtime_error(("Missing parameter " + name).toStdString());
}
void normalized(AudioProcessor &p, const String &name, float value)
{
    param(p, name).setValueNotifyingHost(value);
}
float physicalValue(AudioProcessorParameter &p, float n)
{
    const auto text = p.getText(n, 128).trim().toLowerCase();
    if (text.contains("inf"))
        return -200.f;
    float val = text.getFloatValue();
    return (text.endsWith("khz") || (text.endsWith(" s") && !text.endsWith("ms"))) ? val * 1000.f : val;
}
float match(AudioProcessorParameter &p, float target)
{
    float parsed = p.getValueForText(String(target, 5));
    if (std::isfinite(parsed) && parsed >= 0 && parsed <= 1 &&
        std::abs(physicalValue(p, parsed) - target) < .005f)
        return parsed;
    float lo = 0.f, hi = 1.f;
    for (int j = 0; j < 25; ++j)
    {
        float m = (lo + hi) * .5f;
        if (physicalValue(p, m) < target)
            lo = m;
        else
            hi = m;
    }
    return std::abs(physicalValue(p, lo) - target) < std::abs(physicalValue(p, hi) - target) ? lo : hi;
}
void physical(AudioProcessor &p, const String &name, float goal)
{
    auto &a = param(p, name);
    a.setValueNotifyingHost(match(a, goal));
}
void choice(AudioProcessor &p, const String &name, const String &wanted)
{
    auto &a = param(p, name);
    int first = -1, last = -1;
    for (int i = 0; i <= 2000; ++i)
        if (a.getText(i / 2000.f, 128).equalsIgnoreCase(wanted))
        {
            if (first < 0)
                first = i;
            last = i;
        }
    if (first >= 0)
    {
        a.setValueNotifyingHost(float(first + last) / 4000.f);
        return;
    }
    throw std::runtime_error(("Unavailable choice " + name + " = " + wanted).toStdString());
}
struct Play : AudioPlayHead
{
    std::int64_t frame = 0;
    double hz = rate;
    Optional<PositionInfo> getPosition() const override
    {
        PositionInfo p;
        p.setBpm(120.);
        p.setTimeSignature(TimeSignature{4, 4});
        p.setTimeInSamples(frame);
        p.setTimeInSeconds(double(frame) / hz);
        p.setPpqPosition(double(frame) * 2. / hz);
        p.setPpqPositionOfLastBarStart(4. * std::floor(double(frame) / (2. * hz)));
        p.setIsPlaying(true);
        return p;
    }
};
struct Rig
{
    AudioPluginFormatManager formats;
    std::unique_ptr<AudioPluginInstance> device;
    Play clock;
    explicit Rig(const File &file)
    {
        addDefaultFormatsToManager(formats);
        OwnedArray<PluginDescription> list;
        for (auto *f : formats.getFormats())
            if (f->getName() == "VST3")
                f->findAllTypesForFile(list, file.getFullPathName());
        check(list.size() == 1, "External VST3 scan");
        String err;
        device = formats.createPluginInstance(*list[0], rate, block, err);
        check(bool(device), err);
        device->setPlayHead(&clock);
        device->setNonRealtime(true);
        std::cout << "# " << list[0]->name << " " << list[0]->version
                  << " programs=" << device->getNumPrograms() << "\n";
    }
    ~Rig()
    {
        device->setPlayHead(nullptr);
        device->releaseResources();
    }
    AudioProcessor &p()
    {
        return *device;
    }
    void start()
    {
        device->releaseResources();
        device->setRateAndBufferSizeDetails(rate, block);
        device->prepareToPlay(rate, block);
        device->reset();
        clock.hz = rate;
        clock.frame = 0;
    }
};
using Signal = std::vector<float>; // interleaved stereo
MidiBuffer performance(int frames)
{
    MidiBuffer m;
    for (auto n : {0, 1, 2, 3, 4})
    {
        int ch = 2 + n % 3, key = 42 + n * 5;
        m.addEvent(MidiMessage::noteOn(ch, key, .52f + n * .08f), 13 + n * 37);
        m.addEvent(MidiMessage::controllerEvent(ch, 1, 70 + n * 12), 2130 + n * 433);
        m.addEvent(MidiMessage::aftertouchChange(ch, key, 27 + n * 17), 6980 + n * 61);
        m.addEvent(MidiMessage::channelPressureChange(ch, 110 - n * 13), 11164 + n * 95);
        m.addEvent(MidiMessage::controllerEvent(ch, 74, 97 - n * 12), 15523 + n * 127);
        m.addEvent(MidiMessage::pitchWheel(ch, 8192 + 123 * n - 700), 17911 + n * 51);
        m.addEvent(MidiMessage::noteOff(ch, key, float(.3 + n * .07)), frames / 2 + n * 221);
    }
    m.addEvent(MidiMessage::controllerEvent(1, 64, 127), 12347);
    m.addEvent(MidiMessage::controllerEvent(1, 64, 0), frames * 2 / 3);
    return m;
}
Signal render(Rig &r, int frames, const MidiBuffer &score, const std::function<void(int)> &change = {})
{
    Signal output(size_t(frames) * 2);
    AudioBuffer<float> buffer(2, block);
    MidiBuffer messages;
    messages.ensureSize(4096);
    r.start();
    for (int at = 0; at < frames; at += block)
    {
        if (change)
            change(at);
        const int n = std::min(block, frames - at);
        AudioBuffer<float> slice(buffer.getArrayOfWritePointers(), 2, n);
        slice.clear();
        r.clock.frame = at;
        messages.clear();
        messages.addEvents(score, at, n, -at);
        r.p().processBlock(slice, messages);
        for (int i = 0; i < n; ++i)
            for (int ch = 0; ch < 2; ++ch)
            {
                const float v = slice.getSample(ch, i);
                check(std::isfinite(v), "Non-finite synth output");
                output[size_t(at + i) * 2 + ch] = v;
            }
    }
    return output;
}
void save(const File &path, const Signal &data)
{
    check(path.replaceWithData(data.data(), data.size() * sizeof(float)), "PCM write");
}
Signal read(const File &f)
{
    MemoryBlock data;
    check(f.loadFileAsData(data) && data.getSize() % 8 == 0 && data.getSize() > 0, "PCM read");
    Signal s(data.getSize() / sizeof(float));
    std::memcpy(s.data(), data.getData(), data.getSize());
    return s;
}
void restore(AudioProcessor &p, const File &path)
{
    MemoryBlock blob;
    check(path.loadFileAsData(blob) && blob.getSize() > 0, "Cannot read state");
    p.setStateInformation(blob.getData(), int(blob.getSize()));
}
void prime(Rig &r)
{
    // Flush host parameter queues and the previous setting's envelope/parameter ramps before a static check.
    r.start();
    AudioBuffer<float> b(2, block);
    MidiBuffer m;
    for (int n = 0; n < 96; ++n)
    {
        b.clear();
        r.clock.frame = n * block;
        r.p().processBlock(b, m);
    }
}
void capture(AudioProcessor &p, const File &path)
{
    MemoryBlock b;
    p.getStateInformation(b);
    check(b.getSize() > 0 && path.replaceWithData(b.getData(), b.getSize()), "Cannot save state");
}
struct Diff
{
    double worst = 0, relative = 0, peak = 0;
};
Diff difference(const Signal &actual, const Signal &ref)
{
    check(actual.size() == ref.size(), "Frame count mismatch");
    Diff d;
    double a = 0, b = 0;
    for (size_t i = 0; i < actual.size(); ++i)
    {
        double e = actual[i] - ref[i];
        d.worst = std::max(d.worst, std::abs(e));
        d.peak = std::max(d.peak, std::abs(double(ref[i])));
        a += e * e;
        b += double(ref[i]) * ref[i];
    }
    d.relative = 10. * std::log10(std::max(a, 1.e-30) / std::max(b, 1.e-30));
    return d;
}
void legacy(Rig &r, const File &dir, const String &operation)
{
    const bool archive = operation == "archive";
    auto &p = r.p();
    check(p.getNumPrograms() == (operation == "old-control" || archive ? 23 : 26),
          "Unexpected program count");
    bool success = true;
    check(dir.createDirectory().wasOk(), "No archival directory");
    constexpr int frames = 65536;
    auto score = performance(frames);
    std::cout << "program,name,frames,peakFS,maxDiffFS,bitIdentical\n";
    for (int i = 0; i < 23; ++i)
    {
        const auto state = dir.getChildFile("state-" + String(i) + ".bin"),
                   wav = dir.getChildFile("render-" + String(i) + ".f32");
        if (archive)
        {
            p.setCurrentProgram(i);
            capture(p, state);
        }
        {
            p.setCurrentProgram(archive || operation == "old-control" ? (i + 8) % 23 : 23 + i % 3);
            if (!archive && operation != "old-control")
            {
                normalized(p, "Timbre morph X", .37f);
                normalized(p, "Timbre morph Y", .74f);
                normalized(p, "Timbre morph amount", 1.f);
            }
            MidiBuffer m;
            m.addEvent(MidiMessage::noteOn(2, 62, .84f), 3);
            auto prior = render(r, 8192, m);
            check(*std::max_element(prior.begin(), prior.end()) > 1.e-4f, "Preloaded Atlas silent");
        }
        restore(p, state);
        if (!archive && operation != "old-control")
            for (auto name : {"Timbre morph X", "Timbre morph Y", "Timbre morph amount"})
                check(param(p, name).getValue() == 0.f, "Legacy state retained an active morph macro");
        const auto data = render(r, frames, score);
        if (archive)
            save(wav, data);
        auto ref = read(wav);
        auto d = difference(data, ref);
        const bool equal = std::memcmp(data.data(), ref.data(), data.size() * 4) == 0;
        std::cout << i << ",\"" << p.getProgramName(i) << "\"," << frames << "," << d.peak << "," << d.worst
                  << "," << equal << "\n";
        check(d.peak > 1.e-5, "Silent legacy fixture");
        success = success && equal;
    }
    check(success, "Legacy bit-exact check failed; inspect the per-program CSV.");
}
// A separate suite reuses the calibrated external host, transport and expressive score.
void liftMigration(Rig& r,const File& directory,const String& action)
{
    const bool archive=action=="lift-archive",old=archive||action=="lift-control";
    auto& p=r.p();check(p.getNumPrograms()==(old?26:28),"Unexpected Vector program count for key-lift audit");
    const int frames=65536;const auto score=performance(frames);bool pass=true;
    std::cout<<"program,name,frames,maxFS,bitIdentical\n";
    for(int index=0;index<26;++index)
    {
        const auto state=directory.getChildFile("release-"+String(index)+".state");
        const auto audio=directory.getChildFile("release-"+String(index)+".f32");
        if(archive){p.setCurrentProgram(index);capture(p,state);}
        p.setCurrentProgram(old?(index+8)%26:26+index%2);
        if(!old){physical(p,"Key lift to amplitude release",-2.4f);physical(p,"Key lift to filter release",1.7f);}
        MidiBuffer pre;pre.addEvent(MidiMessage::noteOn(3,69,.84f),17);pre.addEvent(MidiMessage::noteOff(3,69,uint8(105)),3000);render(r,8192,pre);
        restore(p,state);
        if(!old)for(auto n:{"Key lift to amplitude release","Key lift to filter release"})
        {
            auto& v=param(p,n);check(std::abs(physicalValue(v,v.getValue()))<.006f,"Previous release depth survived a legacy restore");
        }
        const auto actual=render(r,frames,score);if(archive)save(audio,actual);
        const auto reference=read(audio);const bool equal=std::memcmp(actual.data(),reference.data(),actual.size()*sizeof(float))==0;
        auto d=difference(actual,reference);std::cout<<index<<",\""<<p.getProgramName(index)<<"\","<<frames<<","<<d.worst<<","<<equal<<"\n";pass&=equal;
    }
    check(pass,"At least one archived 0.14 program changed PCM.");
}
void inspect(AudioProcessor &p)
{
    for (auto *a : p.getParameters())
    {
        const auto name = a->getName(128);
        if (name == "A Filter 1 Type" || name == "A Filter Configuration" || name == "A Filter 1 Subtype")
        {
            String last;
            for (int n = 0; n <= 2000; n++)
            {
                auto value = a->getText(n / 2000.f, 128);
                if (value != last)
                {
                    last = value;
                    std::cout << name << "," << n / 2000.f << "," << value << "\n";
                }
            }
        }
    }
}
// Both programs isolate one saw, one low-pass and one amplitude stage. Displayed physical
// cutoff and gain are calibrated independently in each plug-in before the listening passage.
void vectorBase(AudioProcessor &p)
{
    p.setCurrentProgram(0);
    for (auto n : {"Osc A wave", "Osc A additional unison voices", "Osc A voices", "Osc A detune",
                   "Osc A width", "Osc B level", "Layer B level", "LFO filter depth", "LFO pitch depth",
                   "Delay mix", "Arpeggiator order", "Filter mode", "Filter resonance",
                   "Layer A filter bypass", "Wheel vibrato depth"})
        normalized(p, n, 0.f);
    normalized(p, "Oscillator bandwidth", 1.f);
    normalized(p, "Osc A level", 1.f);
    normalized(p, "Amplitude sustain", 1.f);
    physical(p, "Osc A tune", 0.f);
    physical(p, "Filter envelope amount", 0.f);
    physical(p, "Amplitude attack", 5.f);
    physical(p, "Amplitude release", 90.f);
}
void surgeBase(AudioProcessor &p)
{
    choice(p, "Scene Mode", "Single");
    choice(p, "A Osc 1 Type", "Classic");
    check(param(p, "A Osc 1 Shape").getText(param(p, "A Osc 1 Shape").getValue(), 128).startsWith("0.00"),
          "Surge classic saw init needed");
    normalized(p, "A Osc 1 Retrigger", 1.f);
    normalized(p, "A Osc Drift", 0.f);
    normalized(p, "A Osc 1 Unison Voices", 0.f);
    for (auto n : {"A Osc 2 Mute", "A Osc 3 Mute", "A Noise Mute", "A Ring Modulation 1x2 Mute",
                   "A Ring Modulation 2x3 Mute"})
        normalized(p, n, 1.f);
    choice(p, "A Filter Configuration", "Serial 1");
    choice(p, "A Filter 1 Type", "LP 12 dB");
    normalized(p, "A Filter 1 Resonance", 0.f);
    normalized(p, "A Filter 2 Type", 0.f);
    normalized(p, "A Amp EG Sustain", 1.f);
    physical(p, "A Amp EG Attack", 5.f);
    physical(p, "A Amp EG Release", 90.f);
}
// Surge 1.3.4's Init patch stores filter enable separately from the automatable model choice.
// Preserve its own standard VST3 preset and change only that same-width XML attribute.
// This is the preset-level equivalent of toggling Enabled on the filter-type context menu.
struct EnableFilter final : ExtensionsVisitor
{
    bool applied = false, inspectOnly = false;
    void visitVST3Client(const VST3Client &client) override
    {
        auto saved = client.getPreset();
        std::string bytes(static_cast<const char *>(saved.getData()), saved.getSize());
        const std::string element = "<a_filter1_type ", attr = "deactivated=\"1\"";
        const auto start = bytes.find(element), end = bytes.find('>', start);
        check(start != std::string::npos && end != std::string::npos,
              "Surge filter tag unavailable in its preset");
        if (inspectOnly)
        {
            auto tag = bytes.substr(start, end - start + 1);
            std::cout << "# Active Surge filter tag: " << tag << "\n";
            applied = tag.find("deactivated=\"1\"") == std::string::npos &&
                      tag.find("value=\"1\"") != std::string::npos;
            return;
        }
        const auto off = bytes.find(attr, start);
        if (off != std::string::npos && off < end)
            bytes[off + attr.size() - 2] = '0';
        const auto tag = bytes.substr(start, end - start + 1);
        check(tag.find("deactivated=\"0\"") != std::string::npos, "Surge filter enable field unavailable");
        check(client.setPreset(MemoryBlock(bytes.data(), bytes.size())),
              "Surge rejected calibrated filter preset");
        auto read = client.getPreset();
        std::string restored(static_cast<const char *>(read.getData()), read.getSize());
        const auto p = restored.find(element), q = restored.find('>', p);
        applied = p != std::string::npos && q != std::string::npos &&
                  restored.substr(p, q - p + 1).find("deactivated=\"0\"") != std::string::npos;
        std::cout << "# Filter enabled (own preset roundtrip): " << tag << "\n";
    }
};

struct XY
{
    float x = 0, y = 0;
};
constexpr std::array<XY, 9> path{
    {{0, 0}, {1, 0}, {1, 1}, {0, 1}, {.27f, .69f}, {.78f, .35f}, {.65f, .97f}, {.18f, .18f}, {.5f, .5f}}};
XY travel(double seconds)
{
    const double u = std::clamp(seconds / 8., 0., 1.) * (path.size() - 1);
    int i = std::min(int(path.size()) - 2, int(u));
    double t = u - i;
    t = t * t * (3 - 2 * t);
    return {float(path[size_t(i)].x + (path[size_t(i + 1)].x - path[size_t(i)].x) * t),
            float(path[size_t(i)].y + (path[size_t(i + 1)].y - path[size_t(i)].y) * t)};
}
MidiBuffer phrase()
{
    MidiBuffer m;
    const int bass[]{45, 48, 43, 50, 45, 52, 43, 48};
    for (int b = 0; b < 16; b++)
    {
        const int note = bass[b / 2] + (b % 2 ? 12 : 0);
        int start = int(.5 * b * rate) + 32;
        m.addEvent(MidiMessage::noteOn(1, note, .8f), start);
        m.addEvent(MidiMessage::noteOff(1, note), start + int(rate * (b % 2 ? .22 : .39)));
        if (b % 4 == 2)
        {
            m.addEvent(MidiMessage::noteOn(1, note + 7, .8f), start + 2400);
            m.addEvent(MidiMessage::noteOff(1, note + 7), start + 14320);
        }
    }
    return m;
}
constexpr float low = 400.f, high = 4000.f, quiet = .35f, loud = .95f;
void control(AudioProcessor &p, XY xy, bool surge)
{
    const float cutoff = low * std::pow(high / low, xy.x), amp = quiet + (loud - quiet) * xy.y;
    if (surge)
    {
        physical(p, "A Filter 1 Cutoff", cutoff);
        physical(p, "A Volume", 20.f * std::log10(amp));
    }
    else
    {
        physical(p, "Filter cutoff", cutoff);
        physical(p, "Layer A level", 100.f * amp);
    }
}
void macro(AudioProcessor &p, XY xy)
{
    normalized(p, "Timbre morph X", xy.x);
    normalized(p, "Timbre morph Y", xy.y);
}
void passage(Rig &r, const File &dir, const String &which)
{
    const bool surge = which == "surge", atlas = which == "atlas";
    if (surge)
        surgeBase(r.p());
    else if (atlas)
        restore(r.p(), dir.getChildFile("Calibration.state"));
    else
        vectorBase(r.p());
    auto &p = r.p();
    if (atlas)
        normalized(p, "Timbre morph amount", 1);
    auto set = [&](XY xy)
    {
        if (atlas)
            macro(p, xy);
        else
            control(p, xy, surge);
    };
    const auto score = phrase();
    const int frames = rate * 8 + rate / 4;
    set(path.front());
    prime(r);
    if (surge)
    {
        EnableFilter enabled;
        r.device->getExtensions(enabled);
        prime(r);
        enabled.inspectOnly = true;
        r.device->getExtensions(enabled);
        check(enabled.applied, "Surge filter did not remain enabled");
        prime(r);
    }
    if (surge)
        for (auto name :
             {"Scene Mode", "A Osc 1 Type", "A Filter Configuration", "A Osc 1 Route", "A Filter 1 Type",
              "A Filter 1 Subtype", "A Filter 2 Type", "A Amp EG Attack", "A Amp EG Release"})
        {
            auto &v = param(p, name);
            std::cout << "# " << name << "=" << v.getText(v.getValue(), 128) << " (" << v.getValue() << ")\n";
        }
    auto data = render(r, frames, score, [&](int f) { set(travel(double(f) / rate)); });
    save(dir.getChildFile(which + "-phrase.f32"), data);
    std::cout << "program,position,x,y,targetCutoffHz,targetGain,inputCutoffText,inputGainText,"
                 "morphXReadback,morphYReadback,morphAmountReadback\n";
    for (auto point : {"A", "B", "C", "D", "Center", "Interior"})
    {
        const int i = StringArray{"A", "B", "C", "D", "Center", "Interior"}.indexOf(point);
        const XY points[]{{0, 0}, {1, 0}, {0, 1}, {1, 1}, {.5f, .5f}, {.33f, .76f}};
        auto xy = points[i];
        set(xy);
        prime(r);
        auto test = render(r, rate, score);
        save(dir.getChildFile(which + "-" + String(point) + ".f32"), test);
        auto &cutoff = param(p, surge ? "A Filter 1 Cutoff" : "Filter cutoff");
        auto &gain = param(p, surge ? "A Volume" : "Layer A level");
        std::cout << which << "," << point << "," << xy.x << "," << xy.y << ","
                  << low * std::pow(high / low, xy.x) << "," << quiet + (loud - quiet) * xy.y << ","
                  << cutoff.getText(cutoff.getValue(), 80) << "," << gain.getText(gain.getValue(), 80);
        if (atlas)
            std::cout << "," << param(p, "Timbre morph X").getValue() << ","
                      << param(p, "Timbre morph Y").getValue() << ","
                      << param(p, "Timbre morph amount").getValue();
        else
            std::cout << ",,,";
        std::cout << "\n";
    }
}
void factory(Rig &r, const File &dir)
{
    auto &p = r.p();
    check(p.getNumPrograms() == 26, "Missing Atlas programs");
    std::cout << "program,position,xNorm,yNorm,peakFS,minimumOtherCornerDifferenceDb,stateRecallMaxFS\n";
    for (int n = 23; n <= 25; ++n)
    {
        std::array<Signal, 5> prints;
        std::array<double, 5> recall{};
        const std::array<XY, 5> xy{{{0, 0}, {1, 0}, {0, 1}, {1, 1}, {.5f, .5f}}};
        for (int i = 0; i < 5; ++i)
        {
            p.setCurrentProgram(n);
            macro(p, xy[i]);
            normalized(p, "Timbre morph amount", 1);
            prime(r);
            prints[i] = render(r, 48000, performance(48000));
            MemoryBlock state;
            p.getStateInformation(state);
            p.setCurrentProgram(0);
            prime(r);
            p.setStateInformation(state.getData(), int(state.getSize()));
            prime(r);
            auto checkPrint = render(r, 48000, performance(48000));
            recall[i] = difference(checkPrint, prints[i]).worst;
            check(recall[i] == 0, "Factory corner state did not recall exactly");
        }
        for (int i = 0; i < 5; ++i)
        {
            double minOther = 0.;
            bool first = true;
            for (int j = 0; j < 5; ++j)
                if (i != j)
                {
                    auto d = difference(prints[j], prints[i]);
                    if (first || d.relative < minOther)
                        minOther = d.relative;
                    first = false;
                }
            auto peak = difference(prints[i], prints[i]).peak;
            std::cout << p.getProgramName(n) << "," << i << "," << xy[i].x << "," << xy[i].y << "," << peak
                      << "," << minOther << "," << recall[i] << "\n";
            check(peak > 1.e-4 && minOther > -68., "Indistinguishable or silent factory corner.");
        }
    }
}
double partial(const Signal &data, double hz)
{
    constexpr int first = 24000, width = 32768;
    std::complex<double> z{1, 0}, v{};
    auto step = std::polar(1., -MathConstants<double>::twoPi * hz / rate);
    for (int i = 0; i < width; ++i)
    {
        auto w = .5 - .5 * std::cos(MathConstants<double>::twoPi * i / (width - 1));
        v += double(data[size_t(first + i) * 2]) * w * z;
        z *= step;
    }
    return 4 * std::abs(v) / (width - 1);
}
void aliases(Rig &r, const File &dir, bool atlas)
{
    if (atlas)
        restore(r.p(), dir.getChildFile("Calibration.state"));
    else
        vectorBase(r.p());
    std::cout << "position,note,fundamentalHz,firstFoldOrder,foldHz,foldDbRelativeToFundamental\n";
    for (auto xy : std::array<XY, 3>{{{0.f, 1.f}, {.5f, .5f}, {1.f, 1.f}}})
        for (int note : {96, 102, 108, 113})
        {
            auto &p = r.p();
            if (atlas)
            {
                macro(p, xy);
                normalized(p, "Timbre morph amount", 1);
            }
            else
                control(p, xy, false);
            prime(r);
            MidiBuffer m;
            m.addEvent(MidiMessage::noteOn(1, note, .8f), 11);
            auto signal = render(r, 65536, m);
            double hz = 440 * std::exp2((note - 69) / 12.);
            int order = int((rate * .5) / hz) + 1;
            double fold = rate - order * hz;
            const double response = 20 * std::log10(std::max(partial(signal, fold), 1.e-15) /
                                                    std::max(partial(signal, hz), 1.e-15));
            std::cout << xy.x << "," << note << "," << hz << "," << order << "," << fold << "," << response
                      << "\n";
        }
}
struct Paced : Thread
{
    Rig &rig;
    String name;
    int hz, bufferSize;
    AudioBuffer<float> audio;
    MidiBuffer midi;
    std::vector<double> wall, cpu;
    Paced(Rig &r, String setting, int sampleRate, int size)
        : Thread("Atlas callback"), rig(r), name(setting), hz(sampleRate), bufferSize(size), audio(2, size)
    {
        r.clock.hz = hz;
        auto &p = r.p();
        p.setCurrentProgram(name == "legacy" ? 16 : 24);
        if (name != "legacy")
        {
            macro(p, {.5f, .5f});
            normalized(p, "Timbre morph amount", 1.f);
        }
        p.releaseResources();
        p.setNonRealtime(false);
        p.setRateAndBufferSizeDetails(hz, size);
        p.prepareToPlay(hz, size);
        p.reset();
        midi.ensureSize(4096);
        for (int i = 0; i < 16; ++i)
            midi.addEvent(MidiMessage::noteOn(i + 1, 36 + i * 3, .85f), 0);
        wall.resize(size_t(hz) / size);
        cpu.resize(wall.size());
    }
    static double cpuUs()
    {
#if JUCE_WINDOWS
        FILETIME created{}, ended{}, kernel{}, user{};
        if (!GetThreadTimes(GetCurrentThread(), &created, &ended, &kernel, &user))
            return 0.;
        auto value = [](FILETIME a)
        { return double((std::uint64_t(a.dwHighDateTime) << 32) | a.dwLowDateTime); };
        return .1 * (value(kernel) + value(user));
#else
        timespec t{};
        clock_gettime(CLOCK_THREAD_CPUTIME_ID, &t);
        return 1.e6 * t.tv_sec + .001 * t.tv_nsec;
#endif
    }
    void run() override
    {
        using Clock = std::chrono::steady_clock;
        constexpr int warmup = 160;
        auto origin = Clock::now();
        for (int i = -warmup; i < int(wall.size()); ++i)
        {
            const int index = warmup + i;
            if (name == "moving")
                macro(rig.p(), travel(double(index * bufferSize) / hz * 4.));
            audio.clear();
            rig.clock.frame = index * bufferSize;
            const auto a = Clock::now();
            const auto before = cpuUs();
            rig.p().processBlock(audio, midi);
            const auto used = cpuUs() - before;
            const auto elapsed = std::chrono::duration<double, std::micro>(Clock::now() - a).count();
            midi.clear();
            if (i >= 0)
            {
                wall[size_t(i)] = elapsed;
                cpu[size_t(i)] = used;
            }
            std::this_thread::sleep_until(
                origin + std::chrono::microseconds(std::int64_t(1.e6 * (index + 1) * bufferSize / hz)));
        }
    }
    void execute()
    {
        double budget = 1.e6 * bufferSize / hz;
        bool realtime = startRealtimeThread(RealtimeOptions()
                                                .withPeriodMs(budget * .001)
                                                .withProcessingTimeMs(budget * .0003)
                                                .withMaximumProcessingTimeMs(budget * .0009));
        if (!realtime)
            check(startThread(Priority::highest), "Cannot start measurement thread");
        waitForThreadToExit(-1);
        std::sort(wall.begin(), wall.end());
        std::sort(cpu.begin(), cpu.end());
        auto p99 = [](const auto &v) { return v[size_t(.99 * (v.size() - 1))]; };
        auto avg = [](const auto &v)
        {
            double sum = 0;
            for (auto n : v)
                sum += n;
            return sum / v.size();
        };
        std::cout << name << ',' << hz << ',' << bufferSize << ',' << realtime << ',' << wall.size() << ','
                  << budget << ',' << avg(wall) << ',' << p99(wall) << ',' << wall.back() << ','
                  << std::count_if(wall.begin(), wall.end(), [=](double t) { return t > budget; }) << ','
                  << avg(cpu) << ',' << p99(cpu) << "\n";
    }
};
void timing(Rig &r)
{
    std::cout << "scenario,rate,frames,realtime,callbacks,periodUs,meanWallUs,p99WallUs,maxWallUs,overruns,"
                 "meanCpuUs,p99CpuUs\n";
    for (auto name : {"legacy", "static", "moving"})
    {
        if (r.p().getNumPrograms() < 26 && String(name) != "legacy")
            continue;
        for (int hz : {48000, 96000})
        {
            Paced sample(r, name, hz, 64);
            sample.execute();
        }
    }
}

#include "KeyLiftReference.h"

} // namespace
int main(int argc, char **argv)
{
    ScopedJuceInitialiser_GUI gui;
    try
    {
        check(argc == 4, "Usage: AtlasHost <VST3> <directory> <archive|recall|inspect|atlas|manual|surge>");
        const auto cwd = File::getCurrentWorkingDirectory(),
                   file = cwd.getChildFile(String::fromUTF8(argv[1])),
                   dir = cwd.getChildFile(String::fromUTF8(argv[2]));
        check(dir.createDirectory().wasOk(), "Output directory");
        Rig rig(file);
        String op(argv[3]);
        std::cout << std::setprecision(10);
        if(op=="lift-archive" || op=="lift-recall" || op=="lift-control")liftMigration(rig,dir,op);
        else if(op=="lift" || op=="lift-sostenuto" || op=="lift-surge" || op=="lift-shape")checkLift(rig,dir,op);
        else if (op == "timing")
            timing(rig);
        else if (op == "factory")
            factory(rig, dir);
        else if (op == "alias-atlas" || op == "alias-manual")
            aliases(rig, dir, op == "alias-atlas");
        else if (op == "archive" || op == "recall" || op == "old-control")
            legacy(rig, dir, op);
        else if (op == "base")
        {
            vectorBase(rig.p());
            capture(rig.p(), dir.getChildFile("Base.state"));
        }
        else if (op == "inspect")
            inspect(rig.p());
        else if (op == "atlas" || op == "manual" || op == "surge")
            passage(rig, dir, op);
        else
            check(false, "Unknown mode");
        return 0;
    }
    catch (const std::exception &e)
    {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
