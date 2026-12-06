#include "standalone/RoutingPanel.h"

#include "standalone/StandaloneHost.h"
#include "ui/NoCheatsLookAndFeel.h"
#include "ui/Palette.h"
#include "ui/TextLine.h"
#include "ui/Typography.h"

#include <algorithm>
#include <array>
#include <cmath>

namespace nowave::standalone
{
namespace
{
namespace token = nowave::token;

constexpr std::array<const char*, kBusChannels> kBusNames { "Main L", "Main R", "SC1 L", "SC1 R",
                                                            "SC2 L",  "SC2 R",  "SC3 L", "SC3 R" };
constexpr std::array<const char*, kBusChannels / 2> kBusGroups { "Main", "SC1", "SC2", "SC3" };
constexpr std::array<const char*, kOutputChannels> kOutputNames { "Out L", "Out R" };
// Short names under the source meters (Main, SC1, SC2, SC3; left and right).
constexpr std::array<const char*, kBusChannels> kBusMeterNames { "ML", "MR", "S1L", "S1R", "S2L", "S2R", "S3L", "S3R" };

constexpr int kPadding = token::space2;
constexpr int kCell = 30;      // one cross point column; the box is 18 px, the click area the whole cell
constexpr int kRowHeight = 28; // above the 24 px minimum target
constexpr int kTitleHeight = 24;
constexpr int kHeaderHeight = 16;
constexpr int kSectionGap = token::space4;
constexpr int kNominalWidth = token::dockPanelWidth - 1 - token::space3; // the panel without its border and the scroll bar
constexpr int kMetersHeight = 112;
constexpr int kMeterGroupGap = token::space3;
constexpr int kMeterSlotMax = 28;
constexpr int kMeterSlotMin = 6;
constexpr int kMeterTitleHeight = 16;
constexpr int kMeterLabelHeight = 16;
constexpr int kMeterTimerHz = 30;

juce::Colour colour(uint32_t argb)
{
    return juce::Colour(argb);
}

/** A cross point of the matrix: a box with a tick while on. */
class CrossPoint final : public juce::ToggleButton
{
public:
    CrossPoint(const juce::String& tooltipText, const juce::String& accessibleName, bool on, std::function<void(bool)> set)
    {
        setToggleState(on, juce::dontSendNotification);
        setTooltip(tooltipText);
        setTitle(accessibleName);
        onClick = [this, set = std::move(set)] { set(getToggleState()); };
    }

