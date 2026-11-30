#include "standalone/StandaloneWindow.h"

#include "standalone/StandaloneHost.h"

#include <juce_audio_utils/juce_audio_utils.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <functional>
#include <optional>

namespace nowave::standalone
{
namespace
{
constexpr std::array<const char*, kBusChannels> kBusNames { "Main L", "Main R", "SC1 L", "SC1 R",
                                                            "SC2 L",  "SC2 R",  "SC3 L", "SC3 R" };
constexpr std::array<const char*, kOutputChannels> kOutputNames { "Out L", "Out R" };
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

juce::Label& addLabel(juce::OwnedArray<juce::Component>& items, juce::Component& parent, const juce::String& text,
                      juce::Rectangle<int> bounds, juce::Justification justification = juce::Justification::centredLeft)
{
    auto* label = new juce::Label(juce::String(), text);
    items.add(label);
    label->setJustificationType(justification);
    label->setBounds(bounds);
    parent.addAndMakeVisible(label);
    return *label;
}

// --- Routing ---------------------------------------------------------------------------------

/** The cross points: device inputs x 8 bus channels, device outputs x 2 processor outputs. */
class RoutingComponent final : public juce::Component, private juce::ChangeListener
{
public:
    RoutingComponent(StandaloneHost& owner, std::function<void()> onChange)
        : host(owner), changed(std::move(onChange))
    {
        addAndMakeVisible(viewport);
        viewport.setViewedComponent(&grid, false);
        host.deviceManager().addChangeListener(this);
        rebuild();
        setSize(nameWidth + kBusChannels * cellWidth + 40, 420);
    }

    ~RoutingComponent() override { host.deviceManager().removeChangeListener(this); }

    void resized() override { viewport.setBounds(getLocalBounds()); }

private:
    static constexpr int nameWidth = 200;
    static constexpr int cellWidth = 56;
    static constexpr int rowHeight = 26;

    void changeListenerCallback(juce::ChangeBroadcaster*) override { rebuild(); }

    void addCrossPoint(int x, int y, bool on, const juce::String& tooltip, std::function<void(bool)> set)
    {
        auto* button = new juce::ToggleButton();
        items.add(button);
        button->setToggleState(on, juce::dontSendNotification);
        button->setTooltip(tooltip);
        button->setBounds(x + (cellWidth - rowHeight) / 2, y, rowHeight, rowHeight);
        button->onClick = [this, button, set = std::move(set)] {
            set(button->getToggleState());
            if (changed)
                changed();
        };
        grid.addAndMakeVisible(button);
    }

    void rebuild()
    {
        items.clear();
        const auto inputs = host.activeInputChannels();
        const auto outputs = host.activeOutputChannels();
        const auto& state = host.routing().state();
        int y = 8;

        if (inputs.empty() && outputs.empty())
        {
            addLabel(items, grid, "No audio device is open. Choose one under Audio > Audio Settings...",
                     { 8, y, nameWidth + kBusChannels * cellWidth, rowHeight });
            y += rowHeight;
        }

        if (!inputs.empty())
        {
            addLabel(items, grid, "Device inputs to sources", { 8, y, nameWidth - 8, rowHeight });
            for (int b = 0; b < kBusChannels; ++b)
                addLabel(items, grid, kBusNames[static_cast<std::size_t>(b)],
                         { nameWidth + b * cellWidth, y, cellWidth, rowHeight }, juce::Justification::centred);
            y += rowHeight;
            for (const auto& input : inputs)
            {
                addLabel(items, grid, input.name, { 8, y, nameWidth - 8, rowHeight });
                for (int b = 0; b < kBusChannels; ++b)
                    addCrossPoint(nameWidth + b * cellWidth, y, state.input(input.number, b),
                                  input.name + " -> " + kBusNames[static_cast<std::size_t>(b)],
                                  [this, number = input.number, b](bool on) { host.routing().setInput(number, b, on); });
                y += rowHeight;
            }
            y += rowHeight / 2;
        }

        if (!outputs.empty())
        {
            addLabel(items, grid, "Processor outputs to device outputs", { 8, y, nameWidth - 8, rowHeight });
            for (int o = 0; o < kOutputChannels; ++o)
                addLabel(items, grid, kOutputNames[static_cast<std::size_t>(o)],
                         { nameWidth + o * cellWidth, y, cellWidth, rowHeight }, juce::Justification::centred);
            y += rowHeight;
            for (const auto& output : outputs)
            {
                addLabel(items, grid, output.name, { 8, y, nameWidth - 8, rowHeight });
                for (int o = 0; o < kOutputChannels; ++o)
                    addCrossPoint(nameWidth + o * cellWidth, y, state.output(o, output.number),
                                  juce::String(kOutputNames[static_cast<std::size_t>(o)]) + " -> " + output.name,
                                  [this, number = output.number, o](bool on) { host.routing().setOutput(o, number, on); });
                y += rowHeight;
            }
        }

        grid.setSize(nameWidth + kBusChannels * cellWidth + 16, y + 8);
    }

    StandaloneHost& host;
    std::function<void()> changed;
    juce::Viewport viewport;
    juce::Component grid;
    juce::OwnedArray<juce::Component> items;
    juce::TooltipWindow tooltips { this };
};

// --- Meters ----------------------------------------------------------------------------------

/** Peak (line) and RMS (bar) of the device inputs, the 8 source channels and the device outputs. */
class MeterComponent final : public juce::Component, private juce::Timer, private juce::ChangeListener
{
public:
    explicit MeterComponent(StandaloneHost& owner) : host(owner)
    {
        host.deviceManager().addChangeListener(this);
        refreshNames();
        lastTick = juce::Time::getMillisecondCounterHiRes();
        startTimerHz(30);
        setSize(720, 260);
    }

