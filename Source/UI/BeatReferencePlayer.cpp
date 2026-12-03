#include "BeatReferencePlayer.h"
#include "../Engine/StereoMonitor.h"
#include <algorithm>
#include <cmath>
namespace studio
{
using namespace juce;
BeatReferencePlayer::BeatReferencePlayer(AudioDeviceManager &manager) : devices(manager)
{
    formats.registerBasicFormats();
}
BeatReferencePlayer::~BeatReferencePlayer()
{
    unload();
}
void BeatReferencePlayer::unload()
{
    stop();
    transport.setSource(nullptr);
    reader.reset();
    disk.stopThread(3000);
    duration = 0.;
}
Result BeatReferencePlayer::load(const File &path)
{
    std::unique_ptr<AudioFormatReader> audio(formats.createReaderFor(path));
    if (!audio || audio->sampleRate <= 0 || audio->lengthInSamples <= 0)
        return Result::fail("The reference audio is unavailable.");
    if (!disk.isThreadRunning() && !disk.startThread())
        return Result::fail("Could not start reference playback.");
    stop();
    transport.setSource(nullptr);
    const double sourceRate = audio->sampleRate;
    duration = audio->lengthInSamples / sourceRate;
    reader = std::make_unique<AudioFormatReaderSource>(audio.release(), true);
    transport.setSource(reader.get(), 65536, &disk, sourceRate, 2);
    return Result::ok();
}
Result BeatReferencePlayer::play(double start)
{
    if (!reader)
        return Result::fail("Reference audio is still being prepared.");
    auto *device = devices.getCurrentAudioDevice();
    if (!device || !device->isPlaying())
        return Result::fail("Select an active audio output to hear the reference.");
    if (!connected)
    {
        output.setSource(this);
        attachMonitorSource(devices, &output);
        connected = true;
    }
    seek(start >= duration ? 0. : start);
    transport.start();
    return Result::ok();
}
void BeatReferencePlayer::stop()
{
    if (!connected)
        return;
    if (auto *d = devices.getCurrentAudioDevice(); d && d->isPlaying())
        transport.stop();
    detachMonitorSource(devices, &output);
    output.setSource(nullptr);
    connected = false;
}
void BeatReferencePlayer::seek(double time)
{
    if (reader && std::isfinite(time))
        transport.setPosition(jlimit(0., duration, time));
}
double BeatReferencePlayer::position() const
{
    const auto time = transport.getCurrentPosition();
    if (playing())
        if (auto *d = devices.getCurrentAudioDevice(); d && d->getCurrentSampleRate() > 0)
            return std::max(0., time - d->getOutputLatencyInSamples() / d->getCurrentSampleRate());
    return time;
}
bool BeatReferencePlayer::playing() const
{
    return connected && transport.isPlaying();
}
void BeatReferencePlayer::setGuide(std::vector<double> times, bool enabled)
{
    times.erase(
        std::remove_if(times.begin(), times.end(), [](double t) { return !std::isfinite(t) || t < 0; }),
        times.end());
    std::sort(times.begin(), times.end());
    times.erase(std::unique(times.begin(), times.end()), times.end());
    const ScopedLock lock(gate);
    beats.swap(times);
    clicks = enabled;
}
void BeatReferencePlayer::prepareToPlay(int block, double sampleRate)
{
    rate = sampleRate;
    transport.prepareToPlay(block, rate);
    click.resize(size_t(std::max(1, roundToInt(rate * .020))));
    for (size_t i = 0; i < click.size(); ++i)
    {
        const double t = i / rate;
        click[i] = float(.20 * std::min(1., t / .0003) * std::exp(-t * 310.) *
                         std::sin(MathConstants<double>::twoPi * 1650. * t));
    }
}
void BeatReferencePlayer::releaseResources()
{
    transport.releaseResources();
}
void BeatReferencePlayer::getNextAudioBlock(const AudioSourceChannelInfo &block)
{
    const double start = transport.getCurrentPosition();
    const bool active = transport.isPlaying();
    transport.getNextAudioBlock(block);
    block.buffer->applyGain(block.startSample, block.numSamples, .68f);
    if (!active || click.empty())
        return;
    const ScopedLock lock(gate);
    if (!clicks)
        return;
    auto i = std::lower_bound(beats.begin(), beats.end(), start - click.size() / rate);
    for (; i != beats.end() && *i < start + block.numSamples / rate; ++i)
    {
        const int offset = roundToInt((*i - start) * rate);
        const int first = std::max(0, -offset), end = std::min(int(click.size()), block.numSamples - offset);
        if (end <= first)
            continue;
        for (int c = 0; c < std::min(2, block.buffer->getNumChannels()); ++c)
            block.buffer->addFrom(c, block.startSample + offset + first, click.data() + first, end - first);
    }
}
} // namespace studio
