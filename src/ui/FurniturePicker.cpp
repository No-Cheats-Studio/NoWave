// The furniture picker of the viewport toolbar (phase-5 plan 3.1, P5-11); see ui/FurniturePicker.h.

#include "ui/FurniturePicker.h"

#include "ui/NoCheatsLookAndFeel.h"
#include "ui/Palette.h"
#include "ui/TextLine.h"
#include "ui/Typography.h"

#include <nowave/generator/FurnitureCatalog.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <utility>
#include <vector>

namespace nowave
{
namespace
{
namespace tk = token;

constexpr int kColumns = 3;
constexpr int kPadding = tk::space3;
constexpr int kTitleHeight = tk::controlHeightS;
constexpr int kCaptionHeight = 16;
constexpr int kButtonHeight = tk::controlHeightS;
constexpr int kGap = tk::space1;
constexpr int kGroupGap = tk::space3;
constexpr int kMinColumnWidth = 112;

juce::Colour col(uint32_t argb) noexcept
{
    return juce::Colour(argb);
}

// Display names of the catalogue items (furniture/catalog.json, "name") in their groups.
struct KnownItem
{
    std::string_view item;
    const char* name;
};
struct KnownGroup
{
    const char* title;
    std::vector<KnownItem> items;
};
const std::array<KnownGroup, 5>& knownGroups()
{
    static const std::array<KnownGroup, 5> table {
        KnownGroup { "Seating",
                     { { "chair", "Chair" }, { "armchair", "Armchair" }, { "sofa", "Sofa" }, { "bench", "Bench" },
                       { "audience_row", "Audience row" } } },
        KnownGroup { "Tables and desks",
                     { { "desk", "Desk" }, { "dining_table", "Dining table" }, { "coffee_table", "Coffee table" },
                       { "school_desk", "School desk with chair" }, { "teacher_desk", "Teacher desk" },
                       { "reception_desk", "Reception desk" } } },
        KnownGroup { "Storage", { { "bookshelf", "Bookshelf" }, { "cabinet_low", "Low cabinet" }, { "wardrobe", "Wardrobe" } } },
        KnownGroup { "Music and studio",
                     { { "mixing_console", "Mixing console" }, { "monitor_stand", "Monitor stand" },
                       { "equipment_rack", "Equipment rack" }, { "corner_bass_trap", "Corner bass trap" },
                       { "grand_piano", "Grand piano" }, { "piano_upright", "Upright piano" },
                       { "stage_riser", "Stage riser" } } },
        KnownGroup { "Other", { { "bed", "Bed" }, { "car", "Car" } } },
    };
    return table;
}

/** "coffee_table" -> "Coffee table": the name of an item the table does not know. */
juce::String nameFromKey(std::string_view key)
{
    juce::String name = juce::String(std::string(key)).replaceCharacter('_', ' ').trim();
    if (name.isEmpty())
        return "Furniture";
    return name.substring(0, 1).toUpperCase() + name.substring(1);
}

float textWidth(const juce::Font& font, const juce::String& text)
{
    juce::GlyphArrangement glyphs;
    glyphs.addLineOfText(font, text, 0.0f, 0.0f);
    return glyphs.getBoundingBox(0, -1, true).getWidth();
}

/** The look and feel of the picker: No Cheats, plus the call-out frame as a token popover. */
class PickerLookAndFeel final : public NoCheatsLookAndFeel
{
public:
    void drawCallOutBoxBackground(juce::CallOutBox& box, juce::Graphics& g, const juce::Path& path,
                                  juce::Image& cachedImage) override
    {
        if (cachedImage.isNull())
        {
            cachedImage = { juce::Image::ARGB, box.getWidth(), box.getHeight(), true };
            juce::Graphics shadow(cachedImage);
            juce::DropShadow(col(tk::scrim), 12, { 0, 4 }).drawForPath(shadow, path);
        }
        g.drawImageAt(cachedImage, 0, 0);
        g.setColour(col(tk::panelElevated));
        g.fillPath(path);
        g.setColour(col(tk::border));
        g.strokePath(path, juce::PathStrokeType(tk::borderWidth));
    }

