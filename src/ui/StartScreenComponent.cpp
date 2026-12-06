#include "ui/StartScreenComponent.h"

#include "ui/NoCheatsLookAndFeel.h"
#include "ui/Palette.h"
#include "ui/TextLine.h"
#include "ui/Typography.h"

#include <algorithm>

namespace nowave
{
namespace
{
using typography::Weight;

constexpr int kMaxColumnWidth = 720;
constexpr int kBrowseButtonWidth = 160;
constexpr int kStatusHeight = 24;

juce::Colour colour(uint32_t argb)
{
    return juce::Colour(argb);
}

/** A room preset as a card: name and size, the whole description as tooltip. */
class PresetCard final : public juce::Button
{
public:
    explicit PresetCard(const RoomPresetInfo& info)
        : juce::Button(info.displayName), name(info.displayName)
    {
        const juce::String description(info.description);
        const int separator = description.indexOf(" - ");
        dimensions = separator > 0 ? description.substring(0, separator) : juce::String();
        setTooltip(description);
        setDescription(description);
        setWantsKeyboardFocus(true);
    }

    void paintButton(juce::Graphics& g, bool over, bool down) override
    {
        const auto bounds = getLocalBounds().toFloat();
        g.setColour(colour(down ? token::surface3 : over ? token::panelElevated : token::panel));
        g.fillRoundedRectangle(bounds, token::radiusM);
        g.setColour(colour(over || down ? token::borderStrong : token::border));
        g.drawRoundedRectangle(bounds.reduced(0.5f), token::radiusM - 0.5f, token::borderWidth);

        constexpr int nameHeight = 20;
        constexpr int dimensionsHeight = 16;
        auto lines = getLocalBounds().reduced(token::space4, 0);
        lines = lines.withSizeKeepingCentre(lines.getWidth(), nameHeight + 2 + dimensionsHeight);
        g.setColour(colour(token::textPrimary));
        g.setFont(typography::text(token::sizeHeadline, Weight::medium));
        g.drawText(name, lines.removeFromTop(nameHeight), juce::Justification::centredLeft, true);
        lines.removeFromTop(2);
        g.setColour(colour(token::textDim));
        g.setFont(typography::mono(token::sizeFootnote));
        g.drawText(dimensions, lines, juce::Justification::centredLeft, true);

        if (hasKeyboardFocus(false))
            NoCheatsLookAndFeel::paintFocusRing(g, bounds, token::radiusM);
    }

private:
    juce::String name;
    juce::String dimensions;
};

std::unique_ptr<TextLine> makeLine(const juce::Font& font, uint32_t textColour, juce::Justification justification,
                                   bool passesClicks)
{
    auto line = std::make_unique<TextLine>();
    line->setTextFont(font);
    line->setColour(juce::Label::textColourId, colour(textColour));
    line->setJustificationType(justification);
    if (passesClicks)
        line->setInterceptsMouseClicks(false, false);
    return line;
}
} // namespace

bool StartScreenComponent::isSupportedFile(const juce::String& path)
{
    return path.endsWithIgnoreCase(".obj") || path.endsWithIgnoreCase(".fbx") || isSceneFile(path);
}

bool StartScreenComponent::isSceneFile(const juce::String& path)
{
    return path.endsWithIgnoreCase(".json");
}

const char* StartScreenComponent::fileFilter() noexcept
{
    return "*.obj;*.fbx;*.json";
}

juce::String StartScreenComponent::unsupportedFileMessage()
{
    return "Unsupported file format. Please drop a .obj, .fbx or .json file.";
}

StartScreenComponent::StartScreenComponent(FileSelectedCallback onFileSelected,
                                           PresetSelectedCallback onPresetSelected)
    : fileCallback(std::move(onFileSelected)),
      presetCallback(std::move(onPresetSelected)),
      brandLine(makeLine(typography::display(token::sizeDisplay, Weight::bold), token::textPrimary,
                         juce::Justification::centred, true)),
      taglineLine(makeLine(typography::text(token::sizeBody), token::textSecondary, juce::Justification::centred, true)),
      dropTitleLine(makeLine(typography::display(token::sizeTitle3, Weight::medium), token::textPrimary,
                             juce::Justification::centred, true)),
      dropCaptionLine(makeLine(typography::text(token::sizeFootnote), token::textDim, juce::Justification::centred, true)),
      presetHeaderLine(makeLine(typography::text(token::sizeFootnote, Weight::medium), token::textSecondary,
                                juce::Justification::centredLeft, true)),
      statusLine(makeLine(typography::text(token::sizeCallout), token::textDim, juce::Justification::centred, false))
{
    brandLine->setText("NoWave", juce::dontSendNotification);
    taglineLine->setText("Real-Time GPU Raytraced Acoustic Reverb", juce::dontSendNotification);
    dropTitleLine->setText("Drop a room file or scene", juce::dontSendNotification);
    dropCaptionLine->setText("OBJ, FBX or scene JSON", juce::dontSendNotification);
    presetHeaderLine->setText("Room presets", juce::dontSendNotification);
    for (auto* line : { brandLine.get(), taglineLine.get(), dropTitleLine.get(), dropCaptionLine.get(),
                        presetHeaderLine.get(), statusLine.get() })
        addAndMakeVisible(*line);

    browseButton.setButtonText("Browse files...");
    browseButton.setTooltip("Open a room file (.obj, .fbx) or a scene (.json).");
    browseButton.setWantsKeyboardFocus(true);
    browseButton.onClick = [this] { openFileBrowser(); };
    addAndMakeVisible(browseButton);

    for (const auto& info : RoomPresets::getAll())
    {
        auto card = std::make_unique<PresetCard>(info);
        const RoomPresetId presetId = info.id;
        card->onClick = [this, presetId]
        {
            if (presetCallback)
                presetCallback(presetId);
        };
        addAndMakeVisible(*card);
        presetButtons.push_back(std::move(card));
    }
}

StartScreenComponent::~StartScreenComponent() = default;

void StartScreenComponent::setStatusMessage(const juce::String& message, bool isError)
{
    statusLine->setColour(juce::Label::textColourId, colour(isError ? token::danger : token::textDim));
    statusLine->setText(message, juce::dontSendNotification);
}

juce::String StartScreenComponent::getStatusMessage() const
{
    return statusLine->getText();
}

juce::Button& StartScreenComponent::getBrowseButton() noexcept
{
    return browseButton;
}

juce::Button& StartScreenComponent::getPresetCard(int index) noexcept
{
    return *presetButtons[static_cast<std::size_t>(index)];
}

void StartScreenComponent::paint(juce::Graphics& g)
{
    g.fillAll(colour(token::bg));
    if (dropZoneBounds.isEmpty())
        return;

    const auto zone = dropZoneBounds.toFloat();
    g.setColour(colour(isDragOver ? token::accentSoft : token::panel));
    g.fillRoundedRectangle(zone, token::radiusM);

    const float dashLengths[] = { 8.0f, 6.0f };
    juce::Path border;
    border.addRoundedRectangle(zone.reduced(1.0f), token::radiusM);
    juce::Path dashed;
    juce::PathStrokeType(2.0f).createDashedStroke(dashed, border, dashLengths, 2);
    g.setColour(colour(isDragOver ? token::accent : token::borderStrong));
    g.fillPath(dashed);
}

void StartScreenComponent::resized()
{
    const auto area = getLocalBounds().reduced(token::space6, token::space4);
    const bool compact = getHeight() < 640 || getWidth() < 640;
    const int columnWidth = std::min(area.getWidth(), kMaxColumnWidth);
    const int columns = columnWidth >= 600 ? 3 : 2;
    const int numPresets = static_cast<int>(presetButtons.size());
    const int rows = std::max(1, (numPresets + columns - 1) / columns);

    const int brandHeight = compact ? 36 : 48;
    const int taglineHeight = 22;
    const int dropHeight = compact ? 120 : 152;
    const int cardHeight = compact ? 56 : 68;
    const int gap = compact ? token::space2 : token::space3;
    const int headerHeight = 20;
    const int gridHeight = rows * cardHeight + (rows - 1) * gap;
    const int total = brandHeight + taglineHeight + token::space4 + dropHeight + token::space5 + headerHeight
                      + token::space2 + gridHeight + token::space3 + kStatusHeight;

    auto column = area.withSizeKeepingCentre(columnWidth, area.getHeight());
    column.removeFromTop(std::max(0, (column.getHeight() - total) / 2));

    brandLine->setTextFont(typography::display(compact ? token::sizeTitle1 : token::sizeDisplay, Weight::bold));
    brandLine->setBounds(column.removeFromTop(brandHeight));
    taglineLine->setBounds(column.removeFromTop(taglineHeight));
    column.removeFromTop(token::space4);

    dropZoneBounds = column.removeFromTop(dropHeight);
    constexpr int titleHeight = 28;
    constexpr int captionHeight = 18;
    constexpr int blockHeight = titleHeight + 4 + captionHeight + token::space4 + token::controlHeightM;
    auto block = dropZoneBounds.withSizeKeepingCentre(dropZoneBounds.getWidth() - 2 * token::space4, blockHeight);
    dropTitleLine->setBounds(block.removeFromTop(titleHeight));
    block.removeFromTop(4);
    dropCaptionLine->setBounds(block.removeFromTop(captionHeight));
    block.removeFromTop(token::space4);
    browseButton.setBounds(block.withSizeKeepingCentre(kBrowseButtonWidth, token::controlHeightM));

    column.removeFromTop(token::space5);
    presetHeaderLine->setBounds(column.removeFromTop(headerHeight));
    column.removeFromTop(token::space2);
    const auto grid = column.removeFromTop(gridHeight);
    const int cardWidth = (grid.getWidth() - gap * (columns - 1)) / columns;
    for (int i = 0; i < numPresets; ++i)
        presetButtons[static_cast<std::size_t>(i)]->setBounds(grid.getX() + (i % columns) * (cardWidth + gap),
                                                              grid.getY() + (i / columns) * (cardHeight + gap), cardWidth,
                                                              cardHeight);

    column.removeFromTop(token::space3);
    statusLine->setBounds(column.removeFromTop(kStatusHeight));
    repaint();
}

void StartScreenComponent::mouseUp(const juce::MouseEvent& event)
{
    if (dropZoneBounds.contains(event.getPosition()))
        openFileBrowser();
}

bool StartScreenComponent::isInterestedInFileDrag(const juce::StringArray& files)
{
    // Every file: an unsupported one gets its message from the editor instead of a silent no-drop.
    return files.size() > 0;
}

void StartScreenComponent::fileDragEnter(const juce::StringArray& files, int, int)
{
    isDragOver = std::any_of(files.begin(), files.end(), [](const juce::String& path) { return isSupportedFile(path); });
    repaint();
}

void StartScreenComponent::fileDragExit(const juce::StringArray&)
{
    isDragOver = false;
    repaint();
}

void StartScreenComponent::filesDropped(const juce::StringArray& files, int, int)
{
    isDragOver = false;
    repaint();

    // The first supported file; else the first one, which the editor reports as unsupported.
    juce::String chosen;
    for (const auto& path : files)
        if (isSupportedFile(path))
        {
            chosen = path;
            break;
        }
    if (chosen.isEmpty() && files.size() > 0)
        chosen = files[0];
    if (chosen.isNotEmpty() && fileCallback)
        fileCallback(juce::File(chosen));
}

void StartScreenComponent::openFileBrowser()
{
    fileChooser = std::make_unique<juce::FileChooser>(
        "Open a room file or scene (.obj, .fbx, .json)",
        juce::File::getSpecialLocation(juce::File::userDesktopDirectory),
        fileFilter());

    // Not `flags`: that name hides juce::Component::flags (C4458, P3-17-E4).
    constexpr int chooserFlags = juce::FileBrowserComponent::openMode
                               | juce::FileBrowserComponent::canSelectFiles;

    fileChooser->launchAsync(chooserFlags, [this](const juce::FileChooser& chooser)
    {
        const auto file = chooser.getResult();
        if (file.existsAsFile() && fileCallback)
            fileCallback(file);
    });
}
} // namespace nowave
