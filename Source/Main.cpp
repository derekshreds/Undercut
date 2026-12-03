#include "../Tests/Smoke.h"
#include "Model/PublishFile.h"
#include "UI/Studio.h"
#include "OfflineCommands.h"

namespace studio
{
namespace
{
juce::File commandFile(const juce::StringArray& args, const juce::String& flag)
{
    const int index = args.indexOf(flag);
    return index >= 0 && index + 1 < args.size()
        ? juce::File::getCurrentWorkingDirectory().getChildFile(args[index + 1])
        : juce::File{};
}
int runBatch(const juce::StringArray& args)
{
    if (isOfflineCommand(args))
        return runOfflineCommand(args);
    return runSmokeTests(commandFile(args, "--report"), commandFile(args, "--vst-folder"));
}
}
class MainWindow final : public juce::DocumentWindow
{
  public:
    explicit MainWindow(const juce::File &file) : DocumentWindow("Undercut", ui::bg, allButtons)
    {
        setUsingNativeTitleBar(true);
        auto *content = new Studio(file);
        setContentOwned(content, true);
        setResizable(true, true);
        setResizeLimits(920, 630, 3200, 2200);
        auto display = juce::Desktop::getInstance().getDisplays().getPrimaryDisplay();
        int w = 1360, h = 828;
        if (display)
        {
            w = juce::jmin(w, display->userArea.getWidth() - 30);
            h = juce::jmin(h, display->userArea.getHeight() - 58);
        }
        centreWithSize(w, h);
        setVisible(true);
    }
    Studio &studio()
    {
        return *static_cast<Studio *>(getContentComponent());
    }
    void closeButtonPressed() override
    {
        studio().requestQuit();
    }
};

class Application final : public juce::JUCEApplication
{
  public:
    const juce::String getApplicationName() override
    {
        return "Undercut";
    }
    const juce::String getApplicationVersion() override
    {
        return UNDERCUT_VERSION;
    }
    bool moreThanOneInstanceAllowed() override
    {
        auto args = getCommandLineParameterArray();
        return args.contains("--self-test") || args.contains("--preview") || isOfflineCommand(args);
    }
    void initialise(const juce::String &) override
    {
        auto args = getCommandLineParameterArray();
        juce::LookAndFeel::setDefaultLookAndFeel(&theme);
        auto argFile = [&](const juce::String& flag) { return commandFile(args, flag); };
        if (isOfflineCommand(args) || args.contains("--self-test"))
        {
            setApplicationReturnValue(runBatch(args));
            quit();
            return;
        }
        if (args.contains("--preview"))
        {
            auto out = argFile("--preview");
            auto scratch = out.getParentDirectory().getNonexistentChildFile("Preview project", "");
            const auto source=argFile("--project");
            if(args.contains("--project") && !source.existsAsFile()){setApplicationReturnValue(1);quit();return;}
            preview = std::make_unique<Studio>(source, scratch);
            auto readSize = [&](const juce::String &flag, int fallback, int low, int high)
            {
                const int i = args.indexOf(flag);
                return i >= 0 && i + 1 < args.size() ? juce::jlimit(low, high, args[i + 1].getIntValue())
                                                     : fallback;
            };
            preview->setSize(readSize("--width", 1360, 920, 2600), readSize("--height", 828, 630, 1600));
            juce::Timer::callAfterDelay(
                750,
                [this, out, scratch]
                {
                    auto img = preview->createComponentSnapshot(preview->getLocalBounds(), true);
                    studio::StagingFile temp(out);
                    auto stream = temp.getFile().createOutputStream();
                    bool ok = stream && juce::PNGImageFormat().writeImageToStream(img, *stream);
                    stream.reset();
                    ok = ok && temp.overwriteTargetFileWithTemporary();
                    preview.reset();
                    scratch.deleteRecursively();
                    setApplicationReturnValue(ok ? 0 : 1);
                    quit();
                });
            return;
        }
        auto file = pendingOpen;
        pendingOpen = juce::File{};
        if (file == juce::File{} && !args.isEmpty() && juce::File::isAbsolutePath(args[0]))
            file = juce::File(args[0]);
        const auto portable = file.hasFileExtension("undercutpack");
        window = std::make_unique<MainWindow>(portable ? juce::File{} : file);
        if (pendingOpen != juce::File{})
            window->studio().requestOpen(std::exchange(pendingOpen, juce::File{}));
        else if (portable)
            window->studio().requestOpen(file);
    }
    void systemRequestedQuit() override
    {
        if (window)
            window->studio().requestQuit();
        else
            quit();
    }
    void anotherInstanceStarted(const juce::String &command) override
    {
        auto args = juce::StringArray::fromTokens(command, true);
        const auto path = args[0].unquoted();
        if (juce::File::isAbsolutePath(path))
        {
            if (window)
                window->studio().requestOpen(juce::File(path));
            else
                pendingOpen = juce::File(path);
        }
        if (window)
            window->toFront(true);
    }
    void shutdown() override
    {
        window.reset();
        preview.reset();
        juce::LookAndFeel::setDefaultLookAndFeel(nullptr);
    }

  private:
    ui::Theme theme;
    juce::File pendingOpen;
    std::unique_ptr<MainWindow> window;
    std::unique_ptr<Studio> preview;
};
} // namespace studio
#if JUCE_MAC
JUCE_CREATE_APPLICATION_DEFINE(studio::Application)
JUCE_MAIN_FUNCTION
{
    juce::StringArray args;
    for (int i = 1; i < argc; ++i)
        args.add(juce::String::fromUTF8(argv[i]));
    // Offline commands do not register a desktop application.
    if (studio::isOfflineCommand(args))
    {
        juce::ScopedAutoReleasePool pool;
        juce::ScopedJuceInitialiser_GUI runtime;
        return studio::runOfflineCommand(args);
    }
    if (args.contains("--self-test"))
    {
        juce::ScopedAutoReleasePool pool;
        juce::ScopedJuceInitialiser_GUI runtime;
        auto& displays = const_cast<juce::Displays&>(juce::Desktop::getInstance().getDisplays());
        if (!displays.getPrimaryDisplay())
            displays.displays.add({true, {0, 0, 1600, 1000}, {0, 28, 1600, 972}, {}, {}, {}, 1., 96., {}});
        studio::ui::Theme theme;
        juce::LookAndFeel::setDefaultLookAndFeel(&theme);
        const auto result = studio::runBatch(args);
        juce::LookAndFeel::setDefaultLookAndFeel(nullptr);
        return result;
    }
    juce::JUCEApplicationBase::createInstance = &juce_CreateApplication;
    return juce::JUCEApplicationBase::main(JUCE_MAIN_FUNCTION_ARGS);
}
#else
START_JUCE_APPLICATION(studio::Application)
#endif
