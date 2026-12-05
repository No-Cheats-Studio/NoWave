#include "PluginEditor.h"
#include "ui/Palette.h"

#include <nowave/generator/GeneratorLimits.h>
#include <nowave/generator/SceneJson.h>
#include <nowave/juce/DeviceMenu.h>
#include <nowave/scene/RoomPresets.h>
#include <nowave/scene/SceneFileLoader.h>

#include <filesystem>

namespace
{
constexpr int kToolbarHeight = 32;
constexpr int kHintLineHeight = 22;
constexpr int kMaxHintCharacters = 300; // longer hints are cut here; the tooltip has them whole

/** First error of a diagnostics list, English, without file system paths. */
juce::String firstSceneError(const std::vector<nowave::Diagnostic>& diagnostics)
{
    for (const auto& diagnostic : diagnostics)
        if (diagnostic.severity == nowave::Diagnostic::Severity::Error)
            return juce::String::fromUTF8(diagnostic.message.c_str())
                   + (diagnostic.path.empty() ? juce::String() : " (" + juce::String::fromUTF8(diagnostic.path.c_str()) + ")");
    return "unknown error";
}
} // namespace

NoWaveAudioProcessorEditor::NoWaveAudioProcessorEditor(NoWaveAudioProcessor& processor)
    : AudioProcessorEditor(&processor),
      audioProcessor(processor),
      startScreen(
          [this](const juce::File& file) { loadRoomFromFile(file); },
          [this](nowave::RoomPresetId presetId) { loadRoomPreset(presetId); }),
      viewport3D(
          processor.getParameterPointers(),
          [this]() { return audioProcessor.getRayPathsSnapshot(); },
          [this]() { return audioProcessor.getRoomView(); },
          [this]()
          {
              // The setup the engine gets (P4-07): main input, receiver and the enabled sidechains.
              const auto setup = audioProcessor.currentSetup();
              nowave::MultiSourceSetup sources;
              sources.groups = setup.groups;
              sources.receiverAndMain = setup.main;
              return sources;
          },
          [this]() { showStartScreen(); }),
      bottomControlBar(processor.getAPVTS(), [this] { resized(); },
                       nowave::juce_adapter::makeDeviceMenu(nowave::Engine::listDevices()),
                       processor.getDevice(),
                       [this](const nowave::DeviceId& device) { audioProcessor.setDevice(device); },
                       [this] { return audioProcessor.getEngineStatus(); }),
      sourcesPanel(processor.getAPVTS(),
                   [this](int sidechain)
                   {
                       return audioProcessor.getBusCount(true) > sidechain
                                  ? audioProcessor.getChannelCountOfBus(true, sidechain)
                                  : 0;
                   })
{
    addAndMakeVisible(startScreen);
    addChildComponent(viewport3D);
    addChildComponent(bottomControlBar);
    addChildComponent(sourcesPanel);

    openSceneButton.setColour(juce::TextButton::buttonColourId, nowave::palette::viewportButton);
    openSceneButton.setColour(juce::TextButton::textColourOffId, nowave::palette::text);
    openSceneButton.setTooltip("Open a room scene (.json) and use it as the room.");
    openSceneButton.onClick = [this] { chooseSceneFile(); };
    addAndMakeVisible(openSceneButton);
    sceneStatusLabel.setFont(juce::FontOptions(12.5f));
    sceneStatusLabel.setMinimumHorizontalScale(1.0f);
    addAndMakeVisible(sceneStatusLabel);
    roomHintLabel.setFont(juce::FontOptions(12.0f));
    roomHintLabel.setMinimumHorizontalScale(1.0f); // too long: ellipsis, not squeezed
    roomHintLabel.setColour(juce::Label::textColourId, nowave::palette::warning);
    roomHintLabel.setColour(juce::Label::backgroundColourId, nowave::palette::panel);
    addChildComponent(roomHintLabel);

    viewport3D.onRoomEdit = [this](const nowave::RoomEdit& edit) { return applyRoomEdit(edit); };
    viewport3D.onRoomViewChanged = [this](const nowave::RoomView& view) { roomViewChanged(view); };

    setResizable(true, true);
    setResizeLimits(880, 560, 1920, 1200);
    setSize(1080, 680);

    // The room the processor already has (also one restored from a state) shows at once.
    viewport3D.refresh();
}

void NoWaveAudioProcessorEditor::paint(juce::Graphics& g)
{
    g.fillAll(nowave::palette::background);
}

void NoWaveAudioProcessorEditor::resized()
{
    auto area = getLocalBounds();
    auto toolbar = area.removeFromTop(kToolbarHeight).reduced(6, 3);
    openSceneButton.setBounds(toolbar.removeFromLeft(130));
    sceneStatusLabel.setBounds(toolbar.reduced(8, 0));
    startScreen.setBounds(area);
    if (roomHintLabel.isVisible())
        roomHintLabel.setBounds(area.removeFromTop(kHintLineHeight).reduced(6, 0));

    const int bottomBarHeight = bottomControlBar.getPreferredHeight();
    bottomControlBar.setBounds(area.removeFromBottom(bottomBarHeight));
    sourcesPanel.setBounds(area.removeFromRight(nowave::SourcesPanel::getPreferredWidth()));
    viewport3D.setBounds(area);
}

