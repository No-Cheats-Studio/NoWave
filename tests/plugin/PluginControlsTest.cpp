// Bottom control bar, sources panel and level legend in the token style (phase-5 plan P5-08b, label
// controls). The tests measure the real components with the NoCheatsLookAndFeel, no window needed:
//   - the bar's height follows its width (strip rows), the editor gives it the width it will get;
//   - nothing in the bar overlaps, leaves the bar or is cut off (every caption, choice, value box and
//     switch is measured against the width its control really has), for every listener/source type;
//   - every slider, choice and switch of the bar still is an attachment to exactly one parameter, in
//     both directions;
//   - the sources panel shows "On", the titles and the choices whole.
// The gallery [.ui-gallery][controls] writes the pictures of entwurf/leisten-*.png (software
// snapshots, the 3D area stays empty); the file name prefix comes from $NOWAVE_LEISTEN_PREFIX
// (default "leisten"), so the same test makes the "before" set on an old tree.

#include "PluginEditor.h"
#include "PluginProcessor.h"
#include "PluginTestSupport.h"
#include "parameters/ParameterLayout.h"
#include "ui/BottomControlBar.h"
#include "ui/EditorLayout.h"
#include "ui/LevelLegendComponent.h"
#include "ui/NoCheatsLookAndFeel.h"
#include "ui/Palette.h"
#include "ui/SidePanelHost.h"
#include "ui/SourcesPanel.h"
#include "ui/Typography.h"

#include <nowave/engine/Engine.h>
#include <nowave/juce/DeviceMenu.h>

#include <juce_gui_basics/juce_gui_basics.h>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <array>
#include <map>
#include <memory>
#include <string>
#include <vector>

namespace
{
namespace tk = nowave::token;
using nowave::plugintest::setParameter;

float textWidth(const juce::Font& font, const juce::String& text)
{
    juce::GlyphArrangement glyphs;
    glyphs.addLineOfText(font, text, 0.0f, 0.0f);
    return glyphs.getBoundingBox(0, -1, true).getWidth();
}

/** A bar of its own in the look and feel of the editor, built on a processor (CPU device). */
struct BarFixture
{
    NoWaveAudioProcessor processor;
    nowave::NoCheatsLookAndFeel lookAndFeel;
    std::unique_ptr<nowave::BottomControlBar> bar;

    BarFixture()
    {
        processor.setDevice(nowave::DeviceId::cpu());
        bar = std::make_unique<nowave::BottomControlBar>(
            processor.getAPVTS(), [] {}, nowave::juce_adapter::makeDeviceMenu(nowave::Engine::listDevices()),
            processor.getDevice(), [](const nowave::DeviceId&) {}, [] { return nowave::EngineStatus {}; });
        bar->setLookAndFeel(&lookAndFeel);
    }
    ~BarFixture() { bar->setLookAndFeel(nullptr); }

