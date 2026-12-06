// LookAndFeel of the No Cheats design system (phase-5 plan 3.1, P5-05): colours from the tokens
// (ui/Palette.h), fonts from ui/Typography.h, own drawing of buttons, switches, sliders (1:1 with
// the pointer, no springs, no animation), combo boxes, popup menus, tooltips, scroll bars, text
// editors, group boxes and the focus ring (2 px --accent). Radii 8/12, control heights 24/32.
//
// Look of the standard widgets:
//   TextButton    --accent-fill (hover and pressed from the tokens), text --on-accent-fill. A
//                 toggling button (setClickingTogglesState) rests as a secondary button (--fill-2,
//                 hover --fill-3, pressed --fill-3 + --fill-1, text --text-primary) and turns
//                 --accent-fill when on. Any other fill set through TextButton::buttonColourId is
//                 drawn as given, with lighter hover and darker pressed variants.
//   ToggleButton  a switch (28 x 16, pill); with a radio group id a round radio dot.
//   ComboBox, TextEditor  --field-bg with a --field-border edge, focus: --accent edge, 2 px.
//   PopupMenu, tooltip    --panel-elevated, hover --surface-3, text --text-primary.
//
// Use: in the plugin only on the editor (setLookAndFeel on the editor, the children inherit it,
// setLookAndFeel(nullptr) before the editor goes); never LookAndFeel::setDefaultLookAndFeel in the
// plugin, it is global per DLL (plan section 5). The standalone app may set it as the default
// (P5-13). The object must outlive every component that uses it. While it lives it keeps the
// embedded typefaces cached (ui/Typography.h).
//
// The static paint functions draw one widget in an explicit state. The overrides read the state
// from the component and call them, and the widget gallery of the tests (state forced: hover,
// pressed, focus) calls them directly, so both draw the same pixels. They draw inside `bounds`
// (the focus ring too; the switch ring sits 2 px outside its box, leave a 4 px margin), use only
// tokens and need no component.
//
// Threads: message thread only. Errors: none.
#pragma once

#include <juce_gui_basics/juce_gui_basics.h>

#include <memory>

namespace nowave
{
class NoCheatsLookAndFeel : public juce::LookAndFeel_V4
{
public:
    NoCheatsLookAndFeel();
    ~NoCheatsLookAndFeel() override;

    /** State of a widget as the design system distinguishes it. */
    struct WidgetState
    {
        bool hover = false;
        bool pressed = false;
        bool focus = false;
        bool enabled = true;
    };

    /**
     * Marks a control whose value is invalid: it gets a 2 px --danger edge (text editors, buttons and
     * linear sliders; the edge replaces the focus edge of a text editor). The mark is a property of the
     * component, so callers need no colour; it repaints the component.
     */
    static void setInvalid(juce::Component& component, bool invalid);
    static bool isInvalid(const juce::Component& component);
    /** The --danger edge of an invalid control, inside `bounds`. */
    static void paintInvalidEdge(juce::Graphics& g, juce::Rectangle<float> bounds, float cornerRadius);

    /** Focus ring, 2 px --accent, inside `bounds`. */
    static void paintFocusRing(juce::Graphics& g, juce::Rectangle<float> bounds, float cornerRadius);
    /** Button: fill (see the class comment), optional centred label, focus ring. */
    static void paintButton(juce::Graphics& g, juce::Rectangle<float> bounds, juce::Colour fill,
                            const juce::String& text, WidgetState state);
    /** Switch in `box` (28 x 16 is the design size; the pill follows the box height). */
    static void paintSwitch(juce::Graphics& g, juce::Rectangle<float> box, bool on, WidgetState state);
    /** Field (combo box, text editor): --field-bg, edge, focus edge. */
    static void paintField(juce::Graphics& g, juce::Rectangle<float> bounds, WidgetState state);
    /** Linear slider in `area`; `position` 0..1 from the left (bottom when vertical). */
    static void paintLinearSlider(juce::Graphics& g, juce::Rectangle<float> area, bool vertical, float position,
                                  WidgetState state);
    /** Rotary slider in `area`; `position` 0..1 between the two angles (JUCE rotary defaults). */
    static void paintRotarySlider(juce::Graphics& g, juce::Rectangle<float> area, float position, WidgetState state,
                                  float startAngle = juce::MathConstants<float>::pi * 1.2f,
                                  float endAngle = juce::MathConstants<float>::pi * 2.8f);

