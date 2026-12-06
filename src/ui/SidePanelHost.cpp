// Stub of ui/SidePanelHost.h (P5-01): bookkeeping of the panels and the open id only; P5-08a adds
// the rail, the panel frame, drawing, layout, keyboard and focus.

#include "ui/SidePanelHost.h"

#include <utility>

namespace nowave
{
SidePanelHost::SidePanelHost() = default;
SidePanelHost::~SidePanelHost() = default;

bool SidePanelHost::addPanel(juce::String id, juce::String title, juce::Path icon, std::unique_ptr<juce::Component> content)
{
    if (id.isEmpty() || content == nullptr || getPanel(id) != nullptr)
        return false;
    panels.push_back({ std::move(id), std::move(title), std::move(icon), std::move(content) });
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
    for (const auto& entry : panels)
        if (entry.id == id)
            return entry.content.get();
    return nullptr;
}

void SidePanelHost::openPanel(const juce::String& id)
{
    if (getPanel(id) != nullptr)
        setOpenPanel(id);
}

void SidePanelHost::closePanel()
{
    setOpenPanel({});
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
    static_cast<void>(g);
}

void SidePanelHost::resized() {}

void SidePanelHost::setOpenPanel(const juce::String& id)
{
    if (openId == id)
        return;
    openId = id;
    if (onOpenPanelChanged)
        onOpenPanelChanged();
}
} // namespace nowave
