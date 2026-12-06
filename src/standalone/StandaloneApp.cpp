// NoWave's own standalone application (JUCE_USE_CUSTOM_PLUGIN_STANDALONE_APP=1, set in
// cmake/NoWavePlugin.cmake). JUCE's standalone wrapper then calls juce_CreateApplication() from
// here instead of creating its StandaloneFilterApp, and provides main()/WinMain.
//
// P3-13: the app runs NoWave's own host and window (StandaloneHost, StandaloneWindow) instead of
// JUCE's StandalonePluginHolder/StandaloneFilterWindow: device and channels, routing matrix,
// meters, file render and batch, state files (phase-3 plan 3.1, P3-Q6). The settings file and its
// keys stay those of JUCE's standalone, so the device setup and state of NoWave 0.9.x carry over.
//
// P5-13: the app sets the StandaloneLookAndFeel (NoCheatsLookAndFeel plus the menu bar) as the default
// look and feel, only here: in the plugin a global look would stay behind after the editor closes. So the
// menu bar, the dialogs and the tool windows look like the editor. The main window shows the "input
// muted" banner and the routing panel.
//
// Command line: --smoke creates the host and the window without opening an audio device and
// without reading or writing the settings file, and quits after 2 s with exit code 0 (1 if the
// window, the editor or the host is missing or a device is open).

#include "standalone/StandaloneHost.h"
#include "standalone/StandaloneWindow.h"

#include <juce_audio_plugin_client/juce_audio_plugin_client.h>
#include <juce_gui_basics/juce_gui_basics.h>

#if JucePlugin_Build_Standalone && JUCE_USE_CUSTOM_PLUGIN_STANDALONE_APP

 #include <cstdio>
 #include <memory>
 #include <optional>

namespace nowave::standalone
{
class StandaloneApp final : public juce::JUCEApplication
{
public:
    static constexpr int kSmokeMilliseconds = 2000;

    const juce::String getApplicationName() override { return juce::CharPointer_UTF8(JucePlugin_Name); }
    const juce::String getApplicationVersion() override { return JucePlugin_VersionString; }
    bool moreThanOneInstanceAllowed() override { return true; }
    void anotherInstanceStarted(const juce::String&) override {}

    void initialise(const juce::String&) override
    {
        smoke = getCommandLineParameterArray().contains("--smoke");
        lookAndFeel.emplace(); // before the first component (the window shares this object)
        juce::LookAndFeel::setDefaultLookAndFeel(&lookAndFeel->get());
        host = std::make_unique<StandaloneHost>();

        if (!smoke)
        {
            settings = std::make_unique<juce::PropertiesFile>(StandaloneHost::settingsFile(),
                                                              StandaloneHost::settingsOptions());
            const auto audioSetup = host->loadSettings(*settings);
            if (const auto error = host->openAudioDevice(audioSetup.get()); error.isNotEmpty())
                juce::Logger::writeToLog("NoWave: " + error); // the window offers Audio Settings
        }

        if (juce::Desktop::getInstance().getDisplays().displays.isEmpty())
        {
            // No display, no window: nothing to show the user.
            report("no display");
            setApplicationReturnValue(1);
            quit();
            return;
        }

        window = std::make_unique<StandaloneWindow>(*host, settings.get());
        window->setVisible(true);

        if (smoke)
            juce::Timer::callAfterDelay(kSmokeMilliseconds, [this] { finishSmoke(); });
    }

    void shutdown() override
    {
        window = nullptr; // the editor goes before the processor
        if (settings != nullptr && host != nullptr)
        {
            host->saveSettings(*settings);
            settings->saveIfNeeded();
        }
        host = nullptr;
        settings = nullptr;
        juce::LookAndFeel::setDefaultLookAndFeel(nullptr); // before the look and feel goes
        lookAndFeel.reset();
    }

    void systemRequestedQuit() override
    {
        if (juce::ModalComponentManager::getInstance()->cancelAllModalComponents())
        {
            juce::Timer::callAfterDelay(100, [] {
                if (auto* app = juce::JUCEApplicationBase::getInstance())
                    app->systemRequestedQuit();
            });
        }
        else
        {
            quit();
        }
    }

private:
    static void report(const juce::String& text)
    {
        std::fprintf(stdout, "NoWave --smoke: %s\n", text.toRawUTF8());
        std::fflush(stdout);
    }

    void finishSmoke()
    {
        const bool hasWindow = window != nullptr && window->isVisible();
        const bool hasEditor = window != nullptr && window->editor() != nullptr;
        const bool noDevice = host != nullptr && host->deviceManager().getCurrentAudioDevice() == nullptr;
        const bool ok = hasWindow && hasEditor && noDevice;
        report(juce::String("window ") + (hasWindow ? "yes" : "no") + ", editor " + (hasEditor ? "yes" : "no")
               + ", audio device " + (noDevice ? "none" : "OPEN") + " -> " + (ok ? "ok" : "failed"));
        setApplicationReturnValue(ok ? 0 : 1);
        quit();
    }

    bool smoke = false;
    // Held first: it outlives the window and every dialog (members go in reverse order, shutdown() resets it last).
    std::optional<juce::SharedResourcePointer<StandaloneLookAndFeel>> lookAndFeel;
    std::unique_ptr<juce::PropertiesFile> settings;
    std::unique_ptr<StandaloneHost> host;
    std::unique_ptr<StandaloneWindow> window;
};
} // namespace nowave::standalone

// Defines juce_CreateApplication() (JucePlugin_Build_Standalone with the custom-app flag); JUCE's
// standalone wrapper provides main()/WinMain.
START_JUCE_APPLICATION(nowave::standalone::StandaloneApp)

#endif
