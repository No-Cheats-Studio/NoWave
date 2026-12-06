// Editor layout and side panel dock (phase-5 plan 3.2/3.3, label layout). P5-01 registered the file
// with the contract of the frozen interfaces (ui/EditorLayout.h, ui/SidePanelHost.h) that every
// implementation must keep; P5-08a adds the breakpoints, minimum sizes and overlap checks, the dock
// behaviour (rail, Esc, focus return, accessibility) and the layout gallery [.ui-gallery]
// (entwurf/layout-*.png, no OpenGL: the 3D area of a snapshot stays empty).

#include "MessagePump.h"
#include "PluginEditor.h"
#include "PluginProcessor.h"
#include "PluginTestSupport.h"
#include "ui/EditorLayout.h"
#include "ui/SidePanelHost.h"

#include <juce_gui_basics/juce_gui_basics.h>

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <array>
#include <chrono>
#include <memory>
#include <vector>

TEST_CASE("Editor layout contract: the sizes of plan 3.3 and every region inside the editor", "[plugin][layout]")
{
    using namespace nowave::layout;
    STATIC_REQUIRE(kMinEditorWidth <= kDefaultEditorWidth);
    STATIC_REQUIRE(kDefaultEditorWidth <= kMaxEditorWidth);
    STATIC_REQUIRE(kMinEditorHeight <= kDefaultEditorHeight);
    STATIC_REQUIRE(kDefaultEditorHeight <= kMaxEditorHeight);
    STATIC_REQUIRE(kMinEditorWidth == 880);
    STATIC_REQUIRE(kMinEditorHeight == 560);
    STATIC_REQUIRE(kMaxEditorWidth == 3840);
    STATIC_REQUIRE(kMaxEditorHeight == 2160);
    STATIC_REQUIRE(kSourcesCollapseBelowWidth < kPanelOverlayBelowWidth);

    constexpr std::array<std::array<int, 2>, 4> sizes { { { 880, 560 }, { 1280, 800 }, { 1920, 1200 }, { 3840, 2160 } } };
    for (const auto& size : sizes)
        for (const bool startScreen : { false, true })
            for (const bool panelOpen : { false, true })
                for (const bool hint : { false, true })
                {
                    const juce::Rectangle<int> bounds(0, 0, size[0], size[1]);
                    nowave::LayoutState state;
                    state.startScreen = startScreen;
                    state.panelOpen = panelOpen;
                    state.panelId = panelOpen ? 0 : -1;
                    state.hintVisible = hint;
                    const auto rects = nowave::computeEditorLayout(bounds, state, 96);
                    INFO(size[0] << " x " << size[1] << ", start screen " << startScreen << ", panel " << panelOpen
                                 << ", hint " << hint);
                    for (const auto& rect : { rects.topBar, rects.rail, rects.panel, rects.content, rects.hint,
                                              rects.viewport, rects.toolbar, rects.sources, rects.bottomBar })
                    {
                        CHECK(rect.getWidth() >= 0);
                        CHECK(rect.getHeight() >= 0);
                        if (!rect.isEmpty())
                            CHECK(bounds.contains(rect));
                    }
                    if (startScreen)
                    {
                        CHECK(rects.viewport.isEmpty());
                        CHECK(rects.bottomBar.isEmpty());
                    }
                    if (!panelOpen)
                        CHECK(rects.panel.isEmpty());
                }
}

