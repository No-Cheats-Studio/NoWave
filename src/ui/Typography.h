// Typography of the No Cheats design system (phase-5 plan 3.1; interface from P5-01, implemented in P5-05).
// Three roles after tokens.css (P5-Q1):
//   text()    body text in the system font (Windows "Segoe UI Variable Text", else "Segoe UI";
//             macOS and Linux the JUCE default sans-serif font);
//   display() brand and headings in Space Grotesk (500, 700; the static release has no 600,
//             P5-03), bundled through ui/FontData.h;
//   mono()    values in JetBrains Mono (400, 500) with tabular figures, bundled as well.
// Without bundled data (the font stub, e.g. in nowave-cli and its tests) display() and mono()
// fall back to the system font, so every caller always gets a usable font.
//
// Sizes are in logical pixels (the type scale of tokens.css runs from 11 to 40 px, token::size* in
// ui/Palette.h); HiDPI is the host's and JUCE's job. text() and display() apply the tracking of
// tokens.css for the size (large type tight, small type open); mono() does not (monospaced).
//
// The embedded typefaces are created once and shared through a juce::SharedResourcePointer. The
// NoCheatsLookAndFeel holds one reference while the editor is open; without a holder the typefaces
// are rebuilt per call (correct, only slower). text() resolves the system family once. Medium maps
// to the "Semibold" (else "Medium") style of the system family if it has one, else to regular.
//
// Threads: message thread (fonts are created for painting). Errors: none, see the fallback above.
#pragma once

#include <juce_graphics/juce_graphics.h>

namespace nowave::typography
{
/** Font weights the design system uses (CSS numbers 400, 500, 700; tokens.css 600 maps to 700). */
enum class Weight
{
    regular, // 400
    medium,  // 500
    bold     // 700
};

/** Body text in the system font. */
juce::Font text(float size, Weight weight = Weight::regular);
/** Brand and headings (Space Grotesk 500/700; regular maps to medium). */
juce::Font display(float size, Weight weight = Weight::medium);
/** Values (JetBrains Mono 400/500; bold maps to medium). */
juce::Font mono(float size, Weight weight = Weight::regular);
} // namespace nowave::typography
