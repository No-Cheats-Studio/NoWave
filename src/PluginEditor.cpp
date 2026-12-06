#include "PluginEditor.h"
#include "ui/Palette.h"
#include "ui/Typography.h"

#include <nowave/generator/GeneratorLimits.h>
#include <nowave/generator/SceneJson.h>
#include <nowave/juce/DeviceMenu.h>
#include <nowave/scene/RoomPresets.h>
#include <nowave/scene/SceneFileLoader.h>

#include "ui/GeneratorPanel.h"
#include "ui/MaterialEditorPanel.h"

#include <algorithm>
#include <filesystem>

namespace
{
constexpr int kMaxHintCharacters = 300; // longer hints are cut here; the tooltip has them whole
constexpr int kOpenButtonWidth = 88;
constexpr int kBrandWidth = 96;
constexpr int kFirstPresetMenuId = 10;
constexpr int kRoomFileMenuId = 1;
constexpr int kSceneFileMenuId = 2;

juce::Colour colour(uint32_t argb)
{
    return juce::Colour(argb);
}

/**
 * The editor layout with the bottom bar's height at the width the bar will get (P5-08b: the strip of
 * the bar has more rows the narrower it is, and its width only depends on the editor size and the
 * dock, never on its height).
 */
nowave::EditorRects layoutWithBar(juce::Rectangle<int> bounds, const nowave::LayoutState& state,
                                  const nowave::BottomControlBar& bar)
{
    const int provisional = bar.getPreferredHeight(bounds.getWidth());
    auto rects = nowave::computeEditorLayout(bounds, state, provisional);
    if (rects.bottomBar.isEmpty())
        return rects;
    const int height = bar.getPreferredHeight(rects.bottomBar.getWidth());
    return height == provisional ? rects : nowave::computeEditorLayout(bounds, state, height);
}

/** First error of a diagnostics list, English, without file system paths. */
juce::String firstSceneError(const std::vector<nowave::Diagnostic>& diagnostics)
{
    for (const auto& diagnostic : diagnostics)
        if (diagnostic.severity == nowave::Diagnostic::Severity::Error)
            return juce::String::fromUTF8(diagnostic.message.c_str())
                   + (diagnostic.path.empty() ? juce::String() : " (" + juce::String::fromUTF8(diagnostic.path.c_str()) + ")");
    return "unknown error";
}

/** A loader message with the full path of `file` reduced to its name (messages show no paths). */
juce::String withoutPath(const std::string& message, const juce::File& file)
{
    auto text = juce::String::fromUTF8(message.c_str());
    if (file.getFullPathName().isNotEmpty())
        text = text.replace(file.getFullPathName(), file.getFileName());
    return text;
}
} // namespace

NoWaveAudioProcessorEditor::NoWaveAudioProcessorEditor(NoWaveAudioProcessor& processor)
    : AudioProcessorEditor(&processor),
      audioProcessor(processor),
      materialCatalog(nowave::MaterialCatalog::withDefaultUserDirectory()),
      startScreen(
          [this](const juce::File& file) { openFile(file); },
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
    namespace token = nowave::token;

    addAndMakeVisible(startScreen);
    addChildComponent(viewport3D);
    addChildComponent(bottomControlBar);
    addChildComponent(sourcesPanel);
    addAndMakeVisible(sidePanels);

    sidePanels.addPanel("generator", "Generator", nowave::icons::generator(),
                        std::make_unique<nowave::GeneratorPanel>(processor, materialCatalog));
    sidePanels.addPanel("materials", "Materials", nowave::icons::materials(),
                        std::make_unique<nowave::MaterialEditorPanel>(processor, materialCatalog));
    sidePanels.onOpenPanelChanged = [this] { layoutChanged(); };

    brandLine.setText("NoWave", juce::dontSendNotification);
    brandLine.setTextFont(nowave::typography::display(token::sizeTitle3, nowave::typography::Weight::bold));
    brandLine.setColour(juce::Label::textColourId, colour(token::textPrimary));
    brandLine.setInterceptsMouseClicks(false, false);
    addAndMakeVisible(brandLine);

    sceneStatusLabel.setTextFont(nowave::typography::text(token::sizeFootnote));
    sceneStatusLabel.setColour(juce::Label::textColourId, colour(token::textDim));
    sceneStatusLabel.setJustificationType(juce::Justification::centred);
    addAndMakeVisible(sceneStatusLabel);

    roomHintLabel.setTextFont(nowave::typography::text(token::sizeFootnote));
    roomHintLabel.setHorizontalPadding(token::space3);
    roomHintLabel.setColour(juce::Label::textColourId, colour(token::warning));
    roomHintLabel.setColour(juce::Label::backgroundColourId, colour(token::panel));
    addChildComponent(roomHintLabel);

    openButton.setColour(juce::TextButton::buttonColourId, colour(token::fill2));
    openButton.setTooltip("Open a room preset, a room file (.obj, .fbx) or a scene (.json).");
    openButton.onClick = [this] { showOpenMenu(); };
    addAndMakeVisible(openButton);

    sourcesToggle.setClickingTogglesState(true);
    sourcesToggle.onClick = [this] { toggleSources(); };
    addChildComponent(sourcesToggle);

    viewport3D.onRoomEdit = [this](const nowave::RoomEdit& edit) { return applyRoomEdit(edit); };
    viewport3D.onRoomViewChanged = [this](const nowave::RoomView& view) { roomViewChanged(view); };

    namespace layout = nowave::layout;
    setResizable(true, true);
    setResizeLimits(layout::kMinEditorWidth, layout::kMinEditorHeight, layout::kMaxEditorWidth, layout::kMaxEditorHeight);
    const auto stored = processor.getEditorSize();
    setSize(std::clamp(stored ? stored->first : layout::kDefaultEditorWidth, layout::kMinEditorWidth, layout::kMaxEditorWidth),
            std::clamp(stored ? stored->second : layout::kDefaultEditorHeight, layout::kMinEditorHeight, layout::kMaxEditorHeight));

    // The room the processor already has (also one restored from a state) shows at once.
    viewport3D.refresh();

    // After the children exist: a child made earlier would keep the value box of its old look.
    setLookAndFeel(&lookAndFeel.get());
    sizeTracking = true;
    startTimerHz(2);
}

