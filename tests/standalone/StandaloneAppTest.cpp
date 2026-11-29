// The standalone runs NoWave's own application class (JUCE_USE_CUSTOM_PLUGIN_STANDALONE_APP,
// src/standalone/StandaloneApp.cpp; scaffold P3-01). The app is created as JUCE's standalone
// wrapper does it, through juce_CreateApplication(), without initialising it (no window, no
// device).

#include <juce_gui_basics/juce_gui_basics.h>

#include <catch2/catch_test_macros.hpp>

#include <nowave/version.h>

#include <memory>

juce::JUCEApplicationBase* juce_CreateApplication();  // defined by START_JUCE_APPLICATION

TEST_CASE("The standalone app is NoWave's own and reports the plugin name and version",
          "[standalone]")
{
    // JUCE's main() sets createInstance first; JUCEApplicationBase asserts on it.
    juce::JUCEApplicationBase::createInstance = &juce_CreateApplication;
    {
        using App = juce::JUCEApplicationBase;
        const std::unique_ptr<App> app(juce_CreateApplication());
        REQUIRE(app != nullptr);
        CHECK(App::getInstance() == app.get());
        CHECK(app->getApplicationName() == "NoWave");
        CHECK(app->getApplicationVersion() == juce::String(NOWAVE_VERSION_STRING));
        CHECK(app->moreThanOneInstanceAllowed());
    }
    juce::JUCEApplicationBase::createInstance = nullptr;
    CHECK(juce::JUCEApplicationBase::getInstance() == nullptr);
}
