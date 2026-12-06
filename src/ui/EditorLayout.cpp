// Layout of the editor (plan 3.3), see ui/EditorLayout.h.

#include "ui/EditorLayout.h"

#include <algorithm>

namespace nowave
{
EditorRects computeEditorLayout(juce::Rectangle<int> bounds, const LayoutState& state, int bottomBarHeight)
{
    using namespace layout;
    const auto take = [](juce::Rectangle<int>& area, int size, bool fromTop)
    {
        const int amount = std::clamp(size, 0, fromTop ? area.getHeight() : area.getWidth());
        return fromTop ? area.removeFromTop(amount) : area.removeFromLeft(amount);
    };

    EditorRects rects;
    auto area = bounds.withSize(std::max(0, bounds.getWidth()), std::max(0, bounds.getHeight()));

    rects.topBar = take(area, kTopBarHeight, true);
    if (state.startScreen)
    {
        // No bottom bar: the dock takes the whole height, the start screen the rest.
        rects.rail = take(area, kRailWidth, false);
        if (state.panelOpen)
            rects.panel = take(area, kPanelWidth, false);
        rects.content = area;
        return rects;
    }

    // Wide editor: the dock takes the whole height and the bar sits right of it. Narrow editor: the dock
    // only spans the area above the bar, which keeps the full width (a side panel would squeeze it).
    const bool narrow = bounds.getWidth() < kPanelOverlayBelowWidth;
    const auto takeBar = [&](juce::Rectangle<int>& from)
    { return from.removeFromBottom(std::clamp(bottomBarHeight, 0, from.getHeight())); };
    if (narrow)
        rects.bottomBar = takeBar(area);
    rects.rail = take(area, kRailWidth, false);
    if (state.panelOpen)
        rects.panel = take(area, kPanelWidth, false);
    auto band = area;
    rects.content = area;
    if (!narrow)
        rects.bottomBar = takeBar(band);
    if (state.hintVisible)
        rects.hint = take(band, kHintHeight, true);

    // Sources: the panel at wide editors and on request, the icon column alone otherwise.
    const bool compact = bounds.getWidth() < kSourcesCollapseBelowWidth;
    const bool wantsPanel = compact ? state.sourcesExpanded : true;
    const bool fits = band.getWidth() - kSourcesWidth - (compact ? kSourcesIconWidth : 0) >= kMinViewportWidth;
    const bool showPanel = wantsPanel && fits;
    rects.sourcesCollapsed = !showPanel;

    const bool showColumn = compact || !showPanel;
    const int width = (showPanel ? kSourcesWidth : 0) + (showColumn ? kSourcesIconWidth : 0);
    rects.sources = band.removeFromRight(std::clamp(width, 0, band.getWidth()));
    if (showColumn)
    {
        auto region = rects.sources;
        rects.sourcesRail = region.removeFromRight(std::min(kSourcesIconWidth, region.getWidth()));
    }
    rects.viewport = band;
    return rects;
}
} // namespace nowave
