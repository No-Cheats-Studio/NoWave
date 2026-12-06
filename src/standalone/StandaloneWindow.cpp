#include "standalone/StandaloneWindow.h"

#include "PluginEditor.h"
#include "standalone/InputMutedBanner.h"
#include "standalone/RoutingPanel.h"
#include "standalone/StandaloneHost.h"
#include "ui/EditorLayout.h"
#include "ui/Palette.h"
#include "ui/Typography.h"

#include <juce_audio_utils/juce_audio_utils.h>

#include <algorithm>
#include <array>
#include <functional>
#include <optional>

namespace nowave::standalone
{
void StandaloneLookAndFeel::drawMenuBarBackground(juce::Graphics& g, int width, int height, bool, juce::MenuBarComponent&)
{
    g.fillAll(juce::Colour(nowave::token::panelDeep));
    g.setColour(juce::Colour(nowave::token::borderSoft));
    g.fillRect(0, height - 1, width, 1);
}

void StandaloneLookAndFeel::drawMenuBarItem(juce::Graphics& g, int width, int height, int itemIndex,
                                            const juce::String& itemText, bool isMouseOverItem, bool isMenuOpen, bool,
                                            juce::MenuBarComponent& menuBar)
{
    namespace token = nowave::token;
    if (isMenuOpen || isMouseOverItem)
        g.fillAll(juce::Colour(token::surface3));
    g.setColour(juce::Colour(token::textPrimary).withMultipliedAlpha(menuBar.isEnabled() ? 1.0f : 0.45f));
    g.setFont(getMenuBarFont(menuBar, itemIndex, itemText));
    g.drawFittedText(itemText, 0, 0, width, height, juce::Justification::centred, 1);
}

juce::Font StandaloneLookAndFeel::getMenuBarFont(juce::MenuBarComponent&, int, const juce::String&)
{
    return nowave::typography::text(nowave::token::sizeBody);
}

namespace
{
constexpr const char* kAudioPatterns = "*.wav;*.aif;*.aiff";

/** A window beside the main window for one tool; closing only hides it. */
class ToolWindow final : public juce::DocumentWindow
{
public:
    ToolWindow(const juce::String& title, juce::Component* content)
        : juce::DocumentWindow(title,
                               juce::LookAndFeel::getDefaultLookAndFeel().findColour(juce::ResizableWindow::backgroundColourId),
                               juce::DocumentWindow::closeButton)
    {
        setUsingNativeTitleBar(true);
        setContentOwned(content, true);
        setResizable(true, false);
    }

    void closeButtonPressed() override { setVisible(false); }
};

// --- Render and batch ------------------------------------------------------------------------

/** One file render (main input, 3 optional sidechains) or a batch, through a RenderRunner. */
class RenderComponent final : public juce::Component, private juce::Timer
{
public:
    RenderComponent(StandaloneHost& owner, bool batchMode) : host(owner), batch(batchMode)
    {
        if (batch)
        {
            addRow(inputsRow, "Input files", false, [this] { chooseInputs(); });
            addRow(folderRow, "Output folder", false, [this] { chooseFolder(); });
            overwrite.setButtonText("Overwrite existing files");
            addAndMakeVisible(overwrite);
        }
        else
        {
            addRow(mainRow, "Main input", false, [this] { chooseInput(mainRow); });
            for (std::size_t i = 0; i < sidechainRows.size(); ++i)
                addRow(sidechainRows[i], "Sidechain " + juce::String(static_cast<int>(i) + 1), true,
                       [this, i] { chooseInput(sidechainRows[i]); });
            addRow(outputRow, "Output file", false, [this] { chooseOutput(); });
        }

        formatLabel.setText("Format", juce::dontSendNotification);
        format.addItem("WAV 24 bit", 1);
        format.addItem("WAV 32 bit float", 2);
        format.addItem("AIFF 24 bit", 3);
        format.setSelectedId(1, juce::dontSendNotification);
        tailLabel.setText("Tail (s or auto)", juce::dontSendNotification);
        tail.applyFontToAllText(nowave::typography::text(nowave::token::sizeCallout)); // the look does not set a field's font
        tail.setText("auto", false);
        for (auto* component : std::initializer_list<juce::Component*> { &formatLabel, &format, &tailLabel, &tail,
                                                                         &renderButton, &cancelButton, &progressBar,
                                                                         &status })
            addAndMakeVisible(component);

        renderButton.setButtonText(batch ? "Render All" : "Render");
        renderButton.onClick = [this] { start(); };
        cancelButton.setButtonText("Cancel");
        cancelButton.setEnabled(false);
        cancelButton.onClick = [this] { runner.cancel(); };
        status.setJustificationType(juce::Justification::topLeft);
        setSize(620, batch ? 300 : 380);
    }

