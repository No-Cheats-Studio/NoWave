#include "ui/BottomControlBar.h"
#include "parameters/ParameterLayout.h"
#include "ui/Palette.h"
#include "ui/Typography.h"

#include <algorithm>
#include <climits>
#include <cmath>
#include <cstdlib>

namespace nowave
{
namespace
{
namespace tk = nowave::token;
using typography::Weight;

constexpr int kControlHeight = tk::controlHeightS; // 24, every control of the bar
constexpr int kCaptionHeight = 16;                 // caption row above a control
constexpr int kPadX = tk::space3;                  // 12
constexpr int kPadY = tk::space2;                  // 8
constexpr int kCellGap = tk::space3;               // between strip cells
constexpr int kSectionGap = tk::space3;            // between the strip and the columns
constexpr int kColumnPad = 4;                      // beside a column divider
constexpr int kMasterMinWidth = 176; // ROOM / OUTPUT column: three cells of 54 px
constexpr int kMasterMaxWidth = 288;
constexpr int kObjectsHeight = 150;                // title row 24 + gap 4 + captions and rotaries 122
constexpr int kPositionRowsHeight = 94;
constexpr int kPaChannelHeight = 176; // title 16 + 3 position rows of 26 + 2 rotary knobs of 82
constexpr int kObjectTitleHeight = kControlHeight;
constexpr int kRotaryCellHeight = 122; // caption 16 + knob + value box 24; a taller column does not stretch it

juce::Colour col(uint32_t argb)
{
    return juce::Colour(argb);
}

/** Width of the ROOM / OUTPUT column: a sixth of the bar, so that its knobs grow with the other two. */
int masterWidth(int innerWidth)
{
    return std::clamp(innerWidth / 6, kMasterMinWidth, kMasterMaxWidth);
}

void configureCaption(TextLine& line, const juce::String& text, const juce::String& tooltip,
                      juce::Justification justification, juce::Component& parent)
{
    line.setText(text, juce::dontSendNotification);
    line.setTextFont(typography::text(tk::sizeCaption));
    line.setColour(juce::Label::textColourId, col(tk::textDim));
    line.setJustificationType(justification);
    line.setTooltip(tooltip);
    parent.addAndMakeVisible(line);
}

void configureTitle(TextLine& line, const juce::String& text, juce::Colour colour, juce::Component& parent)
{
    line.setText(text, juce::dontSendNotification);
    line.setTextFont(typography::text(tk::sizeCaption, Weight::bold));
    line.setColour(juce::Label::textColourId, colour);
    line.setJustificationType(juce::Justification::centredLeft);
    parent.addAndMakeVisible(line);
}

/** Display text of a slider value: number only (the caption carries the unit), `decimals` places;
 *  from `wholeFrom` on (0 = never) the value shows whole, so that "-180" fits as well as "-90.0". */
void setValueText(juce::Slider& slider, int decimals, int wholeFrom = 0)
{
    slider.textFromValueFunction = [decimals, wholeFrom](double value)
    {
        const bool whole = wholeFrom > 0 && std::abs(value) >= wholeFrom;
        return juce::String(value, whole ? 0 : decimals);
    };
    slider.updateText();
}

void configureRotary(juce::Slider& slider, TextLine& label, const juce::String& text,
                     const juce::String& tooltip, const juce::String& name, juce::Component& parent)
{
    slider.setSliderStyle(juce::Slider::RotaryHorizontalVerticalDrag);
    slider.setTextBoxStyle(juce::Slider::TextBoxBelow, false, 48, kControlHeight);
    slider.lookAndFeelChanged();
    slider.setColour(juce::Slider::textBoxTextColourId, col(tk::textPrimary));
    slider.setTooltip(tooltip);
    slider.setTitle(name); // the screen reader's name, with the unit in words
    slider.setWantsKeyboardFocus(true);
    parent.addAndMakeVisible(slider);

    configureCaption(label, text, tooltip, juce::Justification::centred, parent);
}

void configureAxisSlider(juce::Slider& slider, TextLine& label, const juce::String& text,
                         const juce::String& tooltip, const juce::String& name, int boxWidth,
                         juce::Component& parent)
{
    slider.setSliderStyle(juce::Slider::LinearHorizontal);
    slider.setTextBoxStyle(juce::Slider::TextBoxRight, false, boxWidth, kControlHeight);
    slider.lookAndFeelChanged();
    slider.setColour(juce::Slider::textBoxTextColourId, col(tk::textPrimary));
    slider.setTooltip(tooltip);
    slider.setTitle(name);
    slider.setWantsKeyboardFocus(true);
    parent.addAndMakeVisible(slider);

    label.setText(text, juce::dontSendNotification);
    label.setTextFont(typography::text(tk::sizeFootnote));
    label.setColour(juce::Label::textColourId, col(tk::textSecondary));
    label.setJustificationType(juce::Justification::centredLeft);
    label.setTooltip(tooltip);
    parent.addAndMakeVisible(label);
}

void configureChoice(juce::ComboBox& box, TextLine& label, const juce::String& text,
                     const juce::String& tooltip, juce::Component& parent)
{
    configureCaption(label, text, tooltip, juce::Justification::centredLeft, parent);

    box.setColour(juce::ComboBox::backgroundColourId, col(tk::fieldBg));
    box.setColour(juce::ComboBox::textColourId, col(tk::textPrimary));
    box.setColour(juce::ComboBox::outlineColourId, col(tk::fieldBorder));
    box.setTooltip(tooltip);
    box.setTitle(text);
    box.setWantsKeyboardFocus(true);
    parent.addAndMakeVisible(box);
}

/** The items of a combo box are the choices of its parameter (the names the host shows). */
void addChoices(juce::ComboBox& box, juce::AudioProcessorValueTreeState& apvts, const char* parameterId)
{
    if (auto* choice = dynamic_cast<juce::AudioParameterChoice*>(apvts.getParameter(parameterId)))
        box.addItemList(choice->choices, 1);
}

void configureGainEditor(juce::TextEditor& editor, const juce::String& title, const juce::String& tooltip,
                         int focusOrder, juce::Component& parent)
{
    editor.setColour(juce::TextEditor::backgroundColourId, col(tk::fieldBg));
    editor.setColour(juce::TextEditor::textColourId, col(tk::textPrimary));
    editor.setColour(juce::TextEditor::outlineColourId, col(tk::fieldBorder));
    editor.setColour(juce::TextEditor::focusedOutlineColourId, col(tk::focusRing));
    editor.setJustification(juce::Justification::centred);
    editor.setFont(typography::mono(tk::sizeFootnote));
    editor.setTooltip(tooltip);
    editor.setTitle(title);
    editor.setWantsKeyboardFocus(true);
    editor.setExplicitFocusOrder(focusOrder);
    parent.addAndMakeVisible(editor);
}

juce::String gainText(double value)
{
    return juce::String(value, 1);
}
} // namespace

void BottomControlBar::ValueSlider::lookAndFeelChanged()
{
    juce::Slider::lookAndFeelChanged();
    // The value box is made again by every look-and-feel change; take its side border down so that
    // the 12 px value font fits a narrow rotary cell.
    for (auto* child : getChildren())
        if (auto* box = dynamic_cast<juce::Label*>(child))
            box->setBorderSize({ 0, 1, 0, 1 });
}

BottomControlBar::BottomControlBar(juce::AudioProcessorValueTreeState& apvts,
                                   std::function<void()> layoutChanged,
                                   std::vector<juce_adapter::DeviceMenuEntry> menu,
                                   const DeviceId& initialDevice,
                                   std::function<void(const DeviceId&)> deviceSelected,
                                   std::function<EngineStatus()> status)
    : onLayoutChanged(std::move(layoutChanged)),
      deviceMenu(std::move(menu)),
      onDeviceSelected(std::move(deviceSelected)),
      statusProvider(std::move(status))
{
    configureChoice(outputTypeBox, outputTypeLabel, "Source type",
                    "Type of sound source: Vocal (one source), Speaker Box or PA (two sources).",
                    *this);
    addChoices(outputTypeBox, apvts, ParamIDs::outputType);
    outputTypeBox.setExplicitFocusOrder(10);
    outputTypeAtt = std::make_unique<juce::AudioProcessorValueTreeState::ComboBoxAttachment>(
        apvts, ParamIDs::outputType, outputTypeBox);

    configureChoice(inputTypeBox, inputTypeLabel, "Listener type",
                    "Type of receiver: Microphone (one receiver), Ears (two receivers) or PA (two microphones).",
                    *this);
    addChoices(inputTypeBox, apvts, ParamIDs::inputType);
    inputTypeBox.setExplicitFocusOrder(11);
    inputTypeAtt = std::make_unique<juce::AudioProcessorValueTreeState::ComboBoxAttachment>(
        apvts, ParamIDs::inputType, inputTypeBox);

    configureChoice(microphonePatternBox, microphonePatternLabel, "Mic pattern",
                    "Pickup pattern of the microphone when the listener type is Microphone.",
                    *this);
    addChoices(microphonePatternBox, apvts, ParamIDs::microphonePattern);
    microphonePatternBox.setExplicitFocusOrder(12);
    microphonePatternAtt = std::make_unique<juce::AudioProcessorValueTreeState::ComboBoxAttachment>(
        apvts, ParamIDs::microphonePattern, microphonePatternBox);

    configureChoice(leftPatternBox, leftPatternLabel, "Left mic",
                    "Pickup pattern of the left PA microphone (listener type PA).",
                    *this);
    addChoices(leftPatternBox, apvts, ParamIDs::leftMicrophonePattern);
    leftPatternBox.setExplicitFocusOrder(13);
    leftPatternAtt = std::make_unique<juce::AudioProcessorValueTreeState::ComboBoxAttachment>(
        apvts, ParamIDs::leftMicrophonePattern, leftPatternBox);

    configureChoice(rightPatternBox, rightPatternLabel, "Right mic",
                    "Pickup pattern of the right PA microphone (listener type PA).",
                    *this);
    addChoices(rightPatternBox, apvts, ParamIDs::rightMicrophonePattern);
    rightPatternBox.setExplicitFocusOrder(14);
    rightPatternAtt = std::make_unique<juce::AudioProcessorValueTreeState::ComboBoxAttachment>(
        apvts, ParamIDs::rightMicrophonePattern, rightPatternBox);

    configureChoice(soundViewBox, soundViewLabel, "Sound view",
                    "Sound cloud: colour = level in dB (0 dB = direct sound at 1 m), "
                    "arrows = direction the sound travels.",
                    *this);
    addChoices(soundViewBox, apvts, ParamIDs::soundView);
    soundViewBox.setExplicitFocusOrder(15);
    soundViewAtt = std::make_unique<juce::AudioProcessorValueTreeState::ComboBoxAttachment>(
        apvts, ParamIDs::soundView, soundViewBox);

    configureChoice(soundViewBandBox, soundViewBandLabel, "Band",
                    "Frequency band shown in the cloud: broadband or Low / Mid / High.",
                    *this);
    addChoices(soundViewBandBox, apvts, ParamIDs::soundViewBand);
    soundViewBandBox.setExplicitFocusOrder(18);
    soundViewBandAtt = std::make_unique<juce::AudioProcessorValueTreeState::ComboBoxAttachment>(
        apvts, ParamIDs::soundViewBand, soundViewBandBox);

    configureChoice(soundViewArrivalBox, soundViewArrivalLabel, "Arrival",
                    "Filter the cloud by arrival time: All, Direct sound, Early reflections "
                    "(up to 3 reflections) or Late reverb tail.",
                    *this);
    addChoices(soundViewArrivalBox, apvts, ParamIDs::soundViewArrival);
    soundViewArrivalBox.setExplicitFocusOrder(19);
    soundViewArrivalAtt = std::make_unique<juce::AudioProcessorValueTreeState::ComboBoxAttachment>(
        apvts, ParamIDs::soundViewArrival, soundViewArrivalBox);

    configureAxisSlider(rayDensitySlider, rayDensityLabel, "Ray density",
                        "Rays emitted per simulation. Higher values are more accurate "
                        "but need more computation time.",
                        "Ray density (rays)", 48, *this);
    rayDensitySlider.setExplicitFocusOrder(16);
    rayDensityAtt =
        std::make_unique<juce::AudioProcessorValueTreeState::SliderAttachment>(
            apvts, ParamIDs::rayDensity, rayDensitySlider);
    setValueText(rayDensitySlider, 0);

    configureAxisSlider(rayBouncesSlider, rayBouncesLabel, "Max bounces",
                        "Maximum wall reflections per ray. Higher values capture longer "
                        "reverberation but need more computation time.",
                        "Max bounces (per ray)", 40, *this);
    rayBouncesSlider.setExplicitFocusOrder(17);
    rayBouncesAtt =
        std::make_unique<juce::AudioProcessorValueTreeState::SliderAttachment>(
            apvts, ParamIDs::rayBounces, rayBouncesSlider);
    setValueText(rayBouncesSlider, 0);

    showRayPathsButton.setButtonText("Show rays");
    showRayPathsButton.setColour(juce::ToggleButton::textColourId, col(tk::textSecondary));
    showRayPathsButton.setColour(juce::ToggleButton::tickColourId, col(tk::accent));
    showRayPathsButton.setTooltip(
        "Debug view: draws the simulated ray paths in the 3D room view.");
    showRayPathsButton.setTitle("Show rays");
    showRayPathsButton.setWantsKeyboardFocus(true);
    showRayPathsButton.setExplicitFocusOrder(20);
    addAndMakeVisible(showRayPathsButton);
    showRayPathsAtt =
        std::make_unique<juce::AudioProcessorValueTreeState::ButtonAttachment>(
            apvts, ParamIDs::showRayPaths, showRayPathsButton);

    configureChoice(gpuBox, gpuLabel, "Device",
                    "Device used for the physical sound simulation: a graphics card or the CPU. "
                    "Automatic picks the fastest available GPU and uses the CPU without one.",
                    *this);
    // Items: "Automatic", every GPU, "CPU" (juce_adapter::makeDeviceMenu).
    juce_adapter::fillDeviceMenu(gpuBox, deviceMenu, initialDevice);
    gpuBox.setExplicitFocusOrder(21);
    gpuBox.onChange = [this]
    {
        const int index = gpuBox.getSelectedId() - 1;
        if (onDeviceSelected && index >= 0 && index < static_cast<int>(deviceMenu.size()))
            onDeviceSelected(deviceMenu[static_cast<size_t>(index)].id);
        updateStatusLine();
    };

    statusLabel.setTextFont(typography::text(tk::sizeFootnote, Weight::medium));
    statusLabel.setJustificationType(juce::Justification::centredRight);
    statusLabel.setColour(juce::Label::textColourId, col(tk::textSecondary));
    addAndMakeVisible(statusLabel);
    updateStatusLine();
    startTimerHz(10);

    initObjectPanel(sourcePanel,
                    apvts,
                    "SOURCE",
                    "source",
                    col(tk::groupSource),
                    ParamIDs::srcX,
                    ParamIDs::srcY,
                    ParamIDs::srcZ,
                    ParamIDs::srcYaw,
                    ParamIDs::srcPitch,
                    ParamIDs::srcEqLowGain,
                    ParamIDs::srcEqMidGain,
                    ParamIDs::srcEqMidFreq,
                    ParamIDs::srcEqHighGain,
                    20);

    initObjectPanel(listenerPanel,
                    apvts,
                    "LISTENER",
                    "listener",
                    col(tk::groupReceiver),
                    ParamIDs::dstX,
                    ParamIDs::dstY,
                    ParamIDs::dstZ,
                    ParamIDs::dstYaw,
                    ParamIDs::dstPitch,
                    ParamIDs::dstEqLowGain,
                    ParamIDs::dstEqMidGain,
                    ParamIDs::dstEqMidFreq,
                    ParamIDs::dstEqHighGain,
                    40);

    configureTitle(roomGroupLabel, "ROOM / OUTPUT", col(tk::textSecondary), *this);

    configureRotary(inputGainSlider, inputGainLabel, "Input dB",
                    "Input gain in dB, applied before the room effect. Range -120 to +120 dB.",
                    "Input gain (dB)", *this);
    inputGainSlider.setTextBoxStyle(juce::Slider::NoTextBox, false, 0, 0);
    inputGainSlider.setExplicitFocusOrder(30);
    inputGainAtt = std::make_unique<juce::AudioProcessorValueTreeState::SliderAttachment>(
        apvts, ParamIDs::inputGain, inputGainSlider);
    configureGainEditor(inputGainEditor, "Input gain (dB)",
                        "Type an exact input gain in dB and press Enter. Limited to +/-120 dB; "
                        "no limiter is applied.",
                        31, *this);
    inputGainEditor.setText(gainText(inputGainSlider.getValue()), juce::dontSendNotification);
    inputGainEditor.onReturnKey = [this]
    {
        commitGainEntry(inputGainEditor, inputGainSlider);
    };
    inputGainEditor.onFocusLost = [this]
    {
        commitGainEntry(inputGainEditor, inputGainSlider);
    };
    inputGainSlider.onValueChange = [this]
    {
        if (!inputGainEditor.hasKeyboardFocus(true))
            inputGainEditor.setText(gainText(inputGainSlider.getValue()), juce::dontSendNotification);
    };

    configureRotary(dryWetSlider, dryWetLabel, "Dry/Wet %",
                    "Balance between the original (dry) and reverberant (wet) signal. "
                    "0 % is fully dry, 100 % is fully wet.",
                    "Dry/wet (percent)", *this);
    dryWetSlider.setTextBoxStyle(juce::Slider::NoTextBox, false, 0, 0);
    dryWetSlider.setExplicitFocusOrder(32);
    dryWetAtt = std::make_unique<juce::AudioProcessorValueTreeState::SliderAttachment>(
        apvts, ParamIDs::dryWet, dryWetSlider);
    setValueText(dryWetSlider, 1);
    configureGainEditor(dryWetEditor, "Dry/wet (percent)",
                        "Type an exact dry/wet balance in percent and press Enter. "
                        "0 % is fully dry, 100 % is fully wet.",
                        35, *this);
    dryWetEditor.setText(gainText(dryWetSlider.getValue()), juce::dontSendNotification);
    dryWetEditor.onReturnKey = [this]
    {
        commitDryWetEntry();
    };
    dryWetEditor.onFocusLost = [this]
    {
        commitDryWetEntry();
    };
    dryWetSlider.onValueChange = [this]
    {
        if (!dryWetEditor.hasKeyboardFocus(true))
            dryWetEditor.setText(gainText(dryWetSlider.getValue()), juce::dontSendNotification);
    };

    configureRotary(gainSlider, gainLabel, "Output dB",
                    "Output gain in dB, applied after dry/wet mixing. Range -120 to +120 dB.",
                    "Output gain (dB)", *this);
    gainSlider.setTextBoxStyle(juce::Slider::NoTextBox, false, 0, 0);
    gainSlider.setExplicitFocusOrder(33);
    gainAtt = std::make_unique<juce::AudioProcessorValueTreeState::SliderAttachment>(
        apvts, ParamIDs::gain, gainSlider);
    configureGainEditor(outputGainEditor, "Output gain (dB)",
                        "Type an exact output gain in dB and press Enter. Limited to +/-120 dB; "
                        "no limiter is applied.",
                        34, *this);
    outputGainEditor.setText(gainText(gainSlider.getValue()), juce::dontSendNotification);
    outputGainEditor.onReturnKey = [this]
    {
        commitGainEntry(outputGainEditor, gainSlider);
    };
    outputGainEditor.onFocusLost = [this]
    {
        commitGainEntry(outputGainEditor, gainSlider);
    };
    gainSlider.onValueChange = [this]
    {
        if (!outputGainEditor.hasKeyboardFocus(true))
            outputGainEditor.setText(gainText(gainSlider.getValue()), juce::dontSendNotification);
    };

    initPaChannel(paSourceLeft, apvts, "PA SPEAKER LEFT", col(tk::groupSource), 50,
                  ParamIDs::paSrcLeftX, ParamIDs::paSrcLeftY, ParamIDs::paSrcLeftZ,
                  ParamIDs::paSrcLeftYaw, ParamIDs::paSrcLeftPitch);
    initPaChannel(paSourceRight, apvts, "PA SPEAKER RIGHT", col(tk::groupSourceAlt), 60,
                  ParamIDs::paSrcRightX, ParamIDs::paSrcRightY, ParamIDs::paSrcRightZ,
                  ParamIDs::paSrcRightYaw, ParamIDs::paSrcRightPitch);
    initPaChannel(paListenerLeft, apvts, "PA MIC LEFT", col(tk::groupReceiver), 70,
                  ParamIDs::paDstLeftX, ParamIDs::paDstLeftY, ParamIDs::paDstLeftZ,
                  ParamIDs::paDstLeftYaw, ParamIDs::paDstLeftPitch);
    initPaChannel(paListenerRight, apvts, "PA MIC RIGHT", col(tk::groupReceiverDirectionAlt), 80,
                  ParamIDs::paDstRightX, ParamIDs::paDstRightY, ParamIDs::paDstRightZ,
                  ParamIDs::paDstRightYaw, ParamIDs::paDstRightPitch);

    inputTypeBox.onChange = [this]
    {
        updateInputMenuAvailability();
        updatePaPanelsAvailability();
        resized();
        if (onLayoutChanged)
            onLayoutChanged();
    };
    outputTypeBox.onChange = [this]
    {
        updatePaPanelsAvailability();
        resized();
        if (onLayoutChanged)
            onLayoutChanged();
    };
    updateInputMenuAvailability();
    updatePaPanelsAvailability();
}

void BottomControlBar::initPaChannel(PaChannel& channel,
                                     juce::AudioProcessorValueTreeState& apvts,
                                     const juce::String& title,
                                     juce::Colour accent,
                                     int focusBase,
                                     const char* idX,
                                     const char* idY,
                                     const char* idZ,
                                     const char* idYaw,
                                     const char* idPitch)
{
    configureTitle(channel.title, title, accent, *this);
    channel.title.setVisible(false);

    const juce::String tip = "Placement of the " + title.toLowerCase() + " in meters. ";
    const auto name = title.toLowerCase();
    configureAxisSlider(channel.x, channel.xLabel, "X", tip + "X axis.", name + " x (meters)", 56, *this);
    configureAxisSlider(channel.y, channel.yLabel, "Y", tip + "Y axis (height).", name + " y (meters)", 56, *this);
    configureAxisSlider(channel.z, channel.zLabel, "Z", tip + "Z axis.", name + " z (meters)", 56, *this);
    configureRotary(channel.yaw, channel.yawLabel, "Yaw",
                    "Horizontal facing direction of the " + name + " in degrees.",
                    name + " yaw (degrees)", *this);
    configureRotary(channel.pitch, channel.pitchLabel, "Pitch",
                    "Vertical tilt of the " + name + " in degrees.", name + " pitch (degrees)", *this);

    channel.x.setExplicitFocusOrder(focusBase + 1);
    channel.y.setExplicitFocusOrder(focusBase + 2);
    channel.z.setExplicitFocusOrder(focusBase + 3);
    channel.yaw.setExplicitFocusOrder(focusBase + 4);
    channel.pitch.setExplicitFocusOrder(focusBase + 5);

    channel.xAtt = std::make_unique<juce::AudioProcessorValueTreeState::SliderAttachment>(apvts, idX, channel.x);
    channel.yAtt = std::make_unique<juce::AudioProcessorValueTreeState::SliderAttachment>(apvts, idY, channel.y);
    channel.zAtt = std::make_unique<juce::AudioProcessorValueTreeState::SliderAttachment>(apvts, idZ, channel.z);
    channel.yawAtt = std::make_unique<juce::AudioProcessorValueTreeState::SliderAttachment>(apvts, idYaw, channel.yaw);
    channel.pitchAtt = std::make_unique<juce::AudioProcessorValueTreeState::SliderAttachment>(apvts, idPitch, channel.pitch);
    setValueText(channel.x, 2);
    setValueText(channel.y, 2);
    setValueText(channel.z, 2);
    setValueText(channel.yaw, 1, 100);
    setValueText(channel.pitch, 1);
}

bool BottomControlBar::showingPaSources() const
{
    return outputTypeBox.getSelectedId() == static_cast<int>(OutputType::PA) + 1;
}

bool BottomControlBar::showingPaListeners() const
{
    return inputTypeBox.getSelectedId() == static_cast<int>(InputType::PA) + 1;
}

void BottomControlBar::updatePaPanelsAvailability()
{
    const bool sources = showingPaSources();
    const bool listeners = showingPaListeners();
    for (auto* channel : { &paSourceLeft, &paSourceRight })
    {
        channel->title.setVisible(sources);
        for (auto* slider : { &channel->x, &channel->y, &channel->z, &channel->yaw, &channel->pitch })
            slider->setVisible(sources);
        for (auto* label : { &channel->xLabel, &channel->yLabel, &channel->zLabel,
                             &channel->yawLabel, &channel->pitchLabel })
            label->setVisible(sources);
    }
    for (auto* channel : { &paListenerLeft, &paListenerRight })
    {
        channel->title.setVisible(listeners);
        for (auto* slider : { &channel->x, &channel->y, &channel->z, &channel->yaw, &channel->pitch })
            slider->setVisible(listeners);
        for (auto* label : { &channel->xLabel, &channel->yLabel, &channel->zLabel,
                             &channel->yawLabel, &channel->pitchLabel })
            label->setVisible(listeners);
    }
}

void BottomControlBar::layoutPaChannel(PaChannel& channel, juce::Rectangle<int> bounds)
{
    channel.title.setBounds(bounds.removeFromTop(kCaptionHeight));
    ValueSlider* axisSliders[] = { &channel.x, &channel.y, &channel.z };
    TextLine* axisLabels[] = { &channel.xLabel, &channel.yLabel, &channel.zLabel };
    for (int i = 0; i < 3; ++i)
    {
        auto row = bounds.removeFromTop(kControlHeight + 2);
        row = row.withSizeKeepingCentre(row.getWidth(), kControlHeight);
        axisLabels[i]->setBounds(row.removeFromLeft(16));
        axisSliders[i]->setBounds(row);
    }
    auto rotaryArea = bounds.reduced(2, 0);
    const int cellWidth = rotaryArea.getWidth() / 2;
    auto yawCell = rotaryArea.removeFromLeft(cellWidth).reduced(2, 0);
    channel.yawLabel.setBounds(yawCell.removeFromTop(kCaptionHeight));
    channel.yaw.setTextBoxStyle(juce::Slider::TextBoxBelow, false, yawCell.getWidth(), kControlHeight);
    channel.yaw.setBounds(yawCell);
    auto pitchCell = rotaryArea.reduced(2, 0);
    channel.pitchLabel.setBounds(pitchCell.removeFromTop(kCaptionHeight));
    channel.pitch.setTextBoxStyle(juce::Slider::TextBoxBelow, false, pitchCell.getWidth(), kControlHeight);
    channel.pitch.setBounds(pitchCell);
}

void BottomControlBar::initObjectPanel(ObjectPanel& panel,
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
                                       int focusBase)
{
    panel.accentColour = accent;
    configureTitle(panel.header, title, accent, *this);

    panel.positionToggle.setButtonText("Position");
    panel.positionToggle.setColour(juce::ToggleButton::textColourId, col(tk::textSecondary));
    panel.positionToggle.setColour(juce::ToggleButton::tickColourId, accent);
    panel.positionToggle.setTooltip("Show or hide the X, Y and Z position sliders (in meters) of the "
                                    + roleName + ".");
    panel.positionToggle.setTitle(title + " position");
    panel.positionToggle.setWantsKeyboardFocus(true);
    panel.positionToggle.setExplicitFocusOrder(focusBase);
    panel.positionToggle.onClick = [this, &panel]
    {
        panel.positionExpanded = panel.positionToggle.getToggleState();
        resized();
        if (onLayoutChanged)
            onLayoutChanged();
    };
    addAndMakeVisible(panel.positionToggle);

    const juce::String positionTip = "Position of the " + roleName + " in meters. ";
    configureAxisSlider(panel.xSlider, panel.xLabel, "X (m)", positionTip + "X axis.",
                        roleName + " x (meters)", 56, *this);
    configureAxisSlider(panel.ySlider, panel.yLabel, "Y (m)", positionTip + "Y axis (height).",
                        roleName + " y (meters)", 56, *this);
    configureAxisSlider(panel.zSlider, panel.zLabel, "Z (m)", positionTip + "Z axis.",
                        roleName + " z (meters)", 56, *this);
    panel.xSlider.setVisible(false);
    panel.ySlider.setVisible(false);
    panel.zSlider.setVisible(false);
    panel.xLabel.setVisible(false);
    panel.yLabel.setVisible(false);
    panel.zLabel.setVisible(false);

    configureRotary(panel.yawSlider, panel.yawLabel, "Yaw",
                    "Horizontal facing direction of the " + roleName + " in degrees.",
                    roleName + " yaw (degrees)", *this);
    configureRotary(panel.pitchSlider, panel.pitchLabel, "Pitch",
                    "Vertical tilt of the " + roleName + " in degrees.", roleName + " pitch (degrees)", *this);
    configureRotary(panel.eqLowSlider, panel.eqLowLabel, "Low dB",
                    "Low-shelf EQ gain of the " + roleName + " (about 200 Hz and below), in dB.",
                    roleName + " low shelf gain (dB)", *this);
    configureRotary(panel.eqMidSlider, panel.eqMidLabel, "Mid dB",
                    "Mid-band EQ gain of the " + roleName + " at the frequency set by Mid Hz, in dB.",
                    roleName + " mid gain (dB)", *this);
    configureRotary(panel.eqMidFreqSlider, panel.eqMidFreqLabel, "Mid Hz",
                    "Center frequency of the mid-band EQ of the " + roleName + " (200 to 5000 Hz).",
                    roleName + " mid frequency (Hz)", *this);
    configureRotary(panel.eqHighSlider, panel.eqHighLabel, "High dB",
                    "High-shelf EQ gain of the " + roleName + " (about 8 kHz and above), in dB.",
                    roleName + " high shelf gain (dB)", *this);

    panel.yawSlider.setExplicitFocusOrder(focusBase + 1);
    panel.pitchSlider.setExplicitFocusOrder(focusBase + 2);
    panel.xSlider.setExplicitFocusOrder(focusBase + 3);
    panel.ySlider.setExplicitFocusOrder(focusBase + 4);
    panel.zSlider.setExplicitFocusOrder(focusBase + 5);
    panel.eqLowSlider.setExplicitFocusOrder(focusBase + 6);
    panel.eqMidSlider.setExplicitFocusOrder(focusBase + 7);
    panel.eqMidFreqSlider.setExplicitFocusOrder(focusBase + 8);
    panel.eqHighSlider.setExplicitFocusOrder(focusBase + 9);

    panel.xAtt = std::make_unique<juce::AudioProcessorValueTreeState::SliderAttachment>(apvts, idX, panel.xSlider);
    panel.yAtt = std::make_unique<juce::AudioProcessorValueTreeState::SliderAttachment>(apvts, idY, panel.ySlider);
    panel.zAtt = std::make_unique<juce::AudioProcessorValueTreeState::SliderAttachment>(apvts, idZ, panel.zSlider);
    panel.yawAtt = std::make_unique<juce::AudioProcessorValueTreeState::SliderAttachment>(apvts, idYaw, panel.yawSlider);
    panel.pitchAtt = std::make_unique<juce::AudioProcessorValueTreeState::SliderAttachment>(apvts, idPitch, panel.pitchSlider);
    panel.eqLowAtt = std::make_unique<juce::AudioProcessorValueTreeState::SliderAttachment>(apvts, idLow, panel.eqLowSlider);
    panel.eqMidAtt = std::make_unique<juce::AudioProcessorValueTreeState::SliderAttachment>(apvts, idMid, panel.eqMidSlider);
    panel.eqMidFreqAtt = std::make_unique<juce::AudioProcessorValueTreeState::SliderAttachment>(apvts, idMidFreq, panel.eqMidFreqSlider);
    panel.eqHighAtt = std::make_unique<juce::AudioProcessorValueTreeState::SliderAttachment>(apvts, idHigh, panel.eqHighSlider);

    // Value texts after the attachments (they set their own): number only, the caption has the unit.
    setValueText(panel.xSlider, 2);
    setValueText(panel.ySlider, 2);
    setValueText(panel.zSlider, 2);
    setValueText(panel.yawSlider, 1, 100);
    setValueText(panel.pitchSlider, 1);
    setValueText(panel.eqLowSlider, 1);
    setValueText(panel.eqMidSlider, 1);
    setValueText(panel.eqMidFreqSlider, 0);
    setValueText(panel.eqHighSlider, 1);
}

// --- Strip ---------------------------------------------------------------------------------------------

// Minimum widths hold the widest choice of the cell plus the field's padding and chevron (8 + 28 px at
// 13 px text), measured in PluginControlsTest; maximum widths keep a wide bar from stretching the cells.
std::vector<BottomControlBar::CellSpec> BottomControlBar::visibleCells() const
{
    std::vector<CellSpec> cells {
        { CellId::SourceType, 116, 152 },
        { CellId::ListenerType, 112, 152 },
    };
    if (microphonePatternBox.isVisible())
        cells.push_back({ CellId::MicPattern, 144, 176 });
    if (leftPatternBox.isVisible())
    {
        cells.push_back({ CellId::LeftMic, 144, 176 });
        cells.push_back({ CellId::RightMic, 144, 176 });
    }
    cells.push_back({ CellId::SoundView, 84, 104 });
    cells.push_back({ CellId::Band, 104, 136 });
    cells.push_back({ CellId::Arrival, 92, 136 });
    cells.push_back({ CellId::RayDensity, 140, 220 });
    cells.push_back({ CellId::RayBounces, 128, 176 });
    cells.push_back({ CellId::Device, 144, 280 });
    cells.push_back({ CellId::ShowRays, 112, 112 });
    cells.push_back({ CellId::Status, 96, INT_MAX });
    return cells;
}

int BottomControlBar::flowRows(const std::vector<CellSpec>& cells, int innerWidth, std::vector<int>* widths,
                               std::vector<int>* rowOfCell)
{
    // Greedy fill: cells in order, a new row when the next one does not fit `limit`.
    const auto fill = [&cells](int limit, std::vector<int>& row)
    {
        row.assign(cells.size(), 0);
        int rows = cells.empty() ? 0 : 1;
        int x = 0;
        for (std::size_t i = 0; i < cells.size(); ++i)
        {
            if (x > 0 && x + kCellGap + cells[i].minWidth > limit)
            {
                ++rows;
                x = cells[i].minWidth;
            }
            else
            {
                x += (x > 0 ? kCellGap : 0) + cells[i].minWidth;
            }
            row[i] = rows - 1;
        }
        return rows;
    };

    std::vector<int> row;
    const int rows = fill(innerWidth, row);
    if (rows > 1)
    {
        // Several rows: balance them (the smallest row width that still gives `rows` rows), so that
        // a narrow bar does not end with one cell alone in the last row.
        int widest = 0;
        for (const auto& cell : cells)
            widest = std::max(widest, cell.minWidth);
        int low = widest;
        int high = innerWidth;
        std::vector<int> trial;
        while (low < high)
        {
            const int middle = (low + high) / 2;
            if (fill(middle, trial) <= rows)
                high = middle;
            else
                low = middle + 1;
        }
        fill(low, row);
    }

    if (widths != nullptr)
    {
        widths->assign(cells.size(), 0);
        for (std::size_t i = 0; i < cells.size(); ++i)
            (*widths)[i] = cells[i].minWidth;
        for (int r = 0; r < rows; ++r)
        {
            std::vector<std::size_t> inRow;
            int used = 0;
            for (std::size_t i = 0; i < cells.size(); ++i)
                if (row[i] == r)
                {
                    inRow.push_back(i);
                    used += cells[i].minWidth + (inRow.size() > 1 ? kCellGap : 0);
                }
            int left = std::max(0, innerWidth - used);
            while (left > 0)
            {
                std::vector<std::size_t> flexible;
                for (auto i : inRow)
                    if (cells[i].id != CellId::Status && (*widths)[i] < cells[i].maxWidth)
                        flexible.push_back(i);
                if (flexible.empty())
                    break;
                const int share = std::max(1, left / static_cast<int>(flexible.size()));
                for (auto i : flexible)
                {
                    const int add = std::min({ share, cells[i].maxWidth - (*widths)[i], left });
                    (*widths)[i] += add;
                    left -= add;
                    if (left == 0)
                        break;
                }
            }
            for (auto i : inRow)
                if (cells[i].id == CellId::Status)
                    (*widths)[i] += left; // the status line takes what the others leave
        }
    }
    if (rowOfCell != nullptr)
        *rowOfCell = std::move(row);
    return rows;
}

int BottomControlBar::getStripRows(int width) const
{
    return flowRows(visibleCells(), std::max(1, width - 2 * kPadX), nullptr, nullptr);
}

void BottomControlBar::placeCell(CellId id, juce::Rectangle<int> cell)
{
    juce::Component* caption = nullptr;
    juce::Component* control = nullptr;
    switch (id)
    {
        case CellId::SourceType: caption = &outputTypeLabel; control = &outputTypeBox; break;
        case CellId::ListenerType: caption = &inputTypeLabel; control = &inputTypeBox; break;
        case CellId::MicPattern: caption = &microphonePatternLabel; control = &microphonePatternBox; break;
        case CellId::LeftMic: caption = &leftPatternLabel; control = &leftPatternBox; break;
        case CellId::RightMic: caption = &rightPatternLabel; control = &rightPatternBox; break;
        case CellId::SoundView: caption = &soundViewLabel; control = &soundViewBox; break;
        case CellId::Band: caption = &soundViewBandLabel; control = &soundViewBandBox; break;
        case CellId::Arrival: caption = &soundViewArrivalLabel; control = &soundViewArrivalBox; break;
        case CellId::RayDensity: caption = &rayDensityLabel; control = &rayDensitySlider; break;
        case CellId::RayBounces: caption = &rayBouncesLabel; control = &rayBouncesSlider; break;
        case CellId::Device: caption = &gpuLabel; control = &gpuBox; break;
        case CellId::ShowRays: control = &showRayPathsButton; break;
        case CellId::Status: control = &statusLabel; break;
    }
    auto captionArea = cell.removeFromTop(kCaptionHeight);
    if (caption != nullptr)
        caption->setBounds(captionArea);
    control->setBounds(cell.removeFromTop(kControlHeight));
}

void BottomControlBar::layoutStrip(juce::Rectangle<int> area)
{
    const auto cells = visibleCells();
    std::vector<int> widths, rowOfCell;
    flowRows(cells, area.getWidth(), &widths, &rowOfCell);

    int currentRow = -1;
    int x = area.getX();
    for (std::size_t i = 0; i < cells.size(); ++i)
    {
        if (rowOfCell[i] != currentRow)
        {
            currentRow = rowOfCell[i];
            x = area.getX();
        }
        const int y = area.getY() + currentRow * (kRowHeight + kRowGap);
        placeCell(cells[i].id, { x, y, widths[i], kRowHeight });
        x += widths[i] + kCellGap;
    }
}

// --- Bar -----------------------------------------------------------------------------------------------

void BottomControlBar::paint(juce::Graphics& g)
{
    g.fillAll(col(tk::panel));

    g.setColour(col(tk::borderSoft));
    g.drawLine(0.0f, 0.5f, static_cast<float>(getWidth()), 0.5f, 1.0f);

    const auto inner = getLocalBounds().reduced(kPadX, kPadY);
    const int stripBottom = kPadY + getStripRows(getWidth()) * kRowHeight
                            + (getStripRows(getWidth()) - 1) * kRowGap;
    const float ruleY = static_cast<float>(stripBottom + kSectionGap / 2) + 0.5f;
    g.drawLine(static_cast<float>(inner.getX()), ruleY, static_cast<float>(inner.getRight()), ruleY, 1.0f);

    const int master = masterWidth(inner.getWidth());
    const int sideWidth = (inner.getWidth() - master) / 2;
    const float top = static_cast<float>(stripBottom + kSectionGap);
    const float bottom = static_cast<float>(getHeight() - kPadY);
    const float firstX = static_cast<float>(inner.getX() + sideWidth) + 0.5f;
    const float secondX = static_cast<float>(inner.getX() + sideWidth + master) + 0.5f;
    g.drawLine(firstX, top, firstX, bottom, 1.0f);
    g.drawLine(secondX, top, secondX, bottom, 1.0f);
}

int BottomControlBar::getPreferredHeight(int width) const
{
    const int rows = std::max(1, getStripRows(width));
    int height = 2 * kPadY + rows * kRowHeight + (rows - 1) * kRowGap + kSectionGap + kObjectsHeight;
    if (sourcePanel.positionExpanded || listenerPanel.positionExpanded)
        height += kPositionRowsHeight;
    if (showingPaSources() || showingPaListeners())
        height += kPaChannelHeight;
    return height;
}

void BottomControlBar::resized()
{
    auto area = getLocalBounds().reduced(kPadX, kPadY);
    const int rows = std::max(1, getStripRows(getWidth()));
    layoutStrip(area.removeFromTop(rows * kRowHeight + (rows - 1) * kRowGap));
    area.removeFromTop(kSectionGap);

    const int master = masterWidth(area.getWidth());
    const int sideWidth = (area.getWidth() - master) / 2;

    auto sourceArea = area.removeFromLeft(sideWidth).withTrimmedRight(kColumnPad);
    if (showingPaSources())
    {
        // PA sources: the two speaker channels sit in one row below the shared panel.
        auto paArea = sourceArea.removeFromBottom(kPaChannelHeight);
        const int half = paArea.getWidth() / 2;
        layoutPaChannel(paSourceLeft, paArea.removeFromLeft(half).reduced(2, 0));
        layoutPaChannel(paSourceRight, paArea.reduced(2, 0));
    }
    layoutObjectPanel(sourcePanel, sourceArea);

    auto masterArea = area.removeFromLeft(master).reduced(kColumnPad, 0);
    roomGroupLabel.setBounds(masterArea.removeFromTop(kObjectTitleHeight));
    masterArea.removeFromTop(4);
    masterArea.setHeight(std::min(masterArea.getHeight(), kRotaryCellHeight));
    const int masterCellWidth = masterArea.getWidth() / 3;
    auto inputCell = masterArea.removeFromLeft(masterCellWidth).reduced(1, 0);
    inputGainLabel.setBounds(inputCell.removeFromTop(kCaptionHeight));
    inputGainEditor.setBounds(inputCell.removeFromBottom(kControlHeight));
    inputGainSlider.setBounds(inputCell);

    auto dryWetCell = masterArea.removeFromLeft(masterCellWidth).reduced(1, 0);
    dryWetLabel.setBounds(dryWetCell.removeFromTop(kCaptionHeight));
    dryWetEditor.setBounds(dryWetCell.removeFromBottom(kControlHeight));
    dryWetSlider.setBounds(dryWetCell);

    auto outputCell = masterArea.reduced(1, 0);
    gainLabel.setBounds(outputCell.removeFromTop(kCaptionHeight));
    outputGainEditor.setBounds(outputCell.removeFromBottom(kControlHeight));
    gainSlider.setBounds(outputCell);

    auto listenerArea = area.withTrimmedLeft(kColumnPad);
    if (showingPaListeners())
    {
        auto paArea = listenerArea.removeFromBottom(kPaChannelHeight);
        const int half = paArea.getWidth() / 2;
        layoutPaChannel(paListenerLeft, paArea.removeFromLeft(half).reduced(2, 0));
        layoutPaChannel(paListenerRight, paArea.reduced(2, 0));
    }
    layoutObjectPanel(listenerPanel, listenerArea);
    repaint();
}

void BottomControlBar::timerCallback()
{
    updateStatusLine();
}

// Status line from the engine status (P11): state, active device, CPU fallback, shortened IR.
void BottomControlBar::updateStatusLine()
{
    const EngineStatus status = statusProvider ? statusProvider() : EngineStatus {};
    const auto line = juce_adapter::describeStatus(status);
    const auto key = line.text + "|" + juce::String(static_cast<int>(line.tone));
    if (key == shownStatus)
        return;
    shownStatus = key;

    uint32_t colour = tk::textSecondary;
    switch (line.tone)
    {
        case juce_adapter::StatusTone::Neutral: colour = tk::textSecondary; break;
        case juce_adapter::StatusTone::Busy: colour = tk::accent; break;
        case juce_adapter::StatusTone::Good: colour = tk::success; break;
        case juce_adapter::StatusTone::Warning: colour = tk::warning; break;
        case juce_adapter::StatusTone::Error: colour = tk::danger; break;
    }
    statusLabel.setText(line.text, juce::dontSendNotification);
    statusLabel.setColour(juce::Label::textColourId, col(colour));
    statusLabel.setTooltip(line.tooltip);
    gpuLabel.setText(status.fallbackActive ? "Device (CPU fallback)" : "Device", juce::dontSendNotification);
    const auto tooltip = juce::String("Device used for the physical sound simulation: a graphics card or "
                                      "the CPU. Automatic picks the fastest available GPU and uses the "
                                      "CPU without one.\n")
                         + line.tooltip;
    gpuBox.setTooltip(tooltip);
    gpuLabel.setTooltip(tooltip);
}

void BottomControlBar::updateInputMenuAvailability()
{
    const int inputType = inputTypeBox.getSelectedId();
    const bool showMicrophonePattern = inputType == static_cast<int>(InputType::Microphone) + 1;
    const bool showPaPatterns = inputType == static_cast<int>(InputType::PA) + 1;

    microphonePatternBox.setEnabled(showMicrophonePattern);
    microphonePatternLabel.setEnabled(showMicrophonePattern);
    microphonePatternBox.setVisible(showMicrophonePattern);
    microphonePatternLabel.setVisible(showMicrophonePattern);

    leftPatternBox.setEnabled(showPaPatterns);
    leftPatternLabel.setEnabled(showPaPatterns);
    leftPatternBox.setVisible(showPaPatterns);
    leftPatternLabel.setVisible(showPaPatterns);

    rightPatternBox.setEnabled(showPaPatterns);
    rightPatternLabel.setEnabled(showPaPatterns);
    rightPatternBox.setVisible(showPaPatterns);
    rightPatternLabel.setVisible(showPaPatterns);
}

void BottomControlBar::commitGainEntry(juce::TextEditor& editor, juce::Slider& slider)
{
    auto input = editor.getText().trim();
    if (input.endsWithIgnoreCase("dB"))
        input = input.dropLastCharacters(2).trim();

    const auto text = input.toStdString();
    char* end = nullptr;
    const double requestedDb = std::strtod(text.c_str(), &end);
    if (end == text.c_str() || end == nullptr || *end != '\0' || std::isnan(requestedDb))
    {
        editor.setText(gainText(slider.getValue()), juce::dontSendNotification);
        editor.setTooltip("Invalid gain. Enter a numeric value in dB.");
        return;
    }

    const float boundedDb = static_cast<float>(std::clamp(requestedDb, -120.0, 120.0));
    slider.setValue(boundedDb, juce::sendNotificationSync);
    editor.setText(gainText(boundedDb), juce::dontSendNotification);
    editor.setTooltip(
        "Gain is internally limited to +/-120 dB; no limiter is applied.");
}

void BottomControlBar::commitDryWetEntry()
{
    auto input = dryWetEditor.getText().trim();
    if (input.endsWithChar('%'))
        input = input.dropLastCharacters(1).trim();

    const auto text = input.toStdString();
    char* end = nullptr;
    const double requested = std::strtod(text.c_str(), &end);
    if (end == text.c_str() || end == nullptr || *end != '\0' || std::isnan(requested))
    {
        dryWetEditor.setText(gainText(dryWetSlider.getValue()), juce::dontSendNotification);
        dryWetEditor.setTooltip("Invalid balance. Enter a number from 0 to 100 (percent).");
        return;
    }

    const double bounded = std::clamp(requested, dryWetSlider.getMinimum(), dryWetSlider.getMaximum());
    dryWetSlider.setValue(bounded, juce::sendNotificationSync);
    dryWetEditor.setText(gainText(dryWetSlider.getValue()), juce::dontSendNotification);
    dryWetEditor.setTooltip("Type an exact dry/wet balance in percent and press Enter. "
                            "0 % is fully dry, 100 % is fully wet.");
}

void BottomControlBar::layoutObjectPanel(ObjectPanel& panel, juce::Rectangle<int> bounds)
{
    auto headerArea = bounds.removeFromTop(kObjectTitleHeight);
    panel.positionToggle.setBounds(headerArea.removeFromRight(100));
    headerArea.removeFromRight(4);
    panel.header.setBounds(headerArea);
    bounds.removeFromTop(4);

    ValueSlider* axisSliders[] = { &panel.xSlider, &panel.ySlider, &panel.zSlider };
    TextLine* axisLabels[] = { &panel.xLabel, &panel.yLabel, &panel.zLabel };
    for (int i = 0; i < 3; ++i)
    {
        axisLabels[i]->setVisible(panel.positionExpanded);
        axisSliders[i]->setVisible(panel.positionExpanded);
        if (panel.positionExpanded)
        {
            auto row = bounds.removeFromTop(30).withSizeKeepingCentre(bounds.getWidth(), kControlHeight);
            axisLabels[i]->setBounds(row.removeFromLeft(44));
            axisSliders[i]->setBounds(row);
        }
    }

    if (panel.positionExpanded)
        bounds.removeFromTop(4);

    ValueSlider* sliders[] = {
        &panel.yawSlider,
        &panel.pitchSlider,
        &panel.eqLowSlider,
        &panel.eqMidSlider,
        &panel.eqMidFreqSlider,
        &panel.eqHighSlider
    };
    TextLine* labels[] = {
        &panel.yawLabel,
        &panel.pitchLabel,
        &panel.eqLowLabel,
        &panel.eqMidLabel,
        &panel.eqMidFreqLabel,
        &panel.eqHighLabel
    };

    constexpr int count = 6;
    const int cellWidth = bounds.getWidth() / count;
    for (int i = 0; i < count; ++i)
    {
        auto cell = bounds.removeFromLeft(cellWidth).reduced(2, 0);
        cell.setHeight(std::min(cell.getHeight(), kRotaryCellHeight));
        labels[i]->setBounds(cell.removeFromTop(kCaptionHeight));
        sliders[i]->setTextBoxStyle(juce::Slider::TextBoxBelow, false, cell.getWidth(), kControlHeight);
        sliders[i]->setBounds(cell);
    }
}
} // namespace nowave
