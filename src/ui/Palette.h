#pragma once

#include <cstdint>
#include <glm/vec3.hpp>
#include <juce_graphics/juce_graphics.h>

// Colours and measures of the UI and the 3D view (0xAARRGGBB).
//
// Two layers (phase-5 plan 2.2, 3.1, P5-05):
//   nowave::token::*   the design system "No Cheats": the values of tokens.css, each with its token
//                      name in the comment (`// --bg`). tokens.css itself is not in this repository
//                      (P5-Q14, it holds internal notes); tests/plugin/PluginLookAndFeelTest.cpp pins
//                      every value against a table, and a local script compares both tables with the
//                      file. Where the design system has no token, the NoWave extension below says so
//                      (group colours, P5-Q13; domain colours).
//   nowave::palette::* the names of the code before phase 5. Their colours are aliases of tokens (or
//                      domain colours); they stay until P5-14 so that the other packages compile,
//                      P5-14 checks that no alias is used any more and deletes them.
//
// Colour literals belong here and nowhere else (plan invariant 9). Threads: constants only.
namespace nowave::token
{
// --- Surfaces, back to front --------------------------------------------------------------------
constexpr uint32_t bg = 0xff101216;            // --bg
constexpr uint32_t panelDeep = 0xff0b0d10;     // --panel-deep
constexpr uint32_t panel = 0xff181b21;         // --panel
constexpr uint32_t panelElevated = 0xff20242b; // --panel-elevated
constexpr uint32_t surface3 = 0xff2a2f37;      // --surface-3 (selected segment, menu hover; no --text-dim on it)

// --- Borders ------------------------------------------------------------------------------------
constexpr uint32_t borderSoft = 0xff262a31;   // --border-soft
constexpr uint32_t border = 0xff323741;       // --border
constexpr uint32_t borderStrong = 0xff69707e; // --border-strong (edge of a control, >= 3:1)

// --- Text ---------------------------------------------------------------------------------------
constexpr uint32_t textPrimary = 0xfff1f3f6;   // --text-primary
constexpr uint32_t textSecondary = 0xffb6bcc7; // --text-secondary
constexpr uint32_t textDim = 0xff8e95a2;       // --text-dim (not on --surface-3 and --fill-2)

// --- Accents ------------------------------------------------------------------------------------
constexpr uint32_t accent = 0xff6aa8ff;            // --accent (links, active icons, focus ring)
constexpr uint32_t onAccent = 0xff0d1117;          // --on-accent (text on a filled --accent)
constexpr uint32_t accentSoft = 0x296aa8ff;        // --accent-soft (rgba 106,168,255,0.16)
constexpr uint32_t accentFill = 0xff2262d6;        // --accent-fill (primary button)
constexpr uint32_t accentFillHover = 0xff2668df;   // --accent-fill-hover
constexpr uint32_t accentFillPressed = 0xff1c56c4; // --accent-fill-pressed
constexpr uint32_t onAccentFill = 0xffffffff;      // --on-accent-fill
constexpr uint32_t accentTeal = 0xff22d3ee;        // --accent-teal (meters and waveforms only)
constexpr uint32_t accentRed = 0xffe85d4d;         // --accent-red (recording and peak only)
constexpr uint32_t accentYellow = 0xfff2c14e;      // --accent-yellow

// --- Status -------------------------------------------------------------------------------------
constexpr uint32_t success = 0xff3ccf6e;      // --success
constexpr uint32_t warning = 0xfff2c14e;      // --warning (= --accent-yellow)
constexpr uint32_t danger = 0xffff6b5e;       // --danger (error text)
constexpr uint32_t dangerFill = 0xffc9372c;   // --danger-fill
constexpr uint32_t onDangerFill = 0xffffffff; // --on-danger-fill

// --- Fills and hairlines (white with alpha; judge them over a concrete surface) -----------------
constexpr uint32_t separator = 0x14ffffff; // --separator (rgba 255,255,255,0.08)
constexpr uint32_t fill1 = 0x0fffffff;     // --fill-1 (0.06: row hover)
constexpr uint32_t fill2 = 0x1affffff;     // --fill-2 (0.10: secondary button, selected entry)
constexpr uint32_t fill3 = 0x24ffffff;     // --fill-3 (0.14: pressed)
constexpr uint32_t fieldBg = panelDeep;    // --field-bg
constexpr uint32_t fieldBorder = borderStrong; // --field-border
constexpr uint32_t focusRing = accent;     // --focus-ring
constexpr uint32_t scrim = 0x99080a10;     // --scrim (rgba 8,10,16,0.6)

// --- Geometry (px, logical) ---------------------------------------------------------------------
constexpr float radiusS = 8.0f;  // --radius-s (buttons, fields)
constexpr float radiusM = 12.0f; // --radius-m (cards, groups, popovers)
constexpr float radiusL = 16.0f; // --radius-l (dialogs, sheets)
constexpr int space1 = 4;        // --space-1 (4 px grid)
constexpr int space2 = 8;        // --space-2
constexpr int space3 = 12;       // --space-3
constexpr int space4 = 16;       // --space-4
constexpr int space5 = 20;       // --space-5
constexpr int space6 = 24;       // --space-6
constexpr int space8 = 32;       // --space-8
constexpr int space10 = 40;      // --space-10
constexpr int space12 = 48;      // --space-12
constexpr int space16 = 64;      // --space-16
constexpr int controlHeightS = 24; // --control-h-s (editors, tables)
constexpr int controlHeightM = 32; // --control-h-m
constexpr int controlHeightL = 40; // --control-h-l
constexpr int toolbarHeight = 52;  // --toolbar-h (the web value; the editor top bar is 40, plan 3.3)
constexpr int dockRailWidth = 60;  // --dock-rail-w
constexpr int dockPanelWidth = 340; // --dock-panel-w
constexpr float borderWidth = 1.0f;     // --border-width
constexpr float focusRingWidth = 2.0f;  // --focus-ring-width
constexpr float focusRingOffset = 2.0f; // --focus-ring-offset

// --- Type scale (px; line height and tracking of tokens.css are not applied by JUCE fonts) ------
constexpr float sizeDisplay = 40.0f;  // --size-display (brand lines)
constexpr float sizeTitle1 = 28.0f;   // --size-title-1
constexpr float sizeTitle2 = 22.0f;   // --size-title-2
constexpr float sizeTitle3 = 18.0f;   // --size-title-3
constexpr float sizeHeadline = 15.0f; // --size-headline
constexpr float sizeBody = 14.0f;     // --size-body
constexpr float sizeCallout = 13.0f;  // --size-callout
constexpr float sizeFootnote = 12.0f; // --size-footnote
constexpr float sizeCaption = 11.0f;  // --size-caption (smallest step)

// --- Motion (ms; reduced-motion is the host's concern, sliders never animate) -------------------
constexpr int durFastMs = 120; // --dur-fast
constexpr int durBaseMs = 200; // --dur-base
constexpr int durSlowMs = 320; // --dur-slow

// --- NoWave extension: group colours (P5-Q13; not part of tokens.css) ----------------------------
// Source, sidechains 1..3 and receiver in the 3D view and in the source list. Each is checked
// against --bg (contrast >= 3) in PluginLookAndFeelTest. Sidechain 1 is lime (P4-09, P4-07-E2): the
// former sky blue sat too close to the receiver cyan.
constexpr uint32_t groupSource = 0xfff97316;     // group-source
constexpr uint32_t groupSidechain1 = 0xffa3e635; // group-sidechain-1
constexpr uint32_t groupSidechain2 = 0xffa78bfa; // group-sidechain-2
constexpr uint32_t groupSidechain3 = 0xfff87171; // group-sidechain-3
constexpr uint32_t groupReceiver = 0xff22d3ee;   // group-receiver (= --accent-teal)

// --- NoWave extension: domain colours -----------------------------------------------------------
constexpr uint32_t groupSourceAlt = 0xfffb923c;           // right channel of the PA speakers (lighter orange)
constexpr uint32_t groupSourceDirection = 0xfffcd34d;     // direction line of a source
constexpr uint32_t groupReceiverAlt = 0xff3b82f6;         // right PA microphone marker
constexpr uint32_t groupReceiverDirection = 0xffa5f3fc;   // direction line of a receiver
constexpr uint32_t groupReceiverDirectionAlt = 0xff7dd3fc; // right PA microphone direction
constexpr uint32_t selection = warning;     // the selected piece of furniture in edit mode
constexpr uint32_t roomWireframe = accent;  // room wireframe (drawn at alpha 0.45)
// Sound level colour scale, quietest to loudest (the 3D cloud and its legend): deep blue, blue,
// green, yellow, red from tokens (pressed fill, accent, success, warning, danger).
constexpr uint32_t levelRamp[5] { accentFillPressed, accent, success, warning, danger };
} // namespace nowave::token