    ~RenderComponent() override { stopTimer(); }

    void resized() override
    {
        auto area = getLocalBounds().reduced(10);
        const auto row = [&area] { auto r = area.removeFromTop(26); area.removeFromTop(4); return r; };
        const auto layoutRow = [&](FileRow& fileRow) {
            auto r = row();
            fileRow.caption.setBounds(r.removeFromLeft(110));
            if (fileRow.hasClear)
                fileRow.clear.setBounds(r.removeFromRight(60));
            fileRow.choose.setBounds(r.removeFromRight(90));
            fileRow.path.setBounds(r);
        };
        if (batch)
        {
            layoutRow(inputsRow);
            layoutRow(folderRow);
            overwrite.setBounds(row().withTrimmedLeft(110));
        }
        else
        {
            layoutRow(mainRow);
            for (auto& sidechain : sidechainRows)
                layoutRow(sidechain);
            layoutRow(outputRow);
        }
        auto r = row();
        formatLabel.setBounds(r.removeFromLeft(110));
        format.setBounds(r.removeFromLeft(180));
        r.removeFromLeft(20);
        tailLabel.setBounds(r.removeFromLeft(120));
        tail.setBounds(r.removeFromLeft(80));
        r = row();
        renderButton.setBounds(r.removeFromLeft(120));
        r.removeFromLeft(10);
        cancelButton.setBounds(r.removeFromLeft(100));
        progressBar.setBounds(row());
        status.setBounds(area);
    }

private:
    struct FileRow
    {
        juce::Label caption, path;
        juce::TextButton choose { "Choose..." }, clear { "Clear" };
        bool hasClear = false;
        juce::File file;
        juce::Array<juce::File> files;
    };

    void addRow(FileRow& fileRow, const juce::String& caption, bool withClear, std::function<void()> choose)
    {
        fileRow.caption.setText(caption, juce::dontSendNotification);
        fileRow.path.setText("-", juce::dontSendNotification);
        fileRow.choose.onClick = std::move(choose);
        fileRow.hasClear = withClear;
        fileRow.clear.onClick = [&fileRow] {
            fileRow.file = juce::File();
            fileRow.path.setText("-", juce::dontSendNotification);
        };
        addAndMakeVisible(fileRow.caption);
        addAndMakeVisible(fileRow.path);
        addAndMakeVisible(fileRow.choose);
        if (withClear)
            addAndMakeVisible(fileRow.clear);
    }

    void launch(const juce::String& title, const juce::String& patterns, int chooserFlags,
                std::function<void(const juce::FileChooser&)> done)
    {
        chooser = std::make_unique<juce::FileChooser>(title, juce::File(), patterns);
        chooser->launchAsync(chooserFlags, [done = std::move(done)](const juce::FileChooser& fc) { done(fc); });
    }

    void chooseInput(FileRow& fileRow)
    {
        launch("Choose an audio file", kAudioPatterns, juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles,
               [&fileRow](const juce::FileChooser& fc) {
                   if (fc.getResult() == juce::File())
                       return;
                   fileRow.file = fc.getResult();
                   fileRow.path.setText(fileRow.file.getFullPathName(), juce::dontSendNotification);
               });
    }

    void chooseOutput()
    {
        launch("Render to", kAudioPatterns,
               juce::FileBrowserComponent::saveMode | juce::FileBrowserComponent::canSelectFiles
                   | juce::FileBrowserComponent::warnAboutOverwriting,
               [this](const juce::FileChooser& fc) {
                   auto file = fc.getResult();
                   if (file == juce::File())
                       return;
                   if (!file.hasFileExtension("wav;aif;aiff"))
                       file = file.withFileExtension(format.getSelectedId() == 3 ? ".aiff" : ".wav");
                   outputRow.file = file;
                   outputRow.path.setText(file.getFullPathName(), juce::dontSendNotification);
               });
    }