TEST_CASE("Side panel dock contract: panels by id, one open panel, change callback", "[plugin][layout]")
{
    nowave::SidePanelHost host;
    int changes = 0;
    host.onOpenPanelChanged = [&changes] { ++changes; };

    CHECK(host.getNumPanels() == 0);
    CHECK_FALSE(host.isPanelOpen());
    auto generator = std::make_unique<juce::Component>();
    auto* generatorPointer = generator.get();
    CHECK(host.addPanel("generator", "Generator", juce::Path(), std::move(generator)));
    CHECK(host.addPanel("materials", "Materials", juce::Path(), std::make_unique<juce::Component>()));
    CHECK_FALSE(host.addPanel("generator", "Again", juce::Path(), std::make_unique<juce::Component>())); // id taken
    CHECK_FALSE(host.addPanel("", "No id", juce::Path(), std::make_unique<juce::Component>()));
    CHECK_FALSE(host.addPanel("empty", "No component", juce::Path(), nullptr));
    REQUIRE(host.getNumPanels() == 2);
    CHECK(host.getPanelId(0) == "generator");
    CHECK(host.getPanelId(1) == "materials");
    CHECK(host.getPanelId(2).isEmpty());
    CHECK(host.getPanelId(-1).isEmpty());
    CHECK(host.getPanel("generator") == generatorPointer);
    CHECK(host.getPanel("routing") == nullptr);

    host.openPanel("routing"); // unknown: nothing happens
    CHECK_FALSE(host.isPanelOpen());
    CHECK(changes == 0);
    host.openPanel("materials");
    CHECK(host.getOpenPanelId() == "materials");
    CHECK(changes == 1);
    host.openPanel("generator"); // replaces the open one
    CHECK(host.getOpenPanelId() == "generator");
    CHECK(changes == 2);
    host.openPanel("generator"); // already open: no change
    CHECK(changes == 2);
    host.closePanel();
    CHECK_FALSE(host.isPanelOpen());
    CHECK(host.getOpenPanelId().isEmpty());
    CHECK(changes == 3);
    host.closePanel();
    CHECK(changes == 3);

    host.setOverlayMode(true);
    CHECK(host.isOverlayMode());
    host.setOverlayMode(false);
    CHECK_FALSE(host.isOverlayMode());
}

namespace
{

/** A window far outside the screen that holds `content` (without it a component has no accessibility handler). */
struct OffscreenWindow
{
    explicit OffscreenWindow(juce::Component& content) : window("NoWave layout test", juce::Colours::black, 0)
    {
        window.setContentNonOwned(&content, true);
        window.setTopLeftPosition(-10000, -10000);
        window.setVisible(true);
    }
    ~OffscreenWindow() { window.clearContentComponent(); }
    juce::DocumentWindow window;
};

/** Clicks a button the way a user does: the click goes through the message queue (Button::triggerClick is asynchronous). */
void click(juce::Button& button)
{
#if NOWAVE_PLUGIN_TEST_CAN_PUMP
    using namespace std::chrono_literals;
    bool clicked = false;
    const auto previous = button.onClick;
    button.onClick = [&clicked, previous]
    {
        if (previous)
            previous();
        clicked = true;
    };
    button.triggerClick();
    const bool arrived = nowave::plugintest::pumpMessagesUntil([&clicked] { return clicked; }, 2000ms);
    button.onClick = previous;
    REQUIRE(arrived);
#else
    static_cast<void>(button);
    SKIP("no message pump for tests on this system");
#endif
}

using nowave::EditorRects;
using nowave::LayoutState;

constexpr int kBar = 232; // BottomControlBar::kBaseHeight, the bar's height without extra rows

struct Config
{
    int width, height;
    bool panel, hint, sources, start;
};

EditorRects layoutOf(const Config& c, int bar = kBar)
{
    LayoutState state;
    state.panelOpen = c.panel;
    state.panelId = c.panel ? 0 : -1;
    state.hintVisible = c.hint;
    state.sourcesExpanded = c.sources;
    state.startScreen = c.start;
    return nowave::computeEditorLayout(juce::Rectangle<int>(0, 0, c.width, c.height), state, bar);
}

std::vector<Config> allConfigs()
{
    std::vector<Config> list;
    for (const auto size : std::array<std::array<int, 2>, 9> { { { 880, 560 }, { 999, 600 }, { 1000, 640 }, { 1020, 700 },
                                                                   { 1199, 700 }, { 1200, 700 }, { 1280, 800 },
                                                                   { 1920, 1200 }, { 3840, 2160 } } })
        for (const bool panel : { false, true })
            for (const bool hint : { false, true })
                for (const bool sources : { false, true })
                    for (const bool start : { false, true })
                        list.push_back({ size[0], size[1], panel, hint, sources, start });
    return list;
}

juce::String describe(const Config& c)
{
    return juce::String(c.width) + "x" + juce::String(c.height) + (c.panel ? " panel" : "") + (c.hint ? " hint" : "")
           + (c.sources ? " sources-asked" : "") + (c.start ? " start-screen" : "");
}
} // namespace

