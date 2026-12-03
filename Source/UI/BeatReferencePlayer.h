#pragma once
#include <juce_audio_utils/juce_audio_utils.h>
namespace studio
{
// Plays the originally rendered clip plus optional guide clicks. Markers are file-relative seconds.
class BeatReferencePlayer final : private juce::AudioSource
{
  public:
    explicit BeatReferencePlayer(juce::AudioDeviceManager &);
    ~BeatReferencePlayer() override;
    juce::Result load(const juce::File &);
    void unload();
    juce::Result play(double seconds);
    void stop();
    void seek(double seconds);
    double position() const;
    double length() const { return duration; }
    bool playing() const;
    void setGuide(std::vector<double> seconds, bool enabled);

  private:
    void prepareToPlay(int, double) override;
    void releaseResources() override;
    void getNextAudioBlock(const juce::AudioSourceChannelInfo &) override;
    juce::AudioDeviceManager &devices;
    juce::AudioFormatManager formats;
    juce::TimeSliceThread disk{"Beat map reference playback"};
    std::unique_ptr<juce::AudioFormatReaderSource> reader;
    juce::AudioTransportSource transport;
    juce::AudioSourcePlayer output;
    juce::CriticalSection gate;
    std::vector<double> beats;
    std::vector<float> click;
    double rate = 48000, duration = 0;
    bool connected = false, clicks = true;
};
} // namespace studio