    // Typefaces, fonts
    juce::Typeface::Ptr getTypefaceForFont(const juce::Font&) override;
    juce::Font getTextButtonFont(juce::TextButton&, int buttonHeight) override;
    juce::Font getComboBoxFont(juce::ComboBox&) override;
    juce::Font getPopupMenuFont() override;
    juce::Font getLabelFont(juce::Label&) override;
    juce::Font getSliderPopupFont(juce::Slider&) override;
    juce::Font getAlertWindowTitleFont() override;
    juce::Font getAlertWindowMessageFont() override;
    juce::Font getAlertWindowFont() override;

    // Buttons
    void drawButtonBackground(juce::Graphics&, juce::Button&, const juce::Colour& backgroundColour,
                              bool shouldDrawButtonAsHighlighted, bool shouldDrawButtonAsDown) override;
    void drawButtonText(juce::Graphics&, juce::TextButton&, bool shouldDrawButtonAsHighlighted,
                        bool shouldDrawButtonAsDown) override;
    void drawToggleButton(juce::Graphics&, juce::ToggleButton&, bool shouldDrawButtonAsHighlighted,
                          bool shouldDrawButtonAsDown) override;
    void changeToggleButtonWidthToFitText(juce::ToggleButton&) override;

    // Sliders
    int getSliderThumbRadius(juce::Slider&) override;
    void drawLinearSlider(juce::Graphics&, int x, int y, int width, int height, float sliderPos, float minSliderPos,
                          float maxSliderPos, juce::Slider::SliderStyle, juce::Slider&) override;
    void drawRotarySlider(juce::Graphics&, int x, int y, int width, int height, float sliderPosProportional,
                          float rotaryStartAngle, float rotaryEndAngle, juce::Slider&) override;

    // Combo box, text editor, group box
    void drawComboBox(juce::Graphics&, int width, int height, bool isButtonDown, int buttonX, int buttonY,
                      int buttonW, int buttonH, juce::ComboBox&) override;
    void positionComboBoxText(juce::ComboBox&, juce::Label&) override;
    void fillTextEditorBackground(juce::Graphics&, int width, int height, juce::TextEditor&) override;
    void drawTextEditorOutline(juce::Graphics&, int width, int height, juce::TextEditor&) override;
    void drawGroupComponentOutline(juce::Graphics&, int width, int height, const juce::String& text,
                                   const juce::Justification&, juce::GroupComponent&) override;

    // Popup menu, tooltip, scroll bar, focus outline
    void drawPopupMenuBackground(juce::Graphics&, int width, int height) override;
    int getPopupMenuBorderSize() override;
    void getIdealPopupMenuItemSize(const juce::String& text, bool isSeparator, int standardMenuItemHeight,
                                   int& idealWidth, int& idealHeight) override;
    juce::Rectangle<int> getTooltipBounds(const juce::String& tipText, juce::Point<int> screenPos,
                                          juce::Rectangle<int> parentArea) override;
    void drawTooltip(juce::Graphics&, const juce::String& text, int width, int height) override;
    int getDefaultScrollbarWidth() override;
    void drawScrollbar(juce::Graphics&, juce::ScrollBar&, int x, int y, int width, int height, bool isScrollbarVertical,
                       int thumbStartPosition, int thumbSize, bool isMouseOver, bool isMouseDown) override;
    std::unique_ptr<juce::FocusOutline> createFocusOutlineForComponent(juce::Component&) override;

private:
    std::shared_ptr<void> typefaceKeeper; // keeps the embedded typefaces cached (Typography.cpp)

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(NoCheatsLookAndFeel)
};
} // namespace nowave
