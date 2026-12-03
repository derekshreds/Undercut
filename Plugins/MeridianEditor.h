#pragma once
#include <memory>
namespace juce
{
class AudioProcessorEditor;
}
namespace studio::meridian
{
class Processor;
std::unique_ptr<juce::AudioProcessorEditor> makeEditor(Processor &);
} // namespace studio::meridian
