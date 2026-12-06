// LookAndFeel, typography and font data of the No Cheats design system (phase-5 plan 3.1, label
// lookandfeel). P5-01 registered the file with the contract of the stubs and of the font data seam;
// P5-05 adds the token pin tables, the contrast checks, the typefaces, the drawing checks of every
// override and the widget gallery [.ui-gallery] (entwurf/galerie-1x.png and galerie-2x.png).
//
// The pin tables (colours and measures) are a second copy of tokens.css on purpose: Palette.h must
// not drift from the design system (P5-Q14: the file itself is not in this repository). A local
// script (p505_tokens.py, not in the repository) compares both tables and Palette.h with tokens.css;
// keep every pin on one line in the form  { "--token", nowave::token::name, value },  for it.

#include "PluginTestSupport.h"

#include "ui/FontData.h"
#include "ui/NoCheatsLookAndFeel.h"
#include "ui/Palette.h"
#include "ui/Typography.h"

#include <juce_gui_basics/juce_gui_basics.h>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <initializer_list>
#include <span>
#include <string>

namespace nowave::typography::detail
{
// Defined in Typography.cpp, deliberately not in the frozen header (see there).
std::array<juce::Typeface::Ptr, 6> loadEmbedded(std::span<const nowave::EmbeddedFont> fonts);
} // namespace nowave::typography::detail

namespace
{
namespace tk = nowave::token;
using nowave::NoCheatsLookAndFeel;
using State = NoCheatsLookAndFeel::WidgetState;

// --- Pin tables -------------------------------------------------------------------------------------

struct ColourPin
{
    const char* token;
    std::uint32_t actual;
    std::uint32_t expected;
};

// Values of tokens.css (sha256 fe618a57..., 555 lines). Alpha tokens: rgba alpha rounded to 8 bits.
const ColourPin kTokenColourPins[] = {
    { "--bg", tk::bg, 0xff101216u },
    { "--panel-deep", tk::panelDeep, 0xff0b0d10u },
    { "--panel", tk::panel, 0xff181b21u },
    { "--panel-elevated", tk::panelElevated, 0xff20242bu },
    { "--surface-3", tk::surface3, 0xff2a2f37u },
    { "--border-soft", tk::borderSoft, 0xff262a31u },
    { "--border", tk::border, 0xff323741u },
    { "--border-strong", tk::borderStrong, 0xff69707eu },
    { "--text-primary", tk::textPrimary, 0xfff1f3f6u },
    { "--text-secondary", tk::textSecondary, 0xffb6bcc7u },
    { "--text-dim", tk::textDim, 0xff8e95a2u },
    { "--accent", tk::accent, 0xff6aa8ffu },
    { "--on-accent", tk::onAccent, 0xff0d1117u },
    { "--accent-soft", tk::accentSoft, 0x296aa8ffu },
    { "--accent-fill", tk::accentFill, 0xff2262d6u },
    { "--accent-fill-hover", tk::accentFillHover, 0xff2668dfu },
    { "--accent-fill-pressed", tk::accentFillPressed, 0xff1c56c4u },
    { "--on-accent-fill", tk::onAccentFill, 0xffffffffu },
    { "--accent-teal", tk::accentTeal, 0xff22d3eeu },
    { "--accent-red", tk::accentRed, 0xffe85d4du },
    { "--accent-yellow", tk::accentYellow, 0xfff2c14eu },
    { "--success", tk::success, 0xff3ccf6eu },
    { "--warning", tk::warning, 0xfff2c14eu },
    { "--danger", tk::danger, 0xffff6b5eu },
    { "--danger-fill", tk::dangerFill, 0xffc9372cu },
    { "--on-danger-fill", tk::onDangerFill, 0xffffffffu },
    { "--separator", tk::separator, 0x14ffffffu },
    { "--fill-1", tk::fill1, 0x0fffffffu },
    { "--fill-2", tk::fill2, 0x1affffffu },
    { "--fill-3", tk::fill3, 0x24ffffffu },
    { "--field-bg", tk::fieldBg, 0xff0b0d10u },
    { "--field-border", tk::fieldBorder, 0xff69707eu },
    { "--focus-ring", tk::focusRing, 0xff6aa8ffu },
    { "--scrim", tk::scrim, 0x99080a10u },
};

struct NumberPin
{
    const char* token;
    double actual;
    double expected; // px (rem * 16 for the type scale), ms for the durations
};

const NumberPin kTokenNumberPins[] = {
    { "--radius-s", static_cast<double>(tk::radiusS), 8.0 },
    { "--radius-m", static_cast<double>(tk::radiusM), 12.0 },
    { "--radius-l", static_cast<double>(tk::radiusL), 16.0 },
    { "--space-1", static_cast<double>(tk::space1), 4.0 },
    { "--space-2", static_cast<double>(tk::space2), 8.0 },
    { "--space-3", static_cast<double>(tk::space3), 12.0 },
    { "--space-4", static_cast<double>(tk::space4), 16.0 },
    { "--space-5", static_cast<double>(tk::space5), 20.0 },
    { "--space-6", static_cast<double>(tk::space6), 24.0 },
    { "--space-8", static_cast<double>(tk::space8), 32.0 },
    { "--space-10", static_cast<double>(tk::space10), 40.0 },
    { "--space-12", static_cast<double>(tk::space12), 48.0 },
    { "--space-16", static_cast<double>(tk::space16), 64.0 },
    { "--control-h-s", static_cast<double>(tk::controlHeightS), 24.0 },
    { "--control-h-m", static_cast<double>(tk::controlHeightM), 32.0 },
    { "--control-h-l", static_cast<double>(tk::controlHeightL), 40.0 },
    { "--toolbar-h", static_cast<double>(tk::toolbarHeight), 52.0 },
    { "--dock-rail-w", static_cast<double>(tk::dockRailWidth), 60.0 },
    { "--dock-panel-w", static_cast<double>(tk::dockPanelWidth), 340.0 },
    { "--border-width", static_cast<double>(tk::borderWidth), 1.0 },
    { "--focus-ring-width", static_cast<double>(tk::focusRingWidth), 2.0 },
    { "--focus-ring-offset", static_cast<double>(tk::focusRingOffset), 2.0 },
    { "--size-display", static_cast<double>(tk::sizeDisplay), 40.0 },
    { "--size-title-1", static_cast<double>(tk::sizeTitle1), 28.0 },
    { "--size-title-2", static_cast<double>(tk::sizeTitle2), 22.0 },
    { "--size-title-3", static_cast<double>(tk::sizeTitle3), 18.0 },
    { "--size-headline", static_cast<double>(tk::sizeHeadline), 15.0 },
    { "--size-body", static_cast<double>(tk::sizeBody), 14.0 },
    { "--size-callout", static_cast<double>(tk::sizeCallout), 13.0 },
    { "--size-footnote", static_cast<double>(tk::sizeFootnote), 12.0 },
    { "--size-caption", static_cast<double>(tk::sizeCaption), 11.0 },
    { "--dur-fast", static_cast<double>(tk::durFastMs), 120.0 },
    { "--dur-base", static_cast<double>(tk::durBaseMs), 200.0 },
    { "--dur-slow", static_cast<double>(tk::durSlowMs), 320.0 },
};

// NoWave extension (P5-Q13): no tokens.css counterpart, so the script does not read this table.
const ColourPin kGroupColourPins[] = {
    { "group-source", tk::groupSource, 0xfff97316u },
    { "group-sidechain-1", tk::groupSidechain1, 0xffa3e635u },
    { "group-sidechain-2", tk::groupSidechain2, 0xffa78bfau },
    { "group-sidechain-3", tk::groupSidechain3, 0xfff87171u },
    { "group-receiver", tk::groupReceiver, 0xff22d3eeu },
};

// --- Contrast -------------------------------------------------------------------------------------

double linearChannel(std::uint8_t value) noexcept
{
    const double c = static_cast<double>(value) / 255.0;
    return c <= 0.03928 ? c / 12.92 : std::pow((c + 0.055) / 1.055, 2.4);
}

double luminance(juce::Colour colour) noexcept
{
    return 0.2126 * linearChannel(colour.getRed()) + 0.7152 * linearChannel(colour.getGreen())
           + 0.0722 * linearChannel(colour.getBlue());
}

// WCAG 2.1 contrast ratio of `foreground` on an opaque `background`; a translucent foreground is
// composited over the background first.
double contrast(std::uint32_t foreground, std::uint32_t background) noexcept
{
    const juce::Colour back(background);
    const auto front = back.overlaidWith(juce::Colour(foreground));
    const double a = luminance(front);
    const double b = luminance(back);
    return (std::max(a, b) + 0.05) / (std::min(a, b) + 0.05);
}

// The surface a translucent fill sits on, composited into an opaque colour.
std::uint32_t composite(std::uint32_t fill, std::uint32_t surface) noexcept
{
    return juce::Colour(surface).overlaidWith(juce::Colour(fill)).getARGB();
}

// --- Drawing helpers ----------------------------------------------------------------------------------

juce::Image paintOnto(int width, int height, std::uint32_t background, const std::function<void(juce::Graphics&)>& draw)
{
    juce::Image image(juce::Image::ARGB, width, height, true);
    juce::Graphics g(image);
    g.fillAll(juce::Colour(background));
    draw(g);
    return image;
}

juce::Colour pixel(const juce::Image& image, int x, int y)
{
    return image.getPixelAt(x, y);
}

// Pixels equal up to one step per channel (anti-aliasing never touches the points we probe).
bool closeTo(juce::Colour a, std::uint32_t b, int tolerance = 1)
{
    const juce::Colour other(b);
    return std::abs(a.getRed() - other.getRed()) <= tolerance && std::abs(a.getGreen() - other.getGreen()) <= tolerance
           && std::abs(a.getBlue() - other.getBlue()) <= tolerance;
}

// --- Gallery -----------------------------------------------------------------------------------------------

class Gallery final : public juce::Component
{
public:
    static constexpr int kWidth = 1040;
    static constexpr int kHeight = 940;