    /** Sizes the bar to the height it asks for at `width`. */
    void sizeTo(int width)
    {
        bar->setBounds(0, 0, width, 400);
        bar->setSize(width, bar->getPreferredHeight(width));
    }
};

/** The listener and source types of a processor: input 0 microphone, 1 ears, 2 PA; output 0 vocal, 1 box, 2 PA. */
void setTypes(NoWaveAudioProcessor& processor, int input, int output)
{
    setParameter(processor, nowave::ParamIDs::inputType, static_cast<float>(input));
    setParameter(processor, nowave::ParamIDs::outputType, static_cast<float>(output));
}

struct TypeCase
{
    const char* name;
    int input, output;
};
constexpr std::array<TypeCase, 4> kTypeCases { { { "microphone + vocal", 0, 0 },
                                                 { "ears + speaker box", 1, 1 },
                                                 { "PA microphones", 2, 0 },
                                                 { "PA speakers + microphone", 0, 2 } } };

template <typename T>
void collect(juce::Component& root, std::vector<T*>& out)
{
    for (auto* child : root.getChildren())
    {
        if (auto* typed = dynamic_cast<T*>(child))
            out.push_back(typed);
        collect(*child, out);
    }
}

/** Visible direct children of the bar with a non-empty box. */
std::vector<juce::Component*> shownChildren(juce::Component& parent)
{
    std::vector<juce::Component*> shown;
    for (auto* child : parent.getChildren())
        if (child->isVisible() && !child->getBounds().isEmpty())
            shown.push_back(child);
    return shown;
}

/** Text area of a combo box: its inner label less the label border. */
int comboTextWidth(juce::ComboBox& box)
{
    for (auto* child : box.getChildren())
        if (auto* label = dynamic_cast<juce::Label*>(child))
            return label->getWidth() - label->getBorderSize().getLeftAndRight();
    return box.getWidth();
}

constexpr int kSwitchWidth = 28; // NoCheatsLookAndFeel switch box (ToggleButton)

/** Reports every cut-off text of the bar (empty = none). */
std::vector<std::string> cutOffTexts(nowave::BottomControlBar& bar)
{
    std::vector<std::string> cut;
    const auto report = [&cut](const juce::String& what, float needed, int available)
    {
        if (needed > static_cast<float>(available) + 0.01f)
            cut.push_back((what + ": needs " + juce::String(needed, 1) + " px, has " + juce::String(available)).toStdString());
    };

    // Captions and titles in the font they are painted in, within their padding. Not one bound font
    // for all: the system font of text() is Segoe UI on Windows, Lucida Grande on macOS and the
    // fontconfig choice on Linux, and an upper bound that fits one of them does not fit the others.
    std::vector<nowave::TextLine*> lines;
    collect(bar, lines);
    for (auto* line : lines)
        if (line->isVisible() && !line->getBounds().isEmpty() && line->getParentComponent() == &bar)
            report("caption '" + line->getText() + "'", textWidth(line->getTextFont(), line->getText()),
                   line->getWidth() - 2 * line->getHorizontalPadding());

    std::vector<juce::ComboBox*> combos;
    collect(bar, combos);
    for (auto* box : combos)
    {
        if (!box->isVisible() || box->getBounds().isEmpty())
            continue;
        const auto font = nowave::typography::text(tk::sizeCallout);
        float widest = 0.0f;
        for (int i = 0; i < box->getNumItems(); ++i)
            widest = std::max(widest, textWidth(font, box->getItemText(i)));
        // The device menu lists names of the graphics cards (any length, shortened with an ellipsis,
        // full name in the tooltip); its selected entry alone has to fit.
        if (box->getTitle() == "Device")
            widest = textWidth(font, box->getText());
        report("choice '" + box->getTitle() + "'", widest, comboTextWidth(*box));
    }

    std::vector<juce::Slider*> sliders;
    collect(bar, sliders);
    const auto valueFont = nowave::typography::mono(tk::sizeFootnote);
    for (auto* slider : sliders)
    {
        if (!slider->isVisible() || slider->getBounds().isEmpty() || slider->getTextBoxPosition() == juce::Slider::NoTextBox)
            continue;
        float widest = 0.0f;
        for (const double value : { slider->getMinimum(), slider->getMaximum(), slider->getValue() })
            widest = std::max(widest, textWidth(valueFont, slider->getTextFromValue(value)));
        const int box = std::min(slider->getTextBoxWidth(), slider->getWidth());
        report("value '" + slider->getTitle() + "'", widest + 2.0f, box);
        if (slider->getTextBoxWidth() > slider->getWidth())
            cut.push_back(("value box of '" + slider->getTitle() + "' wider than its slider").toStdString());
    }

    std::vector<juce::TextEditor*> editors;
    collect(bar, editors);
    for (auto* editor : editors)
        if (editor->isVisible() && !editor->getBounds().isEmpty())
            report("editor '" + editor->getTitle() + "'", textWidth(valueFont, "-120.0") + 8.0f, editor->getWidth());

    std::vector<juce::ToggleButton*> toggles;
    collect(bar, toggles);
    const auto switchFont = nowave::typography::text(tk::sizeCallout);
    for (auto* toggle : toggles)
        if (toggle->isVisible() && !toggle->getBounds().isEmpty())
            report("switch '" + toggle->getButtonText() + "'",
                   static_cast<float>(kSwitchWidth + tk::space2) + textWidth(switchFont, toggle->getButtonText()),
                   toggle->getWidth());
    return cut;
}

/** Overlaps and escapes among the visible direct children of the bar. */
std::vector<std::string> layoutFaults(nowave::BottomControlBar& bar)
{
    std::vector<std::string> faults;
    const auto shown = shownChildren(bar);
    const auto name = [](juce::Component* c)
    {
        return c->getTitle().isNotEmpty() ? c->getTitle() : c->getName().isNotEmpty() ? c->getName() : juce::String(typeid(*c).name());
    };
    for (std::size_t i = 0; i < shown.size(); ++i)
    {
        if (!bar.getLocalBounds().contains(shown[i]->getBounds()))
            faults.push_back(("outside the bar: " + name(shown[i])).toStdString());
        for (std::size_t j = i + 1; j < shown.size(); ++j)
            if (shown[i]->getBounds().intersects(shown[j]->getBounds()))
                faults.push_back(("overlap: " + name(shown[i]) + " / " + name(shown[j])).toStdString());
    }
    return faults;
}

void checkNothing(const std::vector<std::string>& findings)
{
    for (const auto& finding : findings)
        FAIL_CHECK(finding);
    CHECK(findings.empty());
}

/** Values of all parameters by id. */
std::map<juce::String, float> parameterValues(NoWaveAudioProcessor& processor)
{
    std::map<juce::String, float> values;
    for (auto* parameter : processor.getParameters())
        if (auto* withId = dynamic_cast<juce::AudioProcessorParameterWithID*>(parameter))
            values[withId->paramID] = parameter->getValue();
    return values;
}

/** The ids whose value differs between two snapshots. */
std::vector<juce::String> changedIds(const std::map<juce::String, float>& before, const std::map<juce::String, float>& after)
{
    std::vector<juce::String> ids;
    for (const auto& [id, value] : after)
        if (std::abs(value - before.at(id)) > 1.0e-6f)
            ids.push_back(id);
    return ids;
}
} // namespace