TEST_CASE("Editor layout: no overlap, inside the editor, nothing overlays the 3D view", "[plugin][layout]")
{
    for (const auto& c : allConfigs())
    {
        INFO(describe(c).toStdString());
        const auto r = layoutOf(c);
        const juce::Rectangle<int> bounds(0, 0, c.width, c.height);
        const std::vector<std::pair<const char*, juce::Rectangle<int>>> exclusive {
            { "topBar", r.topBar }, { "rail", r.rail },         { "panel", r.panel },       { "hint", r.hint },
            { "viewport", r.viewport }, { "sources", r.sources }, { "bottomBar", r.bottomBar }
        };
        for (std::size_t a = 0; a < exclusive.size(); ++a)
        {
            if (!exclusive[a].second.isEmpty())
                CHECK(bounds.contains(exclusive[a].second));
            for (std::size_t b = a + 1; b < exclusive.size(); ++b)
                if (!exclusive[a].second.isEmpty() && !exclusive[b].second.isEmpty())
                {
                    INFO(exclusive[a].first << " against " << exclusive[b].first);
                    CHECK_FALSE(exclusive[a].second.intersects(exclusive[b].second));
                }
        }
        CHECK_FALSE(r.panelOverlays);
        if (!r.content.isEmpty())
            for (const auto& inner : { r.hint, r.viewport, r.sources })
                if (!inner.isEmpty())
                    CHECK(r.content.contains(inner));
        // The bar is inside the content of a wide editor; a narrow editor lets it run under the dock.
        if (!r.bottomBar.isEmpty())
            CHECK(r.content.contains(r.bottomBar) == (c.width >= nowave::layout::kPanelOverlayBelowWidth));
        if (!r.sourcesRail.isEmpty())
            CHECK(r.sources.contains(r.sourcesRail));
        // Panel and content are neighbours, the panel never covers the content.
        if (!r.panel.isEmpty() && !r.content.isEmpty())
            CHECK_FALSE(r.panel.intersects(r.content));
    }
}

TEST_CASE("Editor layout: fixed sizes, minimum viewport and controls from 880 x 560 to 3840 x 2160", "[plugin][layout]")
{
    using namespace nowave::layout;
    for (const auto& c : allConfigs())
    {
        if (c.start)
            continue;
        INFO(describe(c).toStdString());
        const auto r = layoutOf(c);
        CHECK(r.topBar.getHeight() == kTopBarHeight);
        CHECK(r.topBar.getWidth() == c.width);
        const bool wide = c.width >= kPanelOverlayBelowWidth;
        CHECK(r.rail.getWidth() == kRailWidth);
        CHECK(r.rail.getY() == kTopBarHeight);
        if (c.panel)
        {
            CHECK(r.panel.getWidth() == kPanelWidth);
            CHECK(r.panel.getHeight() == r.rail.getHeight());
            CHECK(r.panel.getY() == r.rail.getY());
        }
        CHECK(r.viewport.getWidth() >= kMinViewportWidth);
        CHECK(r.viewport.getHeight() >= kMinViewportHeight);
        CHECK(r.bottomBar.getHeight() == kBar);
        CHECK(r.bottomBar.getBottom() == c.height);
        if (wide)
        {
            // The dock runs to the bottom, the bar sits right of it.
            CHECK(r.rail.getBottom() == c.height);
            CHECK(r.bottomBar.getWidth() == r.content.getWidth());
            CHECK(r.bottomBar.getX() == r.content.getX());
        }
        else
        {
            // The bar keeps the full width (also with an open panel), the dock stands on it.
            CHECK(r.rail.getBottom() == r.bottomBar.getY());
            CHECK(r.bottomBar.getX() == 0);
            CHECK(r.bottomBar.getWidth() == c.width);
        }
        if (c.hint)
            CHECK(r.hint.getHeight() >= kMinControlHeight);
        if (!r.sourcesRail.isEmpty())
        {
            CHECK(r.sourcesRail.getWidth() >= kMinControlHeight);
            CHECK(r.sourcesRail.getWidth() == kSourcesIconWidth);
        }
    }
}