    Gallery()
    {
        setSize(kWidth, kHeight);

        primary.setButtonText("Generate");
        secondaryOff.setButtonText("Preview");
        secondaryOff.setClickingTogglesState(true);
        secondaryOn.setButtonText("Preview");
        secondaryOn.setClickingTogglesState(true);
        secondaryOn.setToggleState(true, juce::dontSendNotification);
        danger.setButtonText("Delete");
        danger.setColour(juce::TextButton::buttonColourId, juce::Colour(tk::dangerFill));
        primaryDisabled.setButtonText("Generate");
        primaryDisabled.setEnabled(false);

        switchOn.setButtonText("Furniture");
        switchOn.setToggleState(true, juce::dontSendNotification);
        switchOff.setButtonText("Edit");
        switchDisabled.setButtonText("Muted");
        switchDisabled.setEnabled(false);
        radioA.setButtonText("Mono");
        radioA.setRadioGroupId(7);
        radioA.setToggleState(true, juce::dontSendNotification);
        radioB.setButtonText("Stereo");
        radioB.setRadioGroupId(7);

        combo.addItemList({ "Studio", "Concert hall", "Glass atrium" }, 1);
        combo.setSelectedId(1, juce::dontSendNotification);
        comboDisabled.addItemList({ "Studio" }, 1);
        comboDisabled.setSelectedId(1, juce::dontSendNotification);
        comboDisabled.setEnabled(false);
        for (auto* field : { &editor, &editorDisabled })
        {
            field->setFont(nowave::typography::text(tk::sizeCallout));
            field->setIndents(tk::space2, (tk::controlHeightM - static_cast<int>(tk::sizeCallout) - 4) / 2);
        }
        editor.setText("Living room", false);
        editorDisabled.setText("Locked", false);
        editorDisabled.setEnabled(false);

        linear.setSliderStyle(juce::Slider::LinearHorizontal);
        linear.setTextBoxStyle(juce::Slider::NoTextBox, false, 0, 0);
        linear.setRange(0.0, 1.0);
        linear.setValue(0.35, juce::dontSendNotification);
        vertical.setSliderStyle(juce::Slider::LinearVertical);
        vertical.setTextBoxStyle(juce::Slider::NoTextBox, false, 0, 0);
        vertical.setRange(0.0, 1.0);
        vertical.setValue(0.6, juce::dontSendNotification);
        rotary.setSliderStyle(juce::Slider::RotaryHorizontalVerticalDrag);
        rotary.setTextBoxStyle(juce::Slider::TextBoxBelow, false, 64, 18);
        rotary.setRange(-24.0, 24.0, 0.1);
        rotary.setValue(-6.5, juce::dontSendNotification);
        rotary.setTextValueSuffix(" dB");
        linearDisabled.setSliderStyle(juce::Slider::LinearHorizontal);
        linearDisabled.setTextBoxStyle(juce::Slider::NoTextBox, false, 0, 0);
        linearDisabled.setRange(0.0, 1.0);
        linearDisabled.setValue(0.35, juce::dontSendNotification);
        linearDisabled.setEnabled(false);

        scrollV.setRangeLimits(0.0, 100.0);
        scrollV.setCurrentRange(20.0, 30.0);
        scrollH.setRangeLimits(0.0, 100.0);
        scrollH.setCurrentRange(40.0, 30.0);
        scrollH.setAutoHide(false);
        scrollV.setAutoHide(false);
        group.setText("Reflections");

        for (auto* component : std::initializer_list<juce::Component*> {
                 &primary, &secondaryOff, &secondaryOn, &danger, &primaryDisabled, &switchOn, &switchOff,
                 &switchDisabled, &radioA, &radioB, &combo, &comboDisabled, &editor, &editorDisabled, &linear,
                 &linearDisabled, &vertical, &rotary, &scrollV, &scrollH, &group })
            addAndMakeVisible(*component);
        layoutRealWidgets();
        // After the children are in: setLookAndFeel() tells them, so a slider rebuilds its value box
        // with the colours of this LookAndFeel (the editor does the same, plan P5-08a).
        setLookAndFeel(&lookAndFeel);
    }

    ~Gallery() override { setLookAndFeel(nullptr); }

