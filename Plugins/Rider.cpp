#include "Rider.h"
#include <cmath>
namespace studio::rider
{
namespace
{
using namespace juce;
struct Control
{
    const char *id;
    const char *name;
    const char *unit;
    float low, high, def, step, mid;
};
constexpr Control controls[]{{"target", "Target level", "LUFS", -48, -6, -20, .1f, 0},
                             {"offset", "Level above bed", "LU", -18, 18, 3, .1f, 0},
                             {"boost", "Maximum boost", "dB", 0, 24, 6, .1f, 0},
                             {"cut", "Maximum cut", "dB", 0, 30, 9, .1f, 0},
                             {"response", "Response time", "ms", 80, 5000, 700, 1, 700},
                             {"gate", "Activity threshold", "LUFS", -80, -24, -50, .1f, 0},
                             {"hold", "Pause hold", "ms", 0, 4000, 400, 1, 0},
                             {"amount", "Ride amount", "%", 0, 100, 75, .1f, 0},
                             {"trim", "Output trim", "dB", -18, 18, 0, .1f, 0}};
struct Patch
{
    const char *name;
    Settings value;
};
constexpr Patch programs[]{{"Voice / Easy ride", {}},
                           {"Dialogue / Close speech", {-18, 3, 10, 14, 420, -53, 650, 100, 0, false}},
                           {"Mix / Slow hands", {-22, 3, 4, 5, 1650, -47, 900, 70, 0, false}},
                           {"Bed / Lead above music", {-19, 3, 8, 9, 600, -56, 500, 90, 0, true}},
                           {"Stem / Gentle lift", {-23, 0, 5, 3, 1100, -52, 800, 60, 0, false}},
                           {"Utility / Unity meter", {-20, 0, 0, 0, 700, -50, 400, 0, 0, false}}};
AudioProcessorValueTreeState::ParameterLayout layout()
{
    AudioProcessorValueTreeState::ParameterLayout p;
    for (const auto &c : controls)
    {
        NormalisableRange<float> range(c.low, c.high, c.step);
        if (c.mid > c.low && c.mid < c.high && c.mid != 0)
            range.setSkewForCentre(c.mid);
        p.add(std::make_unique<AudioParameterFloat>(ParameterID{c.id, 1}, c.name, range, c.def,
                                                    AudioParameterFloatAttributes().withLabel(c.unit)));
    }
    p.add(std::make_unique<AudioParameterChoice>(ParameterID{"mode", 1}, "Target source",
                                                 StringArray{"Fixed target", "Music bed"}, 0));
    return p;
}
} // namespace
Processor::Processor()
    : AudioProcessor(BusesProperties()
                         .withInput("Input", juce::AudioChannelSet::stereo(), true)
                         .withInput("Music bed", juce::AudioChannelSet::stereo(), false)
                         .withOutput("Output", juce::AudioChannelSet::stereo(), true)),
      state(*this, nullptr, "TideRider", layout())
{
    for (size_t i = 0; i < std::size(controls); ++i)
        raw[i] = state.getRawParameterValue(controls[i].id);
    raw[9] = state.getRawParameterValue("mode");
    reset();
}
bool Processor::isBusesLayoutSupported(const BusesLayout &b) const
{
    auto main = b.getMainInputChannelSet(), key = b.getChannelSet(true, 1);
    return (main == juce::AudioChannelSet::mono() || main == juce::AudioChannelSet::stereo()) &&
           b.getMainOutputChannelSet() == main &&
           (key.isDisabled() || key == juce::AudioChannelSet::mono() ||
            key == juce::AudioChannelSet::stereo());
}
int Processor::getNumPrograms()
{
    return int(std::size(programs));
}
const juce::String Processor::getProgramName(int i)
{
    return juce::isPositiveAndBelow(i, getNumPrograms()) ? programs[i].name : "";
}
void Processor::setCurrentProgram(int i)
{
    if (!juce::isPositiveAndBelow(i, getNumPrograms()))
        return;
    const auto &s = programs[i].value;
    const double values[]{s.target, s.offset, s.boost, s.cut,  s.speedMs,
                          s.gate,   s.holdMs, s.depth, s.trim, s.relative ? 1. : 0.};
    for (size_t n = 0; n < 10; ++n)
    {
        auto *p = state.getParameter(n < 9 ? controls[n].id : "mode");
        p->setValueNotifyingHost(p->convertTo0to1(float(values[n])));
    }
    program = i;
}
Settings Processor::settings() const noexcept
{
    return {raw[0]->load(), raw[1]->load(), raw[2]->load(), raw[3]->load(), raw[4]->load(),
            raw[5]->load(), raw[6]->load(), raw[7]->load(), raw[8]->load(), raw[9]->load() > .5f};
}
void Processor::reset()
{
    intervals = 0;
    resetAt.store(written.load(std::memory_order_relaxed), std::memory_order_release);
    kernel.reset(raw[8]->load());
    for (auto &x : published)
        x.store(-120, std::memory_order_relaxed);
    published[2] = -20;
    published[3] = 0;
    activity = 0;
}
void Processor::prepareToPlay(double rate, int)
{
    kernel.prepare(rate);
    reset();
}
void Processor::processBlock(juce::AudioBuffer<float> &buffer, juce::MidiBuffer &)
{
    juce::ScopedNoDenormals quiet;
    auto main = getBusBuffer(buffer, false, 0);
    auto bed = getBusBuffer(buffer, true, 1);
    const int channels = main.getNumChannels(), keys = bed.getNumChannels();
    if (channels == 0)
        return;
    auto *l = main.getWritePointer(0);
    auto *r = channels == 2 ? main.getWritePointer(1) : nullptr;
    auto *kl = keys > 0 ? bed.getReadPointer(0) : nullptr;
    auto *kr = keys == 2 ? bed.getReadPointer(1) : nullptr;
    const auto s = settings();
    for (int i = 0; i < main.getNumSamples(); ++i)
    {
        const float g =
            kernel.process(l[i], r ? r[i] : 0.f, channels, kl ? kl[i] : 0.f, kr ? kr[i] : 0.f, keys, s);
        l[i] *= g;
        if (r)
            r[i] *= g;
        if (kernel.completedInterval() && ++intervals == 4)
        {
            intervals = 0;
            retain(kernel.meters());
        }
    }
    const auto v = kernel.meters();
    const float data[]{v.input, v.bed, v.target, v.gain, v.out};
    for (size_t i = 0; i < 5; ++i)
        published[i].store(data[i], std::memory_order_relaxed);
    activity.store(int(v.active) + 2 * int(v.followingBed), std::memory_order_release);
}
void Processor::retain(const Reading &v) noexcept
{
    const auto index = written.load(std::memory_order_relaxed);
    auto &frame = history[index % history.size()];
    frame.serial.store(0, std::memory_order_release);
    const float values[]{v.input, v.bed, v.target, v.gain, v.out};
    for (size_t i = 0; i < 5; ++i)
        frame.values[i].store(values[i], std::memory_order_relaxed);
    frame.flags.store(int(v.active) + 2 * int(v.followingBed), std::memory_order_relaxed);
    frame.serial.store(index + 1, std::memory_order_release);
    written.store(index + 1, std::memory_order_release);
}
bool Processor::readHistory(History &result) const noexcept
{
    const auto end = written.load(std::memory_order_acquire);
    const auto start = std::max(resetAt.load(std::memory_order_acquire),
                                end > history.size() ? end - history.size() : std::uint64_t(0));
    History next;
    for (auto i = start; i < end; ++i)
    {
        const auto &bin = history[i % history.size()];
        if (bin.serial.load(std::memory_order_acquire) != i + 1)
            return false;
        const auto flags = bin.flags.load(std::memory_order_relaxed);
        next.samples[size_t(next.count++)] = {
            bin.values[0].load(), bin.values[1].load(), bin.values[2].load(), bin.values[3].load(),
            bin.values[4].load(), bool(flags & 1),      bool(flags & 2)};
        if (bin.serial.load(std::memory_order_acquire) != i + 1)
            return false;
    }
    result = next;
    return true;
}
Reading Processor::meters() const noexcept
{
    const auto f = activity.load(std::memory_order_acquire);
    return {published[0].load(), published[1].load(), published[2].load(), published[3].load(),
            published[4].load(), bool(f & 1),         bool(f & 2)};
}
void Processor::getStateInformation(juce::MemoryBlock &data)
{
    auto tree = state.copyState();
    tree.setProperty("factoryProgram", program.load(), nullptr);
    if (auto xml = tree.createXml())
        copyXmlToBinary(*xml, data);
}
void Processor::setStateInformation(const void *data, int bytes)
{
    if (auto xml = getXmlFromBinary(data, bytes); xml && xml->hasTagName("TideRider"))
    {
        auto tree = juce::ValueTree::fromXml(*xml);
        program = juce::jlimit(0, getNumPrograms() - 1, int(tree.getProperty("factoryProgram", 0)));
        state.replaceState(tree);
    }
}
juce::AudioProcessorEditor *Processor::createEditor()
{
    return makeEditor(*this);
}
} // namespace studio::rider