    void paintButton(juce::Graphics& g, bool hover, bool down) override
    {
        const auto bounds = getLocalBounds().toFloat();
        const auto box = juce::Rectangle<float>(18.0f, 18.0f).withCentre(bounds.getCentre());
        const bool on = getToggleState();

        if (on)
        {
            g.setColour(colour(down ? token::accentFillPressed : hover ? token::accentFillHover : token::accentFill));
            g.fillRoundedRectangle(box, 4.0f);
            juce::Path tick;
            tick.startNewSubPath(box.getX() + 4.5f, box.getY() + 9.5f);
            tick.lineTo(box.getX() + 7.8f, box.getY() + 12.8f);
            tick.lineTo(box.getX() + 13.5f, box.getY() + 5.5f);
            g.setColour(colour(token::onAccentFill));
            g.strokePath(tick, juce::PathStrokeType(1.75f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
        }
        else
        {
            g.setColour(colour(down || hover ? token::fill3 : token::fill2));
            g.fillRoundedRectangle(box, 4.0f);
            g.setColour(colour(token::borderStrong));
            g.drawRoundedRectangle(box.reduced(0.5f), 4.0f, token::borderWidth);
        }

        if (hasKeyboardFocus(false))
            NoCheatsLookAndFeel::paintFocusRing(g, bounds.reduced(2.0f), 6.0f);
    }

    void focusGained(FocusChangeType cause) override
    {
        juce::ToggleButton::focusGained(cause);
        // A cross point reached with Tab scrolls into view.
        if (auto* viewport = findParentComponentOfClass<juce::Viewport>())
            if (auto* viewed = viewport->getViewedComponent())
            {
                const auto area = viewed->getLocalArea(this, getLocalBounds());
                const auto view = viewport->getViewArea();
                if (area.getY() < view.getY())
                    viewport->setViewPosition(viewport->getViewPositionX(), std::max(0, area.getY() - kPadding));
                else if (area.getBottom() > view.getBottom())
                    viewport->setViewPosition(viewport->getViewPositionX(), area.getBottom() + kPadding - view.getHeight());
            }
    }
};

/** Peak (tick) and RMS (bar) of the device inputs, the 8 source channels and the device outputs, -60..0 dBFS. */
class MetersView final : public juce::Component, public juce::SettableTooltipClient, private juce::Timer
{
public:
    explicit MetersView(StandaloneHost& owner) : host(owner)
    {
        setTitle("Levels");
        setTooltip("Levels from -60 to 0 dBFS: bar = RMS, tick = peak, red = clipped.");
        setInterceptsMouseClicks(false, false);
        refreshNames();
        lastTick = juce::Time::getMillisecondCounterHiRes();
        startTimerHz(kMeterTimerHz);
    }

    ~MetersView() override { stopTimer(); }

    /** After the device changed: the channel names under the bars. */
    void refreshNames()
    {
        inputNames.clear();
        outputNames.clear();
        sourceNames.clear();
        for (const auto& channel : host.activeInputChannels())
            inputNames.add(juce::String(channel.number + 1));
        for (const auto& channel : host.activeOutputChannels())
            outputNames.add(juce::String(channel.number + 1));
        for (const auto* name : kBusMeterNames)
            sourceNames.add(name);
        repaint();
    }

    void paint(juce::Graphics& g) override
    {
        struct Group
        {
            const char* title;
            LevelMeter* meter;
            const juce::StringArray* names;
            int count;
        };
        std::array<Group, 3> groups { {
            { "In", &host.deviceInputMeter(), &inputNames, 0 },
            { "Sources", &host.sourceMeter(), &sourceNames, 0 },
            { "Out", &host.deviceOutputMeter(), &outputNames, 0 },
        } };
        int total = 0;
        int shown = 0;
        for (auto& group : groups)
        {
            group.count = std::min(group.names->size(), group.meter->numChannels());
            total += group.count;
            shown += group.count > 0 ? 1 : 0;
        }
        if (total == 0)
            return;

        const int gaps = (shown - 1) * kMeterGroupGap;
        const int slot = std::clamp((getWidth() - gaps) / total, kMeterSlotMin, kMeterSlotMax);
        const int barWidth = std::max(4, slot - (slot >= 14 ? 6 : 2));
        const int top = kMeterTitleHeight + token::space1;
        const int bottom = getHeight() - kMeterLabelHeight;
        const int height = std::max(10, bottom - top);
        const auto titleFont = nowave::typography::text(token::sizeCaption, nowave::typography::Weight::medium);
        const auto labelFont = nowave::typography::mono(token::sizeCaption);

        int x = 0;
        for (const auto& group : groups)
        {
            if (group.count == 0)
                continue;
            g.setFont(titleFont);
            g.setColour(colour(token::textDim));
            g.drawText(group.title, x, 0, group.count * slot, kMeterTitleHeight, juce::Justification::centredLeft, true);
            for (int c = 0; c < group.count; ++c)
            {
                const auto level = group.meter->level(c);
                const int barX = x + (slot - barWidth) / 2;
                g.setColour(colour(token::panelDeep));
                g.fillRoundedRectangle(juce::Rectangle<int>(barX, top, barWidth, height).toFloat(), 2.0f);
                const int rmsHeight = static_cast<int>(std::round(fraction(level.rms) * static_cast<float>(height)));
                g.setColour(colour(level.peak >= 1.0f ? token::danger : token::success));
                g.fillRect(barX, bottom - rmsHeight, barWidth, rmsHeight);
                const int peakY = bottom - static_cast<int>(std::round(fraction(level.peak) * static_cast<float>(height)));
                g.setColour(colour(level.peak >= 1.0f ? token::danger : token::warning));
                g.fillRect(barX, std::min(peakY, bottom - 2), barWidth, 2);
                if (slot >= 18)
                {
                    g.setFont(labelFont);
                    g.setColour(colour(token::textDim));
                    g.drawText((*group.names)[c], x - 2, bottom + 2, slot + 4, kMeterLabelHeight - 2,
                               juce::Justification::centred, false);
                }
                x += slot;
            }
            x += kMeterGroupGap;
        }
    }

private:
    /** -60..0 dBFS -> 0..1. */
    static float fraction(float level)
    {
        const float db = 20.0f * std::log10(std::max(level, 1.0e-6f));
        return std::clamp((db + 60.0f) / 60.0f, 0.0f, 1.0f);
    }

    void timerCallback() override
    {
        // The levels are taken also while the panel is closed, so that no old peak waits for the next opening.
        const double now = juce::Time::getMillisecondCounterHiRes();
        const double elapsed = (now - lastTick) * 0.001;
        lastTick = now;
        host.deviceInputMeter().update(elapsed);
        host.sourceMeter().update(elapsed);
        host.deviceOutputMeter().update(elapsed);
        if (isShowing())
            repaint();
    }

    StandaloneHost& host;
    juce::StringArray inputNames, sourceNames, outputNames;
    double lastTick = 0.0;
};

} // namespace

/** The scrolled content: sections of cross points and the meters, rebuilt for a device and a width. */
class RoutingPanel::Content final : public juce::Component
{
public:
    Content(StandaloneHost& owner, std::function<void()> onChanged, std::function<void()> onSettings)
        : host(owner), changed(std::move(onChanged)), settings(std::move(onSettings)), meters(owner)
    {
        addChildComponent(meters);
    }