TEST_CASE("Bottom bar: the strip has one row in a wide bar and two in a narrow one, the height follows the width",
          "[plugin][controls]")
{
    BarFixture fixture;
    auto& bar = *fixture.bar;
    constexpr int rowStep = nowave::BottomControlBar::kRowHeight + nowave::BottomControlBar::kRowGap;

    SECTION("rows and height at the widths of the plan (bar widths of the editor sizes)")
    {
        // 800 = a 1200 px editor with a side panel open; 880 = the smallest editor; 1860 = 1920 px
        // editor, rail only. A narrower bar never has fewer rows, and one row less is rowStep less.
        int previousHeight = 1 << 20;
        int previousRows = 99;
        for (const int width : { 800, 880, 1000, 1100, 1280, 1400, 1536, 1860 })
        {
            INFO("width " << width);
            const int rows = bar.getStripRows(width);
            CHECK(rows >= 1);
            CHECK(rows <= previousRows);
            CHECK(bar.getPreferredHeight(width) <= previousHeight);
            previousRows = rows;
            previousHeight = bar.getPreferredHeight(width);
            CHECK(bar.getPreferredHeight(width)
                  == bar.getPreferredHeight(2000) + (rows - bar.getStripRows(2000)) * rowStep);
        }
        CHECK(bar.getStripRows(800) == 2);
        CHECK(bar.getStripRows(880) == 2);
        CHECK(bar.getStripRows(1860) == 1);
        CHECK(bar.getPreferredHeight(880) - bar.getPreferredHeight(1860) == rowStep);
    }

    SECTION("the bar at the smallest editor leaves the 3D view its minimum height")
    {
        // 880 x 560 editor: top bar, hint line and bar leave at least kMinViewportHeight for the view.
        const int free = nowave::layout::kMinEditorHeight - nowave::layout::kTopBarHeight - nowave::layout::kHintHeight
                         - bar.getPreferredHeight(880);
        CHECK(free >= nowave::layout::kMinViewportHeight);
    }

    SECTION("the bar's height is the preferred height at its own width")
    {
        fixture.sizeTo(1280);
        CHECK(bar.getHeight() == bar.getPreferredHeight(1280));
        fixture.sizeTo(880);
        CHECK(bar.getHeight() == bar.getPreferredHeight(880));
    }

    SECTION("PA channel rows and the position rows add their height at every width")
    {
        const int base = bar.getPreferredHeight(880);
        setTypes(fixture.processor, 2, 0);
        CHECK(bar.getPreferredHeight(880) > base);
        setTypes(fixture.processor, 0, 0);
        CHECK(bar.getPreferredHeight(880) == base);
    }
}

TEST_CASE("Bottom bar: nothing overlaps, leaves the bar or is cut off at any width and for every type",
          "[plugin][controls]")
{
    BarFixture fixture;
    for (const auto& type : kTypeCases)
    {
        setTypes(fixture.processor, type.input, type.output);
        for (const int width : { 800, 880, 1000, 1280, 1536, 1860, 2400 })
        {
            INFO(type.name << " at " << width << " px");
            fixture.sizeTo(width);
            checkNothing(layoutFaults(*fixture.bar));
            checkNothing(cutOffTexts(*fixture.bar));
        }
    }
}

