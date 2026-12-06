// SourcesPanel: functional controls for the main input and the 3 sidechain sources (design in
// phase 5). Every control is an APVTS attachment to the sc{n}_* parameters (P3-12, plan 3.4); a
// sidechain whose bus the host has not connected shows a hint, because its source stays silent
// even when switched on.

#pragma once

#include "parameters/ParameterLayout.h"
#include "ui/TextLine.h"

#include <juce_audio_processors/juce_audio_processors.h>
#include <juce_gui_basics/juce_gui_basics.h>

#include <array>
#include <functional>
#include <memory>

namespace nowave
{
class SourcesPanel final : public juce::Component,
                           private juce::Timer
{
public:
    /** Channels of the host bus of sidechain n (1..3); 0 = not connected. Message thread. */
    using BusChannelsProvider = std::function<int(int sidechain)>;

    SourcesPanel(juce::AudioProcessorValueTreeState& apvts, BusChannelsProvider busChannels);
    ~SourcesPanel() override { stopTimer(); }

    void paint(juce::Graphics& g) override;
    void resized() override;

    static constexpr int getPreferredWidth() noexcept { return 300; }

    /** Re-reads the bus state and shows or hides the hints (also done by a timer). */
    void refreshBusStatus();
    /** True while the "bus not connected" hint of sidechain n (1..3) is shown. */
    bool isBusHintVisible(int sidechain) const;
    /** The slider of a sidechain parameter, e.g. "sc2_gain" (for tests); nullptr if unknown. */
    juce::Slider* findSlider(const juce::String& parameterId);

private:
    struct SourceRow final : juce::Component
    {
        TextLine title, hint;
        juce::Colour groupColour; // the colour of the sidechain in the 3D view (token group colours)
        juce::ToggleButton enabled { "On" };
        juce::ComboBox type;
        struct Control
        {
            juce::String parameterId;
            TextLine label;
            juce::Slider slider;
            std::unique_ptr<juce::AudioProcessorValueTreeState::SliderAttachment> attachment;
        };
        std::array<Control, 6> controls; // gain, x, y, z, yaw, pitch
        std::unique_ptr<juce::AudioProcessorValueTreeState::ButtonAttachment> enabledAtt;
        std::unique_ptr<juce::AudioProcessorValueTreeState::ComboBoxAttachment> typeAtt;

        static constexpr int kHeaderHeight = 28; // title, switch, type
        static constexpr int kHintHeight = 20;   // "bus not connected"; the space stays reserved
        static constexpr int kHeight = kHeaderHeight + kHintHeight + 24 * 6 + 8;
        void paint(juce::Graphics& g) override;
        void resized() override;
    };

    void timerCallback() override { refreshBusStatus(); }

    BusChannelsProvider busChannels;
    TextLine mainInputLabel;
    juce::Viewport scroller;
    struct Content final : juce::Component
    {
        std::array<SourceRow, ParamIDs::kNumSidechains> rows;
        void resized() override;
    } content;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(SourcesPanel)
};
} // namespace nowave
