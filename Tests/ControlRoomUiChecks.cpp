#include "../Source/UI/ControlRoom.h"
#include <stdexcept>
namespace studio
{
void withGeneratedAudioOutput(Engine&,
                              const std::function<void(const std::function<juce::AudioBuffer<float>()>&)>&);
namespace
{
template<typename Control>
Control* control(juce::Component &root, const juce::String &name)
{
    if (auto *b = dynamic_cast<Control*>(&root); b && b->getTitle() == name)
        return b;
    for (auto *c : root.getChildren())
        if (auto *found = control<Control>(*c, name))
            return found;
    return nullptr;
}
} // namespace
void checkControlRoomUi()
{
    Engine engine;
    juce::Component owner;
    owner.setSize(1200, 720);
    int calls = 0;
    ControlRoom room(engine, owner, [&] { ++calls; });
    auto *body = room.getContentComponent();
    auto tap = [&](juce::String title)
    {
        auto *target = control<juce::Button>(*body, title);
        if (!target || !target->isEnabled() || target->getWidth() < 50 || !target->onClick)
            throw std::runtime_error("Missing monitor control: " + title.toStdString());
        target->onClick();
    };
    if (engine.monitorMode() != MonitorMode::stereo || engine.monitorDim())
        throw std::runtime_error("New monitor route is altered.");
    body->setSize(490, 300);
    tap("Monitor Mono");
    tap("Dim monitoring by 18 dB");
    room.closeButtonPressed();
    if (engine.monitorMode() != MonitorMode::mono || !engine.monitorDim())
        throw std::runtime_error("Closing the panel changed monitoring.");
    tap("Monitor Side");
    tap("Monitor Left");
    tap("Monitor Right");
    tap("Monitor Swap L/R");
    tap("Monitor Stereo");
    tap("Dim monitoring by 18 dB");
    if (engine.monitorMode() != MonitorMode::stereo || engine.monitorDim() || calls != 8)
        throw std::runtime_error("Could not restore stereo monitoring.");
    auto* inactive = control<juce::ComboBox>(*body, "Audio input monitoring");
    if (!inactive || inactive->isItemEnabled(2) || inactive->isItemEnabled(3))
        throw std::runtime_error("Input monitoring appeared available without an audio input.");
    withGeneratedAudioOutput(engine, [&](const auto&)
    {
        auto setup = engine.devices().getAudioDeviceSetup();
        setup.inputDeviceName = setup.outputDeviceName;
        setup.useDefaultInputChannels = false;
        setup.inputChannels.setBit(0);
        if (auto error = engine.devices().setAudioDeviceSetup(setup, false); error.isNotEmpty())
            throw std::runtime_error(error.toStdString());
        ControlRoom tracking(engine, owner, [&] { ++calls; });
        auto* input = control<juce::ComboBox>(*tracking.getContentComponent(), "Audio input monitoring");
        if (!input || input->getWidth() < 90 || !input->isItemEnabled(2) || !input->isItemEnabled(3) || !input->onChange)
            throw std::runtime_error("Missing usable input monitor mode chooser.");
        input->setSelectedId(2, juce::dontSendNotification);
        input->onChange();
        if (engine.audioInputMonitorMode() != AudioInputMonitorMode::automatic || calls != 9)
            throw std::runtime_error("Auto monitor selection did not reach the engine.");
        input->setSelectedId(1, juce::dontSendNotification);
        input->onChange();
        if (engine.audioInputMonitorMode() != AudioInputMonitorMode::off || calls != 10)
            throw std::runtime_error("Input monitoring could not be turned off from the control room.");
    });
    auto *band = control<juce::ComboBox>(*body, "Listening band");
    if (!band || band->getWidth() < 170 || band->getSelectedId() != 1 || !band->onChange)
        throw std::runtime_error("Missing usable listening band chooser.");
    band->setSelectedId(3, juce::dontSendNotification);
    band->onChange();
    if (engine.monitorBand() != MonitorBand::bassBody || engine.monitorMode() != MonitorMode::stereo || calls != 11)
        throw std::runtime_error("Listening band altered the matrix or failed to reach the engine.");
    band->setSelectedId(1, juce::dontSendNotification);
    band->onChange();
    if (engine.monitorBand() != MonitorBand::full || calls != 12)
        throw std::runtime_error("Could not restore full range.");
}
} // namespace studio