    void chooseInputs()
    {
        launch("Choose the audio files", kAudioPatterns,
               juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles
                   | juce::FileBrowserComponent::canSelectMultipleItems,
               [this](const juce::FileChooser& fc) {
                   if (fc.getResults().isEmpty())
                       return;
                   inputsRow.files = fc.getResults();
                   inputsRow.path.setText(juce::String(inputsRow.files.size()) + " files", juce::dontSendNotification);
               });
    }

    void chooseFolder()
    {
        launch("Output folder", {}, juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectDirectories,
               [this](const juce::FileChooser& fc) {
                   if (fc.getResult() == juce::File())
                       return;
                   folderRow.file = fc.getResult();
                   folderRow.path.setText(folderRow.file.getFullPathName(), juce::dontSendNotification);
               });
    }

    offline::OutputFormat selectedFormat() const
    {
        switch (format.getSelectedId())
        {
            case 2: return offline::OutputFormat::Wav32f;
            case 3: return offline::OutputFormat::Aiff24;
            default: return offline::OutputFormat::Wav24;
        }
    }

    /** "auto" (or empty) = nothing; otherwise seconds; false if the text is no number. */
    bool parseTail(std::optional<double>& seconds) const
    {
        const auto text = tail.getText().trim();
        if (text.isEmpty() || text.equalsIgnoreCase("auto"))
        {
            seconds.reset();
            return true;
        }
        if (!text.containsOnly("0123456789.") || text.indexOfChar('.') != text.lastIndexOfChar('.'))
            return false;
        seconds = text.getDoubleValue();
        return true;
    }

    void setStatus(const juce::String& text) { status.setText(text, juce::dontSendNotification); }

    void start()
    {
        if (runner.isRunning())
            return;
        if (const auto blocker = host.renderBlocker(); blocker.isNotEmpty())
            return setStatus(blocker);
        std::optional<double> tailSeconds;
        if (!parseTail(tailSeconds))
            return setStatus("The tail must be \"auto\" or a number of seconds.");

        bool started = false;
        if (batch)
        {
            auto plan = makeBatchJobs(inputsRow.files, folderRow.file, selectedFormat(), tailSeconds,
                                      overwrite.getToggleState());
            if (plan.error.isNotEmpty())
                return setStatus(plan.error);
            started = runner.start(std::move(plan.jobs), host.getState(), {}, true);
        }
        else
        {
            if (mainRow.file == juce::File())
                return setStatus("Choose a main input file.");
            if (outputRow.file == juce::File())
                return setStatus("Choose an output file.");
            offline::OfflineJob job;
            job.mainInput = mainRow.file;
            std::array<bool, 3> sidechainsOn {};
            for (std::size_t i = 0; i < sidechainRows.size(); ++i)
            {
                job.sidechains[i] = sidechainRows[i].file;
                sidechainsOn[i] = sidechainRows[i].file != juce::File();
            }
            job.output = outputRow.file;
            job.format = selectedFormat();
            job.tailSeconds = tailSeconds;
            job.overwrite = true; // the save dialog asked before overwriting
            started = runner.start({ job }, host.getState(), sidechainsOn, false);
        }
        if (!started)
            return setStatus("The render could not be started.");
        progress = 0.0;
        renderButton.setEnabled(false);
        cancelButton.setEnabled(true);
        setStatus("Rendering...");
        startTimerHz(10);
    }

    void timerCallback() override
    {
        progress = runner.progress();
        if (!runner.isFinished() || runner.isRunning())
            return;
        stopTimer();
        renderButton.setEnabled(true);
        cancelButton.setEnabled(false);

        const auto& results = runner.results();
        const auto& jobs = runner.jobs();
        int ok = 0;
        juce::String firstError;
        for (std::size_t i = 0; i < results.size(); ++i)
        {
            if (results[i].ok)
                ++ok;
            else if (firstError.isEmpty())
                firstError = (batch ? jobs[i].mainInput.getFileName() + ": " : juce::String()) + results[i].error;
        }
        if (batch)
            setStatus("Rendered " + juce::String(ok) + " of " + juce::String(static_cast<int>(results.size())) + " files."
                      + (firstError.isEmpty() ? juce::String() : "\nFirst problem: " + firstError));
        else if (ok == 1)
            setStatus("Rendered " + jobs.front().output.getFileName() + " (tail "
                      + juce::String(results.front().tailUsed, 2) + " s).");
        else
            setStatus(firstError);
        progress = ok == static_cast<int>(results.size()) ? 1.0 : progress;
    }