TEST_CASE("Editor layout: the sources panel folds into an icon column and is asked back", "[plugin][layout]")
{
    using namespace nowave::layout;
    const auto at = [](int w, int h, bool panel, bool asked) { return layoutOf({ w, h, panel, false, asked, false }); };

    // Wide editor: the panel is there without being asked, the viewport takes the rest.
    auto r = at(1280, 800, false, false);
    CHECK_FALSE(r.sourcesCollapsed);
    CHECK(r.sources.getWidth() == kSourcesWidth);
    CHECK(r.sourcesRail.isEmpty());
    CHECK(r.viewport.getWidth() == 1280 - kRailWidth - kSourcesWidth);
    r = at(1280, 800, true, false);
    CHECK_FALSE(r.sourcesCollapsed);
    CHECK(r.viewport.getWidth() == 1280 - kRailWidth - kPanelWidth - kSourcesWidth);
    CHECK(r.viewport.getX() == kRailWidth + kPanelWidth);

    // At exactly 1000 px with a side panel the viewport would be 300 px: the sources fold, the panel stays.
    r = at(1000, 700, true, false);
    CHECK(r.sourcesCollapsed);
    CHECK(r.sources.getWidth() == kSourcesIconWidth);
    CHECK(r.sourcesRail == r.sources);
    CHECK(r.viewport.getWidth() == 1000 - kRailWidth - kPanelWidth - kSourcesIconWidth);
    r = at(1020, 700, true, false); // 20 px more: the 320 px viewport fits again
    CHECK_FALSE(r.sourcesCollapsed);
    CHECK(r.viewport.getWidth() == kMinViewportWidth);

    // Compact editor (< 1000): an icon column; the panel only on request and only if it fits.
    r = at(880, 560, false, false);
    CHECK(r.sourcesCollapsed);
    CHECK(r.sources == r.sourcesRail);
    CHECK(r.viewport.getWidth() == 880 - kRailWidth - kSourcesIconWidth);
    r = at(880, 560, false, true);
    CHECK_FALSE(r.sourcesCollapsed);
    CHECK(r.sources.getWidth() == kSourcesWidth + kSourcesIconWidth);
    CHECK(r.sourcesRail.getWidth() == kSourcesIconWidth);
    CHECK(r.sourcesRail.getRight() == 880);
    CHECK(r.viewport.getWidth() == 880 - kRailWidth - kSourcesWidth - kSourcesIconWidth);
    r = at(880, 560, true, true); // side panel and sources do not fit together: collapsed
    CHECK(r.sourcesCollapsed);
    CHECK(r.viewport.getWidth() == 880 - kRailWidth - kPanelWidth - kSourcesIconWidth);
    r = at(880, 560, true, false);
    CHECK(r.viewport.getWidth() >= kMinViewportWidth);
}

