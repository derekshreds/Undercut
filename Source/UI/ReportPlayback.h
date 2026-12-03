#pragma once
#include "../Engine/ReferenceAudition.h"
#include "../Engine/RenderAnalysis.h"
#include "../Engine/StereoMonitor.h"
#include <juce_audio_devices/juce_audio_devices.h>

namespace studio
{
class ReportPlayback final : private juce::AudioIODeviceCallback
{
  public:
    explicit ReportPlayback(juce::AudioDeviceManager &d) : devices(d) {}
    ~ReportPlayback() override
    {
        stop();
    }
    juce::Result start(const RenderReport &report, reference::Section section, bool exactWindow = false)
    {
        stop();
        auto *device = devices.getCurrentAudioDevice();
        if (!device || device->getActiveOutputChannels().isZero())
            return juce::Result::fail("Choose an output device to audition the measured file.");
        reference::Source file;
        file.file = report.file;
        file.sampleRate = report.sampleRate;
        file.samples = report.frames;
        file.channels = report.channels;
        file.bytes = report.fileBytes;
        file.modified = report.modifiedMillis;
        juce::String error;
        deck = reference::Player::openEncoded(file, device->getCurrentSampleRate(), section, error, exactWindow);
        if (!deck)
            return juce::Result::fail(error);
        changed = false;
        attachMonitorSource(devices, this);
        return juce::Result::ok();
    }
    juce::Result startPair(const RenderReport& a,const RenderReport& b,int selected)
    {
        stop();auto* device=devices.getCurrentAudioDevice();
        if(!device||device->getActiveOutputChannels().isZero())return juce::Result::fail("Choose an output device for clip audition.");
        auto source=[](const RenderReport& r){reference::Source f;f.file=r.file;f.sampleRate=r.sampleRate;f.samples=r.frames;
            f.channels=r.channels;f.bytes=r.fileBytes;f.modified=r.modifiedMillis;return f;};
        juce::String error;deck=reference::Player::openEncodedPair(source(a),source(b),device->getCurrentSampleRate(),{0,a.duration,0,false},selected,error);
        if(!deck)return juce::Result::fail(error);
        changed=false;attachMonitorSource(devices,this);return juce::Result::ok();
    }
    void select(int slot){if(deck)deck->select(slot);}
    void stop()
    {
        if (!deck)
            return;
        detachMonitorSource(devices, this);
        deck.reset();
    }
    bool playing() const
    {
        return deck && !changed.load() && !deck->ended() && !deck->failed();
    }
    bool failed() const
    {
        return deck && (changed.load() || deck->failed());
    }
    double position() const
    {
        return deck ? deck->position() : 0.;
    }
    void setSection(reference::Section s)
    {
        if (deck)
            deck->setSection(s);
    }

  private:
    void audioDeviceAboutToStart(juce::AudioIODevice *d) override
    {
        if (deck && std::abs(d->getCurrentSampleRate() - deck->sampleRate()) > .01)
            changed = true;
    }
    void audioDeviceStopped() override
    {
        changed = true;
    }
    void audioDeviceIOCallbackWithContext(const float *const *, int, float *const *outputs, int channels,
                                          int frames, const juce::AudioIODeviceCallbackContext &) override
    {
        float *l = nullptr;
        float *r = nullptr;
        for (int i = 0; i < channels; ++i)
            if (outputs[i])
            {
                std::fill_n(outputs[i], frames, 0.f);
                if (!l)
                    l = outputs[i];
                else if (!r)
                    r = outputs[i];
            }
        if (deck && !changed.load(std::memory_order_relaxed) && l)
            deck->render(l, r, frames);
    }
    juce::AudioDeviceManager &devices;
    std::unique_ptr<reference::Player> deck;
    std::atomic<bool> changed{false};
};
} // namespace studio
