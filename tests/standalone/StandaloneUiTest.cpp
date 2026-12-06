// Standalone UI: input muted banner (F12a part C) and routing side panel (phase-5 plan P5-13,
// label standalone). P5-01 registers the file with the stubs' construction; P5-13 adds the banner
// visibility, "Unmute", the menu tick and the routing panel checks.

#include "standalone/InputMutedBanner.h"
#include "standalone/RoutingPanel.h"
#include "standalone/StandaloneHost.h"

#include <catch2/catch_test_macros.hpp>

TEST_CASE("Standalone UI: banner and routing panel are created on a host without an audio device",
          "[standalone]")
{
    nowave::standalone::StandaloneHost host;
    {
        nowave::standalone::InputMutedBanner banner(host);
        nowave::standalone::RoutingPanel routing(host);
        banner.setSize(800, 32);
        routing.setSize(340, 420);
        CHECK(host.isInputMuted()); // creating them changes nothing
    }
    CHECK(host.isInputMuted());
}