NoWaveAudioProcessorEditor::~NoWaveAudioProcessorEditor()
{
    stopTimer();
    setLookAndFeel(nullptr);
}

bool NoWaveAudioProcessorEditor::addExternalPanel(juce::String id, juce::String title, juce::Path icon,
                                                  std::unique_ptr<juce::Component> content)
{
    if (!sidePanels.addPanel(std::move(id), std::move(title), std::move(icon), std::move(content)))
        return false;
    sidePanels.sendLookAndFeelChange(); // the new panel was built before it saw this editor's look
    layoutChanged();
    return true;
}

void NoWaveAudioProcessorEditor::paint(juce::Graphics& g)
{
    namespace token = nowave::token;
    g.fillAll(colour(token::bg));

    auto topBar = layoutRects.topBar;
    g.setColour(colour(token::panelDeep));
    g.fillRect(topBar);
    g.setColour(colour(token::borderSoft));
    g.fillRect(topBar.removeFromBottom(1));

    if (!layoutRects.sourcesRail.isEmpty())
    {
        auto column = layoutRects.sourcesRail;
        g.setColour(colour(token::panelDeep));
        g.fillRect(column);
        g.setColour(colour(token::borderSoft));
        g.fillRect(column.removeFromLeft(1));
    }
}

void NoWaveAudioProcessorEditor::paintOverChildren(juce::Graphics& g)
{
    if (!isFileDragOver)
        return;
    g.setColour(colour(nowave::token::accent));
    g.drawRect(getLocalBounds(), static_cast<int>(nowave::token::focusRingWidth));
}

void NoWaveAudioProcessorEditor::resized()
{
    namespace token = nowave::token;
    layoutRects = layoutWithBar(getLocalBounds(), currentLayoutState(), bottomControlBar);
    // A request for the sources panel that does not fit (a side panel opened later) is dropped: the
    // panel opened last wins. toggleSources() closes the side panel when the sources are asked for last.
    if (sourcesExpanded && layoutRects.sourcesCollapsed)
        sourcesExpanded = false;

    auto bar = layoutRects.topBar.reduced(token::space3, (layoutRects.topBar.getHeight() - token::controlHeightM) / 2);
    brandLine.setBounds(bar.removeFromLeft(kBrandWidth));
    openButton.setBounds(bar.removeFromRight(kOpenButtonWidth));
    sceneStatusLabel.setBounds(bar.reduced(token::space3, 0));

    sidePanels.setBounds(layoutRects.panel.isEmpty() ? layoutRects.rail : layoutRects.rail.getUnion(layoutRects.panel));
    startScreen.setBounds(layoutRects.content);
    roomHintLabel.setBounds(layoutRects.hint);
    viewport3D.setBounds(layoutRects.viewport);
    sourcesPanel.setBounds(layoutRects.sources.withTrimmedRight(layoutRects.sourcesRail.getWidth()));
    sourcesToggle.setBounds(layoutRects.sourcesRail.isEmpty()
                                ? juce::Rectangle<int>()
                                : juce::Rectangle<int>(token::controlHeightM, token::controlHeightM)
                                      .withCentre({ layoutRects.sourcesRail.getCentreX(),
                                                    layoutRects.sourcesRail.getY() + token::space2 + token::controlHeightM / 2 }));
    bottomControlBar.setBounds(layoutRects.bottomBar);

    sourcesPanel.setVisible(isRoomLoaded && !layoutRects.sourcesCollapsed);
    sourcesToggle.setVisible(isRoomLoaded && !layoutRects.sourcesRail.isEmpty());
    sourcesToggle.setToggleState(!layoutRects.sourcesCollapsed, juce::dontSendNotification);
    const juce::String sourcesText = layoutRects.sourcesCollapsed ? "Show sources" : "Hide sources";
    sourcesToggle.setTooltip(sourcesText);
    sourcesToggle.setTitle(sourcesText);

    repaint();
    if (sizeTracking)
        audioProcessor.setEditorSize(getWidth(), getHeight());
}