TEST_CASE("Bottom bar: controls are at least 24 px high and reachable by Tab, every control has a name",
          "[plugin][controls]")
{
    BarFixture fixture;
    for (const auto& type : kTypeCases)
    {
        setTypes(fixture.processor, type.input, type.output);
        fixture.sizeTo(880);
        INFO(type.name);
        std::vector<juce::Component*> controls;
        std::vector<juce::Slider*> sliders;
        std::vector<juce::ComboBox*> combos;
        std::vector<juce::TextEditor*> editors;
        std::vector<juce::ToggleButton*> toggles;
        collect(*fixture.bar, sliders);
        collect(*fixture.bar, combos);
        collect(*fixture.bar, editors);
        collect(*fixture.bar, toggles);
        for (auto* s : sliders)
            if (s->getParentComponent() == fixture.bar.get())
                controls.push_back(s);
        for (auto* c : combos) controls.push_back(c);
        for (auto* e : editors)
            if (e->getParentComponent() == fixture.bar.get())
                controls.push_back(e);
        for (auto* t : toggles) controls.push_back(t);
        for (auto* control : controls)
        {
            if (!control->isVisible() || control->getBounds().isEmpty())
                continue;
            INFO(control->getTitle());
            CHECK(control->getHeight() >= nowave::layout::kMinControlHeight);
            CHECK(control->getTitle().isNotEmpty()); // the screen reader's name
            CHECK(control->getWantsKeyboardFocus());
        }
    }
}

TEST_CASE("Bottom bar: every slider, choice and switch is still an attachment to one parameter, both ways",
          "[plugin][controls][attachments]")
{
    BarFixture fixture;
    auto& processor = fixture.processor;
    // PA types show all four PA channels; the others are hidden but still attached.
    fixture.sizeTo(880);

    std::vector<juce::Slider*> sliders;
    collect(*fixture.bar, sliders);
    std::vector<juce::Slider*> own; // not the value boxes' internals
    for (auto* slider : sliders)
        own.push_back(slider);
    // 9 per object panel (2), 5 per PA channel (4), ray density and bounces, input, dry/wet, output.
    CHECK(own.size() == 2u * 9u + 4u * 5u + 2u + 3u);

    std::vector<juce::String> seen;
    for (auto* slider : own)
    {
        INFO(slider->getTitle());
        const auto before = parameterValues(processor);
        const double original = slider->getValue();
        const double target = original + (slider->getMaximum() - original) * 0.5 > original + 1.0e-9
                                  ? original + (slider->getMaximum() - original) * 0.5
                                  : original - (original - slider->getMinimum()) * 0.5;
        slider->setValue(target, juce::sendNotificationSync);
        const auto ids = changedIds(before, parameterValues(processor));
        REQUIRE(ids.size() == 1u); // exactly one parameter
        CHECK(std::find(seen.begin(), seen.end(), ids[0]) == seen.end()); // and no other slider has it
        seen.push_back(ids[0]);

        // Parameter -> slider: put the parameter back, the slider follows.
        auto* parameter = processor.getAPVTS().getParameter(ids[0]);
        REQUIRE(parameter != nullptr);
        const double moved = slider->getValue();
        parameter->setValueNotifyingHost(before.at(ids[0]));
        CHECK(slider->getValue() == Catch::Approx(original).margin(0.51));
        CHECK(slider->getValue() != Catch::Approx(moved).margin(1.0e-9));
    }
    CHECK(seen.size() == own.size());

    std::vector<juce::ComboBox*> combos;
    collect(*fixture.bar, combos);
    int attachedCombos = 0;
    for (auto* box : combos)
    {
        if (box->getTitle() == "Device")
            continue; // the device is not a parameter (processor.setDevice)
        INFO(box->getTitle());
        const auto before = parameterValues(processor);
        const int original = box->getSelectedItemIndex();
        const int other = (original + 1) % box->getNumItems();
        box->setSelectedItemIndex(other, juce::sendNotificationSync);
        const auto ids = changedIds(before, parameterValues(processor));
        REQUIRE(ids.size() == 1u);
        ++attachedCombos;

        auto* parameter = processor.getAPVTS().getParameter(ids[0]);
        parameter->setValueNotifyingHost(before.at(ids[0]));
        CHECK(box->getSelectedItemIndex() == original);
    }
    CHECK(attachedCombos == 8);

    std::vector<juce::ToggleButton*> toggles;
    collect(*fixture.bar, toggles);
    int attachedToggles = 0;
    for (auto* toggle : toggles)
    {
        if (toggle->getButtonText() != "Show rays")
            continue; // "Position" only folds the X/Y/Z rows
        const auto before = parameterValues(processor);
        toggle->setToggleState(!toggle->getToggleState(), juce::sendNotificationSync);
        const auto ids = changedIds(before, parameterValues(processor));
        REQUIRE(ids.size() == 1u);
        ++attachedToggles;
        processor.getAPVTS().getParameter(ids[0])->setValueNotifyingHost(before.at(ids[0]));
        CHECK(toggle->getToggleState() == (before.at(ids[0]) > 0.5f));
    }
    CHECK(attachedToggles == 1);
}