    MetersView& getMeters() noexcept { return meters; }

    /** Builds the rows for the current device at `width` and sizes itself (the height follows). */
    void build(int width)
    {
        items.clear();
        meters.refreshNames();
        const auto inputs = host.activeInputChannels();
        const auto outputs = host.activeOutputChannels();
        const auto& state = host.routing().state();
        const int nameWidth = std::max(token::space10, width - 2 * kPadding - kBusChannels * kCell);
        const int matrixX = kPadding + nameWidth;
        int y = kPadding;

        if (inputs.empty() && outputs.empty())
        {
            meters.setVisible(false);
            auto* hint = new juce::Label(juce::String(), "No audio device is open.");
            items.add(hint);
            hint->setColour(juce::Label::textColourId, colour(token::textSecondary));
            hint->setBounds(kPadding, y, width - 2 * kPadding, kRowHeight);
            addAndMakeVisible(hint);
            y += kRowHeight + token::space1;
            if (settings)
            {
                auto* open = new juce::TextButton("Audio Settings...");
                items.add(open);
                open->setTooltip("Choose the audio device and its channels.");
                open->onClick = settings;
                open->setBounds(kPadding, y, 140, token::controlHeightM);
                addAndMakeVisible(open);
                y += token::controlHeightM;
            }
            setSize(width, y + kPadding);
            return;
        }

        if (!inputs.empty())
        {
            addTitle("Inputs to sources", kPadding, y, width - 2 * kPadding);
            y += kTitleHeight;
            for (int group = 0; group < kBusChannels / 2; ++group)
                addCaption(kBusGroups[static_cast<std::size_t>(group)], matrixX + group * 2 * kCell, y, 2 * kCell);
            y += kHeaderHeight;
            for (int b = 0; b < kBusChannels; ++b)
                addCaption(b % 2 == 0 ? "L" : "R", matrixX + b * kCell, y, kCell);
            y += kHeaderHeight;
            for (const auto& input : inputs)
            {
                addName(input.name, kPadding, y, nameWidth);
                for (int b = 0; b < kBusChannels; ++b)
                {
                    const auto bus = juce::String(kBusNames[static_cast<std::size_t>(b)]);
                    addCrossPoint(matrixX + b * kCell, y, state.input(input.number, b), input.name + " -> " + bus,
                                  input.name + " to " + bus,
                                  [this, number = input.number, b](bool on) { host.routing().setInput(number, b, on); });
                }
                y += kRowHeight;
            }
            y += kSectionGap;
        }

        if (!outputs.empty())
        {
            addTitle("Outputs", kPadding, y, width - 2 * kPadding);
            y += kTitleHeight;
            addCaption("NoWave", matrixX, y, kOutputChannels * kCell);
            y += kHeaderHeight;
            for (int o = 0; o < kOutputChannels; ++o)
                addCaption(o == 0 ? "L" : "R", matrixX + o * kCell, y, kCell);
            y += kHeaderHeight;
            for (const auto& output : outputs)
            {
                addName(output.name, kPadding, y, nameWidth);
                for (int o = 0; o < kOutputChannels; ++o)
                {
                    const auto source = juce::String(kOutputNames[static_cast<std::size_t>(o)]);
                    addCrossPoint(matrixX + o * kCell, y, state.output(o, output.number), source + " -> " + output.name,
                                  source + " to " + output.name,
                                  [this, number = output.number, o](bool on) { host.routing().setOutput(o, number, on); });
                }
                y += kRowHeight;
            }
            y += kSectionGap;
        }

        addTitle("Levels", kPadding, y, width - 2 * kPadding);
        y += kTitleHeight;
        meters.setBounds(kPadding, y, width - 2 * kPadding, kMetersHeight);
        meters.setVisible(true);
        y += kMetersHeight;
        setSize(width, y + kPadding);
    }

private:
    void addTitle(const juce::String& text, int x, int y, int width)
    {
        auto* line = new nowave::TextLine();
        items.add(line);
        line->setText(text, juce::dontSendNotification);
        line->setTextFont(nowave::typography::text(token::sizeCallout, nowave::typography::Weight::medium));
        line->setColour(juce::Label::textColourId, colour(token::textPrimary));
        line->setBounds(x, y, width, kTitleHeight);
        line->setInterceptsMouseClicks(false, false);
        addAndMakeVisible(line);
    }

