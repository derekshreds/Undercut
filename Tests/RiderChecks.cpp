#include "../Plugins/Rider.h"
#include "../Source/Engine/LoudnessMeter.h"
#include <stdexcept>
namespace studio
{
namespace
{
using namespace juce;
void need(bool ok, const char *text)
{
    if (!ok)
        throw std::runtime_error(text);
}
void param(rider::Processor &p, const char *id, float v)
{
    auto *a = p.state.getParameter(id);
    a->setValueNotifyingHost(a->convertTo0to1(v));
}
} // namespace
void checkTideRider()
{
    using namespace juce;
    constexpr int rate = 48000;
    const float amplitude = .075f;
    rider::Kernel a, b;
    a.prepare(rate);
    b.prepare(rate);
    rider::Settings s;
    s.target = -20;
    s.depth = 100;
    s.speedMs = 230;
    s.boost = 12;
    s.cut = 16;
    float last = 0;
    double largest = 0;
    for (int i = 0; i < rate * 5; ++i)
    {
        const float x = amplitude * float(std::sin(i * 2. * MathConstants<double>::pi * 1000 / rate));
        const float g = a.process(x, x, 2, 0, 0, 0, s);
        if (i > 0)
            largest = std::max(largest, std::abs(double(g) - last));
        last = g;
    }
    const auto result = a.meters();
    need(result.active && std::abs(result.out - s.target) < .08,
         "Rider did not reach calibrated steady target");
    need(std::abs(result.gain - std::clamp(float(s.target - result.input), float(-s.cut), float(s.boost))) <
             .04,
         "Rider gain law mismatch");
    need(largest < .002, "Rider introduced a discontinuous gain change");
    for (int i = 0; i < rate * 5; ++i)
        a.process(.00001f, -.00001f, 2, 0, 0, 0, s);
    need(!a.meters().active && std::abs(a.meters().gain) < .001, "Silence raised the noise floor");
    s.relative = true;
    s.offset = 4;
    for (int i = 0; i < rate * 4; ++i)
    {
        float x = amplitude * float(std::sin(i * 2. * MathConstants<double>::pi * 1000 / rate));
        b.process(x, -x, 2, .5f * x, .5f * x, 2, s);
    }
    need(b.meters().followingBed && std::abs(b.meters().out - b.meters().bed - 4) < .08,
         "Music-bed relative tracking drifted");
    for (int i = 0; i < rate * 3; ++i)
    {
        float x = amplitude * float(std::sin(i * 2. * MathConstants<double>::pi * 1000 / rate));
        b.process(x, -x, 2, 0, 0, 0, s);
    }
    need(!b.meters().followingBed && std::abs(b.meters().out - s.target) < .1,
         "Missing key failed to return to fixed target");
    rider::Processor p;
    p.setCurrentProgram(5);
    p.setRateAndBufferSizeDetails(rate, 128);
    p.prepareToPlay(rate, 128);
    AudioBuffer<float> buffer(2, 128);
    MidiBuffer midi;
    for (int i = 0; i < 128; ++i)
    {
        buffer.setSample(0, i, float(i) * .001f - .06f);
        buffer.setSample(1, i, -buffer.getSample(0, i));
    }
    auto expected = buffer;
    p.processBlock(buffer, midi);
    need(std::equal(expected.getReadPointer(0), expected.getReadPointer(0) + 128, buffer.getReadPointer(0)) &&
             std::equal(expected.getReadPointer(1), expected.getReadPointer(1) + 128,
                        buffer.getReadPointer(1)),
         "Unity program changed stereo samples");
    p.setCurrentProgram(3);
    param(p, "target", -26.2f);
    MemoryBlock saved;
    p.getStateInformation(saved);
    rider::Processor restored;
    restored.setStateInformation(saved.getData(), int(saved.getSize()));
    need(restored.getCurrentProgram() == 3 && std::abs(restored.settings().target + 26.2) < .01 &&
             restored.settings().relative,
         "Rider state recall failed");
}
} // namespace studio
