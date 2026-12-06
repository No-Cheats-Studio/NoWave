// Layout of the plugin editor as a pure function (phase-5 plan 3.1-3.3; frozen interface from
// P5-01, implemented in P5-08a). The editor only hands its bounds and state in and places its
// children on the returned rectangles, so every size and breakpoint is testable without JUCE
// components (tests/plugin/PluginLayoutTest.cpp).
//
// Regions (plan 3.3), all in the editor's local coordinates:
//   topBar     full width, kTopBarHeight: brand, scene status, "Open..."
//   rail       left dock rail, kRailWidth, under the top bar (side panel icons)
//   panel      the open side panel, kPanelWidth, right of the rail, same height; empty while closed
//   content    right of the rail (and of the open panel): the start screen uses all of it, otherwise
//              it holds hint, viewport and sources, and in a wide editor the bottom bar too
//   hint       the hint line at the top of the area right of the panel (empty while
//              LayoutState::hintVisible is false)
//   viewport   the 3D view
//   toolbar    the viewport toolbar strip (empty: the toolbar sits inside the viewport component)
//   sources    the sources region on the right: the panel (kSourcesWidth) and, in compact mode, the
//              icon column (kSourcesIconWidth) at its right edge; only the column while collapsed
//   sourcesRail the icon column with the sources toggle (empty at kSourcesCollapseBelowWidth and
//              wider as long as the panel is shown)
//   bottomBar  the bottom control bar, `bottomBarHeight` high (the bar decides its height, P5-08b)
//
// Wide editor (kPanelOverlayBelowWidth and wider), and the start screen: the dock (rail and panel)
// runs from the top bar to the bottom and the bottom bar sits right of it, as wide as `content`.
// Narrow editor (below kPanelOverlayBelowWidth): the bottom bar keeps the full editor width and the
// dock only spans the area above it, so that an open side panel does not squeeze the bar; the dock
// is then as high as the area above the bar (rail and panel are the same height in both modes).
//
// While LayoutState::startScreen is set, viewport, toolbar, sources, sourcesRail, hint and
// bottomBar are empty. Every non-empty rectangle lies inside `bounds`; non-empty regions never
// overlap, except `content` (which contains hint, viewport, toolbar, sources and sourcesRail, and in
// a wide editor the bottomBar) and `sources` (which contains `sourcesRail`).
//
// Nothing overlays the viewport (decision P5-08a-2, differs from plan 3.3): the 3D view is an OpenGL
// context in a native child window, which covers every JUCE component that lies over it
// (juce_OpenGL_windows.h: the context window is a child of the top-level window and is not clipped
// by siblings). An open panel therefore always sits beside the viewport; a narrow editor gives the
// room by collapsing the sources panel to its icon column, and the viewport keeps at least
// kMinViewportWidth. `panelOverlays` stays false.
//
// Compact sources: below kSourcesCollapseBelowWidth the sources panel is an icon column
// (kSourcesIconWidth) with a toggle; LayoutState::sourcesExpanded asks for the panel beside it.
// The request is honoured while the viewport keeps kMinViewportWidth; otherwise the result is
// collapsed (sourcesCollapsed), and the editor closes the side panel to make room (the user asked
// for the sources last). At kSourcesCollapseBelowWidth and wider the sources panel is shown without
// a request, and collapses only if the viewport would get narrower than kMinViewportWidth.
//
// The viewport reaches kMinViewportWidth x kMinViewportHeight at the minimum editor size with a
// bottom bar up to kMinEditorHeight - kTopBarHeight - kHintHeight - kMinViewportHeight high; the bar
// is never squeezed, it takes the height it asks for (the viewport gets the rest, never negative).
//
// Threads: any (pure function, no state). Errors: none; bounds smaller than the minimum give
// smaller (possibly empty) rectangles, never negative sizes.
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
inline constexpr int kPanelOverlayBelowWidth = 1200;   // below it the bar keeps the full width (file comment)
inline constexpr int kSourcesCollapseBelowWidth = 1000; // editor width below which sources are compact
inline constexpr int kMinViewportWidth = 320;
inline constexpr int kMinViewportHeight = 200;
inline constexpr int kMinControlHeight = 24;
inline constexpr int kHintHeight = 24;       // the hint line (P5-08a)
inline constexpr int kSourcesIconWidth = 40; // the icon column of the compact sources (P5-08a)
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
    bool sourcesExpanded = false; // compact mode: the user asked for the sources panel (P5-08a)
};

/** Rectangles of the editor regions (see the file comment). */
struct EditorRects
{
    juce::Rectangle<int> topBar, rail, panel, content, hint, viewport, toolbar, sources, bottomBar;
    juce::Rectangle<int> sourcesRail; // the icon column inside `sources` (P5-08a)
    bool panelOverlays = false;       // always false, see the file comment
    bool sourcesCollapsed = false;    // the sources panel is not shown, only its icon column
};

/** The regions for an editor of `bounds` (see the file comment). */
EditorRects computeEditorLayout(juce::Rectangle<int> bounds, const LayoutState& state, int bottomBarHeight);
} // namespace nowave