TEST_CASE("Bottom bar: the status line and the device caption keep their place and colour", "[plugin][controls]")
{
    BarFixture fixture;
    fixture.sizeTo(880);
    std::vector<nowave::TextLine*> lines;
    collect(*fixture.bar, lines);
    nowave::TextLine* status = nullptr;
    for (auto* line : lines)
        if (line->getText() == "Idle" || line->getText() == "No room" || line->getText() == "No device")
            status = line;
    REQUIRE(status != nullptr);
    CHECK(status->isVisible());
    CHECK(status->getJustificationType() == juce::Justification::centredRight);
    CHECK(status->getHeight() >= nowave::layout::kMinControlHeight);
    // It sits in the last row of the strip, right of the cells, on the row of the controls.
    CHECK(status->getBottom() <= nowave::BottomControlBar::kRowHeight * fixture.bar->getStripRows(880)
                                        + nowave::BottomControlBar::kRowGap * (fixture.bar->getStripRows(880) - 1)
                                        + tk::space2);
}

TEST_CASE("Editor: the bottom bar gets the height of its width, the 3D view keeps its minimum",
          "[plugin][controls][editor]")
{
    struct Size
    {
        int width, height;
    };
    for (const Size size : { Size { 880, 560 }, Size { 1280, 800 }, Size { 1536, 864 }, Size { 1920, 1200 } })
        for (const char* panel : { "", "generator" })
        {
            INFO(size.width << " x " << size.height << " panel '" << panel << "'");
            NoWaveAudioProcessor processor;
            processor.setDevice(nowave::DeviceId::cpu());
            REQUIRE(processor.loadRoomPreset(nowave::RoomPresetId::Studio).wasOk());
            NoWaveAudioProcessorEditor editor(processor);
            editor.setSize(size.width, size.height);
            if (juce::String(panel).isNotEmpty())
                editor.getSidePanels().openPanel(panel);

            auto& bar = editor.getBottomBar();
            const auto& rects = editor.getLayoutRects();
            CHECK(bar.getBounds() == rects.bottomBar);
            CHECK(bar.getHeight() == bar.getPreferredHeight(bar.getWidth()));
            CHECK(rects.viewport.getWidth() >= nowave::layout::kMinViewportWidth);
            CHECK(rects.viewport.getHeight() >= nowave::layout::kMinViewportHeight);
            CHECK(rects.bottomBar.getBottom() == editor.getHeight());
            checkNothing(layoutFaults(bar));
            checkNothing(cutOffTexts(bar));
        }
}

