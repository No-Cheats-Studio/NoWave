// NoWave's own standalone application (JUCE_USE_CUSTOM_PLUGIN_STANDALONE_APP=1, set in
// cmake/NoWavePlugin.cmake). JUCE's standalone wrapper then calls juce_CreateApplication() from
// here instead of creating its StandaloneFilterApp.
//
// Scaffold (P3-01): functionally a copy of juce::StandaloneFilterApp from JUCE 8.0.6
// (modules/juce_audio_plugin_client/juce_audio_plugin_client_Standalone.cpp, used under the AGPLv3
// like the rest of JUCE in NoWave), so the standalone behaves exactly as before: same window, same
// audio settings dialog, same settings file (<user app data>/NoWave.settings). The iOS parts are
// left out. P3-13 replaces the holder and window with StandaloneHost, RoutingMatrix, LevelMeter and
// StandaloneWindow (phase-3 plan 3.1, P3-Q6).

#include <juce_audio_plugin_client/juce_audio_plugin_client.h>
#include <juce_audio_utils/juce_audio_utils.h>
#include <juce_gui_extra/juce_gui_extra.h>

#if JucePlugin_Build_Standalone && JUCE_USE_CUSTOM_PLUGIN_STANDALONE_APP

 #include <juce_audio_plugin_client/Standalone/juce_StandaloneFilterWindow.h>

namespace nowave::standalone
{
class StandaloneApp final : public juce::JUCEApplication
{
public:
    StandaloneApp()
    {
        juce::PropertiesFile::Options options;

        options.applicationName = juce::CharPointer_UTF8(JucePlugin_Name);
        options.filenameSuffix = ".settings";
        options.osxLibrarySubFolder = "Application Support";
       #if JUCE_LINUX || JUCE_BSD
        options.folderName = "~/.config";
       #else
        options.folderName = "";
       #endif

        appProperties.setStorageParameters(options);
    }

    const juce::String getApplicationName() override
    {
        return juce::CharPointer_UTF8(JucePlugin_Name);
    }

    const juce::String getApplicationVersion() override { return JucePlugin_VersionString; }
    bool moreThanOneInstanceAllowed() override { return true; }
    void anotherInstanceStarted(const juce::String&) override {}

    juce::StandaloneFilterWindow* createWindow()
    {
        if (juce::Desktop::getInstance().getDisplays().displays.isEmpty())
        {
            // No displays are available, so no window will be created!
            jassertfalse;
            return nullptr;
        }

        const auto background = juce::LookAndFeel::getDefaultLookAndFeel().findColour(
            juce::ResizableWindow::backgroundColourId);
        return new juce::StandaloneFilterWindow(getApplicationName(), background,
                                                createPluginHolder());
    }

    std::unique_ptr<juce::StandalonePluginHolder> createPluginHolder()
    {
        constexpr auto autoOpenMidiDevices = false;  // JUCE opens them automatically only on mobile

       #ifdef JucePlugin_PreferredChannelConfigurations
        using InOuts = juce::StandalonePluginHolder::PluginInOuts;
        constexpr InOuts channels[] { JucePlugin_PreferredChannelConfigurations };
        const juce::Array<InOuts> channelConfig(channels, juce::numElementsInArray(channels));
       #else
        const juce::Array<juce::StandalonePluginHolder::PluginInOuts> channelConfig;
       #endif

        return std::make_unique<juce::StandalonePluginHolder>(appProperties.getUserSettings(),
                                                              false,
                                                              juce::String {},
                                                              nullptr,
                                                              channelConfig,
                                                              autoOpenMidiDevices);
    }

    void initialise(const juce::String&) override
    {
        mainWindow = juce::rawToUniquePtr(createWindow());

        if (mainWindow != nullptr)
        {
           #if JUCE_STANDALONE_FILTER_WINDOW_USE_KIOSK_MODE
            juce::Desktop::getInstance().setKioskModeComponent(mainWindow.get(), false);
           #endif

            mainWindow->setVisible(true);
        }
        else
        {
            pluginHolder = createPluginHolder();
        }
    }

    void shutdown() override
    {
        pluginHolder = nullptr;
        mainWindow = nullptr;
        appProperties.saveIfNeeded();
    }

    void systemRequestedQuit() override
    {
        if (pluginHolder != nullptr)
            pluginHolder->savePluginState();

        if (mainWindow != nullptr)
            mainWindow->pluginHolder->savePluginState();

        if (juce::ModalComponentManager::getInstance()->cancelAllModalComponents())
        {
            juce::Timer::callAfterDelay(100, []()
            {
                if (auto app = juce::JUCEApplicationBase::getInstance())
                    app->systemRequestedQuit();
            });
        }
        else
        {
            quit();
        }
    }

private:
    juce::ApplicationProperties appProperties;
    std::unique_ptr<juce::StandaloneFilterWindow> mainWindow;
    std::unique_ptr<juce::StandalonePluginHolder> pluginHolder;
};
}  // namespace nowave::standalone

// Defines juce_CreateApplication() (JucePlugin_Build_Standalone with the custom-app flag); JUCE's
// standalone wrapper provides main()/WinMain.
START_JUCE_APPLICATION(nowave::standalone::StandaloneApp)

#endif
