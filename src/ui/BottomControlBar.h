// Bottom control bar (P5-08b): the strip of choices, the three columns of rotaries below it (source,
// room / output, listener) and the PA channel rows. Everything is built from the design system
// (ui/Palette.h tokens, ui/Typography.h, ui/TextLine.h): 11 px captions in the system font, values in
// JetBrains Mono, controls 24 px high, 4 px grid.
//
// The strip is a flow of cells (caption above, control below). The cells share rows by their width:
// as many as fit a row, the rest wraps, and every row hands its spare width to its cells up to a
// maximum. The bar therefore asks for a height that depends on its width (getPreferredHeight(width),
// one strip row in a wide bar, two in a narrow one); the editor asks with the width the bar will
// get. Nothing in the bar is ever cut: a cell is never narrower than its text (tests/plugin/
// PluginControlsTest.cpp measures every caption, choice and value).
//
// Threads: message thread only.
#pragma once

#include "ui/TextLine.h"

#include <juce_audio_processors/juce_audio_processors.h>
#include <juce_gui_basics/juce_gui_basics.h>
#include <nowave/engine/EngineConfig.h>
#include <nowave/juce/DeviceMenu.h>
#include <functional>
#include <memory>
#include <vector>

namespace nowave
{
class BottomControlBar final : public juce::Component,
                               private juce::Timer
{
public:
    /**
     * deviceMenu: entries of the device dropdown (juce_adapter::makeDeviceMenu), initialDevice the
     * stored choice, onDeviceSelected receives a new choice. statusProvider returns the engine
     * status shown in the status line (polled on the message thread).
     */
    explicit BottomControlBar(juce::AudioProcessorValueTreeState& apvts,
                              std::function<void()> onLayoutChanged,
                              std::vector<juce_adapter::DeviceMenuEntry> deviceMenu,
                              const DeviceId& initialDevice,
                              std::function<void(const DeviceId&)> onDeviceSelected,
                              std::function<EngineStatus()> statusProvider);
    ~BottomControlBar() override { stopTimer(); }

    void paint(juce::Graphics& g) override;
    void resized() override;

    /** Height at the bar's current width (the widest layout while the bar has no width yet). */
    int getPreferredHeight() const;
    /** Height of the bar at `width` px (P5-08b): the strip has more rows the narrower the bar is. */
    int getPreferredHeight(int width) const;
    /** Rows of the strip at `width` px (1 in a wide bar, 2 in a narrow one); for tests. */
    int getStripRows(int width) const;

    static constexpr int kRowHeight = 40; // strip row: caption 16 + control 24
    static constexpr int kRowGap = 8;     // between strip rows

private:
    /** A slider whose value box has little side border, so that five or six characters of the
     *  12 px value font fit a 48 px rotary cell. */
    struct ValueSlider final : juce::Slider
    {
        void lookAndFeelChanged() override;
    };

    struct ObjectPanel
    {
        TextLine header;
        juce::Colour accentColour;
        juce::ToggleButton positionToggle;
        bool positionExpanded { false };

        ValueSlider xSlider, ySlider, zSlider;
        TextLine xLabel, yLabel, zLabel;

        ValueSlider yawSlider, pitchSlider;
        TextLine yawLabel, pitchLabel;

        ValueSlider eqLowSlider, eqMidSlider, eqMidFreqSlider, eqHighSlider;
        TextLine eqLowLabel, eqMidLabel, eqMidFreqLabel, eqHighLabel;

        std::unique_ptr<juce::AudioProcessorValueTreeState::SliderAttachment> xAtt;
        std::unique_ptr<juce::AudioProcessorValueTreeState::SliderAttachment> yAtt;
        std::unique_ptr<juce::AudioProcessorValueTreeState::SliderAttachment> zAtt;
        std::unique_ptr<juce::AudioProcessorValueTreeState::SliderAttachment> yawAtt;
        std::unique_ptr<juce::AudioProcessorValueTreeState::SliderAttachment> pitchAtt;
        std::unique_ptr<juce::AudioProcessorValueTreeState::SliderAttachment> eqLowAtt;
        std::unique_ptr<juce::AudioProcessorValueTreeState::SliderAttachment> eqMidAtt;
        std::unique_ptr<juce::AudioProcessorValueTreeState::SliderAttachment> eqMidFreqAtt;
        std::unique_ptr<juce::AudioProcessorValueTreeState::SliderAttachment> eqHighAtt;
    };

    void initObjectPanel(ObjectPanel& panel,
                         juce::AudioProcessorValueTreeState& apvts,
                         const juce::String& title,
                         const juce::String& roleName,
                         juce::Colour accent,
                         const char* idX,
                         const char* idY,
                         const char* idZ,
                         const char* idYaw,
                         const char* idPitch,
                         const char* idLow,
                         const char* idMid,
                         const char* idMidFreq,
                         const char* idHigh,
                         int focusBase);

    void layoutObjectPanel(ObjectPanel& panel, juce::Rectangle<int> bounds);
    void timerCallback() override;
    void updateStatusLine();
    void updateInputMenuAvailability();
    void updatePaPanelsAvailability();

    // The cells of the strip, in reading order. `id` names the caption and control of a cell.
    enum class CellId
    {
        SourceType, ListenerType, MicPattern, LeftMic, RightMic, SoundView, Band, Arrival,
        RayDensity, RayBounces, Device, ShowRays, Status
    };
    struct CellSpec
    {
        CellId id;
        int minWidth;
        int maxWidth; // the cell grows to this width while its row has room
    };
    std::vector<CellSpec> visibleCells() const;
    /** Rows the cells fill at `innerWidth`; when `widths` is given, the width of every cell too. */
    static int flowRows(const std::vector<CellSpec>& cells, int innerWidth, std::vector<int>* widths,
                        std::vector<int>* rowOfCell);
    void layoutStrip(juce::Rectangle<int> area);
    void placeCell(CellId id, juce::Rectangle<int> cell);

    // Per-channel PA placement, shown only for the matching PA type.
    struct PaChannel
    {
        TextLine title;
        ValueSlider x, y, z, yaw, pitch;
        TextLine xLabel, yLabel, zLabel, yawLabel, pitchLabel;
        std::unique_ptr<juce::AudioProcessorValueTreeState::SliderAttachment> xAtt, yAtt, zAtt,
            yawAtt, pitchAtt;
    };
    void initPaChannel(PaChannel& channel, juce::AudioProcessorValueTreeState& apvts,
                       const juce::String& title, juce::Colour accent, int focusBase,
                       const char* idX, const char* idY, const char* idZ,
                       const char* idYaw, const char* idPitch);
    void layoutPaChannel(PaChannel& channel, juce::Rectangle<int> bounds);
    bool showingPaSources() const;
    bool showingPaListeners() const;

    PaChannel paSourceLeft, paSourceRight, paListenerLeft, paListenerRight;

    ObjectPanel sourcePanel;
    ObjectPanel listenerPanel;
    std::function<void()> onLayoutChanged;

    TextLine roomGroupLabel;

    juce::TextEditor inputGainEditor;
    ValueSlider inputGainSlider;
    TextLine inputGainLabel;
    std::unique_ptr<juce::AudioProcessorValueTreeState::SliderAttachment> inputGainAtt;

    ValueSlider dryWetSlider;
    TextLine dryWetLabel;
    std::unique_ptr<juce::AudioProcessorValueTreeState::SliderAttachment> dryWetAtt;

    juce::TextEditor outputGainEditor;
    ValueSlider gainSlider;
    TextLine gainLabel;
    std::unique_ptr<juce::AudioProcessorValueTreeState::SliderAttachment> gainAtt;

    void commitGainEntry(juce::TextEditor& editor, juce::Slider& slider);

    TextLine outputTypeLabel, inputTypeLabel;
    TextLine microphonePatternLabel, leftPatternLabel, rightPatternLabel;
    juce::ComboBox outputTypeBox, inputTypeBox;
    juce::ComboBox microphonePatternBox, leftPatternBox, rightPatternBox;
    juce::ToggleButton showRayPathsButton;
    std::unique_ptr<juce::AudioProcessorValueTreeState::ButtonAttachment> showRayPathsAtt;
    TextLine soundViewLabel, soundViewBandLabel, soundViewArrivalLabel;
    juce::ComboBox soundViewBox, soundViewBandBox, soundViewArrivalBox;
    std::unique_ptr<juce::AudioProcessorValueTreeState::ComboBoxAttachment> soundViewAtt;
    std::unique_ptr<juce::AudioProcessorValueTreeState::ComboBoxAttachment> soundViewBandAtt;
    std::unique_ptr<juce::AudioProcessorValueTreeState::ComboBoxAttachment> soundViewArrivalAtt;
    TextLine gpuLabel;
    juce::ComboBox gpuBox;
    std::vector<juce_adapter::DeviceMenuEntry> deviceMenu; // per gpuBox item, index = item id - 1
    std::function<void(const DeviceId&)> onDeviceSelected;
    // Status line (P11): state, device, CPU fallback, shortened IR; the last cell of the strip.
    TextLine statusLabel;
    std::function<EngineStatus()> statusProvider;
    juce::String shownStatus;
    ValueSlider rayDensitySlider, rayBouncesSlider;
    TextLine rayDensityLabel, rayBouncesLabel;
    std::unique_ptr<juce::AudioProcessorValueTreeState::ComboBoxAttachment> outputTypeAtt;
    std::unique_ptr<juce::AudioProcessorValueTreeState::ComboBoxAttachment> inputTypeAtt;
    std::unique_ptr<juce::AudioProcessorValueTreeState::ComboBoxAttachment> microphonePatternAtt;
    std::unique_ptr<juce::AudioProcessorValueTreeState::ComboBoxAttachment> leftPatternAtt;
    std::unique_ptr<juce::AudioProcessorValueTreeState::ComboBoxAttachment> rightPatternAtt;
    std::unique_ptr<juce::AudioProcessorValueTreeState::SliderAttachment> rayDensityAtt;
    std::unique_ptr<juce::AudioProcessorValueTreeState::SliderAttachment> rayBouncesAtt;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(BottomControlBar)
};
} // namespace nowave
