#import <Cocoa/Cocoa.h>
#include <juce_audio_processors/juce_audio_processors.h>
#include <iostream>
#include <map>
#include <stdexcept>
using namespace juce;
static void check(bool b, const String &message)
{
    if (!b)
        throw std::runtime_error(message.toStdString());
}
static void loop(double seconds)
{
    NSDate *stop = [NSDate dateWithTimeIntervalSinceNow:seconds];
    while (stop.timeIntervalSinceNow > 0.0)
    {
        @autoreleasepool
        {
            NSEvent *e = [NSApp nextEventMatchingMask:NSEventMaskAny
                                            untilDate:stop
                                               inMode:NSDefaultRunLoopMode
                                              dequeue:YES];
            if (e)
                [NSApp sendEvent:e];
            [NSApp updateWindows];
        }
    }
}
static NSPoint location(NSView *root, double x, double y)
{
    return [root convertPoint:NSMakePoint(x, [root isFlipped] ? y : NSHeight([root bounds]) - y) toView:nil];
}
static void send(NSView *root, NSEventType type, double x, double y)
{
    NSWindow *win = [root window];
    auto at = location(root, x, y);
    NSEvent *ev = [NSEvent mouseEventWithType:type
                                     location:at
                                modifierFlags:0
                                    timestamp:[NSProcessInfo processInfo].systemUptime
                                 windowNumber:win.windowNumber
                                      context:nil
                                  eventNumber:0
                                   clickCount:1
                                     pressure:1.0];
    NSView *hit = [root hitTest:[root convertPoint:at fromView:nil]];
    check(hit != nil, "Mouse missed the hosted NSView");
    if (type == NSEventTypeLeftMouseDown)
        [hit mouseDown:ev];
    else if (type == NSEventTypeLeftMouseDragged)
        [hit mouseDragged:ev];
    else
        [hit mouseUp:ev];
    loop(.04);
}
static void click(NSView *r, int x, int y)
{
    send(r, NSEventTypeLeftMouseDown, x, y);
    send(r, NSEventTypeLeftMouseUp, x, y);
}
struct Window : DocumentWindow
{
    Window() : DocumentWindow("Undercut external Vector morph", Colours::black, 0, true)
    {
        setUsingNativeTitleBar(false);
        setTitleBarHeight(0);
    }
    void closeButtonPressed() override {}
};

float number(AudioProcessorParameter &p, float n)
{
    return p.getText(n, 80).getFloatValue();
}
void physical(AudioProcessorParameter &p, float value)
{
    float n = p.getValueForText(String(value, 4));
    if (std::abs(number(p, n) - value) > .01f)
    {
        float lo = 0, hi = 1;
        for (int j = 0; j < 25; ++j)
        {
            float m = (lo + hi) * .5f;
            if (number(p, m) < value)
                lo = m;
            else
                hi = m;
        }
        n = hi;
    }
    p.setValueNotifyingHost(n);
    check(std::abs(number(p, n) - value) < .11f, "Cannot set physical value");
}
int main(int argc, char **argv)
{
    @autoreleasepool
    {
        try
        {
            check(argc == 4, "AuthorAtlas <Vector VST3> <Base.state> <Calibration.state>");
            ScopedJuceInitialiser_GUI gui;
            [NSApplication sharedApplication];
            [NSApp setActivationPolicy:NSApplicationActivationPolicyAccessory];
            [NSApp finishLaunching];
            const auto base = File::getCurrentWorkingDirectory();
            auto file = [&](int i) { return base.getChildFile(String::fromUTF8(argv[i])); };
            AudioPluginFormatManager formats;
            addDefaultFormatsToManager(formats);
            OwnedArray<PluginDescription> types;
            for (auto *f : formats.getFormats())
                if (f->getName() == "VST3")
                    f->findAllTypesForFile(types, file(1).getFullPathName());
            check(types.size() == 1 && types[0]->name == "Vector Poly", "Vector VST3 unavailable");
            String err;
            auto p = formats.createPluginInstance(*types[0], 48000, 128, err);
            check(bool(p), err);
            MemoryBlock patch;
            check(file(2).loadFileAsData(patch), "Missing calibrated base");
            p->setStateInformation(patch.getData(), int(patch.getSize()));
            p->prepareToPlay(48000, 128);
            auto parameter = [&](String name) -> AudioProcessorParameter &
            {
                for (auto *a : p->getParameters())
                    if (a->getName(80) == name)
                        return *a;
                throw std::runtime_error(name.toStdString());
            };
            auto &cutoff = parameter("Filter cutoff");
            auto &level = parameter("Layer A level");
            std::unique_ptr<AudioProcessorEditor> e(p->createEditorIfNeeded());
            check(bool(e), "Vector VST3 lacks native editor");
            Window w;
            w.setContentNonOwned(e.get(), true);
            w.centreWithSize(e->getWidth(), e->getHeight());
            w.setVisible(true);
            w.toFront(true);
            [NSApp activateIgnoringOtherApps:YES];
            loop(.25);
            auto *root = (NSView *)w.getPeer()->getNativeHandle();
            click(root, 918, 93);
            juce::AudioBuffer<float> audio(2, 128);
            MidiBuffer midi;
            auto flush = [&]
            {
                audio.clear();
                p->processBlock(audio, midi);
                loop(.065);
            };
            for (int i = 0; i < 4; ++i)
            {
                physical(cutoff, (i & 1) ? 4000.f : 400.f);
                physical(level, (i & 2) ? 95.f : 35.f);
                flush();
                click(root, (i & 1) ? 850 : 655, (i & 2) ? 182 : 232);
                click(root, 657, 386);
                flush();
                std::cout << char('A' + i) << " cutoff " << cutoff.getText(cutoff.getValue(), 80) << " gain "
                          << level.getText(level.getValue(), 80) << "\n";
            }
            physical(cutoff, 400.f);
            physical(level, 35.f);
            parameter("Timbre morph X").setValueNotifyingHost(0.f);
            parameter("Timbre morph Y").setValueNotifyingHost(0.f);
            parameter("Timbre morph amount").setValueNotifyingHost(1.f);
            flush();
            MemoryBlock custom;
            p->getStateInformation(custom);
            check(file(3).replaceWithData(custom.getData(), custom.getSize()),
                  "Cannot store calibration state");
            w.clearContentComponent();
            w.setVisible(false);
            e.reset();
            p->releaseResources();
            return 0;
        }
        catch (const std::exception &x)
        {
            std::cerr << x.what() << "\n";
            return 1;
        }
    }
}