    void paint(juce::Graphics& g) override
    {
        g.fillAll(juce::Colour(tk::bg));
        const auto text = [&g](const juce::String& string, juce::Rectangle<int> area, const juce::Font& font,
                               std::uint32_t colour, juce::Justification justification = juce::Justification::centredLeft)
        {
            g.setFont(font);
            g.setColour(juce::Colour(colour));
            g.drawText(string, area, justification, false);
        };

        text("No Cheats widget gallery", { 24, 12, 600, 28 }, nowave::typography::display(tk::sizeTitle2, nowave::typography::Weight::bold),
             tk::textPrimary);
        text("Palette.h tokens, NoCheatsLookAndFeel", { 24, 40, 600, 18 }, nowave::typography::text(tk::sizeFootnote), tk::textSecondary);
        paintSwatches(g);

        // --- Section A: every state, forced -----------------------------------------------------------
        constexpr int labelX = 24;
        constexpr int firstColumn = 190;
        constexpr int columnWidth = 160;
        constexpr int top = 112;
        constexpr int rowHeight = 44;
        const std::array<std::pair<const char*, State>, 5> states { {
            { "normal", State {} },
            { "hover", State { .hover = true } },
            { "pressed", State { .hover = true, .pressed = true } },
            { "disabled", State { .enabled = false } },
            { "focus", State { .focus = true } },
        } };
        for (std::size_t column = 0; column < states.size(); ++column)
            text(states[column].first, { firstColumn + static_cast<int>(column) * columnWidth, top - 24, columnWidth, 18 },
                 nowave::typography::mono(tk::sizeCaption), tk::textDim);

        const std::array<const char*, 8> rows { "Button, primary", "Button, secondary", "Button, danger", "Switch, off",
                                                "Switch, on", "Slider, linear", "Slider, rotary", "Field" };
        for (std::size_t row = 0; row < rows.size(); ++row)
        {
            const int y = top + static_cast<int>(row) * rowHeight;
            text(rows[row], { labelX, y, firstColumn - labelX - 8, rowHeight }, nowave::typography::text(tk::sizeFootnote),
                 tk::textSecondary);
            g.setColour(juce::Colour(tk::separator));
            g.fillRect(labelX, y + rowHeight - 1, firstColumn + static_cast<int>(states.size()) * columnWidth - labelX - 16, 1);

            for (std::size_t column = 0; column < states.size(); ++column)
            {
                const auto& state = states[column].second;
                const float x = static_cast<float>(firstColumn + static_cast<int>(column) * columnWidth);
                const float fy = static_cast<float>(y);
                switch (row)
                {
                    case 0:
                        NoCheatsLookAndFeel::paintButton(g, { x, fy + 6.0f, 120.0f, 32.0f }, juce::Colour(tk::accentFill), "Generate", state);
                        break;
                    case 1:
                        NoCheatsLookAndFeel::paintButton(g, { x, fy + 6.0f, 120.0f, 32.0f }, juce::Colour(tk::fill2), "Preview", state);
                        break;
                    case 2:
                        NoCheatsLookAndFeel::paintButton(g, { x, fy + 6.0f, 120.0f, 32.0f }, juce::Colour(tk::dangerFill), "Delete", state);
                        break;
                    case 3: NoCheatsLookAndFeel::paintSwitch(g, { x + 4.0f, fy + 14.0f, 28.0f, 16.0f }, false, state); break;
                    case 4: NoCheatsLookAndFeel::paintSwitch(g, { x + 4.0f, fy + 14.0f, 28.0f, 16.0f }, true, state); break;
                    case 5: NoCheatsLookAndFeel::paintLinearSlider(g, { x, fy + 8.0f, 140.0f, 28.0f }, false, 0.35f, state); break;
                    case 6: NoCheatsLookAndFeel::paintRotarySlider(g, { x + 40.0f, fy, 44.0f, 44.0f }, 0.4f, state); break;
                    default:
                    {
                        const juce::Rectangle<float> field { x, fy + 6.0f, 140.0f, 32.0f };
                        NoCheatsLookAndFeel::paintField(g, field, state);
                        g.setFont(nowave::typography::text(tk::sizeCallout));
                        g.setColour(juce::Colour(tk::textPrimary).withMultipliedAlpha(state.enabled ? 1.0f : 0.45f));
                        g.drawText("Studio", field.reduced(8.0f, 0.0f), juce::Justification::centredLeft, false);
                        break;
                    }
                }
            }
        }

        // --- Section B captions (the components sit on top) ----------------------------------------------
        text("Real widgets through the LookAndFeel (normal and disabled)", { 24, 478, 700, 18 },
             nowave::typography::text(tk::sizeFootnote, nowave::typography::Weight::medium), tk::textSecondary);

        // --- Section C: menu and tooltip drawn by the LookAndFeel ----------------------------------------------
        constexpr int menuX = 24;
        constexpr int menuY = 748;
        constexpr int menuWidth = 220;
        constexpr int border = 4;
        text("Popup menu and tooltip", { 24, menuY - 24, 400, 18 },
             nowave::typography::text(tk::sizeFootnote, nowave::typography::Weight::medium), tk::textSecondary);
        {
            struct Item
            {
                const char* label;
                bool separator, active, highlighted, ticked, subMenu;
            };
            const std::array<Item, 6> items { {
                { "Studio", false, true, false, true, false },
                { "Concert hall", false, true, true, false, false },
                { "Glass atrium", false, true, false, false, false },
                { "", true, true, false, false, false },
                { "Save scene as...", false, false, false, false, false },
                { "Recent", false, true, false, false, true },
            } };
            int total = 2 * border;
            for (const auto& item : items)
                total += item.separator ? 8 : tk::controlHeightM;
            const juce::Graphics::ScopedSaveState state(g);
            g.setOrigin(menuX, menuY);
            g.reduceClipRegion(0, 0, menuWidth, total);
            lookAndFeel.drawPopupMenuBackground(g, menuWidth, total);
            int y = border;
            for (const auto& item : items)
            {
                const int height = item.separator ? 8 : tk::controlHeightM;
                lookAndFeel.drawPopupMenuItem(g, { border, y, menuWidth - 2 * border, height }, item.separator, item.active,
                                              item.highlighted, item.ticked, item.subMenu, item.label, item.separator ? "" : "Ctrl+O", nullptr, nullptr);
                y += height;
            }
        }
        {
            const juce::String tip = "Furniture can only be edited in a generated room.";
            const auto bounds = lookAndFeel.getTooltipBounds(tip, { 0, 0 }, { 0, 0, 800, 600 });
            const juce::Graphics::ScopedSaveState state(g);
            g.setOrigin(290, menuY + 8);
            g.reduceClipRegion(0, 0, bounds.getWidth(), bounds.getHeight());
            lookAndFeel.drawTooltip(g, tip, bounds.getWidth(), bounds.getHeight());
        }

        // --- Section D: typography --------------------------------------------------------------------------
        constexpr int typeX = 580;
        text("Typography", { typeX, menuY - 24, 400, 18 },
             nowave::typography::text(tk::sizeFootnote, nowave::typography::Weight::medium), tk::textSecondary);
        text("NoWave", { typeX, menuY, 420, 48 }, nowave::typography::display(tk::sizeDisplay, nowave::typography::Weight::bold), tk::textPrimary);
        text("Brand and headings: Space Grotesk 500/700", { typeX, menuY + 52, 440, 24 },
             nowave::typography::display(tk::sizeTitle3), tk::textPrimary);
        text("Body text in the system font, 14 px", { typeX, menuY + 80, 440, 20 }, nowave::typography::text(tk::sizeBody), tk::textSecondary);
        text("Caption 11 px, hints 12 px, labels 13 px", { typeX, menuY + 102, 440, 18 },
             nowave::typography::text(tk::sizeFootnote), tk::textDim);
        text("48 000 Hz   -12.3 dB   0.47 s   T30 1.08", { typeX, menuY + 126, 440, 20 }, nowave::typography::mono(tk::sizeCallout), tk::textPrimary);
        text("0123456789  tabular figures, JetBrains Mono 400/500", { typeX, menuY + 148, 440, 20 },
             nowave::typography::mono(tk::sizeFootnote, nowave::typography::Weight::medium), tk::textSecondary);
    }

private:
    void paintSwatches(juce::Graphics& g) const
    {
        const std::array<std::uint32_t, 14> swatches { tk::bg, tk::panelDeep, tk::panel, tk::panelElevated, tk::surface3,
                                                       tk::borderStrong, tk::textPrimary, tk::textDim, tk::accent, tk::accentFill,
                                                       tk::success, tk::warning, tk::danger, tk::groupSource };
        for (std::size_t i = 0; i < swatches.size(); ++i)
        {
            const juce::Rectangle<float> box { 640.0f + static_cast<float>(i) * 26.0f, 20.0f, 22.0f, 22.0f };
            g.setColour(juce::Colour(swatches[i]));
            g.fillRoundedRectangle(box, 6.0f);
            g.setColour(juce::Colour(tk::borderStrong).withAlpha(0.6f));
            g.drawRoundedRectangle(box.reduced(0.5f), 5.5f, 1.0f);
        }
    }

