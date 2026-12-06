#include "ui/SourcesPanel.h"
#include "ui/Palette.h"
#include "ui/Typography.h"

namespace nowave
{
namespace
{
namespace tk = nowave::token;

constexpr int kRowHeight = tk::controlHeightS; // 24, slider rows and the switch row
constexpr int kMainLabelHeight = tk::controlHeightM;
constexpr int kDotWidth = 12;
constexpr int kTitleWidth = 88;  // dot 12 + "Sidechain 1"
constexpr int kEnabledWidth = 56; // switch 28 + 8 + "On"
constexpr int kLabelWidth = 40;
constexpr int kValueBoxWidth = 56;
constexpr uint32_t kSidechainColours[ParamIDs::kNumSidechains] { tk::groupSidechain1, tk::groupSidechain2,
                                                                 tk::groupSidechain3 };

juce::Colour col(uint32_t argb)
{
    return juce::Colour(argb);
}

struct ControlSpec
{
    const char* ParamIDs::SidechainParamIDs::*member;
    const char* text;
};

constexpr std::array<ControlSpec, 6> kControls { {
    { &ParamIDs::SidechainParamIDs::gain, "Gain" },
    { &ParamIDs::SidechainParamIDs::x, "X" },
    { &ParamIDs::SidechainParamIDs::y, "Y" },
    { &ParamIDs::SidechainParamIDs::z, "Z" },
    { &ParamIDs::SidechainParamIDs::yaw, "Yaw" },
    { &ParamIDs::SidechainParamIDs::pitch, "Pitch" },
} };
} // namespace

SourcesPanel::SourcesPanel(juce::AudioProcessorValueTreeState& apvts, BusChannelsProvider busChannelsProvider)
    : busChannels(std::move(busChannelsProvider))
{
    mainInputLabel.setText("Main input: set in the SOURCE panel", juce::dontSendNotification);
    mainInputLabel.setTooltip("The main input is always active; its position is set in the SOURCE panel "
                              "of the bottom bar.");
    mainInputLabel.setTextFont(typography::text(tk::sizeFootnote));
    mainInputLabel.setColour(juce::Label::textColourId, col(tk::textSecondary));
    addAndMakeVisible(mainInputLabel);

    for (std::size_t n = 0; n < content.rows.size(); ++n)
    {
        const auto& ids = ParamIDs::sidechains[n];
        SourceRow& row = content.rows[n];
        const juce::String name = "Sidechain " + juce::String(static_cast<int>(n) + 1);

        row.groupColour = col(kSidechainColours[n]);
        row.title.setText(name, juce::dontSendNotification);
        row.title.setTextFont(typography::text(tk::sizeCallout, typography::Weight::bold));
        row.title.setColour(juce::Label::textColourId, col(tk::textPrimary));
        row.addAndMakeVisible(row.title);

        row.hint.setText("Bus not connected in the host", juce::dontSendNotification);
        row.hint.setTextFont(typography::text(tk::sizeFootnote));
        row.hint.setColour(juce::Label::textColourId, col(tk::danger));
        row.hint.setVisible(false);
        row.addChildComponent(row.hint);

        row.enabled.setTooltip("Switch this sidechain source on or off.");
        row.enabled.setTitle(name + " on");
        row.enabled.setColour(juce::ToggleButton::textColourId, col(tk::textSecondary));
        row.addAndMakeVisible(row.enabled);
        row.enabledAtt = std::make_unique<juce::AudioProcessorValueTreeState::ButtonAttachment>(
            apvts, ids.enabled, row.enabled);

        if (auto* choice = dynamic_cast<juce::AudioParameterChoice*>(apvts.getParameter(ids.type)))
            row.type.addItemList(choice->choices, 1);
        row.type.setTitle(name + " type");
        row.type.setColour(juce::ComboBox::textColourId, col(tk::textPrimary));
        row.addAndMakeVisible(row.type);
        row.typeAtt = std::make_unique<juce::AudioProcessorValueTreeState::ComboBoxAttachment>(
            apvts, ids.type, row.type);

        for (std::size_t c = 0; c < kControls.size(); ++c)
        {
            auto& control = row.controls[c];
            control.parameterId = juce::String(ids.*(kControls[c].member));
            control.label.setText(kControls[c].text, juce::dontSendNotification);
            control.label.setTextFont(typography::text(tk::sizeFootnote));
            control.label.setColour(juce::Label::textColourId, col(tk::textSecondary));
            row.addAndMakeVisible(control.label);

            control.slider.setSliderStyle(juce::Slider::LinearHorizontal);
            control.slider.setTextBoxStyle(juce::Slider::TextBoxRight, false, kValueBoxWidth, kRowHeight);
            control.slider.setColour(juce::Slider::textBoxTextColourId, col(tk::textPrimary));
            control.slider.setTitle(name + " " + juce::String(kControls[c].text).toLowerCase());
            control.slider.setWantsKeyboardFocus(true);
            row.addAndMakeVisible(control.slider);
            control.attachment = std::make_unique<juce::AudioProcessorValueTreeState::SliderAttachment>(
                apvts, control.parameterId, control.slider);
        }
        content.addAndMakeVisible(row);
    }

    scroller.setViewedComponent(&content, false);
    scroller.setScrollBarsShown(true, false);
    addAndMakeVisible(scroller);

    refreshBusStatus();
    startTimerHz(2);
}

void SourcesPanel::SourceRow::resized()
{
    auto area = getLocalBounds().reduced(8, 4);
    auto header = area.removeFromTop(kHeaderHeight);
    header.removeFromLeft(kDotWidth); // the dot of the group colour is painted here
    title.setBounds(header.removeFromLeft(kTitleWidth - kDotWidth));
    enabled.setBounds(header.removeFromLeft(kEnabledWidth).withSizeKeepingCentre(kEnabledWidth, kRowHeight));
    header.removeFromLeft(4);
    type.setBounds(header.withSizeKeepingCentre(header.getWidth(), kRowHeight));
    hint.setBounds(area.removeFromTop(kHintHeight));
    for (auto& control : controls)
    {
        auto line = area.removeFromTop(kRowHeight);
        control.label.setBounds(line.removeFromLeft(kLabelWidth));
        control.slider.setBounds(line);
    }
}

void SourcesPanel::SourceRow::paint(juce::Graphics& g)
{
    // The sidechain's colour in the 3D view, left of the title; a hairline closes the row.
    const juce::Rectangle<float> dot(static_cast<float>(title.getX() - kDotWidth),
                                     static_cast<float>(title.getBounds().getCentreY()) - 4.0f, 8.0f, 8.0f);
    g.setColour(groupColour);
    g.fillEllipse(dot);
    g.setColour(col(tk::borderSoft));
    g.drawHorizontalLine(getHeight() - 1, 8.0f, static_cast<float>(getWidth() - 8));
}

void SourcesPanel::Content::resized()
{
    int y = 0;
    for (auto& row : rows)
    {
        row.setBounds(0, y, getWidth(), SourceRow::kHeight);
        y += SourceRow::kHeight;
    }
}

void SourcesPanel::paint(juce::Graphics& g)
{
    g.fillAll(col(tk::panel));
    g.setColour(col(tk::borderSoft));
    g.drawVerticalLine(0, 0.0f, static_cast<float>(getHeight()));
}

void SourcesPanel::resized()
{
    auto area = getLocalBounds().reduced(4);
    mainInputLabel.setBounds(area.removeFromTop(kMainLabelHeight));
    scroller.setBounds(area);
    const int width = area.getWidth() - scroller.getScrollBarThickness();
    content.setSize(juce::jmax(100, width), SourceRow::kHeight * static_cast<int>(content.rows.size()));
}

void SourcesPanel::refreshBusStatus()
{
    for (std::size_t n = 0; n < content.rows.size(); ++n)
    {
        const bool connected = !busChannels || busChannels(static_cast<int>(n) + 1) >= 1;
        content.rows[n].hint.setVisible(!connected);
    }
}

bool SourcesPanel::isBusHintVisible(int sidechain) const
{
    return sidechain >= 1 && sidechain <= static_cast<int>(content.rows.size())
           && content.rows[static_cast<std::size_t>(sidechain - 1)].hint.isVisible();
}

juce::Slider* SourcesPanel::findSlider(const juce::String& parameterId)
{
    for (auto& row : content.rows)
        for (auto& control : row.controls)
            if (control.parameterId == parameterId)
                return &control.slider;
    return nullptr;
}
} // namespace nowave