nowave::LayoutState NoWaveAudioProcessorEditor::currentLayoutState() const
{
    nowave::LayoutState state;
    state.panelOpen = sidePanels.isPanelOpen();
    for (int i = 0; i < sidePanels.getNumPanels(); ++i)
        if (sidePanels.getPanelId(i) == sidePanels.getOpenPanelId())
            state.panelId = i;
    state.startScreen = !isRoomLoaded;
    state.hintVisible = roomHintLabel.isVisible();
    state.sourcesExpanded = sourcesExpanded;
    return state;
}

void NoWaveAudioProcessorEditor::layoutChanged()
{
    resized();
}

void NoWaveAudioProcessorEditor::toggleSources()
{
    const bool expand = layoutRects.sourcesCollapsed;
    sourcesExpanded = expand;
    if (expand && sidePanels.isPanelOpen())
    {
        // The sources were asked for last: if both do not fit, the side panel makes room.
        const auto fitted = layoutWithBar(getLocalBounds(), currentLayoutState(), bottomControlBar);
        if (fitted.sourcesCollapsed)
            sidePanels.closePanel();
    }
    layoutChanged();
}

bool NoWaveAudioProcessorEditor::readSceneStream(juce::InputStream& stream, std::string& content)
{
    // The stream may deliver more than getSize() said (a file that grows, a device on POSIX): read
    // one byte past the cap and refuse the file if it is there (R6-N3, as the material import).
    content.assign(nowave::kSceneJsonMaxBytes + 1, '\0');
    std::size_t total = 0;
    while (total < content.size())
    {
        const auto want = static_cast<int>(std::min<std::size_t>(content.size() - total, 1u << 20));
        const int count = stream.read(content.data() + total, want);
        if (count < 0)
            return false;
        if (count == 0)
            break;
        total += static_cast<std::size_t>(count);
    }
    if (total > nowave::kSceneJsonMaxBytes)
        return false;
    content.resize(total);
    return true;
}

juce::Result NoWaveAudioProcessorEditor::loadSceneFile(NoWaveAudioProcessor& processor, const juce::File& file)
{
    const auto unreadable = [&] {
        return juce::Result::fail("The scene file cannot be read (missing or larger than 4 MiB): "
                                  + file.getFileName());
    };
    if (!file.existsAsFile() || file.getSize() > static_cast<juce::int64>(nowave::kSceneJsonMaxBytes))
        return unreadable();
    juce::FileInputStream stream(file);
    std::string json;
    if (!stream.openedOk() || !readSceneStream(stream, json))
        return unreadable();

    auto parsed = nowave::parseSceneJson(json);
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

void NoWaveAudioProcessorEditor::openFile(const juce::File& file)
{
    const auto path = file.getFullPathName();
    if (nowave::StartScreenComponent::isSceneFile(path))
        openSceneFile(file);
    else if (nowave::StartScreenComponent::isSupportedFile(path))
        loadRoomFromFile(file);
    else
        setSceneStatus(nowave::StartScreenComponent::unsupportedFileMessage(), true);
}

void NoWaveAudioProcessorEditor::showOpenMenu()
{
    juce::PopupMenu presets;
    const auto& infos = nowave::RoomPresets::getAll();
    for (std::size_t i = 0; i < infos.size(); ++i)
        presets.addItem(kFirstPresetMenuId + static_cast<int>(i), infos[i].displayName);

    juce::PopupMenu menu;
    menu.addSubMenu("Room preset", presets);
    menu.addItem(kRoomFileMenuId, "Room file (.obj, .fbx)...");
    menu.addItem(kSceneFileMenuId, "Scene (.json)...");

    juce::Component::SafePointer<NoWaveAudioProcessorEditor> safe(this);
    menu.showMenuAsync(juce::PopupMenu::Options().withTargetComponent(&openButton).withMinimumWidth(openButton.getWidth()),
                       [safe](int result)
                       {
                           if (safe == nullptr || result == 0)
                               return;
                           if (result == kRoomFileMenuId)
                               safe->chooseRoomFile();
                           else if (result == kSceneFileMenuId)
                               safe->chooseSceneFile();
                           else if (const auto index = static_cast<std::size_t>(result - kFirstPresetMenuId);
                                    index < nowave::RoomPresets::getAll().size())
                               safe->loadRoomPreset(nowave::RoomPresets::getAll()[index].id);
                       });
}

void NoWaveAudioProcessorEditor::chooseRoomFile()
{
    chooseFile("Open a room file (.obj, .fbx)", "*.obj;*.fbx");
}

void NoWaveAudioProcessorEditor::chooseSceneFile()
{
    chooseFile("Open a scene (.json)", "*.json");
}

void NoWaveAudioProcessorEditor::chooseFile(const juce::String& title, const char* filter)
{
    fileChooser = std::make_unique<juce::FileChooser>(
        title, juce::File::getSpecialLocation(juce::File::userDocumentsDirectory), filter);
    constexpr int chooserFlags = juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles;
    fileChooser->launchAsync(chooserFlags, [this](const juce::FileChooser& chooser)
    {
        if (const auto file = chooser.getResult(); file != juce::File())
            openFile(file);
    });
}

void NoWaveAudioProcessorEditor::setSceneStatus(const juce::String& message, bool isError)
{
    sceneStatusLabel.setColour(juce::Label::textColourId,
                               colour(isError ? nowave::token::danger : nowave::token::textDim));
    sceneStatusLabel.setText(message, juce::dontSendNotification);
    sceneStatusLabel.setTooltip(message);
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
        setSceneStatus("Failed to load room: " + withoutPath(result.errorMessage, file), true);
        return;
    }

    audioProcessor.setRoomMesh(result.mesh, "file", file.getFullPathName(), result.warnings);
    setSceneStatus("Room loaded: " + file.getFileName(), false);
    viewport3D.refresh();
    showRoomView();
}

