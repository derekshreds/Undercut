#include "../Plugins/ParametricEQ.h"
#include <cmath>
#include <complex>
#include <stdexcept>

namespace studio
{
namespace
{
using namespace juce;
using spectral::Shape;

void require(bool pass, const String& detail)
{
    if (!pass) throw std::runtime_error(("Spectral EQ: " + detail).toStdString());
}
void set(spectral::Processor& eq, const String& id, float physical)
{
    auto* p = eq.parameters.getParameter(id);
    require(p != nullptr, "missing parameter " + id);
    p->setValueNotifyingHost(p->convertTo0to1(physical));
}
void configure(spectral::Processor& eq, int band, Shape shape, float hz, float db, float q)
{
    for (int i = 0; i < spectral::bandCount; ++i)
        set(eq, spectral::parameterID(i, "enabled"), i == band ? 1.f : 0.f);
    set(eq, spectral::parameterID(band, "shape"), float(int(shape)));
    set(eq, spectral::parameterID(band, "hz"), hz);
    set(eq, spectral::parameterID(band, "gain"), db);
    set(eq, spectral::parameterID(band, "q"), q);
}

double measuredDb(spectral::Processor& eq, int sampleRate, int frequency)
{
    constexpr int blockSize = 257;
    eq.setRateAndBufferSizeDetails(sampleRate, blockSize);
    eq.prepareToPlay(sampleRate, blockSize);
    AudioBuffer<float> work(2, blockSize);
    MidiBuffer events;
    double inputPower = 0, outputPower = 0;
    for (int start = 0; start < sampleRate; start += blockSize)
    {
        const int count = jmin(blockSize, sampleRate - start);
        AudioBuffer<float> block(work.getArrayOfWritePointers(), 2, count);
        for (int i = 0; i < count; ++i)
        {
            const auto x = float(.05 * std::sin(MathConstants<double>::twoPi * frequency * (start + i) / sampleRate));
            block.setSample(0, i, x);
            block.setSample(1, i, 0);
            if (start + i >= sampleRate / 2) inputPower += x * x;
        }
        eq.processBlock(block, events);
        require(block.getMagnitude(1, 0, count) == 0, "stereo channels bleed into one another");
        for (int i = jmax(0, sampleRate / 2 - start); i < count; ++i)
        {
            const double x = block.getSample(0, i);
            outputPower += x * x;
        }
    }
    eq.releaseResources();
    return 10. * std::log10(outputPower / inputPower);
}
constexpr int testBand = 3, testRate = 48000;

void field(spectral::Processor& eq, const char* name, float value)
{
    set(eq, spectral::parameterID(testBand, name), value);
}

struct Drive
{
    float center = .4f, low = 0, rightMultiplier = 1, keyLeft = 0, keyRight = 0;
};

struct Measurement
{
    double leftDb = 0, rightDb = 0, lowDb = 0;
    float movement = 0, keyLevel = -120;
};

Measurement drive(spectral::Processor& eq, Drive signal, int frames, bool initialise, int blockSize = 257)
{
    if (initialise)
    {
        eq.setRateAndBufferSizeDetails(testRate, blockSize);
        eq.prepareToPlay(testRate, blockSize);
    }
    const int main = eq.getChannelCountOfBus(false, 0), keys = eq.getChannelCountOfBus(true, 1);
    AudioBuffer<float> work(main + keys, blockSize);
    MidiBuffer midi;
    std::complex<double> left {}, right {}, low {};
    // All measurements use a final integer number of 200 Hz periods.
    const int window = std::max(240, (std::min(frames, 12000) / 240) * 240);
    for (int offset = 0; offset < frames; offset += blockSize)
    {
        const int count = std::min(blockSize, frames - offset);
        AudioBuffer<float> b(work.getArrayOfWritePointers(), main + keys, count);
        for (int j = 0; j < count; ++j)
        {
            const double t = double(offset + j) / testRate;
            const float center = float(std::sin(MathConstants<double>::twoPi * 1000. * t));
            const float bass = float(std::sin(MathConstants<double>::twoPi * 200. * t));
            b.setSample(0, j, signal.center * center + signal.low * bass);
            if (main > 1) b.setSample(1, j, signal.rightMultiplier * b.getSample(0, j));
            if (keys > 0) b.setSample(main, j, signal.keyLeft * center);
            if (keys > 1) b.setSample(main + 1, j, signal.keyRight * center);
        }
        eq.processBlock(b, midi);
        for (int j = 0; j < count; ++j)
        {
            const int i = offset + j;
            const double t = double(i) / testRate;
            if (keys > 0)
                require(std::abs(b.getSample(main, j) - signal.keyLeft * float(std::sin(MathConstants<double>::twoPi * 1000. * t))) < 1.e-6f,
                        "processor modified the auxiliary input");
            if (i < frames - window) continue;
            auto ref = std::polar(1., -MathConstants<double>::twoPi * 1000. * t);
            left += double(b.getSample(0, j)) * ref;
            if (main > 1) right += double(b.getSample(1, j)) * ref;
            low += double(b.getSample(0, j)) * std::polar(1., -MathConstants<double>::twoPi * 200. * t);
        }
    }
    auto db = [window](auto sum, double amplitude)
    {
        return 20. * std::log10(std::max(1.e-9, 2. * std::abs(sum) / (window * std::max(1.e-9, std::abs(amplitude)))));
    };
    return {db(left, signal.center), db(right, signal.center * signal.rightMultiplier), db(low, signal.low),
            eq.gainMotion(testBand), eq.detectorDb(testBand)};
}
void busLayout(spectral::Processor& eq, int channels, int sidechain)
{
    eq.releaseResources();
    auto buses = eq.getBusesLayout();
    auto main = channels == 1 ? AudioChannelSet::mono() : AudioChannelSet::stereo();
    buses.inputBuses.set(0, main); buses.outputBuses.set(0, main);
    buses.inputBuses.set(1, sidechain == 2 ? AudioChannelSet::stereo() : sidechain == 1 ? AudioChannelSet::mono() : AudioChannelSet::disabled());
    require(eq.setBusesLayout(buses), "main/aux layout was rejected");
}

void dynamicChecks(spectral::Processor& eq)
{
    using spectral::Placement;
    eq.setCurrentProgram(0);
    const StringArray bank {"Neutral", "Vocal de-ess", "Bass control", "Stereo air",
                            "Lead pocket / External key", "Overhead sheen", "Master / Center weight",
                            "Keys / Tame the bell", "Spectral / Vocal resonance", "Spectral / Voice-keyed pocket", "Spectral / Overhead detail"};
    require(eq.getNumPrograms() == bank.size(), "factory program count");
    for (int index = 0; index < bank.size(); ++index)
    {
        require(eq.getProgramName(index) == bank[index], "factory program order");
        eq.setCurrentProgram(index);
        const auto reference = eq.factoryValues(index);
        for (auto* parameter : eq.getParameters())
            if (parameter->isAutomatable())
                require(std::abs(parameter->getValue() - reference[size_t(parameter->getParameterIndex())]) < .00001f,
                        "factory sound marked as edited: " + bank[index] + " / " + parameter->getName(128));
    }
    eq.setCurrentProgram(0);
    const auto& params = eq.getParameters();
    const auto* trim = dynamic_cast<RangedAudioParameter*>(params[40]);
    require(trim && trim->paramID == "output", "legacy Output trim index moved");
    require(eq.getChannelCountOfBus(true, 1) == 0, "sidechain must start disabled");
    configure(eq, testBand, Shape::bell, 1000, 0, 6);
    field(eq, "dynamic", 1); field(eq, "range", -12); field(eq, "threshold", -28);
    field(eq, "attack", 3); field(eq, "release", 120);
    auto loud = drive(eq, {.4f, .06f}, testRate, true);
    require(std::abs(loud.leftDb + 12.) < .1 && std::abs(loud.lowDb) < .15
            && std::abs(loud.movement + 12.f) < .05f, "dynamic cut did not isolate the 1 kHz component of a two-tone input");
    auto quiet = drive(eq, {.006f}, testRate, true);
    require(std::abs(quiet.leftDb) < .04 && std::abs(quiet.movement) < .01f, "below-threshold signal was processed");
    auto bassOnly = drive(eq, {0, .4f}, testRate, true);
    require(std::abs(bassOnly.lowDb) < .04 && bassOnly.movement == 0, "out-of-band energy incorrectly triggered the bell detector");
    field(eq, "range", 6);
    auto expanded = drive(eq, {}, testRate, true);
    require(std::abs(expanded.leftDb - 6) < .12 && expanded.movement > 5.95f, "positive dynamic range did not boost");
    field(eq, "range", -12); field(eq, "attack", 200); field(eq, "release", 500);
    auto first = drive(eq, {}, 2400, true);
    auto settled = drive(eq, {}, testRate, false);
    auto tail = drive(eq, {.001f}, 12000, false);
    auto recovered = drive(eq, {.001f}, 96000, false);
    require(first.movement < -.5f && first.movement > -5 && settled.movement < -11.6f,
            "attack did not transition from initial to sustained dynamic cut");
    require(tail.movement < -5 && tail.movement > -10 && recovered.movement > -.3f,
            "release did not decay over its requested interval");

    // Pure M/S signals expose decode and detector mistakes immediately.
    field(eq, "attack", 2); field(eq, "release", 60);
    for (auto side : {false, true})
    {
        field(eq, "placement", float(int(side ? Placement::side : Placement::mid)));
        auto matching = drive(eq, {.4f, 0, side ? -1.f : 1.f}, testRate, true);
        auto orthogonal = drive(eq, {.4f, 0, side ? 1.f : -1.f}, testRate, true);
        require(std::abs(matching.leftDb + 12.) < .1 && std::abs(matching.rightDb + 12.) < .1
                && std::abs(orthogonal.leftDb) < .001 && std::abs(orthogonal.movement) < .001f, "M/S dynamics leaked across the stereo basis");
    }
    field(eq, "dynamic", 0); field(eq, "gain", -9);
    field(eq, "placement", float(int(Placement::left)));
    auto leftOnly = drive(eq, {}, testRate, true);
    field(eq, "placement", float(int(Placement::right)));
    auto rightOnly = drive(eq, {}, testRate, true);
    require(std::abs(leftOnly.leftDb + 9) < .04 && std::abs(leftOnly.rightDb) < .001
            && std::abs(rightOnly.rightDb + 9) < .04 && std::abs(rightOnly.leftDb) < .001, "L/R selection leaked into the opposite channel");

    busLayout(eq, 1, 0);
    field(eq, "placement", float(int(Placement::side)));
    require(std::abs(drive(eq, {}, testRate, true).leftDb) < .001, "side processing changed a mono program");
    field(eq, "placement", float(int(Placement::mid)));
    require(std::abs(drive(eq, {}, testRate, true).leftDb + 9) < .04, "mid processing did not process mono input");

    busLayout(eq, 2, 2);
    field(eq, "placement", float(int(Placement::stereo))); field(eq, "gain", 0); field(eq, "dynamic", 1); field(eq, "key", 1);
    auto silentKey = drive(eq, {}, testRate, true);
    auto external = drive(eq, {.004f, 0, 1, 0, .6f}, testRate, true);
    require(std::abs(silentKey.leftDb) < .04 && silentKey.movement == 0 && silentKey.keyLevel < -90,
            "external detector fell back to the loud program");
    require(std::abs(external.leftDb + 12) < .1 && std::abs(external.rightDb + 12) < .1 && eq.externalChannels() == 2,
            "quiet program was not ducked from the right auxiliary input");
    busLayout(eq, 1, 1);
    require(std::abs(drive(eq, {.004f, 0, 1, .6f}, testRate, true).leftDb + 12) < .1 && eq.externalChannels() == 1,
            "mono program and mono key were not kept separate");
    busLayout(eq, 2, 0);
    require(std::abs(drive(eq, {}, testRate, true).leftDb) < .03, "disconnected external detector changed the program");
    field(eq, "key", 0); field(eq, "enabled", 0);
    require(std::abs(drive(eq, {}, testRate, true).leftDb) < .03 && eq.gainMotion(testBand) == 0, "band bypass did not disable dynamics");

    eq.setCurrentProgram(2);
    require(eq.getProgramName(2) == "Bass control" && eq.band(1).dynamic && eq.band(1).placement == Placement::mid, "factory dynamics program not applied");
    field(eq, "threshold", -37.2f); field(eq, "key", 1);
    MemoryBlock state; eq.getStateInformation(state);
    const auto original = eq.band(testBand);
    eq.setCurrentProgram(0); eq.setStateInformation(state.getData(), int(state.getSize()));
    require(eq.getCurrentProgram() == 2 && eq.band(testBand) == original && eq.band(1).dynamic, "dynamic program/state recall failed");
    ValueTree legacy("SpectralEQ");
    for (int i = 0; i < 41; ++i)
    {
        auto* p = dynamic_cast<RangedAudioParameter*>(params[i]);
        require(p, "missing legacy ranged parameter");
        ValueTree item("PARAM");
        item.setProperty("id", p->paramID, nullptr);
        item.setProperty("value", p->convertFrom0to1(p->getValue()), nullptr);
        legacy.addChild(item, -1, nullptr);
    }
    MemoryBlock oldState;
    AudioProcessor::copyXmlToBinary(*legacy.createXml(), oldState);
    eq.setStateInformation(oldState.getData(), int(oldState.getSize()));
    for (int i = 0; i < spectral::bandCount; ++i)
        require(!eq.band(i).dynamic && !eq.band(i).external && eq.band(i).placement == Placement::stereo,
                "older static-only state retained newer routing or dynamics");
}

}

void checkParametricEQ()
{
    auto plugin = createParametricEQ();
    auto* eq = dynamic_cast<spectral::Processor*>(plugin.get());
    require(eq && plugin->getName() == "Spectral EQ" && plugin->getParameters().size() == 364, "incorrect factory or parameter layout");
    const auto mono = AudioChannelSet::mono();
    auto layout = eq->getBusesLayout();
    layout.inputBuses.set(0, mono);
    require(!eq->isBusesLayoutSupported(layout), "accepted an unmatched input/output layout");
    layout.outputBuses.set(0, mono);
    require(eq->isBusesLayoutSupported(layout), "rejected mono");
    for (int hz : { 55, 1000, 11000 })
        require(std::abs(measuredDb(*eq, 48000, hz)) < .001, "factory settings color a neutral signal");

    constexpr int band = 3;
    for (auto shape : { Shape::highPass, Shape::lowShelf, Shape::bell, Shape::highShelf, Shape::lowPass })
    {
        configure(*eq, band, shape, 1000, 9, float(std::sqrt(.5)));
        for (int hz : { 100, 1000, 6000 })
        {
            const auto actual = measuredDb(*eq, 44100, hz);
            const auto chart = spectral::responseDb(eq->band(band), hz, 44100);
            require(std::isfinite(actual) && std::abs(actual - chart) < .05,
                    spectral::shapeNames()[int(shape)] + " curve disagrees with rendered audio at " + String(hz) + " Hz");
            if (shape == Shape::bell && hz == 1000) require(std::abs(actual - 9) < .04, "bell missed its requested boost");
            if (shape == Shape::highPass && hz == 100) require(actual < -35, "high-pass failed to reject bass");
            if (shape == Shape::lowPass && hz == 6000) require(actual < -30, "low-pass failed to reject treble");
            if (shape == Shape::lowShelf && hz == 100) require(actual > 8.5, "low shelf failed to lift bass");
            if (shape == Shape::highShelf && hz == 6000) require(actual > 8.5, "high shelf failed to lift treble");
        }
    }

    configure(*eq, band, Shape::bell, 2000, -15, .5f);
    const auto broad = measuredDb(*eq, 96000, 1400);
    set(*eq, spectral::parameterID(band, "q"), 7.f);
    const auto narrow = measuredDb(*eq, 96000, 1400);
    require(narrow > broad + 5, "Q does not change bandwidth");
    set(*eq, "output", -3.f);
    MemoryBlock state;
    eq->getStateInformation(state);
    auto reopened = createParametricEQ();
    reopened->setStateInformation(state.getData(), int(state.getSize()));
    auto& restored = dynamic_cast<spectral::Processor&>(*reopened);
    require(restored.band(band) == eq->band(band) && std::abs(restored.trimDb() + 3.f) < .001f, "preset recall changed band or trim");
    require(std::abs(measuredDb(restored, 96000, 2000) + 18) < .04, "preset recall changed the audio response");
    set(restored, spectral::parameterID(band, "enabled"), 0.f);
    require(std::abs(measuredDb(restored, 96000, 2000) + 3) < .04, "band bypass or output trim is incorrect");

    configure(restored, band, Shape::lowPass, 20000, 24, 12);
    const auto limited = measuredDb(restored, 8000, 3600);
    require(std::isfinite(limited) && std::abs(limited - spectral::responseDb(restored.band(band), 3600, 8000) + 3.) < .05,
            "filter failed at a sample rate below its nominal cutoff");
    set(restored, spectral::parameterID(band, "enabled"), 0.f);
    set(restored, "output", 0);
    restored.prepareToPlay(48000, 512);
    AudioBuffer<float> monoAudio(1, 512);
    MidiBuffer midi;
    for (int i = 0; i < 512; ++i) monoAudio.setSample(0, i, .1f);
    set(restored, "output", -24);
    restored.processBlock(monoAudio, midi);
    require(std::abs(monoAudio.getSample(0, 0) - .1f) < .001 && monoAudio.getSample(0, 511) < .03f,
            "level automation did not ramp through intermediate samples");

    configure(restored, band, Shape::bell, 750, 0, 1);
    set(restored, "output", 0);
    restored.enableAnalyser(true);
    restored.prepareToPlay(48000, 257);
    AudioBuffer<float> opposite(2, 257);
    for (int b = 0; b < 1+spectral::SpectrumFrame::size/257; ++b)
    {
        for (int i = 0; i < 257; ++i)
        {
            float x = float(.12 * std::sin(MathConstants<double>::twoPi * 750 * (b * 257 + i) / 48000));
            opposite.setSample(0, i, x); opposite.setSample(1, i, -x);
        }
        restored.processBlock(opposite, midi);
    }
    spectral::SpectrumFrame spectrum;
    require(restored.takeSpectrum(spectrum) && spectrum.rate == 48000, "analyser did not publish an audio frame");
    require(*std::max_element(spectrum.left.begin(), spectrum.left.end()) > .11f, "analyser lost stereo energy");
    for (size_t i = 0; i < spectrum.left.size(); i += 43)
        require(std::abs(spectrum.left[i] + spectrum.right[i]) < 1.e-5f, "analyser did not preserve independent channels");
    restored.enableAnalyser(false);
    dynamicChecks(*eq);
}
}