    ~MeterComponent() override
    {
        stopTimer();
        host.deviceManager().removeChangeListener(this);
    }

    void paint(juce::Graphics& g) override
    {
        g.fillAll(findColour(juce::ResizableWindow::backgroundColourId).darker(0.2f));
        constexpr int barWidth = 16;
        constexpr int gap = 4;
        constexpr int groupGap = 24;
        const int top = 24;
        const int bottom = getHeight() - 22;
        const int height = std::max(10, bottom - top);
        int x = 10;

        const std::array<std::pair<const char*, std::pair<LevelMeter*, const juce::StringArray*>>, 3> groups { {
            { "Device in", { &host.deviceInputMeter(), &inputNames } },
            { "Sources", { &host.sourceMeter(), &sourceNames } },
            { "Device out", { &host.deviceOutputMeter(), &outputNames } },
        } };
        for (const auto& [title, data] : groups)
        {
            const auto& [meter, names] = data;
            const int count = std::min(names->size(), meter->numChannels());
            g.setColour(juce::Colours::white);
            g.drawText(title, x, 2, std::max(80, count * (barWidth + gap)), 20, juce::Justification::centredLeft);
            for (int c = 0; c < count; ++c)
            {
                const auto level = meter->level(c);
                const juce::Rectangle<int> bar(x, top, barWidth, height);
                g.setColour(juce::Colours::black);
                g.fillRect(bar);
                const int rmsHeight = static_cast<int>(std::round(fraction(level.rms) * height));
                g.setColour(level.peak >= 1.0f ? juce::Colours::red : juce::Colours::limegreen);
                g.fillRect(x, bottom - rmsHeight, barWidth, rmsHeight);
                const int peakY = bottom - static_cast<int>(std::round(fraction(level.peak) * height));
                g.setColour(juce::Colours::yellow);
                g.fillRect(x, std::min(peakY, bottom - 1), barWidth, 2);
                g.setColour(juce::Colours::lightgrey);
                g.drawText((*names)[c], x - gap, bottom + 2, barWidth + 2 * gap, 18, juce::Justification::centred);
                x += barWidth + gap;
            }
            x += groupGap;
        }
    }

private:
    /** -60..0 dBFS -> 0..1. */
    static float fraction(float level)
    {
        const float db = 20.0f * std::log10(std::max(level, 1.0e-6f));
        return std::clamp((db + 60.0f) / 60.0f, 0.0f, 1.0f);
    }

    void refreshNames()
    {
        inputNames.clear();
        outputNames.clear();
        sourceNames.clear();
        for (const auto& channel : host.activeInputChannels())
            inputNames.add(juce::String(channel.number + 1));
        for (const auto& channel : host.activeOutputChannels())
            outputNames.add(juce::String(channel.number + 1));
        for (const auto* name : kBusNames)
            sourceNames.add(juce::String(name).replace(" ", ""));
    }

    void changeListenerCallback(juce::ChangeBroadcaster*) override
    {
        refreshNames();
        repaint();
    }

    void timerCallback() override
    {
        const double now = juce::Time::getMillisecondCounterHiRes();
        const double elapsed = (now - lastTick) * 0.001;
        lastTick = now;
        host.deviceInputMeter().update(elapsed);
        host.sourceMeter().update(elapsed);
        host.deviceOutputMeter().update(elapsed);
        if (isShowing())
            repaint();
    }

    StandaloneHost& host;
    juce::StringArray inputNames, sourceNames, outputNames;
    double lastTick = 0.0;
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

StandaloneWindow::StandaloneWindow(StandaloneHost& owner, juce::PropertiesFile* settingsFile)
    : juce::DocumentWindow("NoWave",
                           juce::LookAndFeel::getDefaultLookAndFeel().findColour(juce::ResizableWindow::backgroundColourId),
                           juce::DocumentWindow::minimiseButton | juce::DocumentWindow::closeButton),
      host(owner),
      settings(settingsFile)
{
    setUsingNativeTitleBar(true);
    setMenuBar(this);

    pluginEditor.reset(host.processor().createEditorIfNeeded());
    if (pluginEditor != nullptr)
    {
        setContentNonOwned(pluginEditor.get(), true);
        setResizable(pluginEditor->isResizable(), false);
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
    setMenuBar(nullptr);
    clearContentComponent();
    pluginEditor.reset(); // before the processor goes (the host outlives the window)
}

void StandaloneWindow::closeButtonPressed()
{
    if (auto* app = juce::JUCEApplicationBase::getInstance())
        app->systemRequestedQuit();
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
        menu.addItem(routing, "Routing...");
        menu.addItem(meters, "Meters...");
    }
    return menu;
}

void StandaloneWindow::menuItemSelected(int menuItemID, int)
{
    if (menuItemID >= renderFile && menuItemID <= meters)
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
        case routing:
            window = std::make_unique<ToolWindow>("Routing", new RoutingComponent(host, [this] { storeSettings(); }));
            break;
        case meters:
            window = std::make_unique<ToolWindow>("Meters", new MeterComponent(host));
            break;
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
            storeSettings();
            menuItemsChanged();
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