    void addCaption(const juce::String& text, int x, int y, int width)
    {
        auto* line = new nowave::TextLine();
        items.add(line);
        line->setText(text, juce::dontSendNotification);
        line->setTextFont(nowave::typography::text(token::sizeCaption));
        line->setColour(juce::Label::textColourId, colour(token::textDim));
        line->setJustificationType(juce::Justification::centred);
        line->setBounds(x, y, width, kHeaderHeight);
        line->setInterceptsMouseClicks(false, false);
        addAndMakeVisible(line);
    }

    void addName(const juce::String& text, int x, int y, int width)
    {
        auto* line = new nowave::TextLine();
        items.add(line);
        line->setText(text, juce::dontSendNotification);
        line->setTextFont(nowave::typography::text(token::sizeCallout));
        line->setColour(juce::Label::textColourId, colour(token::textPrimary));
        line->setTooltip(text); // the full name if it is shortened
        line->setBounds(x, y, width, kRowHeight);
        addAndMakeVisible(line);
    }

    void addCrossPoint(int x, int y, bool on, const juce::String& tooltip, const juce::String& name,
                       std::function<void(bool)> set)
    {
        auto* point = new CrossPoint(tooltip, name, on, [this, set = std::move(set)](bool value) {
            set(value);
            if (changed)
                changed();
        });
        items.add(point);
        point->setBounds(x, y, kCell, kRowHeight);
        addAndMakeVisible(point);
    }

    StandaloneHost& host;
    std::function<void()> changed;
    std::function<void()> settings;
    MetersView meters;
    juce::OwnedArray<juce::Component> items;
};

RoutingPanel::RoutingPanel(StandaloneHost& owner, std::function<void()> onRoutingChanged,
                           std::function<void()> onAudioSettings)
    : host(owner),
      routingChanged(std::move(onRoutingChanged)),
      audioSettings(std::move(onAudioSettings)),
      content(std::make_unique<Content>(owner, routingChanged, audioSettings))
{
    setTitle(kPanelTitle);
    viewport.setViewedComponent(content.get(), false);
    viewport.setScrollBarsShown(true, false);
    viewport.setScrollOnDragMode(juce::Viewport::ScrollOnDragMode::never);
    addAndMakeVisible(viewport);
    host.deviceManager().addChangeListener(this);
    content->build(kNominalWidth);
}

RoutingPanel::~RoutingPanel()
{
    host.deviceManager().removeChangeListener(this);
    viewport.setViewedComponent(nullptr, false);
}

juce::Path RoutingPanel::icon()
{
    juce::Path p;
    p.startNewSubPath(5.0f, 7.0f);
    p.cubicTo(13.0f, 7.0f, 11.0f, 17.0f, 19.0f, 17.0f);
    p.startNewSubPath(5.0f, 17.0f);
    p.cubicTo(13.0f, 17.0f, 11.0f, 7.0f, 19.0f, 7.0f);
    for (const float y : { 7.0f, 17.0f })
    {
        p.addEllipse(2.5f, y - 1.75f, 3.5f, 3.5f);
        p.addEllipse(18.0f, y - 1.75f, 3.5f, 3.5f);
    }
    return p;
}

juce::Component& RoutingPanel::getMeters() noexcept
{
    return content->getMeters();
}

void RoutingPanel::resized()
{
    viewport.setBounds(getLocalBounds());
    if (columnWidth() != content->getWidth()) // only a new width needs new rows (a rebuild drops the focus)
        rebuild();
}

void RoutingPanel::changeListenerCallback(juce::ChangeBroadcaster*)
{
    rebuild();
}

int RoutingPanel::columnWidth() const
{
    // The room of the scroll bar is always kept, so the columns do not jump when it appears.
    return std::max(kBusChannels * kCell + 2 * kPadding + token::space10, viewport.getWidth() - viewport.getScrollBarThickness());
}

void RoutingPanel::rebuild()
{
    content->build(columnWidth());
}

} // namespace nowave::standalone