void NoWaveAudioProcessorEditor::loadRoomPreset(nowave::RoomPresetId presetId)
{
    // The processor builds the preset's scene, so its furniture can be edited (P4-05b).
    if (const auto loaded = audioProcessor.loadRoomPreset(presetId); loaded.failed())
    {
        setSceneStatus(loaded.getErrorMessage(), true);
        return;
    }
    setSceneStatus({}, false);
    viewport3D.refresh();
    showRoomView();
}

bool NoWaveAudioProcessorEditor::isInterestedInFileDrag(const juce::StringArray& files)
{
    // Every file: one that is not supported gets its message instead of a silent no-drop.
    return files.size() > 0;
}

void NoWaveAudioProcessorEditor::fileDragEnter(const juce::StringArray& files, int, int)
{
    isFileDragOver = std::any_of(files.begin(), files.end(),
                                 [](const juce::String& path) { return nowave::StartScreenComponent::isSupportedFile(path); });
    repaint();
}

void NoWaveAudioProcessorEditor::fileDragExit(const juce::StringArray&)
{
    isFileDragOver = false;
    repaint();
}

void NoWaveAudioProcessorEditor::filesDropped(const juce::StringArray& files, int, int)
{
    isFileDragOver = false;
    repaint();

    juce::String chosen;
    for (const auto& path : files)
        if (nowave::StartScreenComponent::isSupportedFile(path))
        {
            chosen = path;
            break;
        }
    if (chosen.isEmpty() && files.size() > 0)
        chosen = files[0];
    if (chosen.isNotEmpty())
        openFile(juce::File(chosen));
}

void NoWaveAudioProcessorEditor::showRoomView()
{
    isRoomLoaded = true;
    resized(); // the 3D view gets its bounds before it is shown
    startScreen.setVisible(false);
    viewport3D.setVisible(true);
    bottomControlBar.setVisible(true);
    showRoomHints(audioProcessor.getRoomView().hints);
}

void NoWaveAudioProcessorEditor::roomViewChanged(const nowave::RoomView& view)
{
    materialCatalog.setScene(view.scene);
    // A room the processor got without the editor (a state of the host, plan 2.2) replaces the
    // start screen; "Change Room" alone keeps the start screen (the generation stays).
    if (view.mesh != nullptr && !isRoomLoaded)
    {
        showRoomView();
        return;
    }
    showRoomHints(view.hints);
}

void NoWaveAudioProcessorEditor::refreshRoomHints()
{
    if (!isRoomLoaded)
        return;
    const auto hints = audioProcessor.getRoomView().hints;
    if (hints != shownHints)
        showRoomHints(hints);
}

void NoWaveAudioProcessorEditor::showRoomHints(const std::vector<juce::String>& hints)
{
    shownHints = hints;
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
    roomHintLabel.setVisible(false);
    startScreen.setVisible(true);
    resized();
}