TEST_CASE("Editor layout: start screen, bar heights and degenerate bounds", "[plugin][layout]")
{
    using namespace nowave::layout;
    // The start screen has the whole content, next to the rail and an open panel.
    auto r = layoutOf({ 1280, 800, false, true, true, true });
    CHECK(r.content == juce::Rectangle<int>(kRailWidth, kTopBarHeight, 1280 - kRailWidth, 800 - kTopBarHeight));
    for (const auto& empty : { r.viewport, r.hint, r.sources, r.sourcesRail, r.bottomBar, r.toolbar })
        CHECK(empty.isEmpty());
    r = layoutOf({ 880, 560, true, false, false, true });
    CHECK(r.content.getX() == kRailWidth + kPanelWidth);
    CHECK(r.content.getRight() == 880);

    // A taller bar takes its height, the viewport gets the rest (never negative).
    r = layoutOf({ 880, 560, false, false, false, false }, kBar + 94);
    CHECK(r.bottomBar.getHeight() == kBar + 94);
    CHECK(r.viewport.getHeight() == 560 - kTopBarHeight - kBar - 94);
    r = layoutOf({ 880, 560, false, false, false, false }, 5000);
    CHECK(r.bottomBar.getHeight() == 560 - kTopBarHeight);
    CHECK(r.viewport.getHeight() == 0);
    r = layoutOf({ 880, 560, false, true, false, false }, -10);
    CHECK(r.bottomBar.getHeight() == 0);

    // Below the minimum size and for empty bounds: smaller rectangles, never negative, all inside.
    for (const auto size : std::array<std::array<int, 2>, 5> { { { 0, 0 }, { 10, 10 }, { 100, 30 }, { 300, 200 }, { 700, 400 } } })
        for (const bool panel : { false, true })
            for (const bool start : { false, true })
            {
                const juce::Rectangle<int> bounds(0, 0, size[0], size[1]);
                LayoutState state;
                state.panelOpen = panel;
                state.startScreen = start;
                state.hintVisible = true;
                state.sourcesExpanded = true;
                const auto rects = nowave::computeEditorLayout(bounds, state, kBar);
                INFO(size[0] << " x " << size[1]);
                for (const auto& rect : { rects.topBar, rects.rail, rects.panel, rects.content, rects.hint, rects.viewport,
                                          rects.toolbar, rects.sources, rects.sourcesRail, rects.bottomBar })
                {
                    CHECK(rect.getWidth() >= 0);
                    CHECK(rect.getHeight() >= 0);
                    if (!rect.isEmpty())
                        CHECK(bounds.contains(rect));
                }
            }

    // Bounds that do not start at the origin move every region with them.
    LayoutState state;
    state.panelOpen = true;
    const auto shifted = nowave::computeEditorLayout(juce::Rectangle<int>(100, 50, 1280, 800), state, kBar);
    const auto origin = nowave::computeEditorLayout(juce::Rectangle<int>(0, 0, 1280, 800), state, kBar);
    CHECK(shifted.viewport == origin.viewport.translated(100, 50));
    CHECK(shifted.panel == origin.panel.translated(100, 50));
}

