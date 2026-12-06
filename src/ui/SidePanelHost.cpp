// Dock of the side panels, see ui/SidePanelHost.h.

#include "ui/SidePanelHost.h"

#include "ui/EditorLayout.h"
#include "ui/IconButton.h"
#include "ui/Palette.h"
#include "ui/TextLine.h"
#include "ui/Typography.h"

#include <algorithm>
#include <utility>

namespace nowave
{
namespace
{
constexpr int kRailButtonSize = 44;                       // a 4-px grid size, well above the 24 px minimum
constexpr int kRailButtonGap = token::space1;
constexpr int kHeaderHeight = token::space10;             // the title row of an open panel
constexpr int kCloseButtonSize = token::controlHeightM;
constexpr int kTitlePadding = token::space4;

juce::Colour colour(uint32_t argb)
{
    return juce::Colour(argb);
}
} // namespace

SidePanelHost::SidePanelHost()
    : titleLine(std::make_unique<TextLine>()),
      closeButton(std::make_unique<IconButton>("Close panel", icons::close(), 16.0f))
{
    titleLine->setTextFont(typography::display(token::sizeHeadline, typography::Weight::medium));
    titleLine->setColour(juce::Label::textColourId, colour(token::textPrimary));
    titleLine->setHorizontalPadding(kTitlePadding);
    titleLine->setInterceptsMouseClicks(false, false);
    titleLine->setVisible(false);
    addChildComponent(*titleLine);

    closeButton->setTooltip("Close panel (Esc)");
    closeButton->onClick = [this] { setOpenPanel({}, true); };
    closeButton->setVisible(false);
    addChildComponent(*closeButton);
}

SidePanelHost::~SidePanelHost() = default;

bool SidePanelHost::addPanel(juce::String id, juce::String title, juce::Path icon, std::unique_ptr<juce::Component> content)
{
    if (id.isEmpty() || content == nullptr || getPanel(id) != nullptr)
        return false;

    auto button = std::make_unique<IconButton>(title, icon);
    button->setComponentID(id);
    button->setTooltip(title);
    button->setClickingTogglesState(true); // the accessibility role reports "checked" from the toggle state
    button->onClick = [this, id] { setOpenPanel(openId == id ? juce::String() : id, false); };
    addAndMakeVisible(*button);
    content->setVisible(false);
    addChildComponent(*content);

    panels.push_back({ std::move(id), std::move(title), std::move(icon), std::move(content), std::move(button) });
    resized();
    return true;
}

int SidePanelHost::getNumPanels() const noexcept
{
    return static_cast<int>(panels.size());
}

juce::String SidePanelHost::getPanelId(int index) const
{
    if (index < 0 || index >= getNumPanels())
        return {};
    return panels[static_cast<std::size_t>(index)].id;
}

juce::Component* SidePanelHost::getPanel(const juce::String& id) const noexcept
{
    const auto* entry = findEntry(id);
    return entry != nullptr ? entry->content.get() : nullptr;
}

juce::Button* SidePanelHost::getRailButton(const juce::String& id) const noexcept
{
    const auto* entry = findEntry(id);
    return entry != nullptr ? entry->button.get() : nullptr;
}

juce::Button& SidePanelHost::getCloseButton() noexcept
{
    return *closeButton;
}

void SidePanelHost::openPanel(const juce::String& id)
{
    if (getPanel(id) != nullptr)
        setOpenPanel(id, false);
}

void SidePanelHost::closePanel()
{
    setOpenPanel({}, true);
}

juce::String SidePanelHost::getOpenPanelId() const
{
    return openId;
}

bool SidePanelHost::isPanelOpen() const noexcept
{
    return openId.isNotEmpty();
}

void SidePanelHost::setOverlayMode(bool overlays)
{
    overlayMode = overlays;
}

bool SidePanelHost::isOverlayMode() const noexcept
{
    return overlayMode;
}

void SidePanelHost::paint(juce::Graphics& g)
{
    auto area = getLocalBounds();
    auto rail = area.removeFromLeft(std::min(layout::kRailWidth, area.getWidth()));
    g.setColour(colour(token::panelDeep));
    g.fillRect(rail);
    g.setColour(colour(token::borderSoft));
    g.fillRect(rail.removeFromRight(1));

    if (!isPanelOpen() || area.isEmpty())
        return;
    g.setColour(colour(token::panel));
    g.fillRect(area);
    g.setColour(colour(token::border));
    g.fillRect(area.removeFromRight(1));
    g.setColour(colour(token::separator));
    g.fillRect(area.removeFromTop(kHeaderHeight).removeFromBottom(1));
}

void SidePanelHost::resized()
{
    auto area = getLocalBounds();
    const auto rail = area.removeFromLeft(std::min(layout::kRailWidth, area.getWidth()));
    int y = rail.getY() + token::space2;
    for (auto& entry : panels)
    {
        entry.button->setBounds(rail.getX() + (rail.getWidth() - kRailButtonSize) / 2, y, kRailButtonSize, kRailButtonSize);
        y += kRailButtonSize + kRailButtonGap;
    }

    if (!isPanelOpen())
        return;
    area.removeFromRight(1); // the border line
    auto header = area.removeFromTop(std::min(kHeaderHeight, area.getHeight()));
    closeButton->setBounds(header.removeFromRight(kHeaderHeight).withSizeKeepingCentre(kCloseButtonSize, kCloseButtonSize));
    titleLine->setBounds(header);
    if (auto* entry = findEntry(openId))
        entry->content->setBounds(area);
}

bool SidePanelHost::keyPressed(const juce::KeyPress& key)
{
    if (key == juce::KeyPress::escapeKey && isPanelOpen())
    {
        setOpenPanel({}, true);
        return true;
    }
    return false;
}

SidePanelHost::Entry* SidePanelHost::findEntry(const juce::String& id) noexcept
{
    for (auto& entry : panels)
        if (entry.id == id)
            return &entry;
    return nullptr;
}

const SidePanelHost::Entry* SidePanelHost::findEntry(const juce::String& id) const noexcept
{
    return const_cast<SidePanelHost*>(this)->findEntry(id);
}

void SidePanelHost::updateChildren()
{
    const auto* open = findEntry(openId);
    for (auto& entry : panels)
    {
        entry.content->setVisible(&entry == open);
        entry.button->setToggleState(&entry == open, juce::dontSendNotification);
    }
    titleLine->setText(open != nullptr ? open->title : juce::String(), juce::dontSendNotification);
    titleLine->setVisible(open != nullptr);
    closeButton->setVisible(open != nullptr);
    closeButton->setTitle(open != nullptr ? "Close " + open->title : juce::String("Close panel"));
}

void SidePanelHost::setOpenPanel(const juce::String& id, bool returnFocus)
{
    if (openId == id)
        return;

    // Closing from inside the panel (Esc, the close button) gives the focus back to the rail button.
    juce::Button* focusTarget = nullptr;
    if (returnFocus && id.isEmpty())
        if (auto* entry = findEntry(openId))
            if (auto* focused = juce::Component::getCurrentlyFocusedComponent();
                focused != nullptr
                && (entry->content->isParentOf(focused) || focused == entry->content.get() || focused == closeButton.get()))
                focusTarget = entry->button.get();

    openId = id;
    updateChildren();
    resized();
    repaint();
    if (focusTarget != nullptr && focusTarget->isShowing())
        focusTarget->grabKeyboardFocus();
    if (onOpenPanelChanged)
        onOpenPanelChanged();
}
} // namespace nowave