    void layoutRealWidgets()
    {
        // Row 1: buttons, 2: switches, radios, fields, 3: sliders, scroll bars and a group box.
        primary.setBounds(24, 502, 110, 32);
        secondaryOff.setBounds(144, 502, 110, 32);
        secondaryOn.setBounds(264, 502, 110, 32);
        danger.setBounds(384, 502, 110, 32);
        primaryDisabled.setBounds(504, 502, 110, 32);
        combo.setBounds(640, 502, 160, 32);
        comboDisabled.setBounds(810, 502, 160, 32);

        switchOn.setBounds(24, 548, 120, 28);
        switchOff.setBounds(154, 548, 120, 28);
        switchDisabled.setBounds(284, 548, 120, 28);
        radioA.setBounds(414, 548, 100, 28);
        radioB.setBounds(524, 548, 100, 28);
        editor.setBounds(640, 546, 160, 32);
        editorDisabled.setBounds(810, 546, 160, 32);

        linear.setBounds(24, 600, 220, 28);
        linearDisabled.setBounds(24, 636, 220, 28);
        vertical.setBounds(270, 596, 28, 90);
        rotary.setBounds(320, 596, 80, 96);
        scrollV.setBounds(424, 596, 12, 90);
        scrollH.setBounds(450, 596, 170, 12);
        group.setBounds(640, 592, 330, 100);
    }

    NoCheatsLookAndFeel lookAndFeel;
    juce::TextButton primary, secondaryOff, secondaryOn, danger, primaryDisabled;
    juce::ToggleButton switchOn, switchOff, switchDisabled, radioA, radioB;
    juce::ComboBox combo, comboDisabled;
    juce::TextEditor editor, editorDisabled;
    juce::Slider linear, linearDisabled, vertical, rotary;
    juce::ScrollBar scrollV { true }, scrollH { false };
    juce::GroupComponent group;
};
} // namespace

// === Token pins ==========================================================================================

TEST_CASE("Tokens: every colour of Palette.h equals the value pinned from tokens.css", "[plugin][lookandfeel]")
{
    for (const auto& pin : kTokenColourPins)
    {
        INFO(pin.token);
        CHECK(pin.actual == pin.expected);
    }
}

TEST_CASE("Tokens: every measure of Palette.h equals the value pinned from tokens.css", "[plugin][lookandfeel]")
{
    for (const auto& pin : kTokenNumberPins)
    {
        INFO(pin.token);
        CHECK(pin.actual == Catch::Approx(pin.expected));
    }
}

TEST_CASE("Tokens: the group colours are the NoWave extension of P5-Q13 and sidechain 1 stays lime (P4-09)",
          "[plugin][lookandfeel]")
{
    for (const auto& pin : kGroupColourPins)
    {
        INFO(pin.token);
        CHECK(pin.actual == pin.expected);
    }
    CHECK(tk::sourceGroups[0] == tk::groupSource);
    CHECK(tk::sourceGroups[1] == 0xffa3e635u);
    CHECK(tk::sourceGroups[2] == tk::groupSidechain2);
    CHECK(tk::sourceGroups[3] == tk::groupSidechain3);
}

TEST_CASE("Tokens: the level colour runs from the first to the last stop of the ramp", "[plugin][lookandfeel]")
{
    // palette:: keeps only helpers; the old colour names (palette::argb::*) were deleted in P5-14.
    CHECK(tk::levelRamp[0] == tk::accentFillPressed);
    CHECK(tk::levelRamp[1] == tk::accent);
    CHECK(tk::levelRamp[2] == tk::success);
    CHECK(tk::levelRamp[3] == tk::warning);
    CHECK(tk::levelRamp[4] == tk::danger);
    CHECK(nowave::palette::levelColour(0.0f).getARGB() == tk::levelRamp[0]);
    CHECK(nowave::palette::levelColour(1.0f).getARGB() == tk::levelRamp[4]);
    CHECK(nowave::palette::levelColour(0.5f).getARGB() == tk::levelRamp[2]);
    CHECK(nowave::palette::levelColour(-1.0f).getARGB() == tk::levelRamp[0]); // clamped
    CHECK(nowave::palette::levelColour(2.0f).getARGB() == tk::levelRamp[4]);
    // rgb() splits 0xAARRGGBB into 0..1 channels.
    const auto white = nowave::palette::rgb(0xffffffffu);
    CHECK(white.x == Catch::Approx(1.0f));
    const auto accent = nowave::palette::rgb(tk::accent);
    CHECK(accent.x == Catch::Approx(0x6a / 255.0f));
    CHECK(accent.y == Catch::Approx(0xa8 / 255.0f));
    CHECK(accent.z == Catch::Approx(1.0f));
}

// === Contrast (WCAG 2.1) ===================================================================================

TEST_CASE("Contrast: text tokens reach 4.5:1 on the surfaces they are used on", "[plugin][lookandfeel]")
{
    const std::array<std::pair<const char*, std::uint32_t>, 4> surfaces { {
        { "--bg", tk::bg }, { "--panel", tk::panel }, { "--panel-elevated", tk::panelElevated }, { "--panel-deep", tk::panelDeep } } };
    const std::array<std::pair<const char*, std::uint32_t>, 7> texts { {
        { "--text-primary", tk::textPrimary }, { "--text-secondary", tk::textSecondary }, { "--text-dim", tk::textDim },
        { "--accent", tk::accent }, { "--success", tk::success }, { "--warning", tk::warning }, { "--danger", tk::danger } } };
    for (const auto& [textName, text] : texts)
        for (const auto& [surfaceName, surface] : surfaces)
        {
            INFO(textName << " on " << surfaceName);
            CHECK(contrast(text, surface) >= 4.5);
        }
}

TEST_CASE("Contrast: --text-dim keeps its documented exceptions on --surface-3 and --fill-2", "[plugin][lookandfeel]")
{
    // tokens.css forbids --text-dim there (4.47:1 on --surface-3; over --panel with --fill-2 it names
    // 4.27, this blend computes 4.21). Both stay below 4.5 and above 4: the exception cannot silently
    // move; --text-secondary and --text-primary stay fine there.
    CHECK(contrast(tk::textDim, tk::surface3) == Catch::Approx(4.47).margin(0.02));
    const double dimOnFill2 = contrast(tk::textDim, composite(tk::fill2, tk::panel));
    CHECK(dimOnFill2 < 4.5);
    CHECK(dimOnFill2 > 4.0);
    CHECK(contrast(tk::textSecondary, tk::surface3) >= 4.5);
    CHECK(contrast(tk::textPrimary, tk::surface3) >= 4.5);
    CHECK(contrast(tk::textPrimary, composite(tk::fill2, tk::panel)) >= 4.5);
    CHECK(contrast(tk::textPrimary, composite(tk::fill3, tk::panel)) >= 4.5);
}

TEST_CASE("Contrast: boundaries of controls and the focus ring reach 3:1", "[plugin][lookandfeel]")
{
    for (const auto surface : { tk::bg, tk::panel, tk::panelElevated })
    {
        INFO(std::hex << surface);
        CHECK(contrast(tk::borderStrong, surface) >= 3.0);  // field edge, switch edge, scroll thumb
        CHECK(contrast(tk::focusRing, surface) >= 3.0);
        CHECK(contrast(tk::textSecondary, surface) >= 3.0); // chevron
    }
    CHECK(contrast(tk::focusRing, tk::panelDeep) >= 3.0);
    CHECK(contrast(tk::borderStrong, tk::panelDeep) >= 3.0);   // field edge on the field itself
    CHECK(contrast(tk::accent, tk::surface3) >= 3.0);          // slider value on its track
    CHECK(contrast(tk::textPrimary, tk::surface3) >= 3.0);     // slider thumb on its track
    CHECK(contrast(tk::textSecondary, composite(tk::fill2, tk::panel)) >= 3.0); // switch knob on its track
}

