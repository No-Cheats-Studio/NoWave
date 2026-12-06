// Layout of the plugin editor as a pure function (phase-5 plan 3.1-3.3; frozen interface from
// P5-01, P5-08a implements). The editor only hands its bounds and state in and places its children
// on the returned rectangles, so every size and breakpoint is testable without JUCE components
// (tests/plugin/PluginLayoutTest.cpp).
//
// Regions (plan 3.3), all in the editor's local coordinates:
//   topBar     full width, kTopBarHeight: brand, scene status, "Open..."
//   rail       left dock rail, kRailWidth, under the top bar (side panel icons)
//   panel      the open side panel, kPanelWidth, right of the rail; empty while closed. Below
//              kPanelOverlayBelowWidth it overlays the viewport (panelOverlays) instead of
//              pushing it aside.
//   content    everything right of the rail and under the top bar (the start screen uses it)
//   hint       the hint line under the top bar (empty while LayoutState::hintVisible is false)
//   viewport   the 3D view (at least kMinViewportWidth x kMinViewportHeight when the editor has
//              at least its minimum size)
//   toolbar    the viewport toolbar strip (may be empty if the toolbar sits inside the viewport)
//   sources    the sources panel on the right, kSourcesWidth; below kSourcesCollapseBelowWidth
//              it collapses to an icon column (sourcesCollapsed)
//   bottomBar  the bottom control bar, `bottomBarHeight` high (the bar decides its height for the
//              width, P5-08b)
// While LayoutState::startScreen is set, viewport, toolbar, sources, hint and bottomBar are empty.
// Every non-empty rectangle lies inside `bounds`; non-empty regions never overlap, except `content`
// (which contains hint, viewport, toolbar, sources and bottomBar) and `panel` over `viewport` when
// panelOverlays is true.
//
// Threads: any (pure function, no state). Errors: none; bounds smaller than the minimum give
// smaller (possibly empty) rectangles, never negative sizes.
//
// Stub (P5-01): computeEditorLayout() returns empty rectangles.
#pragma once

#include <juce_graphics/juce_graphics.h>

namespace nowave
{
namespace layout
{
// Fixed values of plan 3.3 (logical pixels).
inline constexpr int kTopBarHeight = 40;
inline constexpr int kRailWidth = 60;
inline constexpr int kPanelWidth = 340;
inline constexpr int kSourcesWidth = 300;
inline constexpr int kPanelOverlayBelowWidth = 1200;   // editor width below which the panel overlays
inline constexpr int kSourcesCollapseBelowWidth = 1000; // editor width below which sources collapse
inline constexpr int kMinViewportWidth = 320;
inline constexpr int kMinViewportHeight = 200;
inline constexpr int kMinControlHeight = 24;
// Editor size (P5-Q3): resize limits and the default without a stored size.
inline constexpr int kMinEditorWidth = 880;
inline constexpr int kMinEditorHeight = 560;
inline constexpr int kMaxEditorWidth = 3840;
inline constexpr int kMaxEditorHeight = 2160;
inline constexpr int kDefaultEditorWidth = 1280;
inline constexpr int kDefaultEditorHeight = 800;
} // namespace layout

/** What the layout depends on besides the bounds. */
struct LayoutState
{
    bool panelOpen = false;   // a side panel is open
    int panelId = -1;         // index of the open panel in the rail (informative for the layout)
    float uiScale = 1.0f;     // 1.0 in 1.0 (no zoom, P5-Q3); kept for a later zoom
    bool startScreen = false; // no room: the start screen fills `content`
    bool hintVisible = false; // the hint line has a text
};

/** Rectangles of the editor regions (see the file comment). */
struct EditorRects
{
    juce::Rectangle<int> topBar, rail, panel, content, hint, viewport, toolbar, sources, bottomBar;
    bool panelOverlays = false;    // the open panel lies over the viewport
    bool sourcesCollapsed = false; // the sources panel shows only its icon column
};

/** The regions for an editor of `bounds` (see the file comment). */
EditorRects computeEditorLayout(juce::Rectangle<int> bounds, const LayoutState& state, int bottomBarHeight);
} // namespace nowave
