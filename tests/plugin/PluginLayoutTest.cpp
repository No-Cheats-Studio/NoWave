// Editor layout and side panel dock (phase-5 plan 3.2/3.3, label layout). P5-01 registers the file
// with the contract of the frozen interfaces (ui/EditorLayout.h, ui/SidePanelHost.h) that every
// implementation must keep; P5-08a adds the breakpoints, minimum sizes and overlap checks.

#include "ui/EditorLayout.h"
#include "ui/SidePanelHost.h"

#include <juce_gui_basics/juce_gui_basics.h>

#include <catch2/catch_test_macros.hpp>

#include <array>
#include <memory>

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