TEST_CASE("Contrast: filled buttons carry their label", "[plugin][lookandfeel]")
{
    CHECK(contrast(tk::onAccentFill, tk::accentFill) >= 4.5);
    CHECK(contrast(tk::onAccentFill, tk::accentFillHover) >= 4.5);
    CHECK(contrast(tk::onAccentFill, tk::accentFillPressed) >= 4.5);
    CHECK(contrast(tk::onDangerFill, tk::dangerFill) >= 4.5);
    CHECK(contrast(tk::onAccent, tk::accent) >= 4.5);
}

TEST_CASE("Contrast: group colours and the level scale read on --bg and --panel", "[plugin][lookandfeel]")
{
    for (const auto& pin : kGroupColourPins)
    {
        INFO(pin.token);
        CHECK(contrast(pin.actual, tk::bg) >= 3.0);
        CHECK(contrast(pin.actual, tk::panel) >= 3.0);
    }
    // The quietest stop is a deep blue by design (it fades into the room); the others are visible.
    for (std::size_t i = 1; i < 5; ++i)
    {
        INFO("level stop " << i);
        CHECK(contrast(tk::levelRamp[i], tk::bg) >= 3.0);
    }
    CHECK(contrast(tk::selection, tk::bg) >= 3.0);
    CHECK(contrast(tk::roomWireframe, tk::bg) >= 3.0);
}

// === Fonts and typography ===========================================================================

TEST_CASE("Font data seam: the plugin tests get the bundled TTF files through the data adapter",
          "[plugin][lookandfeel]")
{
    // tests/plugin links nowave_font_data like the plugin formats; resources/fonts holds TTFs
    // since P5-03 (the CLI and its tests link the stub instead and get none).
    const auto fonts = nowave::embeddedFonts();
    REQUIRE_FALSE(fonts.empty());
    for (std::size_t i = 0; i < fonts.size(); ++i)
    {
        const auto& font = fonts[i];
        INFO(std::string(font.file));
        CHECK(font.file.ends_with(".ttf"));
        REQUIRE(font.data != nullptr);
        REQUIRE(font.size > 12u);
        // sfnt version of a TrueType outline font: 0x00010000 or "true".
        std::uint8_t head[4] {};
        std::memcpy(head, font.data, sizeof(head));
        const bool trueType = (head[0] == 0 && head[1] == 1 && head[2] == 0 && head[3] == 0)
                              || std::memcmp(head, "true", 4) == 0;
        CHECK(trueType);
        if (i > 0)
            CHECK(fonts[i - 1].file < font.file); // sorted, no duplicates

        const auto found = nowave::findEmbeddedFont(font.file);
        REQUIRE(found.has_value());
        CHECK(found->data == font.data);
        CHECK(found->size == font.size);
    }
    CHECK_FALSE(nowave::findEmbeddedFont("missing.ttf").has_value());
    CHECK_FALSE(nowave::findEmbeddedFont("").has_value());
}

TEST_CASE("Typography gives every role a font of the requested size", "[plugin][lookandfeel]")
{
    using nowave::typography::Weight;
    for (const float size : { 11.0f, 13.0f, 20.0f, 40.0f })
    {
        CHECK(nowave::typography::text(size).getHeight() == Catch::Approx(size));
        CHECK(nowave::typography::display(size, Weight::bold).getHeight() == Catch::Approx(size));
        CHECK(nowave::typography::mono(size, Weight::medium).getHeight() == Catch::Approx(size));
    }
}

TEST_CASE("Typography: with the bundled data display() is Space Grotesk and mono() JetBrains Mono, shared while the "
          "LookAndFeel lives",
          "[plugin][lookandfeel]")
{
    using nowave::typography::Weight;
    const nowave::NoCheatsLookAndFeel keeper; // holds the typeface cache
    const auto family = [](const juce::Font& font)
    {
        const auto face = font.getTypefacePtr();
        REQUIRE(face != nullptr);
        return (face->getName() + " " + face->getStyle()).toLowerCase();
    };

    for (const auto weight : { Weight::regular, Weight::medium, Weight::bold })
    {
        CHECK(family(nowave::typography::display(20.0f, weight)).contains("grotesk"));
        CHECK(family(nowave::typography::mono(13.0f, weight)).contains("jetbrains"));
    }
    CHECK(family(nowave::typography::display(20.0f, Weight::bold)).contains("bold"));
    CHECK(family(nowave::typography::display(20.0f, Weight::medium)).contains("medium"));
    CHECK(family(nowave::typography::mono(13.0f, Weight::medium)).contains("medium"));
    CHECK_FALSE(family(nowave::typography::mono(13.0f, Weight::regular)).contains("medium"));

    // Weights map to different files; roles that share a weight share the typeface (no second copy).
    const auto bold = nowave::typography::display(20.0f, Weight::bold).getTypefacePtr();
    const auto medium = nowave::typography::display(20.0f, Weight::medium).getTypefacePtr();
    CHECK(bold != medium);
    CHECK(nowave::typography::display(20.0f, Weight::regular).getTypefacePtr() == medium); // regular maps to medium
    CHECK(nowave::typography::display(20.0f, Weight::bold).getTypefacePtr() == bold);      // cached
    CHECK(nowave::typography::mono(13.0f, Weight::bold).getTypefacePtr()
          == nowave::typography::mono(13.0f, Weight::medium).getTypefacePtr());           // bold maps to medium

    // The body text is a named system family, never one of the bundled faces.
    const auto body = family(nowave::typography::text(13.0f));
    CHECK_FALSE(body.contains("grotesk"));
    CHECK_FALSE(body.contains("jetbrains"));
}

TEST_CASE("Typography: without bundled data (the stub) display() and mono() fall back to the system font",
          "[plugin][lookandfeel]")
{
    // The CLI links the stub (empty list); loadEmbedded() on an empty list leaves every slot empty and
    // display()/mono() then return text(). With the data it fills all six slots.
    const auto none = nowave::typography::detail::loadEmbedded({});
    for (const auto& face : none)
        CHECK(face == nullptr);

    const auto all = nowave::typography::detail::loadEmbedded(nowave::embeddedFonts());
    for (const auto& face : all)
        CHECK(face != nullptr);
    CHECK(all[0] == all[1]); // display regular = medium
    CHECK(all[4] == all[5]); // mono medium = bold
    CHECK(all[1] != all[2]);
    CHECK(all[3] != all[4]);

    // A list with a bogus entry (no font data) is skipped without a crash.
    const std::array<nowave::EmbeddedFont, 2> broken { { { "a.ttf", nullptr, 0 }, { "b.ttf", "not a font", 10 } } };
    for (const auto& face : nowave::typography::detail::loadEmbedded(broken))
        CHECK(face == nullptr);
}