    float getCallOutBoxCornerSize(const juce::CallOutBox&) override { return tk::radiusM; }
};
} // namespace

struct FurniturePicker::ItemButton final : juce::TextButton
{
    ItemButton(std::string key, const juce::String& name) : juce::TextButton(name), item(std::move(key))
    {
        setColour(juce::TextButton::buttonColourId, col(tk::fill2)); // secondary button
        setTitle(name);
    }
    std::string item;
};

std::vector<FurniturePicker::Group> FurniturePicker::groups()
{
    const auto keys = furnitureItemKeys();
    const auto inCatalogue = [&keys](std::string_view key) { return std::find(keys.begin(), keys.end(), key) != keys.end(); };

    std::vector<Group> result;
    std::vector<std::string_view> listed;
    for (const KnownGroup& known : knownGroups())
    {
        Group group { known.title, {} };
        for (const KnownItem& entry : known.items)
            if (inCatalogue(entry.item)) // an item the catalogue lost is not offered
            {
                group.entries.push_back({ std::string(entry.item), entry.name });
                listed.push_back(entry.item);
            }
        result.push_back(std::move(group));
    }
    for (std::string_view key : keys)
        if (std::find(listed.begin(), listed.end(), key) == listed.end())
            result.back().entries.push_back({ std::string(key), nameFromKey(key) }); // "Other"
    result.erase(std::remove_if(result.begin(), result.end(), [](const Group& group) { return group.entries.empty(); }),
                 result.end());
    return result;
}

FurniturePicker::FurniturePicker(std::function<void(const std::string& item)> onPicked)
    : lookAndFeel(std::make_unique<PickerLookAndFeel>()),
      pickedCallback(std::move(onPicked))
{
    setLookAndFeel(lookAndFeel.get());
    setOpaque(false);
    setTitle("Add furniture");

    auto heading = std::make_unique<TextLine>();
    heading->setText("Add furniture", juce::dontSendNotification);
    heading->setTextFont(typography::display(tk::sizeHeadline));
    heading->setColour(juce::Label::textColourId, col(tk::textPrimary));
    addAndMakeVisible(*heading);
    title = std::move(heading);

    const std::vector<Group> all = groups();
    for (std::size_t g = 0; g < all.size(); ++g)
    {
        auto caption = std::make_unique<TextLine>();
        caption->setText(all[g].title, juce::dontSendNotification);
        caption->setTextFont(typography::text(tk::sizeCaption, typography::Weight::medium));
        caption->setColour(juce::Label::textColourId, col(tk::textSecondary));
        addAndMakeVisible(*caption);
        captions.push_back(std::move(caption));
        for (const Entry& entry : all[g].entries)
        {
            auto button = std::make_unique<ItemButton>(entry.item, entry.name);
            button->onClick = [this, item = entry.item] { pick(item); };
            addAndMakeVisible(*button);
            buttons.push_back(std::move(button));
            groupOfButton.push_back(static_cast<int>(g));
        }
    }

    // One column width for all: the widest name at the font the look and feel draws it with, plus
    // the button's inner padding (tk::space2 left and right).
    float widest = 0.0f;
    for (const auto& button : buttons)
        widest = std::max(widest, textWidth(lookAndFeel->getTextButtonFont(*button, kButtonHeight), button->getButtonText()));
    columnWidth = std::max(kMinColumnWidth, static_cast<int>(std::ceil(widest)) + 2 * tk::space2 + 4);

    int height = kPadding + kTitleHeight;
    for (std::size_t g = 0; g < captions.size(); ++g)
    {
        const auto count = std::count(groupOfButton.begin(), groupOfButton.end(), static_cast<int>(g));
        const int rows = static_cast<int>((count + kColumns - 1) / kColumns);
        height += kGroupGap + kCaptionHeight + kGap + rows * kButtonHeight + std::max(0, rows - 1) * kGap;
    }
    height += kPadding;
    setSize(2 * kPadding + kColumns * columnWidth + (kColumns - 1) * kGap, height);
}

FurniturePicker::~FurniturePicker()
{
    setLookAndFeel(nullptr);
}

juce::Button* FurniturePicker::getButton(std::string_view item) const noexcept
{
    for (const auto& button : buttons)
        if (button->item == item)
            return button.get();
    return nullptr;
}

juce::CallOutBox& FurniturePicker::launch(std::unique_ptr<FurniturePicker> picker, juce::Rectangle<int> screenArea)
{
    jassert(picker != nullptr);
    FurniturePicker& content = *picker;
    juce::CallOutBox& box = juce::CallOutBox::launchAsynchronously(std::move(picker), screenArea, nullptr);
    // The box deletes itself before its content, so the picker's look and feel outlives it.
    box.setLookAndFeel(content.lookAndFeel.get());
    box.updatePosition(screenArea, juce::Desktop::getInstance().getDisplays().getDisplayForRect(screenArea)->userArea);
    if (content.isShowing() && !content.buttons.empty())
        content.buttons.front()->grabKeyboardFocus(); // Tab walks the types, Space or Return picks
    return box;
}

void FurniturePicker::pick(const std::string& item)
{
    if (picked)
        return; // a second click before the box is gone adds nothing
    picked = true;
    if (auto* box = findParentComponentOfClass<juce::CallOutBox>())
        box->dismiss(); // asynchronous: this picker lives until the callback is done
    if (pickedCallback)
        pickedCallback(item);
}

void FurniturePicker::paint(juce::Graphics& g)
{
    // In a CallOutBox the frame is the popover; alone (tests, gallery) the picker draws its own.
    if (findParentComponentOfClass<juce::CallOutBox>() != nullptr)
        return;
    const auto bounds = getLocalBounds().toFloat();
    g.setColour(col(tk::panelElevated));
    g.fillRoundedRectangle(bounds, tk::radiusM);
    g.setColour(col(tk::border));
    g.drawRoundedRectangle(bounds.reduced(0.5f), tk::radiusM, tk::borderWidth);
}

void FurniturePicker::resized()
{
    auto area = getLocalBounds().reduced(kPadding);
    title->setBounds(area.removeFromTop(kTitleHeight));
    std::size_t next = 0;
    for (std::size_t g = 0; g < captions.size(); ++g)
    {
        area.removeFromTop(kGroupGap);
        captions[g]->setBounds(area.removeFromTop(kCaptionHeight));
        area.removeFromTop(kGap);
        int column = 0;
        auto row = area.removeFromTop(kButtonHeight);
        while (next < buttons.size() && groupOfButton[next] == static_cast<int>(g))
        {
            if (column == kColumns)
            {
                area.removeFromTop(kGap);
                row = area.removeFromTop(kButtonHeight);
                column = 0;
            }
            buttons[next]->setBounds(row.removeFromLeft(columnWidth));
            row.removeFromLeft(kGap);
            ++column;
            ++next;
        }
    }
}
} // namespace nowave
