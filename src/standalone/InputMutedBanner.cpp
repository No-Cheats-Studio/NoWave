#include "standalone/InputMutedBanner.h"

#include "standalone/StandaloneHost.h"
#include "ui/Palette.h"
#include "ui/Typography.h"

namespace nowave::standalone
{
namespace
{
constexpr int kStripeWidth = 4;
constexpr int kButtonWidth = 80;
constexpr int kPollMilliseconds = 250; // changes made outside the window (the buttons refresh at once)

juce::Colour colour(uint32_t argb)
{
    return juce::Colour(argb);
}
} // namespace

InputMutedBanner::InputMutedBanner(StandaloneHost& owner) : host(owner)
{
    namespace token = nowave::token;
    static_assert(kHeight == token::space8, "the banner is --space-8 high");

    setTitle("Audio input is muted");
    setFocusContainerType(FocusContainerType::focusContainer);

    message.setText("Audio input is muted.", juce::dontSendNotification);
    message.setTextFont(nowave::typography::text(token::sizeCallout, nowave::typography::Weight::medium));
    message.setColour(juce::Label::textColourId, colour(token::warning));
    message.setInterceptsMouseClicks(false, false);
    addAndMakeVisible(message);

    unmuteButton.setTooltip("Let the audio input through. Open speakers can cause feedback.");
    unmuteButton.onClick = [this] {
        host.setInputMuted(false);
        refresh();
        if (onMuteChanged)
            onMuteChanged();
    };
    addAndMakeVisible(unmuteButton);

    setVisible(host.isInputMuted());
    startTimer(kPollMilliseconds);
}

InputMutedBanner::~InputMutedBanner()
{
    stopTimer();
}

void InputMutedBanner::refresh()
{
    const bool muted = host.isInputMuted();
    if (muted == isVisible())
        return;
    setVisible(muted);
    if (onVisibilityChanged)
        onVisibilityChanged();
}

void InputMutedBanner::paint(juce::Graphics& g)
{
    namespace token = nowave::token;
    auto area = getLocalBounds();
    g.fillAll(colour(token::bg));
    g.setColour(colour(token::warning).withAlpha(0.14f)); // the warning colour as a tint over the window
    g.fillRect(area);
    g.setColour(colour(token::warning));
    g.fillRect(area.removeFromLeft(kStripeWidth));
    g.setColour(colour(token::borderSoft));
    g.fillRect(area.removeFromBottom(1));
}

void InputMutedBanner::resized()
{
    namespace token = nowave::token;
    auto area = getLocalBounds().withTrimmedLeft(kStripeWidth).reduced(token::space3, 0);
    unmuteButton.setBounds(area.removeFromRight(kButtonWidth).withSizeKeepingCentre(kButtonWidth, token::controlHeightS));
    message.setBounds(area.withTrimmedRight(token::space3));
}
} // namespace nowave::standalone