TEST_CASE("The LookAndFeel maps the default sans-serif request to the system text font", "[plugin][lookandfeel]")
{
    nowave::NoCheatsLookAndFeel lookAndFeel;
    const auto face = lookAndFeel.getTypefaceForFont(juce::Font(juce::FontOptions(13.0f)));
    const auto bold = lookAndFeel.getTypefaceForFont(juce::Font(juce::FontOptions(13.0f, juce::Font::bold)));
    CHECK(bold != nullptr);
    REQUIRE(face != nullptr);

    // A named font goes the usual way (that of LookAndFeel_V4), it does not become the system text
    // font. The name is a family of this system other than the text font: a family the system lacks
    // has no typeface on Linux (JUCE's FreeType lookup has no fallback), so a fixed name such as
    // "Segoe UI" would test which fonts are installed, not the LookAndFeel.
    juce::LookAndFeel_V4 usual;
    juce::String family;
    juce::Typeface::Ptr expected;
    for (const auto& name : juce::Font::findAllTypefaceNames())
    {
        auto candidate = usual.getTypefaceForFont(juce::Font(juce::FontOptions(name, 13.0f, juce::Font::plain)));
        if (candidate != nullptr && candidate->getName() != face->getName())
        {
            family = name;
            expected = candidate;
            break;
        }
    }
    INFO("named family \"" << family.toStdString() << "\", system text font \"" << face->getName().toStdString() << "\"");
    REQUIRE(expected != nullptr);
    const auto named = lookAndFeel.getTypefaceForFont(juce::Font(juce::FontOptions(family, 13.0f, juce::Font::plain)));
    REQUIRE(named != nullptr);
    CHECK(named->getName() == expected->getName());
    CHECK(named->getStyle() == expected->getStyle());
    CHECK(named->getName() != face->getName());
}

// === LookAndFeel =====================================================================================

TEST_CASE("The No Cheats LookAndFeel can be set on a component, paint it and be removed again",
          "[plugin][lookandfeel]")
{
    nowave::NoCheatsLookAndFeel lookAndFeel;
    juce::TextButton button("Generate");
    button.setSize(120, 32);
    button.setLookAndFeel(&lookAndFeel);
    CHECK(&button.getLookAndFeel() == &lookAndFeel);
    const auto image = button.createComponentSnapshot(button.getLocalBounds(), true, 1.0f);
    CHECK(image.getWidth() == 120);
    CHECK(image.getHeight() == 32);
    button.setLookAndFeel(nullptr);
    CHECK(&button.getLookAndFeel() != &lookAndFeel);
}

TEST_CASE("The LookAndFeel takes its colours from the tokens", "[plugin][lookandfeel]")
{
    nowave::NoCheatsLookAndFeel lookAndFeel;
    CHECK(lookAndFeel.findColour(juce::ResizableWindow::backgroundColourId).getARGB() == tk::bg);
    CHECK(lookAndFeel.findColour(juce::TextButton::buttonColourId).getARGB() == tk::accentFill);
    CHECK(lookAndFeel.findColour(juce::TextButton::textColourOffId).getARGB() == tk::onAccentFill);
    CHECK(lookAndFeel.findColour(juce::Label::textColourId).getARGB() == tk::textPrimary);
    CHECK(lookAndFeel.findColour(juce::TextEditor::backgroundColourId).getARGB() == tk::fieldBg);
    CHECK(lookAndFeel.findColour(juce::TextEditor::outlineColourId).getARGB() == tk::fieldBorder);
    CHECK(lookAndFeel.findColour(juce::TextEditor::focusedOutlineColourId).getARGB() == tk::focusRing);
    CHECK(lookAndFeel.findColour(juce::ComboBox::backgroundColourId).getARGB() == tk::fieldBg);
    CHECK(lookAndFeel.findColour(juce::PopupMenu::backgroundColourId).getARGB() == tk::panelElevated);
    CHECK(lookAndFeel.findColour(juce::PopupMenu::highlightedBackgroundColourId).getARGB() == tk::surface3);
    CHECK(lookAndFeel.findColour(juce::TooltipWindow::backgroundColourId).getARGB() == tk::panelElevated);
    CHECK(lookAndFeel.findColour(juce::Slider::trackColourId).getARGB() == tk::accent);
    CHECK(lookAndFeel.findColour(juce::ScrollBar::thumbColourId).getARGB() == tk::borderStrong);
    CHECK(lookAndFeel.getDefaultScrollbarWidth() == tk::space3);
    CHECK(lookAndFeel.getPopupMenuBorderSize() == tk::space1);
}

TEST_CASE("Buttons: fill, hover, pressed, disabled and focus come from the tokens", "[plugin][lookandfeel]")
{
    const auto draw = [](std::uint32_t fill, State state)
    {
        return paintOnto(120, 32, tk::panel,
                         [&](juce::Graphics& g)
                         { NoCheatsLookAndFeel::paintButton(g, { 0, 0, 120, 32 }, juce::Colour(fill), "", state); });
    };
    // Primary: the three accent fills; probe inside the rounded corners, left of any label.
    CHECK(closeTo(pixel(draw(tk::accentFill, {}), 8, 16), tk::accentFill));
    CHECK(closeTo(pixel(draw(tk::accentFill, { .hover = true }), 8, 16), tk::accentFillHover));
    CHECK(closeTo(pixel(draw(tk::accentFill, { .hover = true, .pressed = true }), 8, 16), tk::accentFillPressed));
    CHECK_FALSE(closeTo(pixel(draw(tk::accentFill, { .enabled = false }), 8, 16), tk::accentFill, 8));
    // Focus: the ring is --accent, 2 px, on the edge; the fill inside is unchanged.
    const auto focused = draw(tk::accentFill, { .focus = true });
    CHECK(closeTo(pixel(focused, 60, 0), tk::focusRing));
    CHECK(closeTo(pixel(focused, 60, 1), tk::focusRing));
    CHECK(closeTo(pixel(focused, 60, 8), tk::accentFill));
    CHECK_FALSE(closeTo(pixel(draw(tk::accentFill, {}), 60, 0), tk::focusRing, 8));

    // Secondary (--fill-2): rest, hover (--fill-3), pressed (--fill-3 plus --fill-1) get lighter.
    const auto rest = pixel(draw(tk::fill2, {}), 8, 16);
    const auto hover = pixel(draw(tk::fill2, { .hover = true }), 8, 16);
    const auto pressed = pixel(draw(tk::fill2, { .hover = true, .pressed = true }), 8, 16);
    CHECK(closeTo(rest, composite(tk::fill2, tk::panel)));
    CHECK(closeTo(hover, composite(tk::fill3, tk::panel)));
    CHECK(rest.getBrightness() < hover.getBrightness());
    CHECK(hover.getBrightness() < pressed.getBrightness());
}

TEST_CASE("Buttons: a TextButton draws primary, and a toggling one rests secondary and turns --accent-fill when on",
          "[plugin][lookandfeel]")
{
    nowave::NoCheatsLookAndFeel lookAndFeel;
    const auto snapshot = [&lookAndFeel](bool toggling, bool on, bool enabled)
    {
        juce::TextButton button("Preview");
        button.setLookAndFeel(&lookAndFeel);
        button.setSize(120, 32);
        button.setClickingTogglesState(toggling);
        button.setToggleState(on, juce::dontSendNotification);
        button.setEnabled(enabled);
        const auto image = button.createComponentSnapshot(button.getLocalBounds(), true, 1.0f);
        button.setLookAndFeel(nullptr);
        return image;
    };
    CHECK(closeTo(pixel(snapshot(false, false, true), 8, 16), tk::accentFill));
    CHECK(closeTo(pixel(snapshot(true, true, true), 8, 16), tk::accentFill));
    const auto secondary = pixel(snapshot(true, false, true), 8, 16);
    CHECK(secondary.getAlpha() == Catch::Approx(0x1a).margin(2)); // --fill-2
    CHECK(secondary.getRed() > 250);
    CHECK(pixel(snapshot(false, false, false), 8, 16).getAlpha() < 140); // disabled: 45 % of the fill
}

TEST_CASE("Buttons: the label of a button is the on-fill colour and sits in the middle", "[plugin][lookandfeel]")
{
    nowave::NoCheatsLookAndFeel lookAndFeel;
    juce::TextButton button("Generate");
    button.setLookAndFeel(&lookAndFeel);
    button.setSize(120, 32);
    const auto image = button.createComponentSnapshot(button.getLocalBounds(), true, 1.0f);
    button.setLookAndFeel(nullptr);
    // Some pixel of the label is bright (white on the fill), and none is in the outer 12 px.
    int bright = 0;
    int brightOutside = 0;
    for (int y = 0; y < image.getHeight(); ++y)
        for (int x = 0; x < image.getWidth(); ++x)
            if (pixel(image, x, y).getBrightness() > 0.9f)
            {
                ++bright;
                brightOutside += (x < 12 || x >= 108) ? 1 : 0;
            }
    CHECK(bright > 40);
    CHECK(brightOutside == 0);
}

