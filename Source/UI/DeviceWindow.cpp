#include "DeviceWindow.h"

namespace studio
{
using namespace juce;
class DeviceWindow::Frame final : public Component, private ComponentListener
{
  public:
    Frame(std::unique_ptr<AudioProcessorEditor> p, const Actions &callbacks)
        : plugin(std::move(p)), fixed(!plugin->isResizable()), naturalW(plugin->getWidth()),
          naturalH(plugin->getHeight())
    {
        addAndMakeVisible(*plugin);
        plugin->addComponentListener(this);
        for (auto *b : {&browse, &learn, &write, &presets})
            addAndMakeVisible(b);
        for (auto *b : {&learnCC, &unmap})
            addAndMakeVisible(b);
        if (callbacks.chooseKey)
        {
            addAndMakeVisible(key);
            key.setTitle("Route plug-in sidechain");
            key.setButtonText("Key: " + callbacks.keySource);
            key.setTooltip("Choose the track feeding this plug-in's sidechain. Current input: " + callbacks.keySource);
            key.onClick = [this, action = callbacks.chooseKey] { action(key); };
        }
        addAndMakeVisible(target);
        target.setTitle("MIDI controller target");
        target.setName("MIDI controller target");
        target.setTextWhenNothingSelected("Choose parameter");
        target.setTooltip("Choose a parameter here or move a control in the editor.");
        target.onChange = [this, action = callbacks.selectMidiTarget]
        {
            if (action)
                action(target.getSelectedId() - 1);
        };
        learnCC.setTitle("Learn a MIDI controller");
        learnCC.setTooltip("Bind a CC from any enabled MIDI input. The assigned channel and CC are reserved "
                           "for host control.");
        learnCC.onClick = callbacks.learnCC;
        unmap.setTitle("Remove MIDI controller assignment");
        unmap.setTooltip("Release this channel and CC for MIDI instruments or a different mapping.");
        unmap.onClick = callbacks.unmap;
        addAndMakeVisible(binding);
        binding.setTitle("MIDI assignment");
        binding.setFont(ui::font(13));
        binding.setColour(Label::textColourId, ui::text);
        binding.setTooltip(
            "Move the MIDI knob to match or cross the displayed parameter value before taking control.");
        addAndMakeVisible(mode);
        mode.setTitle("Automation write mode");
        mode.setName("Automation write mode");
        mode.addItem("Touch", 1);
        mode.addItem("Latch", 2);
        mode.setSelectedId(1, dontSendNotification);
        mode.setTooltip("Touch returns to the envelope on release. Latch holds moved controls until the "
                        "write pass ends.");
        mode.onChange = [this, action = callbacks.latch]
        {
            if (action)
                action(mode.getSelectedId() == 2);
        };
        presets.onClick = callbacks.presets;
        presets.setTooltip("Save or load a standard VST3 preset");
        learn.onClick = callbacks.learn;
        write.onClick = callbacks.write;
        browse.onClick = callbacks.browse;
        learn.setTooltip("Link the next plug-in control you move to an automation lane.");
        write.setTooltip("Record control moves during playback, or set a point at the stopped playhead.");
        browse.setTooltip("Find an automatable plug-in parameter by name.");
        setSize(jmax(510, naturalW), naturalH + barHeight);
    }
    ~Frame() override
    {
        plugin->removeComponentListener(this);
        plugin->processor.editorBeingDeleted(plugin.get());
    }
    void update(bool learning, bool writing, bool latch, const String &target)
    {
        mode.setSelectedId(latch ? 2 : 1, dontSendNotification);
        learn.active = learning;
        write.active = writing;
        write.ink = writing ? ui::pink : ui::text;
        learn.setButtonText(learning ? "Turn a knob" : "Learn control");
        write.setButtonText(writing ? "Writing" : "Write moves");
        hint = target;
        repaint();
        learn.repaint();
        write.repaint();
    }
    void controllerTargets(const StringArray &names, const Array<int> &ids)
    {
        target.clear(dontSendNotification);
        for (int i = 0; i < names.size(); ++i)
            target.addItem(names[i], ids[i] + 1);
    }
    void controllerState(int selected, bool learning, bool mapped, const String &status)
    {
        target.setSelectedId(selected + 1, dontSendNotification);
        learnCC.active = learning;
        learnCC.setButtonText(learning ? "Cancel" : "Learn CC");
        learnCC.setEnabled(target.getNumItems() > 0);
        unmap.setEnabled(mapped && !learning);
        binding.setText(status, dontSendNotification);
        learnCC.repaint();
    }
    void resized() override
    {
        auto body = getLocalBounds();
        auto strip = body.removeFromTop(barHeight);
        auto bar = strip.removeFromTop(40).reduced(8, 6);
        auto midi = strip.reduced(8, 3);
        target.setBounds(midi.removeFromLeft(jlimit(125, 260, getWidth() / 3)));
        midi.removeFromLeft(5);
        unmap.setBounds(midi.removeFromRight(62));
        midi.removeFromRight(4);
        learnCC.setBounds(midi.removeFromRight(80));
        if (key.isVisible() && getWidth() < 700)
        {
            key.setBounds(midi.removeFromLeft(jlimit(92, 138, midi.getWidth() / 2)));
            midi.removeFromLeft(5);
        }
        binding.setBounds(midi);
        write.setBounds(bar.removeFromRight(96));
        bar.removeFromRight(4);
        mode.setBounds(bar.removeFromRight(82));
        bar.removeFromRight(5);
        learn.setBounds(bar.removeFromRight(108));
        bar.removeFromRight(5);
        browse.setBounds(bar.removeFromRight(105));
        presets.setBounds(bar.removeFromLeft(78));
        if (key.isVisible() && getWidth() >= 700)
        {
            bar.removeFromLeft(5);
            key.setBounds(bar.removeFromLeft(jmin(164, bar.getWidth())));
        }
        hintBounds = bar.reduced(7, 0);
        ScopedValueSetter<bool> guard(layingOut, true);
        if (fixed)
            plugin->setBounds(body.withSizeKeepingCentre(naturalW, naturalH));
        else
            plugin->setBounds(body);
    }
    void paint(Graphics &g) override
    {
        g.fillAll(ui::bg);
        g.setColour(Colour(0xff1a1d26));
        g.fillRect(0, 0, getWidth(), barHeight);
        g.setColour(ui::line);
        g.drawHorizontalLine(barHeight - 1, 0.f, (float)getWidth());
        if (hintBounds.getWidth() > 80)
            ui::label(g, hint.isEmpty() ? "Automation" : hint, hintBounds, 14, ui::text, true);
    }