TEST_CASE("Sources panel: 'On', the titles, the choices and the hints are shown whole", "[plugin][controls]")
{
    NoWaveAudioProcessor processor;
    processor.setDevice(nowave::DeviceId::cpu());
    nowave::NoCheatsLookAndFeel lookAndFeel;
    nowave::SourcesPanel panel(processor.getAPVTS(), [](int) { return 0; });
    panel.setLookAndFeel(&lookAndFeel);
    panel.refreshBusStatus();
    panel.setBounds(0, 0, nowave::SourcesPanel::getPreferredWidth(), 640);

    std::vector<std::string> cut;
    const auto report = [&cut](const juce::String& what, float needed, int available)
    {
        if (needed > static_cast<float>(available) + 0.01f)
            cut.push_back((what + ": needs " + juce::String(needed, 1) + " px, has " + juce::String(available)).toStdString());
    };

    std::vector<nowave::TextLine*> lines;
    collect(panel, lines);
    REQUIRE(lines.size() >= 1u + 3u * 8u); // main line + per sidechain title, hint and six names
    const auto labelFont = nowave::typography::text(tk::sizeCallout, nowave::typography::Weight::bold);
    for (auto* line : lines)
    {
        if (!line->isVisible() && line->getText() != "Bus not connected in the host")
            continue;
        report("text '" + line->getText() + "'", textWidth(labelFont, line->getText()), line->getWidth());
    }

    std::vector<juce::ToggleButton*> toggles;
    collect(panel, toggles);
    REQUIRE(toggles.size() == 3u);
    const auto switchFont = nowave::typography::text(tk::sizeCallout);
    for (auto* toggle : toggles)
    {
        CHECK(toggle->getButtonText() == "On");
        CHECK(toggle->getHeight() >= nowave::layout::kMinControlHeight);
        report("switch 'On'", static_cast<float>(kSwitchWidth + tk::space2) + textWidth(switchFont, "On"), toggle->getWidth());
    }

    std::vector<juce::ComboBox*> combos;
    collect(panel, combos);
    REQUIRE(combos.size() == 3u);
    for (auto* box : combos)
    {
        float widest = 0.0f;
        for (int i = 0; i < box->getNumItems(); ++i)
            widest = std::max(widest, textWidth(nowave::typography::text(tk::sizeCallout), box->getItemText(i)));
        report("type '" + box->getTitle() + "'", widest, comboTextWidth(*box));
        CHECK(box->getHeight() >= nowave::layout::kMinControlHeight);
    }

    std::vector<juce::Slider*> sliders;
    collect(panel, sliders);
    REQUIRE(sliders.size() == 18u);
    const auto valueFont = nowave::typography::mono(tk::sizeFootnote);
    for (auto* slider : sliders)
    {
        float widest = 0.0f;
        for (const double value : { slider->getMinimum(), slider->getMaximum() })
            widest = std::max(widest, textWidth(valueFont, slider->getTextFromValue(value)));
        report("value '" + slider->getTitle() + "'", widest + 2.0f, std::min(slider->getTextBoxWidth(), slider->getWidth()));
        CHECK(slider->getHeight() >= nowave::layout::kMinControlHeight);
        CHECK(slider->getTitle().isNotEmpty());
    }
    checkNothing(cut);
    panel.setLookAndFeel(nullptr);
}

TEST_CASE("Sources panel: the sliders stay attached to the sc{n}_* parameters", "[plugin][controls][attachments]")
{
    NoWaveAudioProcessor processor;
    nowave::SourcesPanel panel(processor.getAPVTS(), [](int) { return 1; });
    panel.setBounds(0, 0, nowave::SourcesPanel::getPreferredWidth(), 640);
    for (std::size_t n = 0; n < nowave::ParamIDs::kNumSidechains; ++n)
    {
        const auto& ids = nowave::ParamIDs::sidechains[n];
        for (const char* id : { ids.gain, ids.x, ids.y, ids.z, ids.yaw, ids.pitch })
        {
            INFO(id);
            auto* slider = panel.findSlider(id);
            REQUIRE(slider != nullptr);
            auto* parameter = processor.getAPVTS().getParameter(id);
            REQUIRE(parameter != nullptr);
            const float before = parameter->getValue();
            slider->setValue(slider->proportionOfLengthToValue(before > 0.5f ? 0.2 : 0.8), juce::sendNotificationSync);
            CHECK(parameter->getValue() != Catch::Approx(before).margin(1.0e-4));
            parameter->setValueNotifyingHost(before);
            CHECK(slider->valueToProportionOfLength(slider->getValue()) == Catch::Approx(before).margin(0.02));
        }
    }
}

juce::TextEditor* findEditor(juce::Component& root, const juce::String& title)
{
    std::vector<juce::TextEditor*> editors;
    collect(root, editors);
    for (auto* editor : editors)
        if (editor->getTitle() == title)
            return editor;
    return nullptr;
}