TEST_CASE("Side panel dock: rail buttons, open panel under its title row, Esc and the close button", "[plugin][layout]")
{
    nowave::SidePanelHost host;
    auto first = std::make_unique<juce::Component>();
    auto* firstPointer = first.get();
    REQUIRE(host.addPanel("generator", "Generator", juce::Path(), std::move(first)));
    REQUIRE(host.addPanel("materials", "Materials", juce::Path(), std::make_unique<juce::Component>()));
    int changes = 0;
    host.onOpenPanelChanged = [&changes] { ++changes; };
    constexpr int railWidth = nowave::layout::kRailWidth;
    constexpr int panelWidth = nowave::layout::kPanelWidth;
    host.setBounds(0, nowave::layout::kTopBarHeight, railWidth + panelWidth, 520);

    auto* generatorButton = host.getRailButton("generator");
    auto* materialsButton = host.getRailButton("materials");
    REQUIRE(generatorButton != nullptr);
    REQUIRE(materialsButton != nullptr);
    CHECK(host.getRailButton("routing") == nullptr);

    SECTION("rail buttons: at least 24 px, inside the rail, one below the other, named and with a tooltip")
    {
        const auto rail = juce::Rectangle<int>(0, 0, railWidth, host.getHeight());
        for (auto* button : { generatorButton, materialsButton })
        {
            CHECK(button->getWidth() >= nowave::layout::kMinControlHeight);
            CHECK(button->getHeight() >= nowave::layout::kMinControlHeight);
            CHECK(rail.contains(button->getBounds()));
            CHECK(button->isVisible());
            CHECK(button->getWantsKeyboardFocus());
        }
        CHECK_FALSE(generatorButton->getBounds().intersects(materialsButton->getBounds()));
        CHECK(generatorButton->getY() < materialsButton->getY());
        CHECK(generatorButton->getName() == "Generator");
        CHECK(dynamic_cast<juce::SettableTooltipClient*>(generatorButton)->getTooltip() == "Generator");
        CHECK(generatorButton->getComponentID() == "generator");
    }

    SECTION("a click opens the panel, a second click closes it, the panel gets the area under the title row")
    {
        CHECK_FALSE(firstPointer->isVisible());
        click(*generatorButton);
        CHECK(host.getOpenPanelId() == "generator");
        CHECK(changes == 1);
        CHECK(firstPointer->isVisible());
        CHECK(firstPointer->getX() == railWidth);
        CHECK(firstPointer->getY() >= nowave::layout::kMinControlHeight); // under the title row
        CHECK(firstPointer->getRight() <= host.getWidth());
        CHECK(firstPointer->getBottom() == host.getHeight());
        CHECK(host.getCloseButton().isVisible());
        CHECK(host.getCloseButton().getHeight() >= nowave::layout::kMinControlHeight);
        CHECK(generatorButton->getToggleState());
        CHECK_FALSE(materialsButton->getToggleState());

        click(*materialsButton); // another panel replaces it
        CHECK(host.getOpenPanelId() == "materials");
        CHECK_FALSE(firstPointer->isVisible());
        CHECK_FALSE(generatorButton->getToggleState());
        CHECK(materialsButton->getToggleState());

        click(*materialsButton);
        CHECK_FALSE(host.isPanelOpen());
        CHECK_FALSE(materialsButton->getToggleState());
        CHECK_FALSE(host.getCloseButton().isVisible());
        CHECK(changes == 3);
    }

    SECTION("Esc and the close button close the open panel, Esc does nothing while it is closed")
    {
        CHECK_FALSE(host.keyPressed(juce::KeyPress(juce::KeyPress::escapeKey)));
        CHECK(changes == 0);
        host.openPanel("generator");
        CHECK(host.keyPressed(juce::KeyPress(juce::KeyPress::escapeKey)));
        CHECK_FALSE(host.isPanelOpen());
        CHECK(changes == 2);
        host.openPanel("generator");
        CHECK_FALSE(host.keyPressed(juce::KeyPress('a')));
        CHECK(host.isPanelOpen());
        click(host.getCloseButton());
        CHECK_FALSE(host.isPanelOpen());
    }

    SECTION("accessibility: the rail buttons are buttons that report their state, the panel is named")
    {
        OffscreenWindow window(host);
        REQUIRE(generatorButton->getAccessibilityHandler() != nullptr);
        CHECK(generatorButton->getAccessibilityHandler()->getRole() == juce::AccessibilityRole::button);
        CHECK(generatorButton->getAccessibilityHandler()->getTitle() == "Generator");
        CHECK(generatorButton->getAccessibilityHandler()->getCurrentState().isCheckable());
        CHECK_FALSE(generatorButton->getAccessibilityHandler()->getCurrentState().isChecked());
        host.openPanel("generator");
        CHECK(generatorButton->getAccessibilityHandler()->getCurrentState().isChecked());
        CHECK_FALSE(materialsButton->getAccessibilityHandler()->getCurrentState().isChecked());
        REQUIRE(host.getCloseButton().getAccessibilityHandler() != nullptr);
        CHECK(host.getCloseButton().getAccessibilityHandler()->getTitle() == "Close Generator");
    }

    SECTION("Tab goes from the rail buttons into the open panel")
    {
        juce::TextEditor field;
        firstPointer->addAndMakeVisible(field);
        firstPointer->setBounds(railWidth, 60, panelWidth, 200);
        field.setBounds(8, 8, 200, 24);
        host.openPanel("generator");
        std::unique_ptr<juce::ComponentTraverser> traverser(host.createFocusTraverser());
        REQUIRE(traverser != nullptr);
        auto* current = static_cast<juce::Component*>(generatorButton);
        std::vector<juce::Component*> order;
        for (int i = 0; i < 8 && current != nullptr; ++i)
        {
            current = traverser->getNextComponent(current);
            if (current == nullptr || std::find(order.begin(), order.end(), current) != order.end())
                break;
            order.push_back(current);
        }
        CHECK(std::find(order.begin(), order.end(), static_cast<juce::Component*>(&field)) != order.end());
        CHECK(std::find(order.begin(), order.end(), static_cast<juce::Component*>(materialsButton)) != order.end());
    }

    SECTION("a refused panel leaves the rail alone")
    {
        CHECK_FALSE(host.addPanel("generator", "Again", juce::Path(), std::make_unique<juce::Component>()));
        CHECK(host.getNumPanels() == 2);
    }
}