TEST_CASE("Switch, radio and tooltip geometry follow the design", "[plugin][lookandfeel]")
{
    // Switch 28 x 16: on = --accent-fill track with a white knob on the right; off = --fill-2 track
    // with a --border-strong edge and a --text-secondary knob on the left.
    const auto draw = [](bool on, State state)
    {
        return paintOnto(40, 24, tk::panel,
                         [&](juce::Graphics& g)
                         { NoCheatsLookAndFeel::paintSwitch(g, { 4, 4, 28, 16 }, on, state); });
    };
    const auto on = draw(true, {});
    CHECK(closeTo(pixel(on, 8, 12), tk::accentFill));     // track, left of the knob
    CHECK(closeTo(pixel(on, 26, 12), tk::onAccentFill));  // knob on the right
    const auto off = draw(false, {});
    CHECK(closeTo(pixel(off, 26, 12), composite(tk::fill2, tk::panel)));                // track on the right
    CHECK(closeTo(pixel(off, 10, 12), tk::textSecondary, 2));                           // knob on the left
    CHECK(closeTo(pixel(off, 18, 4), tk::borderStrong, 3));                             // the edge
    CHECK(closeTo(pixel(draw(true, { .hover = true }), 8, 12), tk::accentFillHover));
    const auto focus = draw(false, { .focus = true });
    CHECK(closeTo(pixel(focus, 18, 0), tk::focusRing)); // ring 2 px outside the box (4 px margin: rows 0 and 1)
    CHECK(closeTo(pixel(focus, 18, 1), tk::focusRing));

    nowave::NoCheatsLookAndFeel lookAndFeel;
    const auto bounds = lookAndFeel.getTooltipBounds("A short hint", { 100, 100 }, { 0, 0, 800, 600 });
    CHECK(bounds.getWidth() > 24);
    CHECK(bounds.getHeight() >= 20);
    CHECK(juce::Rectangle<int>(0, 0, 800, 600).contains(bounds));
    const auto wrapped = lookAndFeel.getTooltipBounds(juce::String::repeatedString("long hint text ", 40), { 100, 100 },
                                                     { 0, 0, 800, 600 });
    CHECK(wrapped.getWidth() <= 321);
    CHECK(wrapped.getHeight() > bounds.getHeight());
    // At the lower right corner the tip moves to the upper left of the pointer and stays inside.
    const auto corner = lookAndFeel.getTooltipBounds("A short hint", { 790, 590 }, { 0, 0, 800, 600 });
    CHECK(juce::Rectangle<int>(0, 0, 800, 600).contains(corner));
}

TEST_CASE("Sliders follow the value 1:1 and show hover, pressed and focus", "[plugin][lookandfeel]")
{
    const auto linear = [](float position, State state)
    {
        return paintOnto(200, 24, tk::panel,
                         [&](juce::Graphics& g)
                         { NoCheatsLookAndFeel::paintLinearSlider(g, { 0, 0, 200, 24 }, false, position, state); });
    };
    // The thumb centre runs between 7 and 193: the value part (--accent) ends at it, the rest is --surface-3.
    const auto half = linear(0.5f, {});
    CHECK(closeTo(pixel(half, 100, 12), tk::textPrimary)); // thumb
    CHECK(closeTo(pixel(half, 40, 12), tk::accent));       // value part
    CHECK(closeTo(pixel(half, 160, 12), tk::surface3));    // rest of the track
    CHECK(closeTo(pixel(linear(0.0f, {}), 100, 12), tk::surface3));
    CHECK(closeTo(pixel(linear(1.0f, {}), 100, 12), tk::accent));
    // Another value moves the thumb with no easing: the image at 0.75 differs from 0.5 at the old thumb.
    CHECK(closeTo(pixel(linear(0.75f, {}), 100, 12), tk::accent));
    CHECK(closeTo(pixel(linear(0.75f, {}), 150, 12), tk::textPrimary));
    // Pressed: the thumb is --accent; hover adds the halo (--accent-soft) around it; focus draws the ring.
    CHECK(closeTo(pixel(linear(0.5f, { .hover = true, .pressed = true }), 100, 12), tk::accent));
    CHECK_FALSE(closeTo(pixel(linear(0.5f, { .hover = true }), 100, 3), tk::panel, 4)); // halo above the thumb
    CHECK(closeTo(pixel(linear(0.5f, { .focus = true }), 100, 2), tk::focusRing));
    // Disabled: no full-strength value colour.
    CHECK_FALSE(closeTo(pixel(linear(0.5f, { .enabled = false }), 40, 12), tk::accent, 8));

    const auto vertical = paintOnto(24, 200, tk::panel,
                                    [](juce::Graphics& g)
                                    { NoCheatsLookAndFeel::paintLinearSlider(g, { 0, 0, 24, 200 }, true, 0.25f, {}); });
    CHECK(closeTo(pixel(vertical, 12, 193 - 48), tk::textPrimary)); // 25 % up from the bottom of the thumb range
    CHECK(closeTo(pixel(vertical, 12, 180), tk::accent));           // below the thumb: value part
    CHECK(closeTo(pixel(vertical, 12, 40), tk::surface3));          // above the thumb: rest

    const auto rotary = [](float position, State state)
    {
        return paintOnto(64, 64, tk::panel,
                         [&](juce::Graphics& g)
                         { NoCheatsLookAndFeel::paintRotarySlider(g, { 0, 0, 64, 64 }, position, state); });
    };
    const auto idle = rotary(0.5f, {});
    CHECK(closeTo(pixel(idle, 32, 32 + 6), tk::panelElevated, 2)); // body, below the pointer
    CHECK(pixel(idle, 32, 32 - 10).getBrightness() > 0.8f);      // pointer at the top for 50 %
    CHECK(closeTo(pixel(rotary(0.5f, { .hover = true }), 32, 32 + 12), tk::surface3, 2)); // hover: lighter body
    CHECK(closeTo(pixel(rotary(0.5f, { .focus = true }), 32, 1), tk::focusRing));          // ring around the dial
}

TEST_CASE("Fields: --field-bg with --field-border, a focus edge and a disabled look", "[plugin][lookandfeel]")
{
    const auto draw = [](State state)
    {
        return paintOnto(140, 32, tk::panel,
                         [&](juce::Graphics& g) { NoCheatsLookAndFeel::paintField(g, { 0, 0, 140, 32 }, state); });
    };
    CHECK(closeTo(pixel(draw({}), 70, 16), tk::fieldBg));
    CHECK(closeTo(pixel(draw({}), 70, 0), tk::fieldBorder, 2));
    CHECK(closeTo(pixel(draw({ .hover = true }), 70, 0), tk::textDim, 2));
    CHECK(closeTo(pixel(draw({ .focus = true }), 70, 0), tk::focusRing));
    CHECK(closeTo(pixel(draw({ .focus = true }), 70, 1), tk::focusRing));
    // Disabled: the field and its edge are drawn at 45 %, so neither keeps its full-strength colour.
    CHECK_FALSE(closeTo(pixel(draw({ .enabled = false }), 70, 0), tk::fieldBorder, 8));
}