TEST_CASE("Bottom bar: Dry/Wet has the same edged entry field as Input and Output dB (P5-14b)", "[plugin][controls]")
{
    BarFixture fixture;
    fixture.sizeTo(880);
    auto& processor = fixture.processor;
    auto* dryWet = findEditor(*fixture.bar, "Dry/wet (percent)");
    auto* input = findEditor(*fixture.bar, "Input gain (dB)");
    REQUIRE(dryWet != nullptr);
    REQUIRE(input != nullptr);

    SECTION("same look and size as the gain fields, in the cell of the Dry/Wet dial")
    {
        CHECK(dryWet->isVisible());
        CHECK(dryWet->getHeight() == input->getHeight());
        CHECK(dryWet->getBottom() == input->getBottom());
        CHECK(dryWet->getWidth() > 0);
        for (const int id : { juce::TextEditor::backgroundColourId, juce::TextEditor::outlineColourId,
                              juce::TextEditor::focusedOutlineColourId, juce::TextEditor::textColourId })
            CHECK(dryWet->findColour(id) == input->findColour(id));
        CHECK(dryWet->findColour(juce::TextEditor::outlineColourId) == juce::Colour(tk::fieldBorder));
        CHECK(dryWet->getFont().getHeight() == input->getFont().getHeight());
        // The dial no longer carries a value box of its own: the field shows the value.
        std::vector<juce::Slider*> sliders;
        collect(*fixture.bar, sliders);
        for (auto* slider : sliders)
            if (slider->getTitle() == "Dry/wet (percent)")
                CHECK(slider->getTextBoxPosition() == juce::Slider::NoTextBox);
        // The field is drawn with its edge: a pixel of the border colour on the left edge, mid height.
        const auto image = fixture.bar->createComponentSnapshot(dryWet->getBounds(), true, 1.0f);
        CHECK(image.getPixelAt(0, dryWet->getHeight() / 2) == juce::Colour(tk::fieldBorder));
    }
    SECTION("shows the parameter, follows it, and Enter sets it (percent, clamped, junk refused)")
    {
        setParameter(processor, nowave::ParamIDs::dryWet, 30.0f);
        CHECK(dryWet->getText() == "30.0");
        const auto dryWetValue = [&processor] { return processor.getAPVTS().getRawParameterValue(nowave::ParamIDs::dryWet)->load(); };

        dryWet->setText("72.5 %", juce::dontSendNotification);
        dryWet->onReturnKey();
        CHECK(dryWetValue() == Catch::Approx(72.5f).margin(0.06));
        CHECK(dryWet->getText() == "72.5");

        dryWet->setText("250", juce::dontSendNotification);
        dryWet->onReturnKey();
        CHECK(dryWetValue() == Catch::Approx(100.0f));
        dryWet->setText("-5", juce::dontSendNotification);
        dryWet->onFocusLost();
        CHECK(dryWetValue() == Catch::Approx(0.0f));

        setParameter(processor, nowave::ParamIDs::dryWet, 40.0f);
        dryWet->setText("abc", juce::dontSendNotification);
        dryWet->onReturnKey();
        CHECK(dryWetValue() == Catch::Approx(40.0f).margin(0.06)); // unchanged
        CHECK(dryWet->getText() == "40.0");
    }
}

TEST_CASE("Level legend: stays short at the right edge and clear of the viewport's controls (P5-14b)",
          "[plugin][controls]")
{
    struct Size
    {
        int width, height;
    };
    for (const Size size : { Size { 880, 560 }, Size { 1280, 800 }, Size { 1920, 1200 } })
    {
        INFO(size.width << " x " << size.height);
        NoWaveAudioProcessor processor;
        processor.setDevice(nowave::DeviceId::cpu());
        REQUIRE(processor.loadRoomPreset(nowave::RoomPresetId::Studio).wasOk());
        NoWaveAudioProcessorEditor editor(processor);
        editor.setSize(size.width, size.height);
        auto& viewport = editor.getViewport3D();

        std::vector<nowave::LevelLegendComponent*> found;
        collect(viewport, found);
        REQUIRE(found.size() == 1u);
        const auto legend = found[0]->getBounds();
        CHECK(legend.getHeight() <= 150); // before P5-14b: 220 px of the room
        CHECK(legend.getHeight() >= 100);
        CHECK(viewport.getLocalBounds().contains(legend));
        CHECK(viewport.getWidth() - legend.getRight() <= 12 + 1); // keeps to the right edge
        for (auto* child : viewport.getChildren())
            if (child != found[0] && child->isVisible() && !child->getBounds().isEmpty())
            {
                INFO(child->getTitle() << " " << child->getComponentID());
                CHECK_FALSE(child->getBounds().intersects(legend));
            }
    }
}