juce::Result NoWaveAudioProcessorEditor::loadSceneFile(NoWaveAudioProcessor& processor, const juce::File& file)
{
    juce::MemoryBlock json;
    if (!file.existsAsFile() || file.getSize() > static_cast<juce::int64>(nowave::kSceneJsonMaxBytes)
        || !file.loadFileAsData(json))
        return juce::Result::fail("The scene file cannot be read (missing or larger than 4 MiB): " + file.getFileName());

    auto parsed = nowave::parseSceneJson(std::string_view(static_cast<const char*>(json.getData()), json.getSize()));
    if (!parsed.ok())
        return juce::Result::fail("Not a valid scene: " + firstSceneError(parsed.diagnostics));
    return processor.setRoomScene(*parsed.value);
}

void NoWaveAudioProcessorEditor::openSceneFile(const juce::File& file)
{
    const auto result = loadSceneFile(audioProcessor, file);
    if (result.failed())
    {
        setSceneStatus(result.getErrorMessage(), true);
        return;
    }
    setSceneStatus("Scene loaded: " + file.getFileName(), false);
    viewport3D.refresh();
    showRoomView();
}

void NoWaveAudioProcessorEditor::chooseSceneFile()
{
    sceneChooser = std::make_unique<juce::FileChooser>(
        "Open a scene (.json)", juce::File::getSpecialLocation(juce::File::userDocumentsDirectory), "*.json");
    constexpr int chooserFlags = juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles;
    sceneChooser->launchAsync(chooserFlags, [this](const juce::FileChooser& chooser)
    {
        if (const auto file = chooser.getResult(); file != juce::File())
            openSceneFile(file);
    });
}

void NoWaveAudioProcessorEditor::setSceneStatus(const juce::String& message, bool isError)
{
    sceneStatusLabel.setColour(juce::Label::textColourId, isError ? nowave::palette::error : nowave::palette::textSubtle);
    sceneStatusLabel.setText(message, juce::dontSendNotification);
    startScreen.setStatusMessage(message, isError);
}

nowave::SceneLoadResult NoWaveAudioProcessorEditor::loadRoomFile(const juce::File& file)
{
    // UTF-16 path (F11c): toStdString() would hand UTF-8 bytes to a path that reads them as ANSI,
    // so a folder with an umlaut would not be found on Windows.
    return nowave::SceneFileLoader::loadFromFile(std::filesystem::path(file.getFullPathName().toWideCharPointer()));
}

void NoWaveAudioProcessorEditor::loadRoomFromFile(const juce::File& file)
{
    const auto result = loadRoomFile(file);
    if (!result.success || result.mesh == nullptr)
    {
        startScreen.setStatusMessage(
            "Failed to load room: " + juce::String(result.errorMessage), true);
        return;
    }

    audioProcessor.setRoomMesh(result.mesh, "file", file.getFullPathName(), result.warnings);
    startScreen.setStatusMessage("", false);
    viewport3D.refresh();
    showRoomView();
}

void NoWaveAudioProcessorEditor::loadRoomPreset(nowave::RoomPresetId presetId)
{
    // The processor builds the preset's scene, so its furniture can be edited (P4-05b).
    if (const auto loaded = audioProcessor.loadRoomPreset(presetId); loaded.failed())
    {
        startScreen.setStatusMessage(loaded.getErrorMessage(), true);
        return;
    }
    startScreen.setStatusMessage("", false);
    viewport3D.refresh();
    showRoomView();
}

void NoWaveAudioProcessorEditor::showRoomView()
{
    isRoomLoaded = true;
    startScreen.setVisible(false);
    viewport3D.setVisible(true);
    bottomControlBar.setVisible(true);
    sourcesPanel.setVisible(true);
    showRoomHints(audioProcessor.getRoomView().hints);
}

void NoWaveAudioProcessorEditor::roomViewChanged(const nowave::RoomView& view)
{
    // A room the processor got without the editor (a state of the host, plan 2.2) replaces the
    // start screen; "Change Room" alone keeps the start screen (the generation stays).
    if (view.mesh != nullptr && !isRoomLoaded)
    {
        showRoomView();
        return;
    }
    showRoomHints(view.hints);
}

void NoWaveAudioProcessorEditor::showRoomHints(const std::vector<juce::String>& hints)
{
    juce::String text;
    juce::StringArray all;
    for (const auto& hint : hints)
        if (hint.isNotEmpty())
            all.add(hint);
    if (!all.isEmpty())
    {
        text = all[0].length() > kMaxHintCharacters ? all[0].substring(0, kMaxHintCharacters - 3) + "..." : all[0];
        if (all.size() > 1)
            text << "  (+" << (all.size() - 1) << " more)";
    }
    roomHintLabel.setText(text, juce::dontSendNotification);
    roomHintLabel.setTooltip(all.joinIntoString("\n"));
    roomHintLabel.setVisible(isRoomLoaded && text.isNotEmpty());
    resized();
}

juce::Result NoWaveAudioProcessorEditor::applyRoomEdit(const nowave::RoomEdit& edit)
{
    const juce::Result result = audioProcessor.editRoom(edit);
    if (result.failed())
        setSceneStatus(result.getErrorMessage(), true);
    return result;
}

void NoWaveAudioProcessorEditor::showStartScreen()
{
    isRoomLoaded = false;
    viewport3D.setVisible(false);
    bottomControlBar.setVisible(false);
    sourcesPanel.setVisible(false);
    roomHintLabel.setVisible(false);
    startScreen.setVisible(true);
    resized();
}