namespace nowave::palette
{
// Aliases of the names used before phase 5 (P5-14 deletes them once nothing uses them).
namespace argb
{
constexpr uint32_t background = token::bg;
constexpr uint32_t panel = token::panel;
constexpr uint32_t surface = token::panel;
constexpr uint32_t surfaceRaised = token::panelElevated;
constexpr uint32_t surfaceActive = token::surface3;
constexpr uint32_t viewportButton = token::panelElevated;
constexpr uint32_t dropHighlight = token::accentSoft;
constexpr uint32_t field = token::fieldBg;
constexpr uint32_t fieldOutline = token::fieldBorder;
constexpr uint32_t divider = token::borderSoft;
constexpr uint32_t border = token::border;
constexpr uint32_t overlay = token::scrim;

constexpr uint32_t textStrong = token::textPrimary;
constexpr uint32_t text = token::textPrimary;
constexpr uint32_t textLabel = token::textSecondary;
constexpr uint32_t textMuted = token::textSecondary;
constexpr uint32_t textSubtle = token::textDim;

constexpr uint32_t source = token::groupSource;
constexpr uint32_t sourceAlt = token::groupSourceAlt;
constexpr uint32_t sourceDirection = token::groupSourceDirection;
constexpr uint32_t receiver = token::groupReceiver;
constexpr uint32_t receiverAlt = token::groupReceiverAlt;
constexpr uint32_t receiverDirection = token::groupReceiverDirection;
constexpr uint32_t receiverDirectionAlt = token::groupReceiverDirectionAlt;
constexpr uint32_t accentSky = token::accent;
constexpr uint32_t accentViolet = token::groupSidechain2;
constexpr uint32_t error = token::danger;

constexpr uint32_t roomWireframe = token::roomWireframe;
constexpr uint32_t rayPath = receiver;

// 3D models (P4-07): the parts of tint (1, 1, 1, 1) of a source model and its direction line take
// the colour of its source group (main input, sidechains 1..3; the marker colours since P3-12),
// receiver models and their lines take `receiver`. kMaxSourceGroups (EmitterLayout.h) is 4.
constexpr uint32_t sourceGroupLime = token::groupSidechain1;
constexpr uint32_t sourceGroups[4] { token::groupSource, token::groupSidechain1, token::groupSidechain2,
                                     token::groupSidechain3 };
constexpr uint32_t selection = token::selection; // the selected piece of furniture in edit mode
constexpr uint32_t warning = token::warning;     // the hint line of the editor (F13a)

// Sound level colour scale, quietest to loudest (shared by the 3D cloud and its legend).
constexpr uint32_t levelRamp[5] { token::levelRamp[0], token::levelRamp[1], token::levelRamp[2],
                                  token::levelRamp[3], token::levelRamp[4] };
} // namespace argb

// Level range mapped onto the colour scale (dB, amplitude based).
constexpr float kLevelFloorDb = -60.0f;
constexpr float kLevelCeilingDb = 0.0f;

inline const juce::Colour background { argb::background };
inline const juce::Colour panel { argb::panel };
inline const juce::Colour surface { argb::surface };
inline const juce::Colour surfaceRaised { argb::surfaceRaised };
inline const juce::Colour surfaceActive { argb::surfaceActive };
inline const juce::Colour viewportButton { argb::viewportButton };
inline const juce::Colour dropHighlight { argb::dropHighlight };
inline const juce::Colour field { argb::field };
inline const juce::Colour fieldOutline { argb::fieldOutline };
inline const juce::Colour divider { argb::divider };
inline const juce::Colour border { argb::border };
inline const juce::Colour overlay { argb::overlay };

inline const juce::Colour textStrong { argb::textStrong };
inline const juce::Colour text { argb::text };
inline const juce::Colour textLabel { argb::textLabel };
inline const juce::Colour textMuted { argb::textMuted };
inline const juce::Colour textSubtle { argb::textSubtle };

inline const juce::Colour source { argb::source };
inline const juce::Colour sourceAlt { argb::sourceAlt };
inline const juce::Colour receiver { argb::receiver };
inline const juce::Colour accentSky { argb::accentSky };
inline const juce::Colour receiverDirectionAlt { argb::receiverDirectionAlt };
inline const juce::Colour accentViolet { argb::accentViolet };
inline const juce::Colour error { argb::error };
inline const juce::Colour selection { argb::selection };
inline const juce::Colour warning { argb::warning };

// Linear 0..1 RGB for OpenGL uniforms.
constexpr glm::vec3 rgb(uint32_t colour) noexcept
{
    return { static_cast<float>((colour >> 16) & 0xff) / 255.0f,
             static_cast<float>((colour >> 8) & 0xff) / 255.0f,
             static_cast<float>(colour & 0xff) / 255.0f };
}

// Colour on the level ramp for t in 0..1 (0 = quietest).
inline juce::Colour levelColour(float t) noexcept
{
    constexpr int stops = 5;
    const float scaled = juce::jlimit(0.0f, 1.0f, t) * static_cast<float>(stops - 1);
    const int index = juce::jmin(static_cast<int>(scaled), stops - 2);
    return juce::Colour(argb::levelRamp[index])
        .interpolatedWith(juce::Colour(argb::levelRamp[index + 1]),
                          scaled - static_cast<float>(index));
}
} // namespace nowave::palette