TEST_CASE("Level legend: draws in the token style and only while the cloud is shown", "[plugin][controls]")
{
    std::atomic<float> mode { 1.0f }; // SoundViewMode::Cloud
    nowave::LevelLegendComponent legend(&mode);
    legend.setBounds(0, 0, 92, 240);
    legend.setVisible(true);
    const auto image = legend.createComponentSnapshot(legend.getLocalBounds(), true, 1.0f);
    REQUIRE(image.isValid());
    // The ramp bar: quietest (bottom) is the pressed accent fill, loudest (top) the danger colour.
    const int x = image.getWidth() / 2 - 92 / 2 + 8 + 7;
    const auto top = image.getPixelAt(x, 8 + 16 + 4 + 1);
    const auto bottom = image.getPixelAt(x, 240 - 8 - 2);
    CHECK(top.getRed() > top.getBlue()); // reddish
    CHECK(bottom.getBlue() > bottom.getRed());
}

// ---------------------------------------------------------------------------------------------------------
// Gallery: entwurf/leisten-*.png (no OpenGL, the 3D area stays empty).

TEST_CASE("Controls gallery: bar at several widths, editors with the panel open and closed, sources panel and legend",
          "[.ui-gallery][controls]")
{
    const auto variable = juce::SystemStats::getEnvironmentVariable("NOWAVE_LEISTEN_PREFIX", {});
    const juce::String prefix = variable.isNotEmpty() ? variable : "leisten";
    const auto write = [&prefix](juce::Component& component, const juce::String& name, float scale = 1.0f)
    {
        const auto file = nowave::plugintest::writeSnapshot(component, prefix + "-" + name, scale);
        INFO(name);
        CHECK(file != juce::File());
    };

    for (const auto& type : kTypeCases)
    {
        const juce::String suffix = type.input == 0 && type.output == 0 ? juce::String() : juce::String("-pa");
        if (type.input == 1 || (type.input == 0 && type.output == 1))
            continue; // the gallery shows the plain and the PA state
        for (const int width : { 800, 880, 1280, 1860 })
        {
            BarFixture fixture;
            setTypes(fixture.processor, type.input, type.output);
            fixture.sizeTo(width);
            write(*fixture.bar, "bar" + suffix + (type.input == 2 ? "-mics" : type.output == 2 ? "-speakers" : "")
                                    + "-" + juce::String(width));
        }
    }

    struct Shot
    {
        const char* name;
        int width, height;
        const char* panel; // "" = closed
    };
    for (const Shot shot : { Shot { "room-880x560", 880, 560, "" }, Shot { "room-panel-880x560", 880, 560, "generator" },
                             Shot { "room-1280x800", 1280, 800, "" }, Shot { "room-panel-1280x800", 1280, 800, "materials" },
                             Shot { "room-1920x1200", 1920, 1200, "" }, Shot { "room-panel-1920x1200", 1920, 1200, "generator" } })
    {
        NoWaveAudioProcessor processor;
        processor.setDevice(nowave::DeviceId::cpu());
        REQUIRE(processor.loadRoomPreset(nowave::RoomPresetId::Studio).wasOk());
        NoWaveAudioProcessorEditor editor(processor);
        editor.setSize(shot.width, shot.height);
        if (juce::String(shot.panel).isNotEmpty())
            editor.getSidePanels().openPanel(shot.panel);
        write(editor, shot.name);
    }

    {
        NoWaveAudioProcessor processor;
        nowave::NoCheatsLookAndFeel lookAndFeel;
        nowave::SourcesPanel panel(processor.getAPVTS(), [](int sidechain) { return sidechain == 1 ? 2 : 0; });
        panel.setLookAndFeel(&lookAndFeel);
        panel.refreshBusStatus();
        panel.setBounds(0, 0, nowave::SourcesPanel::getPreferredWidth(), 640);
        write(panel, "sources");
        panel.setLookAndFeel(nullptr);
    }
    {
        struct Backdrop final : juce::Component
        {
            void paint(juce::Graphics& g) override { g.fillAll(juce::Colour(tk::bg)); }
        } backdrop;
        std::atomic<float> mode { 1.0f };
        nowave::LevelLegendComponent legend(&mode);
        backdrop.addAndMakeVisible(legend);
        backdrop.setBounds(0, 0, 140, 280);
        legend.setBounds(24, 20, 92, 240);
        legend.setVisible(true);
        write(backdrop, "legend");
    }
}