TEST_CASE("Every override of the LookAndFeel draws its widget into an image", "[plugin][lookandfeel]")
{
    // Release builds skip jassert; the debug run of the 1.0 closing run (plan R6) repeats this case with
    // asserts on. What this checks everywhere: the widget draws something that is not the bare surface.
    nowave::NoCheatsLookAndFeel lookAndFeel;
    // Pixels that are not the bare surface; transparent snapshots count their painted (alpha > 8) pixels.
    const auto paintedDifferently = [](const juce::Image& image, std::uint32_t surface)
    {
        int different = 0;
        for (int y = 0; y < image.getHeight(); ++y)
            for (int x = 0; x < image.getWidth(); ++x)
            {
                const auto colour = pixel(image, x, y);
                different += surface == 0x00000000u ? (colour.getAlpha() > 8 ? 1 : 0) : (closeTo(colour, surface, 1) ? 0 : 1);
            }
        return different;
    };
    const auto snapshot = [&lookAndFeel](juce::Component& component, int width, int height)
    {
        component.setLookAndFeel(&lookAndFeel);
        component.setSize(width, height);
        auto image = component.createComponentSnapshot(component.getLocalBounds(), true, 1.0f);
        component.setLookAndFeel(nullptr);
        return image;
    };

    juce::ToggleButton toggle("Furniture");
    toggle.setToggleState(true, juce::dontSendNotification);
    CHECK(paintedDifferently(snapshot(toggle, 160, 24), 0x00000000) > 100);
    juce::ToggleButton radio("Mono");
    radio.setRadioGroupId(3);
    radio.setToggleState(true, juce::dontSendNotification);
    CHECK(paintedDifferently(snapshot(radio, 160, 24), 0x00000000) > 100);
    juce::ComboBox combo;
    combo.addItem("Studio", 1);
    combo.setSelectedId(1, juce::dontSendNotification);
    CHECK(paintedDifferently(snapshot(combo, 160, 32), 0x00000000) > 500);
    juce::TextEditor editor;
    editor.setText("Living room", false);
    CHECK(paintedDifferently(snapshot(editor, 160, 32), 0x00000000) > 500);
    juce::Slider linear(juce::Slider::LinearHorizontal, juce::Slider::NoTextBox);
    linear.setRange(0.0, 1.0);
    linear.setValue(0.4);
    CHECK(paintedDifferently(snapshot(linear, 200, 24), 0x00000000) > 200);
    juce::Slider rotary(juce::Slider::RotaryHorizontalVerticalDrag, juce::Slider::TextBoxBelow);
    rotary.setRange(-24.0, 24.0);
    rotary.setValue(3.0);
    CHECK(paintedDifferently(snapshot(rotary, 80, 96), 0x00000000) > 300);
    // The real slider takes its thumb from the value (skew included), not from JUCE's min/max positions:
    // at 0.75 the thumb sits at three quarters of the thumb range, at 0.25 on the left half.
    for (const double value : { 0.25, 0.75 })
    {
        juce::Slider track(juce::Slider::LinearHorizontal, juce::Slider::NoTextBox);
        track.setRange(0.0, 1.0);
        track.setValue(value, juce::dontSendNotification);
        const auto image = snapshot(track, 200, 24);
        const int thumbX = static_cast<int>(7.0 + value * 186.0);
        CHECK(closeTo(pixel(image, thumbX, 12), tk::textPrimary));
        CHECK(closeTo(pixel(image, value < 0.5 ? 150 : 40, 12), value < 0.5 ? tk::surface3 : tk::accent));
    }
    juce::Slider bar(juce::Slider::LinearBar, juce::Slider::NoTextBox); // a style the base class draws
    bar.setRange(0.0, 1.0);
    bar.setValue(0.4);
    CHECK(paintedDifferently(snapshot(bar, 200, 24), 0x00000000) > 100);
    juce::ScrollBar scroll(true);
    scroll.setAutoHide(false);
    scroll.setRangeLimits(0.0, 100.0);
    scroll.setCurrentRange(10.0, 30.0);
    CHECK(paintedDifferently(snapshot(scroll, 12, 120), 0x00000000) > 100);
    juce::GroupComponent group("g", "Reflections");
    CHECK(paintedDifferently(snapshot(group, 200, 80), 0x00000000) > 200);
    juce::Label label("l", "Level");
    CHECK(paintedDifferently(snapshot(label, 100, 24), 0x00000000) > 20);

    // Popup menu: background and every kind of item; tooltip.
    const auto menu = paintOnto(220, 200, tk::bg,
                                [&lookAndFeel](juce::Graphics& g)
                                {
                                    lookAndFeel.drawPopupMenuBackground(g, 220, 200);
                                    int y = 4;
                                    for (int kind = 0; kind < 6; ++kind)
                                    {
                                        lookAndFeel.drawPopupMenuItem(g, { 4, y, 212, 28 }, kind == 3, kind != 4, kind == 1,
                                                                      kind == 0, kind == 5, "Item", kind == 2 ? "Ctrl+O" : "",
                                                                      nullptr, nullptr);
                                        y += 30;
                                    }
                                });
    CHECK(closeTo(pixel(menu, 2, 100), tk::panelElevated, 1)); // inside the 4 px border, left of the items
    CHECK(closeTo(pixel(menu, 0, 100), tk::border, 1));        // the 1 px border
    CHECK(closeTo(pixel(menu, 12, 4 + 30 + 14), tk::surface3, 1)); // highlighted item (kind 1) --surface-3
    const auto tip = paintOnto(200, 40, tk::bg,
                               [&lookAndFeel](juce::Graphics& g) { lookAndFeel.drawTooltip(g, "Hint", 200, 40); });
    CHECK(closeTo(pixel(tip, 4, 20), tk::panelElevated, 1));
    CHECK(paintedDifferently(tip, tk::panelElevated) > 20); // the text
}

TEST_CASE("A text editor shows its focus edge, a combo box its chevron", "[plugin][lookandfeel]")
{
    nowave::NoCheatsLookAndFeel lookAndFeel;
    juce::ComboBox combo;
    combo.addItem("Studio", 1);
    combo.setSelectedId(1, juce::dontSendNotification);
    combo.setLookAndFeel(&lookAndFeel);
    combo.setSize(160, 32);
    const auto image = combo.createComponentSnapshot(combo.getLocalBounds(), true, 1.0f);
    combo.setLookAndFeel(nullptr);
    CHECK(closeTo(pixel(image, 80, 28), tk::fieldBg, 2));             // field below the text
    CHECK(closeTo(pixel(image, 80, 0), tk::fieldBorder, 3));          // edge
    // The chevron is --text-secondary around x = 160 - 16 = 144.
    int chevron = 0;
    for (int y = 10; y < 22; ++y)
        for (int x = 136; x < 152; ++x)
            chevron += pixel(image, x, y).getBrightness() > 0.5f ? 1 : 0;
    CHECK(chevron >= 6);
}

// === Widget gallery (hidden): entwurf/galerie-1x.png and galerie-2x.png ============================================

TEST_CASE("Widget gallery: every widget in normal, hover, pressed, disabled and focus at scale 1 and 2",
          "[.ui-gallery][lookandfeel]")
{
    Gallery gallery;
    const auto x1 = nowave::plugintest::writeSnapshot(gallery, "galerie-1x", 1.0f);
    const auto x2 = nowave::plugintest::writeSnapshot(gallery, "galerie-2x", 2.0f);
    REQUIRE(x1 != juce::File());
    REQUIRE(x2 != juce::File());
    const auto image1 = juce::ImageFileFormat::loadFrom(x1);
    const auto image2 = juce::ImageFileFormat::loadFrom(x2);
    CHECK(image1.getWidth() == Gallery::kWidth);
    CHECK(image1.getHeight() == Gallery::kHeight);
    CHECK(image2.getWidth() == 2 * Gallery::kWidth);
    CHECK(image2.getHeight() == 2 * Gallery::kHeight);
    UNSCOPED_INFO("written: " << x1.getFullPathName().toStdString() << " and " << x2.getFullPathName().toStdString());
}
