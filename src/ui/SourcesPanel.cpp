#include "ui/SourcesPanel.h"
#include "ui/Palette.h"

namespace nowave
{
namespace
{
constexpr int kRowHeight = 24;
constexpr int kMainLabelHeight = 40;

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
    mainInputLabel.setText("Main input: always active, placed in the SOURCE panel below.",
                           juce::dontSendNotification);
    mainInputLabel.setFont(juce::FontOptions(12.0f));
    mainInputLabel.setColour(juce::Label::textColourId, palette::textMuted);
    addAndMakeVisible(mainInputLabel);

    for (std::size_t n = 0; n < content.rows.size(); ++n)
    {
        const auto& ids = ParamIDs::sidechains[n];
        SourceRow& row = content.rows[n];
        const juce::String name = "Sidechain " + juce::String(static_cast<int>(n) + 1);

        row.title.setText(name, juce::dontSendNotification);
        row.title.setFont(juce::FontOptions(13.5f, juce::Font::bold));
        row.title.setColour(juce::Label::textColourId, palette::textStrong);
        row.addAndMakeVisible(row.title);

        row.hint.setText("Bus not connected in the host", juce::dontSendNotification);
        row.hint.setFont(juce::FontOptions(11.5f));
        row.hint.setColour(juce::Label::textColourId, palette::error);
        row.hint.setVisible(false);
        row.addChildComponent(row.hint);

        row.enabled.setTooltip("Switch this sidechain source on or off.");
        row.addAndMakeVisible(row.enabled);
        row.enabledAtt = std::make_unique<juce::AudioProcessorValueTreeState::ButtonAttachment>(
            apvts, ids.enabled, row.enabled);

        if (auto* choice = dynamic_cast<juce::AudioParameterChoice*>(apvts.getParameter(ids.type)))
            row.type.addItemList(choice->choices, 1);
        row.addAndMakeVisible(row.type);
        row.typeAtt = std::make_unique<juce::AudioProcessorValueTreeState::ComboBoxAttachment>(
            apvts, ids.type, row.type);

        for (std::size_t c = 0; c < kControls.size(); ++c)
        {
            auto& control = row.controls[c];
            control.parameterId = juce::String(ids.*(kControls[c].member));
            control.label.setText(kControls[c].text, juce::dontSendNotification);
            control.label.setFont(juce::FontOptions(11.5f));
            control.label.setColour(juce::Label::textColourId, palette::textMuted);
            row.addAndMakeVisible(control.label);

            control.slider.setSliderStyle(juce::Slider::LinearHorizontal);
            control.slider.setTextBoxStyle(juce::Slider::TextBoxRight, false, 64, kRowHeight);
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
    auto header = area.removeFromTop(26);
    title.setBounds(header.removeFromLeft(88));
    enabled.setBounds(header.removeFromLeft(48));
    type.setBounds(header.reduced(0, 1));
    hint.setBounds(area.removeFromTop(26));
    for (auto& control : controls)
    {
        auto line = area.removeFromTop(kRowHeight);
        control.label.setBounds(line.removeFromLeft(40));
        control.slider.setBounds(line);
    }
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
    g.fillAll(palette::panel);
    g.setColour(palette::divider);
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