    StandaloneHost& host;
    const bool batch;
    FileRow mainRow, outputRow, inputsRow, folderRow;
    std::array<FileRow, 3> sidechainRows;
    juce::ToggleButton overwrite;
    juce::Label formatLabel, tailLabel, status;
    juce::ComboBox format;
    juce::TextEditor tail;
    juce::TextButton renderButton, cancelButton;
    double progress = 0.0;
    juce::ProgressBar progressBar { progress };
    std::unique_ptr<juce::FileChooser> chooser;
    RenderRunner runner; // last: destroyed first (cancels and waits)
};
} // namespace

// --- Window content --------------------------------------------------------------------------

/** What the window shows: the "input muted" banner above the plugin editor. */
class WindowContent final : public juce::Component, private juce::ComponentListener
{
public:
    WindowContent(StandaloneHost& host, juce::AudioProcessorEditor& editorToHold) : editor(editorToHold), banner(host)
    {
        addChildComponent(banner); // its own visibility follows the host
        addAndMakeVisible(editor); // not owned: the window owns the editor
        editor.addComponentListener(this);
        banner.onVisibilityChanged = [this] { bannerChanged(); };
        setSize(editor.getWidth(), editor.getHeight() + bannerHeight());
    }

    ~WindowContent() override { editor.removeComponentListener(this); }

    InputMutedBanner& getBanner() noexcept { return banner; }
    int bannerHeight() const noexcept { return banner.isVisible() ? InputMutedBanner::kHeight : 0; }

    /** After the banner appeared or went away (the window adapts its limits). */
    std::function<void()> onBannerChanged;

    void resized() override
    {
        banner.setBounds(0, 0, getWidth(), InputMutedBanner::kHeight);
        editor.setBounds(0, bannerHeight(), getWidth(), std::max(0, getHeight() - bannerHeight()));
    }

private:
    void componentMovedOrResized(juce::Component&, bool, bool wasResized) override
    {
        // The editor changed its own size: the window follows (ResizableWindow resizes to its content).
        if (wasResized && (editor.getWidth() != getWidth() || editor.getHeight() + bannerHeight() != getHeight()))
            setSize(editor.getWidth(), editor.getHeight() + bannerHeight());
    }

    void bannerChanged()
    {
        // The editor keeps its size (it is part of the state); the window grows or shrinks by the banner.
        setSize(getWidth(), editor.getHeight() + bannerHeight());
        if (onBannerChanged)
            onBannerChanged();
    }

