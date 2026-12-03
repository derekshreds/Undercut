#include "../Plugins/ParametricEQ.h"
#include "../Plugins/SpectralWorkbench.h"
#include <cmath>
#include <stdexcept>

namespace studio
{
namespace
{
using namespace juce;
using namespace spectral;

void expect(bool condition, const String &detail)
{
    if (!condition)
        throw std::runtime_error(("Spectral EQ workbench: " + detail).toStdString());
}
void setParameter(Processor &p, int b, const char *field, float value)
{
    auto *param = p.parameters.getParameter(parameterID(b, field));
    expect(param != nullptr, "missing parameter");
    param->setValueNotifyingHost(param->convertTo0to1(value));
}
void checkAutomationOrder(Processor &p)
{
    StringArray expected;
    const StringArray tuning{"enabled", "shape", "hz", "gain", "q"};
    const StringArray dynamics{"placement", "dynamic", "threshold", "range", "attack", "release", "key"};
    const auto append = [&](int band, const StringArray &suffixes) {
        for (const auto &field : suffixes)
            expected.add(parameterID(band, field.toRawUTF8()));
    };
    for (int i = 0; i < 8; ++i)
        append(i, tuning);
    expected.add("output");
    for (int i = 0; i < 8; ++i)
        append(i, dynamics);
    expected.add("phaseMode");
    expected.add("linearResolution");
    for (int i = 8; i < 24; ++i)
    {
        append(i, tuning);
        append(i, dynamics);
    }
    expect(expected.size()==291,"legacy layout count");
    expected.add("frequencyProcessing");
    for(auto field:{"spectral","selectivity","relative"})
        for(int i=0;i<bandCount;++i)expected.add(parameterID(i,field));
    expect(expected.size() == p.getParameters().size(), "parameter count changed");
    for (int i = 0; i < expected.size(); ++i)
        expect(p.parameters.getParameter(expected[i]) == p.getParameters()[i],
               "incorrect host index for " + expected[i]);
}
template <typename T> T *child(Component &c, const String &title)
{
    if (auto *control = dynamic_cast<T *>(&c); control && control->getTitle() == title)
        return control;
    for (auto *next : c.getChildren())
        if (auto *found = child<T>(*next, title))
            return found;
    return nullptr;
}
void configureBuses(Processor &p, bool key)
{
    auto layout = p.getBusesLayout();
    layout.inputBuses.set(1, key ? AudioChannelSet::stereo() : AudioChannelSet::disabled());
    expect(p.setBusesLayout(layout), "cannot configure sidechain");
    p.setRateAndBufferSizeDetails(48000, 128);
    p.prepareToPlay(48000, 128);
}
} // namespace
void checkSpectralWorkbench()
{
    Processor p;
    checkAutomationOrder(p);
    for (int i = 8; i < 24; ++i)
        expect(!p.band(i).enabled, "unused band colors the factory sound");
    setParameter(p, 23, "enabled", 1);
    setParameter(p, 23, "hz", 1234);
    setParameter(p, 23, "gain", 6);
    setParameter(p, 23, "q", 2);
    p.rememberEditorView({2, 5, 7, 23, 910, 562, false});
    MemoryBlock state;
    p.getStateInformation(state);
    Processor recall;
    recall.setStateInformation(state.getData(), int(state.getSize()));
    expect(recall.band(23) == p.band(23), "band 24 failed session recall");
    const auto view = recall.editorView();
    expect(view.selected == 23 && view.traces == 7 && view.range == 2 && view.channel == 5, "editor recall");
    std::unique_ptr<AudioProcessorEditor> editor(recall.createEditor());
    auto *scale = child<ComboBox>(*editor, "EQ display range");
    auto *basis = child<ComboBox>(*editor, "Spectrum channel");
    auto *monitor = child<ComboBox>(*editor, "Audition signal");
    expect(scale && basis && monitor && editor->getWidth() == 910 && editor->getHeight() == 562,
           "editor size or tools");
    expect(scale->getSelectedId() == 2 && basis->getSelectedId() == 5 && monitor->getSelectedId() == 1,
           "visible editor recall");
    scale->setSelectedId(3, sendNotificationSync);
    expect(recall.editorView().range == 3, "live scale was not saved");
    monitor->setSelectedId(2, sendNotificationSync);
    expect(recall.monitorMode() == MonitorMode::band && recall.monitorBand() == 23, "monitor selected band");
    MemoryBlock monitored;
    recall.getStateInformation(monitored);
    editor.reset();
    expect(recall.monitorMode() == MonitorMode::off, "editor dismissal left audition on");
    recall.setStateInformation(monitored.getData(), int(monitored.getSize()));
    expect(recall.monitorMode() == MonitorMode::off, "audition persisted in a saved mix");

    auto old = AudioProcessor::getXmlFromBinary(state.getData(), int(state.getSize()));
    expect(old != nullptr, "state encoding");
    for (int i = old->getNumChildElements() - 1; i >= 0; --i)
    {
        auto *node = old->getChildElement(i);
        auto *parameter = p.parameters.getParameter(node->getStringAttribute("id"));
        if (parameter && parameter->getParameterIndex() >= 99)
            old->removeChildElement(node, true);
    }
    for (auto name :
         {"viewRange", "viewChannel", "viewTraces", "viewBand", "viewWidth", "viewHeight", "viewDynamics"})
        old->removeAttribute(name);
    MemoryBlock legacy;
    AudioProcessor::copyXmlToBinary(*old, legacy);
    recall.setStateInformation(legacy.getData(), int(legacy.getSize()));
    expect(!recall.band(23).enabled && recall.editorView().range == 4,
           "archived state retained an expansion band");

    configureBuses(p, true);
    p.enableAnalyser(true);
    AudioBuffer<float> io(4, 128);
    MidiBuffer midi;
    constexpr int total = 49152;
    double direct = 0, processed = 0;
    int measured = 0;
    for (int start = 0; start < total; start += 128)
    {
        for (int i = 0; i < 128; ++i)
        {
            const double phase = MathConstants<double>::twoPi * (start + i) / 48000.;
            const auto shared = std::sin(1234. * phase);
            const float program = float(.20 * shared + .32 * std::sin(243. * phase));
            const float key = float(.13 * shared + .47 * std::sin(3190. * phase));
            for (int c = 0; c < 2; ++c)
            {
                io.setSample(c, i, program);
                io.setSample(c + 2, i, key);
            }
        }
        p.processBlock(io, midi);
        if (start >= total - 24000)
            for (int i = 0; i < 128; ++i)
            {
                const double ph = MathConstants<double>::twoPi * 1234. * (start + i) / 48000.;
                ++measured;
                const double v = io.getSample(0, i);
                direct += v * std::cos(ph);
                processed += v * std::sin(ph);
            }
    }
    const double gain = 20. * std::log10(std::hypot(direct, processed) * 2 / (measured * .2));
    expect(std::abs(gain - 6.) < .10, "band 24 measured gain " + String(gain, 4));
    SpectrumFrame frame;
    expect(p.takeSpectrum(frame), "missing analysis");
    SpectralAnalyser spectrum;
    spectrum.update(frame, SpectrumChannel::stereo);
    const auto overlaps = sharedTones(spectrum);
    expect(!overlaps.empty() && std::abs(overlaps.front().hz - 1234) < 4, "strongest common tone was missed");
    for (const auto &peak : overlaps)
        expect(std::abs(peak.hz - 243) > 20 && std::abs(peak.hz - 3190) > 40,
               "isolated peak mislabelled as shared");
    // The display holds falling energy for readability. A note that ended before
    // its counterpart arrived must never be proposed for a keyed cut.
    for (int i = 0; i < frame.numSamples; ++i)
    {
        const double ph = MathConstants<double>::twoPi * i / frame.rate;
        frame.preLeft[size_t(i)] = frame.preRight[size_t(i)] = float(.30 * std::sin(243. * ph));
        frame.left[size_t(i)] = frame.right[size_t(i)] = frame.preLeft[size_t(i)];
        frame.keyLeft[size_t(i)] = frame.keyRight[size_t(i)] = float(.3 * std::sin(1234. * ph));
    }
    frame.sourceStart += 2048;
    spectrum.update(frame, SpectrumChannel::stereo);
    expect(sharedTones(spectrum).empty(), "stale display energy produced a false overlap");
    p.enableAnalyser(false);
}
} // namespace studio
