#pragma once

#include <juce_audio_processors/juce_audio_processors.h>

namespace studio
{
// Keep a Boolean control's raw normalized value and its serialized on/off
// value identical even when a host writes fractional automation values.
class DiscreteSwitch final : public juce::AudioParameterInt
{
  public:
    DiscreteSwitch(const juce::ParameterID &id, const juce::String &name, bool initial)
        : AudioParameterInt(
              id, name, 0, 1, initial ? 1 : 0,
              juce::AudioParameterIntAttributes()
                  .withStringFromValueFunction([](int v, int) { return v ? TRANS("On") : TRANS("Off"); })
                  .withValueFromStringFunction([](const juce::String &input) {
                      const auto s = input.trim();
                      if (s.equalsIgnoreCase(TRANS("on")) || s.equalsIgnoreCase(TRANS("yes")) ||
                          s.equalsIgnoreCase(TRANS("true")))
                          return 1;
                      if (s.equalsIgnoreCase(TRANS("off")) || s.equalsIgnoreCase(TRANS("no")) ||
                          s.equalsIgnoreCase(TRANS("false")))
                          return 0;
                      return s.getIntValue() != 0 ? 1 : 0;
                  }))
    {
    }
    bool isBoolean() const override { return true; }
    bool isDiscrete() const override { return true; }
};
} // namespace studio