    juce::AudioProcessorEditor& editor;
    InputMutedBanner banner;
};

namespace
{
/** Native frame around the content that the border of the window does not count (title bar, edges). */
constexpr int kFrameAllowanceX = 16;
constexpr int kFrameAllowanceY = 48;

/**
 * The editor size that fits the main display (its usable area minus the window frame and the banner),
 * kept within the editor limits (880 x 560 to 3840 x 2160). A display smaller than the minimum gives the minimum.
 */
juce::Point<int> fitToDisplay(juce::Point<int> wanted, int extraHeight, const juce::BorderSize<int>& border)
{
    namespace layout = nowave::layout;
    if (const auto* display = juce::Desktop::getInstance().getDisplays().getPrimaryDisplay())
    {
        wanted.x = std::min(wanted.x, display->userArea.getWidth() - border.getLeftAndRight() - kFrameAllowanceX);
        wanted.y = std::min(wanted.y, display->userArea.getHeight() - border.getTopAndBottom() - kFrameAllowanceY - extraHeight);
    }
    return { std::clamp(wanted.x, layout::kMinEditorWidth, layout::kMaxEditorWidth),
             std::clamp(wanted.y, layout::kMinEditorHeight, layout::kMaxEditorHeight) };
}
} // namespace

StandaloneWindow::StandaloneWindow(StandaloneHost& owner, juce::PropertiesFile* settingsFile)
    : juce::DocumentWindow("NoWave",
                           juce::LookAndFeel::getDefaultLookAndFeel().findColour(juce::ResizableWindow::backgroundColourId),
                           juce::DocumentWindow::minimiseButton | juce::DocumentWindow::closeButton),
      host(owner),
      settings(settingsFile)
{
    setUsingNativeTitleBar(true);
    setLookAndFeel(&lookAndFeel.get()); // the menu bar and the banner look like the editor, with or without an app-wide default
    setMenuBar(this);

    pluginEditor.reset(host.processor().createEditorIfNeeded());
    if (pluginEditor != nullptr)
    {
        // The window has the frame: no second resize corner inside the editor.
        pluginEditor->setResizable(true, false);
        if (auto* nowaveEditor = dynamic_cast<NoWaveAudioProcessorEditor*>(pluginEditor.get()))
            nowaveEditor->addExternalPanel(RoutingPanel::kPanelId, RoutingPanel::kPanelTitle, RoutingPanel::icon(),
                                           std::make_unique<RoutingPanel>(
                                               host, [this] { storeSettings(); }, [this] { perform(audioSettings); }));

        const auto fitted = fitToDisplay({ pluginEditor->getWidth(), pluginEditor->getHeight() },
                                         host.isInputMuted() ? InputMutedBanner::kHeight : 0, getContentComponentBorder());
        if (fitted.x != pluginEditor->getWidth() || fitted.y != pluginEditor->getHeight())
            pluginEditor->setSize(fitted.x, fitted.y);

        content = std::make_unique<WindowContent>(host, *pluginEditor);
        content->getBanner().onMuteChanged = [this] {
            storeSettings();
            menuItemsChanged();
        };
        content->onBannerChanged = [this] { updateSizeLimits(); };
        setContentNonOwned(content.get(), true);
        setResizable(true, false);
        updateSizeLimits();
    }
    else
    {
        placeholder = std::make_unique<juce::Label>(juce::String(), "This processor has no editor.");
        placeholder->setSize(400, 200);
        setContentNonOwned(placeholder.get(), true);
    }
    centreWithSize(getWidth(), getHeight());
    host.deviceManager().addChangeListener(this);
}

StandaloneWindow::~StandaloneWindow()
{
    host.deviceManager().removeChangeListener(this);
    tools.clear(); // a running render is cancelled and waited for
    // The content goes first: removing the menu bar resizes the window's content area, and the editor
    // would take the 24 px into its size and so into the state.
    clearContentComponent();
    content.reset();
    setMenuBar(nullptr);
    pluginEditor.reset(); // before the processor goes (the host outlives the window)
    setLookAndFeel(nullptr);
}

void StandaloneWindow::closeButtonPressed()
{
    if (auto* app = juce::JUCEApplicationBase::getInstance())
        app->systemRequestedQuit();
}

InputMutedBanner* StandaloneWindow::banner() const noexcept
{
    return content != nullptr ? &content->getBanner() : nullptr;
}

RoutingPanel* StandaloneWindow::routingPanel() const noexcept
{
    if (auto* nowaveEditor = dynamic_cast<NoWaveAudioProcessorEditor*>(pluginEditor.get()))
        return dynamic_cast<RoutingPanel*>(nowaveEditor->getSidePanels().getPanel(RoutingPanel::kPanelId));
    return nullptr;
}

void StandaloneWindow::updateSizeLimits()
{
    // The editor limits (P5-Q3) plus what the window adds around the editor: menu bar, banner, frame.
    namespace layout = nowave::layout;
    const auto border = getContentComponentBorder();
    const int extra = content != nullptr ? content->bannerHeight() : 0;
    setResizeLimits(layout::kMinEditorWidth + border.getLeftAndRight(),
                    layout::kMinEditorHeight + extra + border.getTopAndBottom(),
                    layout::kMaxEditorWidth + border.getLeftAndRight(),
                    layout::kMaxEditorHeight + extra + border.getTopAndBottom());
}

juce::StringArray StandaloneWindow::getMenuBarNames()
{
    return { "File", "Audio" };
}

juce::PopupMenu StandaloneWindow::getMenuForIndex(int topLevelMenuIndex, const juce::String&)
{
    juce::PopupMenu menu;
    if (topLevelMenuIndex == 0)
    {
        menu.addItem(renderFile, "Render File...");
        menu.addItem(renderBatch, "Batch Render...");
        menu.addSeparator();
        menu.addItem(saveState, "Save State...");
        menu.addItem(loadState, "Load State...");
        menu.addItem(resetState, "Reset to Default State");
    }
    else if (topLevelMenuIndex == 1)
    {
        menu.addItem(audioSettings, "Audio Settings...");
        menu.addItem(muteInput, "Mute Audio Input", true, host.isInputMuted());
        menu.addSeparator();
        menu.addItem(routing, "Routing and Meters");
    }
    return menu;
}

void StandaloneWindow::menuItemSelected(int menuItemID, int)
{
    if (menuItemID >= renderFile && menuItemID <= routing)
        perform(static_cast<MenuItem>(menuItemID));
}

juce::DocumentWindow* StandaloneWindow::tool(MenuItem item)
{
    if (const auto found = tools.find(item); found != tools.end())
        return found->second.get();

    std::unique_ptr<juce::DocumentWindow> window;
    switch (item)
    {
        case audioSettings:
        {
            auto* selector = new juce::AudioDeviceSelectorComponent(host.deviceManager(), 0, kMaxDeviceChannels, 0,
                                                                    kMaxDeviceChannels, false, false, false, false);
            selector->setSize(520, 460);
            window = std::make_unique<ToolWindow>("Audio Settings", selector);
            break;
        }
        case renderFile:
            window = std::make_unique<ToolWindow>("Render File", new RenderComponent(host, false));
            break;
        case renderBatch:
            window = std::make_unique<ToolWindow>("Batch Render", new RenderComponent(host, true));
            break;
        default:
            return nullptr;
    }
    auto* raw = window.get();
    tools[item] = std::move(window);
    return raw;
}

void StandaloneWindow::perform(MenuItem item)
{
    switch (item)
    {
        case saveState: chooseStateFile(true); return;
        case loadState: chooseStateFile(false); return;
        case resetState:
            host.resetState();
            storeSettings();
            return;
        case muteInput:
            host.setInputMuted(!host.isInputMuted());
            if (content != nullptr)
                content->getBanner().refresh(); // the banner follows the menu
            storeSettings();
            menuItemsChanged();
            return;
        case routing:
            // Routing and the meters are a panel of the editor's dock, not a window.
            if (auto* nowaveEditor = dynamic_cast<NoWaveAudioProcessorEditor*>(pluginEditor.get()))
                nowaveEditor->getSidePanels().openPanel(RoutingPanel::kPanelId);
            return;
        default:
            break;
    }
    if (auto* window = tool(item))
    {
        if (!window->isVisible())
            window->centreAroundComponent(this, window->getWidth(), window->getHeight());
        window->setVisible(true);
        window->toFront(true);
    }
}

void StandaloneWindow::changeListenerCallback(juce::ChangeBroadcaster*)
{
    storeSettings(); // the device setup changed
}

void StandaloneWindow::storeSettings()
{
    if (settings != nullptr)
        host.saveSettings(*settings);
}

void StandaloneWindow::chooseStateFile(bool save)
{
    const auto start = lastStateFile != juce::File() ? lastStateFile
                                                     : juce::File::getSpecialLocation(juce::File::userDocumentsDirectory);
    chooser = std::make_unique<juce::FileChooser>(save ? "Save the NoWave state" : "Load a NoWave state", start,
                                                  juce::String("*") + kStateFileExtension + ";*");
    const int chooserFlags = save ? juce::FileBrowserComponent::saveMode | juce::FileBrowserComponent::canSelectFiles
                                 | juce::FileBrowserComponent::warnAboutOverwriting
                           : juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles;
    chooser->launchAsync(chooserFlags, [this, save](const juce::FileChooser& fc) {
        auto file = fc.getResult();
        if (file == juce::File())
            return;
        if (save && !file.hasFileExtension(kStateFileExtension))
            file = file.withFileExtension(kStateFileExtension);
        const auto result = save ? host.saveStateFile(file) : host.loadStateFile(file);
        if (result.failed())
            return showMessage(save ? "Save State" : "Load State", result.getErrorMessage());
        lastStateFile = file;
        if (!save)
            storeSettings();
    });
}

void StandaloneWindow::showMessage(const juce::String& title, const juce::String& message)
{
    juce::AlertWindow::showMessageBoxAsync(juce::MessageBoxIconType::WarningIcon, title, message, "OK", this);
}
} // namespace nowave::standalone