TEST_CASE("Side panel dock: the focus returns to the rail button when the panel closes from inside", "[plugin][layout]")
{
#if !NOWAVE_PLUGIN_TEST_CAN_PUMP
    SKIP("no window focus for tests on this system");
#else
    nowave::SidePanelHost host;
    juce::TextEditor field; // declared after the host: it is gone before the panel that holds it
    auto content = std::make_unique<juce::Component>();
    content->addAndMakeVisible(field);
    content->setWantsKeyboardFocus(true);
    auto* contentPointer = content.get();
    REQUIRE(host.addPanel("generator", "Generator", juce::Path(), std::move(content)));
    host.setSize(nowave::layout::kRailWidth + nowave::layout::kPanelWidth, 520);

    juce::DocumentWindow window("NoWave dock test", juce::Colours::black, 0);
    window.setContentNonOwned(&host, true);
    window.setTopLeftPosition(-10000, -10000);
    window.setVisible(true);
    struct Release { juce::DocumentWindow& w; ~Release() { w.clearContentComponent(); } } release { window };

    host.openPanel("generator");
    field.setBounds(8, 8, 200, 24);
    field.grabKeyboardFocus();
    if (!field.hasKeyboardFocus(true))
        SKIP("the test window cannot take the keyboard focus here");
    REQUIRE(contentPointer->isParentOf(juce::Component::getCurrentlyFocusedComponent()));

    // Esc, pressed with the focus in the panel (a TextEditor passes Esc up to its parents).
    REQUIRE(host.keyPressed(juce::KeyPress(juce::KeyPress::escapeKey)));
    CHECK_FALSE(host.isPanelOpen());
    CHECK(host.getRailButton("generator")->hasKeyboardFocus(false));

    // The close button, with the focus on it.
    host.openPanel("generator");
    host.getCloseButton().grabKeyboardFocus();
    REQUIRE(host.getCloseButton().hasKeyboardFocus(false));
    click(host.getCloseButton());
    CHECK_FALSE(host.isPanelOpen());
    CHECK(host.getRailButton("generator")->hasKeyboardFocus(false));
#endif
}

// === Layout gallery (hidden): entwurf/layout-*.png ====================================================================

TEST_CASE("Layout gallery: start screen and studio at 880 x 560, 1280 x 800 and 1920 x 1200, panels open and closed",
          "[.ui-gallery][layout]")
{
    struct Shot
    {
        const char* name;
        int width, height;
        bool room;
        const char* panel; // "" = closed
        float scale;
    };
    const std::array<Shot, 12> shots { {
        { "layout-start-880x560", 880, 560, false, "", 1.0f },
        { "layout-start-1280x800", 1280, 800, false, "", 1.0f },
        { "layout-start-1280x800-2x", 1280, 800, false, "", 2.0f },
        { "layout-start-panel-880x560", 880, 560, false, "generator", 1.0f },
        { "layout-room-880x560", 880, 560, true, "", 1.0f },
        { "layout-room-1280x800", 1280, 800, true, "", 1.0f },
        { "layout-room-1920x1200", 1920, 1200, true, "", 1.0f },
        { "layout-room-panel-880x560", 880, 560, true, "generator", 1.0f },
        { "layout-room-panel-1280x800", 1280, 800, true, "materials", 1.0f },
        { "layout-room-panel-1000x700", 1000, 700, true, "generator", 1.0f },
        { "layout-room-1280x800-2x", 1280, 800, true, "", 2.0f },
        { "layout-room-3840x2160", 3840, 2160, true, "", 1.0f },
    } };
    for (const auto& shot : shots)
    {
        NoWaveAudioProcessor processor;
        processor.setDevice(nowave::DeviceId::cpu());
        if (shot.room)
            REQUIRE(processor.loadRoomPreset(nowave::RoomPresetId::Studio).wasOk());
        NoWaveAudioProcessorEditor editor(processor);
        editor.setSize(shot.width, shot.height);
        if (juce::String(shot.panel).isNotEmpty())
            editor.getSidePanels().openPanel(shot.panel);
        const auto file = nowave::plugintest::writeSnapshot(editor, shot.name, shot.scale);
        INFO(shot.name);
        CHECK(file != juce::File());
        const auto image = juce::ImageFileFormat::loadFrom(file);
        CHECK(image.getWidth() == static_cast<int>(static_cast<float>(shot.width) * shot.scale));
        CHECK(image.getHeight() == static_cast<int>(static_cast<float>(shot.height) * shot.scale));
    }
}
