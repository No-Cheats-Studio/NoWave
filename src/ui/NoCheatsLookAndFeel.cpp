// LookAndFeel of the No Cheats design system (phase-5 plan 3.1, P5-05); the contract is in
// ui/NoCheatsLookAndFeel.h. Colours and measures come from ui/Palette.h (token::*), fonts from
// ui/Typography.h. Nothing here animates: a slider follows the pointer 1:1, states switch at once.

#include "ui/NoCheatsLookAndFeel.h"

#include "ui/Palette.h"
#include "ui/Typography.h"

#include <algorithm>
#include <cmath>

namespace nowave::typography::detail
{
// Defined in Typography.cpp (not in the frozen header): a holder that keeps the typeface cache alive.
std::shared_ptr<void> keepFacesAlive();
} // namespace nowave::typography::detail

namespace nowave
{
namespace
{
using juce::Colour;
using juce::Rectangle;
using State = NoCheatsLookAndFeel::WidgetState;
namespace tk = token;
using typography::Weight;

Colour col(uint32_t argb) noexcept
{
    return Colour(argb);
}

Colour dimmedIfDisabled(Colour colour, bool enabled) noexcept
{
    return enabled ? colour : colour.withMultipliedAlpha(0.45f);
}

State stateOf(const juce::Component& component, bool hover, bool pressed, bool focus)
{
    return { hover, pressed, focus, component.isEnabled() };
}

// White with alpha (--fill-1..3): the secondary look.
bool isTranslucentWhite(Colour colour) noexcept
{
    return colour.getAlpha() < 0xff && colour.getRed() == 0xff && colour.getGreen() == 0xff && colour.getBlue() == 0xff;
}

// A toggling TextButton rests as a secondary button; the primary fill is for plain buttons.
Colour effectiveFill(const juce::Button& button, Colour fill)
{
    if (fill.getARGB() == tk::accentFill && button.getClickingTogglesState() && !button.getToggleState())
        return col(tk::fill2);
    return fill;
}

Colour labelColour(Colour fill) noexcept
{
    if (isTranslucentWhite(fill))
        return col(tk::textPrimary);
    if (fill.getARGB() == tk::accentFill || fill.getARGB() == tk::dangerFill)
        return col(tk::onAccentFill);
    return fill.getPerceivedBrightness() > 0.65f ? col(tk::onAccent) : col(tk::textPrimary);
}

float stringWidth(const juce::Font& font, const juce::String& text)
{
    juce::GlyphArrangement glyphs;
    glyphs.addLineOfText(font, text, 0.0f, 0.0f);
    return glyphs.getBoundingBox(0, -1, true).getWidth();
}

juce::Font buttonFont(float height)
{
    return typography::text(height >= static_cast<float>(tk::controlHeightM) ? tk::sizeCallout : tk::sizeFootnote,
                            Weight::medium);
}

void fillButton(juce::Graphics& g, Rectangle<float> bounds, Colour fill, const State& state)
{
    const float radius = std::min(tk::radiusS, bounds.getHeight() * 0.5f);
    if (!state.enabled)
    {
        g.setColour(fill.withMultipliedAlpha(0.45f));
        g.fillRoundedRectangle(bounds, radius);
        return;
    }

    if (isTranslucentWhite(fill))
    {
        // --fill-2 at rest, --fill-3 on hover, --fill-3 plus --fill-1 pressed.
        g.setColour(state.hover || state.pressed ? col(tk::fill3) : fill);
        g.fillRoundedRectangle(bounds, radius);
        if (state.pressed)
        {
            g.setColour(col(tk::fill1));
            g.fillRoundedRectangle(bounds, radius);
        }
        return;
    }

    Colour shown = fill;
    if (fill.getARGB() == tk::accentFill)
        shown = col(state.pressed ? tk::accentFillPressed : state.hover ? tk::accentFillHover : tk::accentFill);
    else if (state.pressed)
        shown = fill.darker(0.15f);
    else if (state.hover)
        shown = fill.brighter(0.12f);
    g.setColour(shown);
    g.fillRoundedRectangle(bounds, radius);
}

void labelButton(juce::Graphics& g, Rectangle<float> bounds, Colour fill, const juce::String& text, bool enabled)
{
    if (text.isEmpty())
        return;
    g.setFont(buttonFont(bounds.getHeight()));
    g.setColour(dimmedIfDisabled(labelColour(fill), enabled));
    g.drawFittedText(text, bounds.reduced(static_cast<float>(tk::space2), 0.0f).toNearestInt(),
                     juce::Justification::centred, 1);
}

void paintRadio(juce::Graphics& g, Rectangle<float> box, bool on, const State& state)
{
    const auto centre = box.getCentre();
    const float radius = box.getHeight() * 0.5f;
    if (on)
    {
        g.setColour(dimmedIfDisabled(col(state.pressed ? tk::accentFillPressed
                                         : state.hover ? tk::accentFillHover : tk::accentFill), state.enabled));
        g.fillEllipse(box);
        g.setColour(dimmedIfDisabled(col(tk::onAccentFill), state.enabled));
        g.fillEllipse(Rectangle<float>(6.0f, 6.0f).withCentre(centre));
    }
    else
    {
        g.setColour(dimmedIfDisabled(col(state.pressed || state.hover ? tk::fill3 : tk::fill2), state.enabled));
        g.fillEllipse(box);
        g.setColour(dimmedIfDisabled(col(tk::borderStrong), state.enabled));
        g.drawEllipse(box.reduced(0.5f), tk::borderWidth);
    }
    if (state.focus)
        NoCheatsLookAndFeel::paintFocusRing(g, box.expanded(4.0f), radius + 4.0f);
}

// Layout of a tooltip text; the same function sizes and paints it.
juce::TextLayout tooltipLayout(const juce::String& text, float maxWidth)
{
    juce::AttributedString string;
    string.setJustification(juce::Justification::left);
    string.append(text, typography::text(tk::sizeFootnote), col(tk::textPrimary));
    juce::TextLayout layout;
    layout.createLayout(string, maxWidth);
    return layout;
}

constexpr float kTooltipMaxWidth = 320.0f;
constexpr float kTooltipPadX = static_cast<float>(tk::space3);
constexpr float kTooltipPadY = 6.0f;
constexpr float kThumbRadius = 7.0f;
constexpr float kSwitchWidth = 28.0f;
constexpr float kSwitchHeight = 16.0f;
constexpr float kSwitchMargin = 4.0f; // room for the focus ring around the switch
// 2 px of room to the component, then the 2 px ring (--focus-ring-offset, --focus-ring-width).
constexpr int kFocusOutlineMargin = 4;

Rectangle<float> switchBox(Rectangle<float> bounds, bool radio)
{
    const float width = radio ? kSwitchHeight : kSwitchWidth;
    return Rectangle<float>(width, kSwitchHeight).withPosition(bounds.getX() + kSwitchMargin,
                                                               bounds.getCentreY() - kSwitchHeight * 0.5f);
}
} // namespace

NoCheatsLookAndFeel::NoCheatsLookAndFeel() : typefaceKeeper(typography::detail::keepFacesAlive())
{
    setColourScheme(ColourScheme(col(tk::bg), col(tk::fieldBg), col(tk::panelElevated), col(tk::border),
                                 col(tk::textPrimary), col(tk::accentFill), col(tk::onAccentFill),
                                 col(tk::accent), col(tk::textPrimary)));

    // Windows and dialogs
    setColour(juce::ResizableWindow::backgroundColourId, col(tk::bg));
    setColour(juce::DocumentWindow::textColourId, col(tk::textPrimary));
    setColour(juce::AlertWindow::backgroundColourId, col(tk::panelElevated));
    setColour(juce::AlertWindow::textColourId, col(tk::textPrimary));
    setColour(juce::AlertWindow::outlineColourId, col(tk::border));

    // Buttons: the primary fill; the secondary look comes from toggling (class comment)
    setColour(juce::TextButton::buttonColourId, col(tk::accentFill));
    setColour(juce::TextButton::buttonOnColourId, col(tk::accentFill));
    setColour(juce::TextButton::textColourOffId, col(tk::onAccentFill));
    setColour(juce::TextButton::textColourOnId, col(tk::onAccentFill));
    setColour(juce::ToggleButton::textColourId, col(tk::textPrimary));
    setColour(juce::ToggleButton::tickColourId, col(tk::accentFill));
    setColour(juce::ToggleButton::tickDisabledColourId, col(tk::textDim));
    setColour(juce::HyperlinkButton::textColourId, col(tk::accent));

    // Text
    setColour(juce::Label::textColourId, col(tk::textPrimary));
    setColour(juce::Label::textWhenEditingColourId, col(tk::textPrimary));
    setColour(juce::Label::backgroundColourId, Colour());
    setColour(juce::Label::outlineColourId, Colour());
    setColour(juce::TextEditor::backgroundColourId, col(tk::fieldBg));
    setColour(juce::TextEditor::textColourId, col(tk::textPrimary));
    setColour(juce::TextEditor::highlightColourId, col(tk::accentSoft));
    setColour(juce::TextEditor::highlightedTextColourId, col(tk::textPrimary));
    setColour(juce::TextEditor::outlineColourId, col(tk::fieldBorder));
    setColour(juce::TextEditor::focusedOutlineColourId, col(tk::focusRing));
    setColour(juce::TextEditor::shadowColourId, Colour());
    setColour(juce::CaretComponent::caretColourId, col(tk::accent));

    // Combo box
    setColour(juce::ComboBox::backgroundColourId, col(tk::fieldBg));
    setColour(juce::ComboBox::textColourId, col(tk::textPrimary));
    setColour(juce::ComboBox::outlineColourId, col(tk::fieldBorder));
    setColour(juce::ComboBox::buttonColourId, col(tk::fieldBg));
    setColour(juce::ComboBox::arrowColourId, col(tk::textSecondary));
    setColour(juce::ComboBox::focusedOutlineColourId, col(tk::focusRing));

    // Popup menu and tooltip
    setColour(juce::PopupMenu::backgroundColourId, col(tk::panelElevated));
    setColour(juce::PopupMenu::textColourId, col(tk::textPrimary));
    setColour(juce::PopupMenu::headerTextColourId, col(tk::textSecondary));
    setColour(juce::PopupMenu::highlightedBackgroundColourId, col(tk::surface3));
    setColour(juce::PopupMenu::highlightedTextColourId, col(tk::textPrimary));
    setColour(juce::TooltipWindow::backgroundColourId, col(tk::panelElevated));
    setColour(juce::TooltipWindow::textColourId, col(tk::textPrimary));
    setColour(juce::TooltipWindow::outlineColourId, col(tk::border));

    // Sliders (the thumb is --text-primary, the value part --accent, the rest --surface-3)
    setColour(juce::Slider::backgroundColourId, col(tk::surface3));
    setColour(juce::Slider::trackColourId, col(tk::accent));
    setColour(juce::Slider::thumbColourId, col(tk::textPrimary));
    setColour(juce::Slider::rotarySliderFillColourId, col(tk::accent));
    setColour(juce::Slider::rotarySliderOutlineColourId, col(tk::surface3));
    setColour(juce::Slider::textBoxTextColourId, col(tk::textPrimary));
    setColour(juce::Slider::textBoxBackgroundColourId, Colour()); // the value sits on the surface; editing opens a field
    setColour(juce::Slider::textBoxHighlightColourId, col(tk::accentSoft));
    setColour(juce::Slider::textBoxOutlineColourId, Colour());

    // Containers
    setColour(juce::ScrollBar::thumbColourId, col(tk::borderStrong));
    setColour(juce::ScrollBar::trackColourId, Colour());
    setColour(juce::GroupComponent::outlineColourId, col(tk::border));
    setColour(juce::GroupComponent::textColourId, col(tk::textSecondary));
    setColour(juce::ListBox::backgroundColourId, col(tk::panel));
    setColour(juce::ListBox::outlineColourId, col(tk::border));
    setColour(juce::ListBox::textColourId, col(tk::textPrimary));
    setColour(juce::ProgressBar::backgroundColourId, col(tk::surface3));
    setColour(juce::ProgressBar::foregroundColourId, col(tk::accent));
}

NoCheatsLookAndFeel::~NoCheatsLookAndFeel() = default;

// --- Painters -------------------------------------------------------------------------------------

void NoCheatsLookAndFeel::paintFocusRing(juce::Graphics& g, Rectangle<float> bounds, float cornerRadius)
{
    g.setColour(col(tk::focusRing));
    g.drawRoundedRectangle(bounds.reduced(tk::focusRingWidth * 0.5f), std::max(0.0f, cornerRadius - tk::focusRingWidth * 0.5f),
                           tk::focusRingWidth);
}

void NoCheatsLookAndFeel::paintButton(juce::Graphics& g, Rectangle<float> bounds, Colour fill,
                                      const juce::String& text, WidgetState state)
{
    fillButton(g, bounds, fill, state);
    labelButton(g, bounds, fill, text, state.enabled);
    if (state.focus && state.enabled)
        paintFocusRing(g, bounds, std::min(tk::radiusS, bounds.getHeight() * 0.5f));
}

void NoCheatsLookAndFeel::paintSwitch(juce::Graphics& g, Rectangle<float> box, bool on, WidgetState state)
{
    const float radius = box.getHeight() * 0.5f;
    if (on)
    {
        g.setColour(dimmedIfDisabled(col(state.pressed ? tk::accentFillPressed
                                         : state.hover ? tk::accentFillHover : tk::accentFill), state.enabled));
        g.fillRoundedRectangle(box, radius);
    }
    else
    {
        g.setColour(dimmedIfDisabled(col(state.pressed || state.hover ? tk::fill3 : tk::fill2), state.enabled));
        g.fillRoundedRectangle(box, radius);
        g.setColour(dimmedIfDisabled(col(tk::borderStrong), state.enabled));
        g.drawRoundedRectangle(box.reduced(0.5f), radius - 0.5f, tk::borderWidth);
    }

    const float knob = box.getHeight() - 6.0f;
    const float knobX = on ? box.getRight() - 3.0f - knob : box.getX() + 3.0f;
    g.setColour(dimmedIfDisabled(col(on ? tk::onAccentFill : state.pressed ? tk::textPrimary : tk::textSecondary), state.enabled));
    g.fillEllipse(knobX, box.getY() + 3.0f, knob, knob);

    if (state.focus && state.enabled)
        paintFocusRing(g, box.expanded(kSwitchMargin), radius + kSwitchMargin);
}

void NoCheatsLookAndFeel::paintField(juce::Graphics& g, Rectangle<float> bounds, WidgetState state)
{
    g.setColour(dimmedIfDisabled(col(tk::fieldBg), state.enabled));
    g.fillRoundedRectangle(bounds, tk::radiusS);
    if (state.focus && state.enabled)
    {
        paintFocusRing(g, bounds, tk::radiusS);
        return;
    }
    g.setColour(dimmedIfDisabled(col(state.hover || state.pressed ? tk::textDim : tk::fieldBorder), state.enabled));
    g.drawRoundedRectangle(bounds.reduced(tk::borderWidth * 0.5f), tk::radiusS - tk::borderWidth * 0.5f, tk::borderWidth);
}

void NoCheatsLookAndFeel::paintLinearSlider(juce::Graphics& g, Rectangle<float> area, bool vertical, float position,
                                            WidgetState state)
{
    constexpr float trackThickness = 4.0f;
    const float proportion = juce::jlimit(0.0f, 1.0f, position);
    const auto centre = area.getCentre();

    // The thumb centre runs along `track`, which is the area minus one thumb radius at both ends.
    const Rectangle<float> track = vertical
        ? Rectangle<float>(trackThickness, std::max(1.0f, area.getHeight() - 2.0f * kThumbRadius))
              .withCentre(centre)
        : Rectangle<float>(std::max(1.0f, area.getWidth() - 2.0f * kThumbRadius), trackThickness).withCentre(centre);
    const auto thumbCentre = vertical
        ? juce::Point<float>(centre.x, track.getBottom() - proportion * track.getHeight())
        : juce::Point<float>(track.getX() + proportion * track.getWidth(), centre.y);

    g.setColour(dimmedIfDisabled(col(tk::surface3), state.enabled));
    g.fillRoundedRectangle(track, trackThickness * 0.5f);

    const Rectangle<float> value = vertical
        ? Rectangle<float>(track.getX(), thumbCentre.y, track.getWidth(), track.getBottom() - thumbCentre.y)
        : Rectangle<float>(track.getX(), track.getY(), thumbCentre.x - track.getX(), track.getHeight());
    g.setColour(dimmedIfDisabled(col(tk::accent), state.enabled));
    g.fillRoundedRectangle(value, trackThickness * 0.5f);

    if (state.enabled && (state.hover || state.pressed))
    {
        g.setColour(col(tk::accentSoft));
        g.fillEllipse(Rectangle<float>(2.0f * (kThumbRadius + 4.0f), 2.0f * (kThumbRadius + 4.0f)).withCentre(thumbCentre));
    }
    g.setColour(dimmedIfDisabled(col(state.pressed ? tk::accent : tk::textPrimary), state.enabled));
    g.fillEllipse(Rectangle<float>(2.0f * kThumbRadius, 2.0f * kThumbRadius).withCentre(thumbCentre));

    if (state.focus && state.enabled)
    {
        const float ring = kThumbRadius + tk::focusRingOffset + tk::focusRingWidth;
        paintFocusRing(g, Rectangle<float>(2.0f * ring, 2.0f * ring).withCentre(thumbCentre), ring);
    }
}

void NoCheatsLookAndFeel::paintRotarySlider(juce::Graphics& g, Rectangle<float> area, float position, WidgetState state,
                                            float startAngle, float endAngle)
{
    const float proportion = juce::jlimit(0.0f, 1.0f, position);
    const auto square = area.withSizeKeepingCentre(std::min(area.getWidth(), area.getHeight()),
                                                   std::min(area.getWidth(), area.getHeight()));
    const float outer = square.getWidth() * 0.5f - (state.focus ? 1.0f : 0.0f);
    if (outer < 6.0f)
        return;
    const float arcThickness = state.pressed ? 4.0f : 3.0f;
    const float arcRadius = outer - tk::focusRingWidth - 2.0f;
    const auto centre = square.getCentre();
    const float angle = startAngle + proportion * (endAngle - startAngle);

    juce::Path track;
    track.addCentredArc(centre.x, centre.y, arcRadius, arcRadius, 0.0f, startAngle, endAngle, true);
    g.setColour(dimmedIfDisabled(col(tk::surface3), state.enabled));
    g.strokePath(track, juce::PathStrokeType(arcThickness, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));

    if (proportion > 0.0f)
    {
        juce::Path valueArc;
        valueArc.addCentredArc(centre.x, centre.y, arcRadius, arcRadius, 0.0f, startAngle, angle, true);
        g.setColour(dimmedIfDisabled(col(tk::accent), state.enabled));
        g.strokePath(valueArc, juce::PathStrokeType(arcThickness, juce::PathStrokeType::curved,
                                                    juce::PathStrokeType::rounded));
    }

    const float bodyRadius = std::max(2.0f, arcRadius - arcThickness - 3.0f);
    g.setColour(dimmedIfDisabled(col(state.hover || state.pressed ? tk::surface3 : tk::panelElevated), state.enabled));
    g.fillEllipse(Rectangle<float>(2.0f * bodyRadius, 2.0f * bodyRadius).withCentre(centre));
    g.setColour(dimmedIfDisabled(col(tk::borderSoft), state.enabled));
    g.drawEllipse(Rectangle<float>(2.0f * bodyRadius, 2.0f * bodyRadius).withCentre(centre), tk::borderWidth);

    // Pointer: from 35 % of the body radius to its edge.
    const juce::Point<float> direction(std::sin(angle), -std::cos(angle));
    g.setColour(dimmedIfDisabled(col(tk::textPrimary), state.enabled));
    g.drawLine(juce::Line<float>(centre + direction * (bodyRadius * 0.35f), centre + direction * (bodyRadius - 2.0f)),
               2.0f);

    if (state.focus && state.enabled)
        paintFocusRing(g, square, square.getWidth() * 0.5f);
}

// --- Typefaces and fonts ----------------------------------------------------------------------------

juce::Typeface::Ptr NoCheatsLookAndFeel::getTypefaceForFont(const juce::Font& font)
{
    // The default sans-serif request (any juce::Font without a name) becomes the system text font of
    // the design system (Typography::text). Asking Typography for that typeface comes back here for the
    // default family on platforms without a named system font, hence the guard.
    thread_local bool resolving = false;
    if (!resolving && font.getTypefaceName() == juce::Font::getDefaultSansSerifFontName())
    {
        const juce::ScopedValueSetter<bool> guard(resolving, true);
        const auto weight = font.isBold() ? Weight::bold : Weight::regular;
        if (auto typeface = typography::text(std::max(1.0f, font.getHeight()), weight).getTypefacePtr())
            return typeface;
    }
    return LookAndFeel_V4::getTypefaceForFont(font);
}

juce::Font NoCheatsLookAndFeel::getTextButtonFont(juce::TextButton&, int buttonHeight)
{
    return buttonFont(static_cast<float>(buttonHeight));
}

juce::Font NoCheatsLookAndFeel::getComboBoxFont(juce::ComboBox&)
{
    return typography::text(tk::sizeCallout);
}

juce::Font NoCheatsLookAndFeel::getPopupMenuFont()
{
    return typography::text(tk::sizeCallout);
}

juce::Font NoCheatsLookAndFeel::getLabelFont(juce::Label& label)
{
    // The value box of a slider shows numbers: JetBrains Mono.
    if (dynamic_cast<juce::Slider*>(label.getParentComponent()) != nullptr)
        return typography::mono(tk::sizeFootnote);
    return typography::text(tk::sizeCallout);
}

juce::Font NoCheatsLookAndFeel::getSliderPopupFont(juce::Slider&)
{
    return typography::mono(tk::sizeFootnote, Weight::medium);
}

juce::Font NoCheatsLookAndFeel::getAlertWindowTitleFont()
{
    return typography::display(tk::sizeTitle3);
}

juce::Font NoCheatsLookAndFeel::getAlertWindowMessageFont()
{
    return typography::text(tk::sizeBody);
}

juce::Font NoCheatsLookAndFeel::getAlertWindowFont()
{
    return typography::text(tk::sizeBody);
}

// --- Buttons ------------------------------------------------------------------------------------------

void NoCheatsLookAndFeel::setInvalid(juce::Component& component, bool invalid)
{
    if (isInvalid(component) == invalid)
        return;
    if (invalid)
        component.getProperties().set("nowaveInvalid", true);
    else
        component.getProperties().remove("nowaveInvalid");
    component.repaint();
}

bool NoCheatsLookAndFeel::isInvalid(const juce::Component& component)
{
    return static_cast<bool>(component.getProperties().getWithDefault("nowaveInvalid", false));
}

void NoCheatsLookAndFeel::paintInvalidEdge(juce::Graphics& g, Rectangle<float> bounds, float cornerRadius)
{
    g.setColour(col(tk::danger));
    g.drawRoundedRectangle(bounds.reduced(tk::focusRingWidth * 0.5f), cornerRadius - tk::focusRingWidth * 0.5f,
                           tk::focusRingWidth);
}

void NoCheatsLookAndFeel::drawButtonBackground(juce::Graphics& g, juce::Button& button, const Colour& backgroundColour,
                                               bool shouldDrawButtonAsHighlighted, bool shouldDrawButtonAsDown)
{
    const auto bounds = button.getLocalBounds().toFloat();
    const auto fill = effectiveFill(button, backgroundColour);
    const auto state = stateOf(button, shouldDrawButtonAsHighlighted, shouldDrawButtonAsDown, button.hasKeyboardFocus(false));
    fillButton(g, bounds, fill, state);
    if (state.focus && state.enabled)
        paintFocusRing(g, bounds, std::min(tk::radiusS, bounds.getHeight() * 0.5f));
    if (isInvalid(button))
        paintInvalidEdge(g, bounds, std::min(tk::radiusS, bounds.getHeight() * 0.5f));
}

void NoCheatsLookAndFeel::drawButtonText(juce::Graphics& g, juce::TextButton& button, bool, bool)
{
    const auto fill = effectiveFill(button, button.findColour(button.getToggleState() ? juce::TextButton::buttonOnColourId
                                                                                      : juce::TextButton::buttonColourId));
    labelButton(g, button.getLocalBounds().toFloat(), fill, button.getButtonText(), button.isEnabled());
}

void NoCheatsLookAndFeel::drawToggleButton(juce::Graphics& g, juce::ToggleButton& button,
                                           bool shouldDrawButtonAsHighlighted, bool shouldDrawButtonAsDown)
{
    const auto bounds = button.getLocalBounds().toFloat();
    const bool radio = button.getRadioGroupId() != 0;
    const auto box = switchBox(bounds, radio);
    const auto state = stateOf(button, shouldDrawButtonAsHighlighted, shouldDrawButtonAsDown, button.hasKeyboardFocus(false));
    if (radio)
        paintRadio(g, box, button.getToggleState(), state);
    else
        paintSwitch(g, box, button.getToggleState(), state);

    const float textX = box.getRight() + static_cast<float>(tk::space2);
    g.setFont(typography::text(tk::sizeCallout));
    g.setColour(dimmedIfDisabled(button.findColour(juce::ToggleButton::textColourId), button.isEnabled()));
    g.drawFittedText(button.getButtonText(),
                     Rectangle<float>(textX, 0.0f, std::max(0.0f, bounds.getRight() - textX), bounds.getHeight()).toNearestInt(),
                     juce::Justification::centredLeft, 1);
}

void NoCheatsLookAndFeel::changeToggleButtonWidthToFitText(juce::ToggleButton& button)
{
    const auto font = typography::text(tk::sizeCallout);
    const float box = switchBox(button.getLocalBounds().toFloat(), button.getRadioGroupId() != 0).getRight();
    button.setSize(static_cast<int>(std::ceil(box + static_cast<float>(tk::space2)
                                              + stringWidth(font, button.getButtonText()) + 2.0f)),
                   button.getHeight());
}

// --- Sliders --------------------------------------------------------------------------------------------

int NoCheatsLookAndFeel::getSliderThumbRadius(juce::Slider&)
{
    return static_cast<int>(kThumbRadius);
}

void NoCheatsLookAndFeel::drawLinearSlider(juce::Graphics& g, int x, int y, int width, int height, float sliderPos,
                                           float minSliderPos, float maxSliderPos, juce::Slider::SliderStyle style,
                                           juce::Slider& slider)
{
    if (style != juce::Slider::LinearHorizontal && style != juce::Slider::LinearVertical)
    {
        LookAndFeel_V4::drawLinearSlider(g, x, y, width, height, sliderPos, minSliderPos, maxSliderPos, style, slider);
        return;
    }
    // min/maxSliderPos are the positions of the lower and upper value of a two-value slider, not the
    // ends of the track; the proportion of the value (skew included) is the position of the thumb.
    const auto proportion = static_cast<float>(slider.valueToProportionOfLength(slider.getValue()));
    paintLinearSlider(g, Rectangle<float>(static_cast<float>(x), static_cast<float>(y), static_cast<float>(width),
                                          static_cast<float>(height)),
                      style == juce::Slider::LinearVertical, proportion,
                      stateOf(slider, slider.isMouseOverOrDragging(true), slider.isMouseButtonDown(true),
                              slider.hasKeyboardFocus(false)));
    if (isInvalid(slider))
        paintInvalidEdge(g, Rectangle<float>(static_cast<float>(x), static_cast<float>(y), static_cast<float>(width),
                                             static_cast<float>(height)),
                         tk::radiusS);
}

void NoCheatsLookAndFeel::drawRotarySlider(juce::Graphics& g, int x, int y, int width, int height,
                                           float sliderPosProportional, float rotaryStartAngle, float rotaryEndAngle,
                                           juce::Slider& slider)
{
    paintRotarySlider(g, Rectangle<float>(static_cast<float>(x), static_cast<float>(y), static_cast<float>(width),
                                          static_cast<float>(height)),
                      sliderPosProportional,
                      stateOf(slider, slider.isMouseOverOrDragging(true), slider.isMouseButtonDown(true),
                              slider.hasKeyboardFocus(false)),
                      rotaryStartAngle, rotaryEndAngle);
}

// --- Combo box, text editor, group box -----------------------------------------------------------------------

void NoCheatsLookAndFeel::drawComboBox(juce::Graphics& g, int width, int height, bool isButtonDown, int, int, int, int,
                                       juce::ComboBox& box)
{
    const Rectangle<float> bounds(static_cast<float>(width), static_cast<float>(height));
    const auto state = stateOf(box, box.isMouseOver(true), isButtonDown || box.isPopupActive(), box.hasKeyboardFocus(true));
    paintField(g, bounds, state);

    // Chevron, 8 x 4 px, 14 px from the right edge.
    const float cx = bounds.getRight() - 16.0f;
    const float cy = bounds.getCentreY();
    juce::Path chevron;
    chevron.startNewSubPath(cx - 4.0f, cy - 2.0f);
    chevron.lineTo(cx, cy + 2.0f);
    chevron.lineTo(cx + 4.0f, cy - 2.0f);
    g.setColour(dimmedIfDisabled(col(tk::textSecondary), box.isEnabled()));
    g.strokePath(chevron, juce::PathStrokeType(1.5f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
}

void NoCheatsLookAndFeel::positionComboBoxText(juce::ComboBox& box, juce::Label& label)
{
    label.setBounds(tk::space2, 1, std::max(0, box.getWidth() - tk::space2 - 28), box.getHeight() - 2);
    label.setFont(getComboBoxFont(box));
}

void NoCheatsLookAndFeel::fillTextEditorBackground(juce::Graphics& g, int width, int height, juce::TextEditor& editor)
{
    g.setColour(dimmedIfDisabled(editor.findColour(juce::TextEditor::backgroundColourId), editor.isEnabled()));
    g.fillRoundedRectangle(Rectangle<float>(static_cast<float>(width), static_cast<float>(height)), tk::radiusS);
}

void NoCheatsLookAndFeel::drawTextEditorOutline(juce::Graphics& g, int width, int height, juce::TextEditor& editor)
{
    const Rectangle<float> bounds(static_cast<float>(width), static_cast<float>(height));
    if (isInvalid(editor))
    {
        paintInvalidEdge(g, bounds, tk::radiusS);
        return;
    }
    if (editor.hasKeyboardFocus(true) && !editor.isReadOnly() && editor.isEnabled())
    {
        g.setColour(editor.findColour(juce::TextEditor::focusedOutlineColourId));
        g.drawRoundedRectangle(bounds.reduced(tk::focusRingWidth * 0.5f), tk::radiusS - tk::focusRingWidth * 0.5f,
                               tk::focusRingWidth);
        return;
    }
    g.setColour(dimmedIfDisabled(editor.findColour(juce::TextEditor::outlineColourId), editor.isEnabled()));
    g.drawRoundedRectangle(bounds.reduced(tk::borderWidth * 0.5f), tk::radiusS - tk::borderWidth * 0.5f, tk::borderWidth);
}

void NoCheatsLookAndFeel::drawGroupComponentOutline(juce::Graphics& g, int width, int height, const juce::String& text,
                                                    const juce::Justification&, juce::GroupComponent& group)
{
    const auto font = typography::text(tk::sizeFootnote, Weight::medium);
    const float textHeight = font.getHeight();
    const float indent = static_cast<float>(tk::space4);
    const float padding = 6.0f;
    const float textWidth = text.isEmpty()
                                ? 0.0f
                                : std::min(static_cast<float>(width) - 2.0f * indent,
                                           stringWidth(font, text) + 2.0f * padding);

    juce::Path outline;
    outline.addRoundedRectangle(0.5f, textHeight * 0.5f + 0.5f, static_cast<float>(width) - 1.0f,
                                static_cast<float>(height) - textHeight * 0.5f - 1.0f, tk::radiusM);
    {
        const juce::Graphics::ScopedSaveState state(g);
        if (textWidth > 0.0f)
            g.excludeClipRegion(Rectangle<int>(static_cast<int>(indent), 0, static_cast<int>(std::ceil(textWidth)),
                                               static_cast<int>(std::ceil(textHeight)) + 1));
        g.setColour(dimmedIfDisabled(group.findColour(juce::GroupComponent::outlineColourId), group.isEnabled()));
        g.strokePath(outline, juce::PathStrokeType(tk::borderWidth));
    }
    if (textWidth > 0.0f)
    {
        g.setFont(font);
        g.setColour(dimmedIfDisabled(group.findColour(juce::GroupComponent::textColourId), group.isEnabled()));
        g.drawText(text, Rectangle<float>(indent + padding, 0.0f, textWidth - 2.0f * padding, textHeight),
                   juce::Justification::centredLeft, true);
    }
}

// --- Popup menu, tooltip, scroll bar, focus outline ---------------------------------------------------------

void NoCheatsLookAndFeel::drawPopupMenuBackground(juce::Graphics& g, int width, int height)
{
    g.fillAll(findColour(juce::PopupMenu::backgroundColourId));
    g.setColour(col(tk::border));
    g.drawRect(0, 0, width, height, 1);
}

int NoCheatsLookAndFeel::getPopupMenuBorderSize()
{
    return tk::space1;
}

void NoCheatsLookAndFeel::getIdealPopupMenuItemSize(const juce::String& text, bool isSeparator,
                                                    int standardMenuItemHeight, int& idealWidth, int& idealHeight)
{
    LookAndFeel_V4::getIdealPopupMenuItemSize(text, isSeparator, standardMenuItemHeight, idealWidth, idealHeight);
    if (!isSeparator)
        idealHeight = std::max(idealHeight, tk::controlHeightM); // --menu-item-h
}

Rectangle<int> NoCheatsLookAndFeel::getTooltipBounds(const juce::String& tipText, juce::Point<int> screenPos,
                                                     Rectangle<int> parentArea)
{
    const auto layout = tooltipLayout(tipText, kTooltipMaxWidth - 2.0f * kTooltipPadX);
    const int width = static_cast<int>(std::ceil(layout.getWidth() + 2.0f * kTooltipPadX));
    const int height = static_cast<int>(std::ceil(layout.getHeight() + 2.0f * kTooltipPadY));
    return Rectangle<int>(screenPos.x > parentArea.getCentreX() ? screenPos.x - (width + 12) : screenPos.x + 12,
                          screenPos.y > parentArea.getCentreY() ? screenPos.y - (height + 6) : screenPos.y + 24, width,
                          height)
        .constrainedWithin(parentArea);
}

void NoCheatsLookAndFeel::drawTooltip(juce::Graphics& g, const juce::String& text, int width, int height)
{
    const Rectangle<float> bounds(static_cast<float>(width), static_cast<float>(height));
    g.setColour(findColour(juce::TooltipWindow::backgroundColourId));
    g.fillRoundedRectangle(bounds, tk::radiusS);
    g.setColour(findColour(juce::TooltipWindow::outlineColourId));
    g.drawRoundedRectangle(bounds.reduced(tk::borderWidth * 0.5f), tk::radiusS - tk::borderWidth * 0.5f, tk::borderWidth);
    tooltipLayout(text, static_cast<float>(width) - 2.0f * kTooltipPadX)
        .draw(g, bounds.reduced(kTooltipPadX, kTooltipPadY));
}

int NoCheatsLookAndFeel::getDefaultScrollbarWidth()
{
    return tk::space3;
}

void NoCheatsLookAndFeel::drawScrollbar(juce::Graphics& g, juce::ScrollBar& bar, int x, int y, int width, int height,
                                        bool isScrollbarVertical, int thumbStartPosition, int thumbSize,
                                        bool isMouseOver, bool isMouseDown)
{
    const Rectangle<float> area(static_cast<float>(x), static_cast<float>(y), static_cast<float>(width),
                                static_cast<float>(height));
    if (isMouseOver || isMouseDown)
    {
        g.setColour(col(tk::fill1));
        g.fillRoundedRectangle(area, std::min(area.getWidth(), area.getHeight()) * 0.5f);
    }
    if (thumbSize <= 0)
        return;
    const auto thumb = isScrollbarVertical
        ? Rectangle<float>(area.getX() + 3.0f, static_cast<float>(thumbStartPosition), area.getWidth() - 6.0f,
                           static_cast<float>(thumbSize))
        : Rectangle<float>(static_cast<float>(thumbStartPosition), area.getY() + 3.0f, static_cast<float>(thumbSize),
                           area.getHeight() - 6.0f);
    const auto rest = bar.findColour(juce::ScrollBar::thumbColourId);
    g.setColour(isMouseDown ? col(tk::textSecondary) : isMouseOver ? col(tk::textDim) : rest);
    g.fillRoundedRectangle(thumb, std::min(thumb.getWidth(), thumb.getHeight()) * 0.5f);
}

std::unique_ptr<juce::FocusOutline> NoCheatsLookAndFeel::createFocusOutlineForComponent(juce::Component&)
{
    struct RingProperties final : public juce::FocusOutline::OutlineWindowProperties
    {
        Rectangle<int> getOutlineBounds(juce::Component& component) override
        {
            return component.getScreenBounds().expanded(kFocusOutlineMargin);
        }

        void drawOutline(juce::Graphics& g, int width, int height) override
        {
            NoCheatsLookAndFeel::paintFocusRing(g, Rectangle<float>(static_cast<float>(width), static_cast<float>(height)),
                                                tk::radiusS + static_cast<float>(kFocusOutlineMargin));
        }
    };
    return std::make_unique<juce::FocusOutline>(std::make_unique<RingProperties>());
}
} // namespace nowave