  private:
    void componentMovedOrResized(Component &c, bool, bool wasResized) override
    {
        if (layingOut || !wasResized)
            return;
        naturalW = c.getWidth();
        naturalH = c.getHeight();
        setSize(jmax(510, naturalW), naturalH + barHeight);
    }
    std::unique_ptr<AudioProcessorEditor> plugin;
    const bool fixed;
    int naturalW, naturalH;
    bool layingOut = false;
    static constexpr int barHeight = 74;
    ui::Button presets{"Presets"}, browse{"Parameters", ui::Icon::settings},
        learn{"Learn control", ui::Icon::autoLine}, write{"Write moves"};
    ComboBox mode, target;
    ui::Button learnCC{"Learn CC"}, unmap{"Unmap"}, key{"Key", ui::Icon::wave};
    Label binding;
    Rectangle<int> hintBounds;
    String hint;
};
DeviceWindow::DeviceWindow(const String &title, std::unique_ptr<AudioProcessorEditor> editor, Actions actions)
    : DocumentWindow(title, ui::panel, closeButton), closeAction(actions.close)
{
    setUsingNativeTitleBar(true);
    const bool resize = editor->isResizable();
    int minW = 510, minH = 120, maxW = 4000, maxH = 3000;
    if (auto *c = editor->getConstrainer())
    {
        minW = jmax(minW, c->getMinimumWidth());
        minH = jmax(minH, c->getMinimumHeight() + 74);
        maxW = jmax(minW, jmin(maxW, c->getMaximumWidth()));
        maxH = jmax(minH, jmin(maxH - 74, c->getMaximumHeight()) + 74);
    }
    frame = new Frame(std::move(editor), actions);
    setContentOwned(frame, true);
    setResizable(resize, false);
    if (resize)
        setResizeLimits(minW, minH, maxW, maxH);
    centreWithSize(getWidth(), getHeight());
    setVisible(true);
}
DeviceWindow::~DeviceWindow()
{
    clearContentComponent();
}
void DeviceWindow::closeButtonPressed()
{
    if (closeAction)
        closeAction();
}
void DeviceWindow::setAutomationState(bool learning, bool writing, bool latch, const String &name)
{
    frame->update(learning, writing, latch, name);
}
void DeviceWindow::setControllerTargets(const StringArray &names, const Array<int> &ids)
{
    frame->controllerTargets(names, ids);
}
void DeviceWindow::setControllerState(int selected, bool learning, bool mapped, const String &status)
{
    frame->controllerState(selected, learning, mapped, status);
}
} // namespace studio
