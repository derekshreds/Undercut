#include <juce_audio_processors/juce_audio_processors.h>
#include "Source/Engine/PresetInterchange.h"
#include "Source/Engine/RenderAnalysis.h"
#include "Plugins/VectorSynth.h"
#include <iomanip>
#include <iostream>
using namespace studio;
using namespace juce;
void ok(bool v, const String &why)
{
    if (!v)
        throw std::runtime_error(why.toStdString());
}
void checked(Result r)
{
    ok(r.wasOk(), r.getErrorMessage());
}
AudioBuffer<float> readWav(const File &f)
{
    WavAudioFormat wav;
    std::unique_ptr<AudioFormatReader> reader(wav.createReaderFor(f.createInputStream().release(), true));
    ok(reader && reader->numChannels == 2 && reader->lengthInSamples < 5 * 48000 * 60 &&
           reader->sampleRate == 48000,
       "read " + f.getFileName());
    AudioBuffer<float> audio(2, int(reader->lengthInSamples));
    ok(reader->read(&audio, 0, audio.getNumSamples(), 0, true, true), "WAV read");
    return audio;
}
void saveWav(const File &f, const AudioBuffer<float> &source, float gain)
{
    ok(!f.exists(), "Choose a fresh listening directory");
    AudioBuffer<float> data;
    data.makeCopyOf(source);
    data.applyGain(gain);
    std::unique_ptr<OutputStream> stream = f.createOutputStream();
    WavAudioFormat wav;
    auto writer = wav.createWriterFor(
        stream, AudioFormatWriterOptions().withSampleRate(48000).withNumChannels(2).withBitsPerSample(24));
    ok(writer && writer->writeFromAudioSampleBuffer(data, 0, data.getNumSamples()), "write " + f.getFileName());
}
RenderReport measure(const File &f)
{
    RenderReport result;
    checked(analyseRender(f, result));
    auto a = readWav(f);
    int end = a.getNumSamples() - 2400;
    std::cout << "LEVEL\t" << f.getFileName() << "\t" << result.frames << "\t" << result.loudness.integrated
              << "\t" << std::max(result.truePeakDbTP[0], result.truePeakDbTP[1]) << "\t"
              << std::max(result.samplePeakDbFS[0], result.samplePeakDbFS[1]) << "\t"
              << Decibels::gainToDecibels(a.getMagnitude(end, 2400), -150.f) << "\n";
    return result;
}
void difference(const File &left, const File &right, const String &label)
{
    auto a = readWav(left), b = readWav(right);
    ok(a.getNumSamples() == b.getNumSamples(), "unaligned " + label);
    double signal = 0, error = 0;
    float peak = 0;
    for (int ch = 0; ch < 2; ++ch)
        for (int i = 0; i < a.getNumSamples(); ++i)
        {
            float x = a.getSample(ch, i), d = x - b.getSample(ch, i);
            signal += double(x) * x;
            error += double(d) * d;
            peak = std::max(peak, std::abs(d));
        }
    std::cout << "DIFFERENCE\t" << label << "\t" << peak << "\t"
              << (error == 0 ? -std::numeric_limits<double>::infinity() : 10 * std::log10(error / std::max(1.e-30, signal))) << "\n";
}
int main(int argc, char **argv)
{
    ScopedJuceInitialiser_GUI init;
    try
    {
        ok(argc >= 3, "Expected convert, levels, compare, or match");
        auto file = [&](int i) {
            return File::getCurrentWorkingDirectory().getChildFile(String::fromUTF8(argv[i]));
        };
        const String op(argv[1]);
        std::cout << std::setprecision(10);
        if (op == "levels")
        {
            for (int i = 2; i < argc; ++i)
                measure(file(i));
            return 0;
        }
        if (op == "compare")
        {
            ok(argc == 4, "compare A B");
            difference(file(2), file(3), "native vs hosted");
            return 0;
        }
        if (op == "match")
        {
            ok(argc == 5, "match written neutral newdir");
            const auto dir = file(4);
            ok(!dir.exists(), "Fresh directory required");
            checked(dir.createDirectory());
            const auto ai = measure(file(2)).loudness.integrated, bi = measure(file(3)).loudness.integrated;
            const auto target = std::min(ai, bi);
            const auto a = dir.getChildFile("01 Glass Current - written expression.wav"),
                       b = dir.getChildFile("02 Glass Current - neutral controls.wav");
            saveWav(a, readWav(file(2)), Decibels::decibelsToGain(target - ai));
            saveWav(b, readWav(file(3)), Decibels::decibelsToGain(target - bi));
            const auto ar = measure(a), br = measure(b);
            ok(std::abs(ar.loudness.integrated - br.loudness.integrated) < .035, "loudness matching");
            difference(a, b, "matched expression difference");
            return 0;
        }
        ok(op == "convert" && argc == 5, "convert Session.undercut Vector.vst3 new-manifest");
        var session = JSON::parse(file(2));
        ok(session["name"].toString() == "Glass Current", "Expected Glass Current");
        AudioPluginFormatManager formats;
        addDefaultFormatsToManager(formats);
        OwnedArray<PluginDescription> types;
        for (auto *f : formats.getFormats())
            if (f->getName() == "VST3")
                f->findAllTypesForFile(types, file(3).getFullPathName());
        ok(types.size() == 1 && types[0]->name == "Vector Poly", "VST3 selection");
        int replaced = 0;
        for (auto &track : *session.getProperty("tracks", {}).getArray())
            if (track["type"].toString() == "midi")
            {
                auto slot = track.getProperty("instrumentPlugin", {});
                ok(slot["identifier"].toString() == "vector", "Expected Vector instrument");
                auto native = std::make_unique<VectorSynth>();
                MemoryBlock payload;
                ok(payload.fromBase64Encoding(slot["state"].toString()), "instrument state");
                native->setStateInformation(payload.getData(), int(payload.getSize()));
                MemoryBlock preset;
                checked(presets::capture(*native, "vector", preset));
                String issue;
                auto hosted = formats.createPluginInstance(*types[0], 48000, 512, issue);
                ok(bool(hosted), issue);
                checked(presets::apply(*hosted, {}, preset));
                MemoryBlock state;
                hosted->getStateInformation(state);
                track.getDynamicObject()->setProperty("instrument", types[0]->createIdentifierString());
                slot.getDynamicObject()->setProperty("identifier", types[0]->createIdentifierString());
                slot.getDynamicObject()->setProperty("state", state.toBase64Encoding());
                ++replaced;
                std::cout << "HOSTED\t" << track["name"].toString() << "\t"
                          << native->getProgramName(native->getCurrentProgram()) << "\t"
                          << types[0]->createIdentifierString() << "\n";
            }
        ok(replaced == 4 && !file(4).exists(), "Unexpected slots or existing destination");
        checked(file(4).getParentDirectory().createDirectory());
        ok(file(4).replaceWithText(JSON::toString(session, false, 20)), "hosted manifest");
    }
    catch (const std::exception &e)
    {
        std::cerr << e.what() << "\n";
        return 1;
    }
}
