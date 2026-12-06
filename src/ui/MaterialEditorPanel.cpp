// Material editor side panel, see ui/MaterialEditorPanel.h (P5-10).

#include "ui/MaterialEditorPanel.h"

#include "PluginProcessor.h"
#include "ui/MaterialCatalog.h"
#include "ui/NoCheatsLookAndFeel.h"
#include "ui/Palette.h"
#include "ui/TextLine.h"
#include "ui/TextureLibrary.h"
#include "ui/Typography.h"

#include <nowave/generator/GeneratorLimits.h>
#include <nowave/material/MaterialJson.h>
#include <nowave/material/MaterialLibrary.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <set>
#include <string>
#include <utility>
#include <vector>

namespace nowave
{
namespace
{
namespace tk = token;
using typography::Weight;

constexpr int kPad = tk::space3;                  // 12 px at the panel edge
constexpr int kGap = tk::space2;                  // 8 px between rows
constexpr int kControl = tk::controlHeightM;      // buttons, fields, rows: 32 px
constexpr int kLabelWidth = 72;
constexpr int kSectionGap = tk::space4;
constexpr int kTitleHeight = 20;
constexpr int kListRowHeight = 32;
constexpr int kStatusHeight = 20;
constexpr int kBandLabelHeight = 16;
constexpr int kBandSliderHeight = 96;             // track plus the value box below it
constexpr int kBandBoxHeight = 24;
constexpr int kBandBoxWidth = 46;
constexpr int kSmallPanelHeight = 420;            // below it the list shows 3 rows, else up to 6

juce::Colour colour(uint32_t argb)
{
    return juce::Colour(argb);
}

juce::String text(const std::string& utf8)
{
    return juce::String::fromUTF8(utf8.c_str(), static_cast<int>(utf8.size()));
}

/** "wood_solid" -> "Wood solid". */
juce::String humanize(std::string_view key)
{
    const auto words = text(std::string(key)).replaceCharacter('_', ' ');
    return words.substring(0, 1).toUpperCase() + words.substring(1);
}

/** A diagnostic message as a sentence ("the name is empty" -> "The name is empty."). */
juce::String sentence(const std::string& message)
{
    auto result = text(message).trim();
    if (result.isEmpty())
        return {};
    result = result.substring(0, 1).toUpperCase() + result.substring(1);
    return result.endsWithChar('.') ? result : result + ".";
}

juce::String firstError(const std::vector<Diagnostic>& diagnostics)
{
    for (const auto& diagnostic : diagnostics)
    {
        if (diagnostic.severity != Diagnostic::Severity::Error)
            continue;
        // The JSON library's own text names a line and a column of its parser; show a fixed one.
        if (diagnostic.code == "parse_error")
            return "The file is not valid JSON.";
        auto message = sentence(diagnostic.message);
        constexpr int kMaxLength = 90; // keeps the status line to one short sentence
        return message.length() > kMaxLength ? message.substring(0, kMaxLength - 3).trimEnd() + "..." : message;
    }
    return "Something went wrong.";
}

/** Text of a name cut to at most `maxBytes` UTF-8 bytes (whole characters). */
std::string cutToBytes(const juce::String& name, std::size_t maxBytes)
{
    auto cut = name;
    while (cut.isNotEmpty() && cut.getNumBytesAsUTF8() > maxBytes)
        cut = cut.dropLastCharacters(1);
    return std::string(cut.toRawUTF8());
}

/** Slider whose arrow keys move by a coarse step (Shift: the fine interval) and that ignores the wheel. */
class StepSlider final : public juce::Slider
{
public:
    explicit StepSlider(double coarseStep) : coarse(coarseStep)
    {
        setScrollWheelEnabled(false); // the wheel scrolls the panel, it must not change a value
        setWantsKeyboardFocus(true);  // JUCE's slider is mouse-only by default; the arrow keys are ours
    }

    bool keyPressed(const juce::KeyPress& key) override
    {
        const auto modifiers = key.getModifiers();
        const int code = key.getKeyCode();
        const bool up = code == juce::KeyPress::rightKey || code == juce::KeyPress::upKey;
        const bool down = code == juce::KeyPress::leftKey || code == juce::KeyPress::downKey;
        if ((up || down) && !modifiers.isCtrlDown() && !modifiers.isAltDown() && !modifiers.isCommandDown())
        {
            const double step = modifiers.isShiftDown() ? getInterval() : coarse;
            setValue(getValue() + (up ? step : -step), juce::sendNotificationSync);
            return true;
        }
        if (!modifiers.isAnyModifierKeyDown() && (code == juce::KeyPress::homeKey || code == juce::KeyPress::endKey))
        {
            setValue(code == juce::KeyPress::homeKey ? getMinimum() : getMaximum(), juce::sendNotificationSync);
            return true;
        }
        return juce::Slider::keyPressed(key);
    }

private:
    double coarse;
};

/** The scrolling content: draws the hairlines between the sections. */
class Body final : public juce::Component
{
public:
    std::vector<int> separators;

    void paint(juce::Graphics& g) override
    {
        g.setColour(colour(tk::separator));
        for (const int y : separators)
            g.fillRect(kPad, y, std::max(0, getWidth() - 2 * kPad), 1);
    }
};

/** A placement parameter: label, slider and the rules that use it. */
struct ParamRow
{
    const char* key;
    const char* title;
    std::function<double(const PlacementSpec&)> get;
    std::function<void(PlacementSpec&, double)> set;
    std::function<bool(const PlacementSpec&)> shown;
    TextLine label;
    StepSlider slider;

    ParamRow(const char* keyName, const char* titleText, double min, double max, double interval, double coarse,
             double mid, int decimals, const char* suffix, std::function<double(const PlacementSpec&)> getter,
             std::function<void(PlacementSpec&, double)> setter, std::function<bool(const PlacementSpec&)> visibleFor)
        : key(keyName), title(titleText), get(std::move(getter)), set(std::move(setter)), shown(std::move(visibleFor)),
          slider(coarse)
    {
        slider.setComponentID(juce::String("placement-") + keyName);
        slider.setTitle(titleText);
        slider.setSliderStyle(juce::Slider::LinearHorizontal);
        slider.setTextBoxStyle(juce::Slider::TextBoxRight, false, 64, kControl);
        slider.setRange(min, max, interval);
        if (mid > min && mid < max)
            slider.setSkewFactorFromMidPoint(mid);
        slider.setNumDecimalPlacesToDisplay(decimals);
        slider.setTextValueSuffix(suffix);
        label.setText(titleText, juce::dontSendNotification);
    }
};

enum class StatusKind
{
    info,
    success,
    error
};
} // namespace

struct MaterialEditorPanel::Ui final : juce::ListBoxModel, juce::FocusChangeListener, private juce::Timer
{
    // The material being edited and where it came from.
    struct Working
    {
        MaterialDefinition material;
        CatalogEntry::Origin origin = CatalogEntry::Origin::builtIn;
        bool draft = false;     // not in the catalogue yet (New, Duplicate, Import)
        std::string loadedId;   // id of the catalogue entry shown; empty for a draft
        bool dirty = false;     // edited since it was loaded, saved or applied
    };

    MaterialEditorPanel& owner;
    NoWaveAudioProcessor& processor;
    MaterialCatalog& catalog;

    Working working;
    std::vector<CatalogEntry> rows; // list order: scene, user, built-in
    std::shared_ptr<const SceneDocument> lastScene;
    RoomEditBlock sceneBlock = RoomEditBlock::noRoom;
    bool sceneAvailable = false;
    bool loading = false;           // controls are being filled: their callbacks do nothing
    bool suppressSelection = false; // the list selection is being set by the panel
    bool statusIsProblem = false;   // the status line shows the problem of the material
    juce::String problem;           // first problem of the material, empty if none
    juce::Component* problemField = nullptr; // the control that holds the problem (nullptr: none or several)
    juce::Component::SafePointer<juce::Component> markedField; // the control with the --danger edge now
    juce::String statusText;
    StatusKind statusKind = StatusKind::info;
    juce::String folderWarning;     // files of the user folder that were skipped, shown after a reload

    juce::Viewport viewport;
    Body body;
    juce::ListBox list { "catalogue", nullptr };
    juce::TextButton newButton { "New" }, duplicateButton { "Duplicate" }, importButton { "Import..." },
        exportButton { "Export..." };
    TextLine readOnlyHint;
    TextLine nameLabel, idLabel, classLabel, surfacesLabel;
    juce::TextEditor nameEditor, idEditor;
    juce::ComboBox classBox;
    std::array<juce::TextButton, 4> surfaceChips;
    TextLine absorptionTitle, scatteringTitle;
    std::array<TextLine, 6> absorptionBands, scatteringBands;
    std::array<std::unique_ptr<StepSlider>, 6> absorption, scattering;
    TextLine lookTitle, styleLabel, textureLabel, tileLabel;
    juce::ComboBox styleBox, textureBox;
    StepSlider tileSlider { 0.05 };
    TextLine placementTitle, ruleLabel, openingLabel;
    juce::ComboBox ruleBox, openingBox;
    std::vector<std::unique_ptr<ParamRow>> params;
    std::vector<TextureReference> textureChoices; // textureBox item id = index + 2 (1 = none)
    TextLine statusLine;
    juce::TextButton saveButton { "Save" }, applyButton { "Apply to scene" };
    std::unique_ptr<juce::FileChooser> chooser;
    int listHeight = 0;

    static constexpr std::array<const char*, 6> kBandNames { "125", "250", "500", "1k", "2k", "4k" };
    static constexpr std::array<const char*, 6> kBandHz { "125 Hz", "250 Hz", "500 Hz", "1 kHz", "2 kHz", "4 kHz" };

    // ------------------------------------------------------------------------------------ setup
    Ui(MaterialEditorPanel& panel, NoWaveAudioProcessor& audioProcessor, MaterialCatalog& materialCatalog)
        : owner(panel), processor(audioProcessor), catalog(materialCatalog)
    {
        buildControls();
        owner.addAndMakeVisible(viewport);
        owner.addAndMakeVisible(statusLine);
        owner.addAndMakeVisible(saveButton);
        owner.addAndMakeVisible(applyButton);
        viewport.setViewedComponent(&body, false);
        viewport.setScrollBarsShown(true, false);
        viewport.setScrollOnDragMode(juce::Viewport::ScrollOnDragMode::never);
        viewport.setComponentID("scroll");
        viewport.setTitle("Material editor");
        statusLine.setComponentID("status");
        juce::Desktop::getInstance().addFocusChangeListener(this);

        refresh();
        if (!rows.empty())
            loadEntry(rows.front());
        showFolderWarning();
    }

    ~Ui() override
    {
        stopTimer();
        juce::Desktop::getInstance().removeFocusChangeListener(this);
        list.setModel(nullptr);
    }

    void styleLabelText(TextLine& line, float size, uint32_t argb, Weight weight = Weight::regular)
    {
        line.setTextFont(typography::text(size, weight));
        line.setColour(juce::Label::textColourId, colour(argb));
        line.setInterceptsMouseClicks(false, false);
    }

    void addToBody(juce::Component& component)
    {
        body.addAndMakeVisible(component);
    }

    void styleButton(juce::TextButton& button, const char* id, const char* tooltip, bool primary)
    {
        button.setComponentID(id);
        button.setTooltip(tooltip);
        if (!primary)
            button.setColour(juce::TextButton::buttonColourId, colour(tk::fill2));
    }

    void styleEditor(juce::TextEditor& editor, const char* id, const char* title, bool mono, int maxLength,
                     const juce::String& allowed)
    {
        editor.setComponentID(id);
        editor.setTitle(title);
        editor.setMultiLine(false);
        editor.setReturnKeyStartsNewLine(false);
        editor.setFont(mono ? typography::mono(tk::sizeCallout) : typography::text(tk::sizeCallout));
        editor.setIndents(tk::space2, (kControl - static_cast<int>(tk::sizeCallout) - 4) / 2);
        editor.setInputRestrictions(maxLength, allowed);
        editor.setSelectAllWhenFocused(true);
    }

    void styleCombo(juce::ComboBox& box, const char* id, const char* title)
    {
        box.setComponentID(id);
        box.setTitle(title);
        box.setJustificationType(juce::Justification::centredLeft);
    }

    void buildControls()
    {
        list.setModel(this);
        list.setComponentID("catalogue");
        list.setTitle("Materials");
        list.setRowHeight(kListRowHeight);
        list.setOutlineThickness(1);
        addToBody(list);

        styleButton(newButton, "new", "Start a new material from generic defaults.", false);
        styleButton(duplicateButton, "duplicate", "Copy the material shown so you can edit it.", false);
        styleButton(importButton, "import", "Load a material from a .json file.", false);
        styleButton(exportButton, "export", "Write the material shown to a .json file.", false);
        newButton.onClick = [this] { askDiscard([this] { newMaterial(); }, [] {}); };
        duplicateButton.onClick = [this] { duplicateMaterial(); };
        importButton.onClick = [this] { askDiscard([this] { launchImport(); }, [] {}); };
        exportButton.onClick = [this] { launchExport(); };
        for (auto* button : { &newButton, &duplicateButton, &importButton, &exportButton })
            addToBody(*button);

        readOnlyHint.setText("Built-in material: read-only. Duplicate it to edit.", juce::dontSendNotification);
        styleLabelText(readOnlyHint, tk::sizeFootnote, tk::textSecondary);
        addToBody(readOnlyHint);

        for (auto* line : { &nameLabel, &idLabel, &classLabel, &surfacesLabel, &styleLabel, &textureLabel, &tileLabel,
                            &ruleLabel, &openingLabel })
        {
            styleLabelText(*line, tk::sizeCallout, tk::textSecondary);
            addToBody(*line);
        }
        nameLabel.setText("Name", juce::dontSendNotification);
        idLabel.setText("ID", juce::dontSendNotification);
        classLabel.setText("Class", juce::dontSendNotification);
        surfacesLabel.setText("Used on", juce::dontSendNotification);
        styleLabel.setText("Style", juce::dontSendNotification);
        textureLabel.setText("Texture", juce::dontSendNotification);
        tileLabel.setText("Tile", juce::dontSendNotification);
        ruleLabel.setText("Rule", juce::dontSendNotification);
        openingLabel.setText("Kind", juce::dontSendNotification);

        for (auto* line : { &absorptionTitle, &scatteringTitle, &lookTitle, &placementTitle })
        {
            styleLabelText(*line, tk::sizeFootnote, tk::textPrimary, Weight::medium);
            addToBody(*line);
        }
        absorptionTitle.setText("Absorption", juce::dontSendNotification);
        scatteringTitle.setText("Scattering", juce::dontSendNotification);
        lookTitle.setText("Look", juce::dontSendNotification);
        placementTitle.setText("Placement", juce::dontSendNotification);

        styleEditor(nameEditor, "name", "Name", false, static_cast<int>(kMaterialNameMaxBytes), {});
        styleEditor(idEditor, "id", "ID", true, static_cast<int>(kMaterialIdMaxBytes),
                    "abcdefghijklmnopqrstuvwxyz0123456789_-");
        nameEditor.setTooltip("The name shown in lists.");
        idEditor.setTooltip("Unique key and file name: a-z, 0-9, _ and -.");
        nameEditor.onTextChange = [this]
        {
            if (loading)
                return;
            working.material.name = std::string(nameEditor.getText().toRawUTF8());
            edited();
        };
        idEditor.onTextChange = [this]
        {
            if (loading)
                return;
            working.material.id = std::string(idEditor.getText().toRawUTF8());
            edited();
        };
        addToBody(nameEditor);
        addToBody(idEditor);

        styleCombo(classBox, "class", "Class");
        for (int i = 0; i < kMaterialClassCount; ++i)
            classBox.addItem(humanize(toKey(static_cast<MaterialClass>(i))), i + 1);
        classBox.onChange = [this]
        {
            if (loading)
                return;
            working.material.materialClass = static_cast<MaterialClass>(classBox.getSelectedId() - 1);
            edited();
        };
        addToBody(classBox);

        constexpr std::array<std::pair<const char*, uint8_t>, 4> surfaces { { { "Wall", Wall },
                                                                            { "Floor", Floor },
                                                                            { "Ceiling", Ceiling },
                                                                            { "Furniture", Furniture } } };
        for (std::size_t i = 0; i < surfaces.size(); ++i)
        {
            auto& chip = surfaceChips[i];
            chip.setButtonText(surfaces[i].first);
            chip.setComponentID(juce::String("surface-") + juce::String(surfaces[i].first).toLowerCase());
            chip.setClickingTogglesState(true);
            chip.setTooltip(juce::String("The material may be used on ") + juce::String(surfaces[i].first).toLowerCase() + " surfaces.");
            const uint8_t bit = surfaces[i].second;
            chip.onClick = [this, i, bit]
            {
                if (loading)
                    return;
                auto& mask = working.material.surfaces;
                mask = surfaceChips[i].getToggleState() ? static_cast<uint8_t>(mask | bit) : static_cast<uint8_t>(mask & ~bit);
                edited();
            };
            addToBody(chip);
        }

        buildBands(absorption, absorptionBands, "absorption", "Absorption", true);
        buildBands(scattering, scatteringBands, "scattering", "Scattering", false);

        styleCombo(styleBox, "style", "Style");
        styleBox.setTooltip("How the surface looks without a texture.");
        for (int i = 0; i <= static_cast<int>(SurfaceTexture::CeilingTile); ++i)
            styleBox.addItem(humanize(toKey(static_cast<SurfaceTexture>(i))), i + 1);
        styleBox.onChange = [this]
        {
            if (loading)
                return;
            working.material.viewportStyle = static_cast<SurfaceTexture>(styleBox.getSelectedId() - 1);
            edited();
        };
        addToBody(styleBox);

        styleCombo(textureBox, "texture", "Texture");
        textureBox.setTooltip("Colour map of the 3D view (the acoustics do not change).");
        textureBox.onChange = [this]
        {
            if (loading)
                return;
            const int id = textureBox.getSelectedId();
            if (id <= 1)
                working.material.texture.reset();
            else if (static_cast<std::size_t>(id - 2) < textureChoices.size())
            {
                const auto& choice = textureChoices[static_cast<std::size_t>(id - 2)];
                const bool same = working.material.texture && working.material.texture->asset == choice.asset;
                if (!same)
                    working.material.texture = choice;
            }
            tileSlider.setEnabled(working.material.texture.has_value() && !isReadOnly());
            edited();
        };
        addToBody(textureBox);

        tileSlider.setComponentID("tile");
        tileSlider.setTitle("Texture tile size");
        tileSlider.setTooltip("Edge length of one texture tile in metres.");
        tileSlider.setSliderStyle(juce::Slider::LinearHorizontal);
        tileSlider.setTextBoxStyle(juce::Slider::TextBoxRight, false, 64, kControl);
        tileSlider.setRange(kTextureTileSizeMinM, kTextureTileSizeMaxM, 0.01);
        tileSlider.setSkewFactorFromMidPoint(1.0);
        tileSlider.setNumDecimalPlacesToDisplay(2);
        tileSlider.setTextValueSuffix(" m");
        tileSlider.onValueChange = [this]
        {
            if (loading || !working.material.texture)
                return;
            working.material.texture->tileSizeM = static_cast<float>(tileSlider.getValue());
            edited();
        };
        addToBody(tileSlider);

        styleCombo(ruleBox, "rule", "Placement rule");
        ruleBox.setTooltip("How the generator spreads the material over a surface.");
        for (int i = 0; i <= static_cast<int>(PlacementRule::Perimeter); ++i)
            ruleBox.addItem(humanize(toKey(static_cast<PlacementRule>(i))), i + 1);
        ruleBox.onChange = [this]
        {
            if (loading)
                return;
            working.material.placement.rule = static_cast<PlacementRule>(ruleBox.getSelectedId() - 1);
            showPlacementParams();
            edited();
        };
        addToBody(ruleBox);

        styleCombo(openingBox, "opening", "Opening kind");
        openingBox.addItem("Window", 1);
        openingBox.addItem("Door", 2);
        openingBox.onChange = [this]
        {
            if (loading)
                return;
            working.material.placement.opening = static_cast<OpeningKind>(openingBox.getSelectedId() - 1);
            showPlacementParams();
            edited();
        };
        addToBody(openingBox);

        buildParams();

        styleLabelText(statusLine, tk::sizeFootnote, tk::textSecondary);
        statusLine.setInterceptsMouseClicks(true, false);
        statusLine.setTitle("Status");

        styleButton(saveButton, "save", "Save to your materials folder (one JSON file per material).", false);
        styleButton(applyButton, "apply", "Embed this material in the scene.", true);
        saveButton.onClick = [this] { saveMaterial(); };
        applyButton.onClick = [this] { applyToScene(); };
    }

    void buildBands(std::array<std::unique_ptr<StepSlider>, 6>& sliders, std::array<TextLine, 6>& labels,
                    const char* key, const char* title, bool isAbsorption)
    {
        for (std::size_t band = 0; band < sliders.size(); ++band)
        {
            auto slider = std::make_unique<StepSlider>(0.01);
            slider->setComponentID(juce::String(key) + "-" + juce::String(static_cast<int>(band)));
            slider->setTitle(juce::String(title) + " " + kBandHz[band]);
            slider->setTooltip(juce::String(title) + " at " + kBandHz[band] + ", 0 to 1. Arrow keys: 0.01, with Shift 0.001.");
            slider->setSliderStyle(juce::Slider::LinearVertical);
            slider->setTextBoxStyle(juce::Slider::TextBoxBelow, false, kBandBoxWidth, kBandBoxHeight);
            slider->setRange(0.0, 1.0, 0.001);
            slider->setNumDecimalPlacesToDisplay(3);
            slider->onValueChange = [this, band, isAbsorption, s = slider.get()]
            {
                if (loading)
                    return;
                (isAbsorption ? working.material.absorption : working.material.scattering)[band] =
                    static_cast<float>(s->getValue());
                // The numbers are the user's now, not literature or an estimate.
                working.material.provenance = Provenance::User;
                working.material.estimatedFields &= ~(isAbsorption ? kEstimatedAbsorption : kEstimatedScattering);
                edited();
            };
            addToBody(*slider);
            sliders[band] = std::move(slider);

            labels[band].setText(kBandNames[band], juce::dontSendNotification);
            labels[band].setTextFont(typography::mono(tk::sizeCaption));
            labels[band].setColour(juce::Label::textColourId, colour(tk::textDim));
            labels[band].setJustificationType(juce::Justification::centred);
            labels[band].setInterceptsMouseClicks(false, false);
            addToBody(labels[band]);
        }
    }

    void buildParams()
    {
        const auto in = [](std::initializer_list<PlacementRule> rules)
        {
            const std::vector<PlacementRule> allowed(rules);
            return [allowed](const PlacementSpec& placement)
            { return std::find(allowed.begin(), allowed.end(), placement.rule) != allowed.end(); };
        };
        const auto lengthRow = [&](const char* key, const char* title, double min, float PlacementSpec::*member,
                                   std::function<bool(const PlacementSpec&)> visible)
        {
            params.push_back(std::make_unique<ParamRow>(
                key, title, min, 100.0, 0.01, 0.1, 3.0, 2, " m",
                [member](const PlacementSpec& placement) { return static_cast<double>(placement.*member); },
                [member](PlacementSpec& placement, double value) { placement.*member = static_cast<float>(value); },
                std::move(visible)));
        };
        lengthRow("heightFrom", "Bottom", 0.0, &PlacementSpec::heightFromM,
                  in({ PlacementRule::Band, PlacementRule::Panels }));
        lengthRow("heightTo", "Top", 0.0, &PlacementSpec::heightToM, in({ PlacementRule::Band }));
        lengthRow("panelWidth", "Width", 0.05, &PlacementSpec::panelWidthM,
                  in({ PlacementRule::Panels, PlacementRule::Openings }));
        lengthRow("panelHeight", "Height", 0.05, &PlacementSpec::panelHeightM,
                  in({ PlacementRule::Panels, PlacementRule::Openings }));
        lengthRow("spacing", "Gap", 0.0, &PlacementSpec::spacingM, in({ PlacementRule::Panels }));
        lengthRow("sill", "Sill", 0.0, &PlacementSpec::sillM, [](const PlacementSpec& placement)
                  { return placement.rule == PlacementRule::Openings && placement.opening == OpeningKind::Window; });
        lengthRow("cornerMargin", "Margin", 0.0, &PlacementSpec::cornerMarginM, in({ PlacementRule::Openings }));
        params.push_back(std::make_unique<ParamRow>(
            "cluster", "Cells", 1.0, 4096.0, 1.0, 1.0, 64.0, 0, "",
            [](const PlacementSpec& placement) { return static_cast<double>(placement.clusterCells); },
            [](PlacementSpec& placement, double value) { placement.clusterCells = static_cast<int32_t>(std::lround(value)); },
            in({ PlacementRule::Scatter })));
        params.push_back(std::make_unique<ParamRow>(
            "gridPeriod", "Period", 1.0, 64.0, 1.0, 1.0, 8.0, 0, "",
            [](const PlacementSpec& placement) { return static_cast<double>(placement.gridPeriod); },
            [](PlacementSpec& placement, double value) { placement.gridPeriod = static_cast<int32_t>(std::lround(value)); },
            in({ PlacementRule::Grid })));

        for (auto& row : params)
        {
            ParamRow* raw = row.get();
            styleLabelText(raw->label, tk::sizeCallout, tk::textSecondary);
            raw->slider.onValueChange = [this, raw]
            {
                if (loading)
                    return;
                raw->set(working.material.placement, raw->slider.getValue());
                edited();
            };
            addToBody(raw->label);
            addToBody(raw->slider);
        }
    }

    // ----------------------------------------------------------------------------- state helpers
    bool isReadOnly() const
    {
        return !working.draft && working.origin == CatalogEntry::Origin::builtIn;
    }

    std::string uniqueId(const std::string& wanted) const
    {
        std::string clean;
        for (const char c : wanted)
        {
            const char lower = (c >= 'A' && c <= 'Z') ? static_cast<char>(c - 'A' + 'a') : c;
            if ((lower >= 'a' && lower <= 'z') || (lower >= '0' && lower <= '9') || lower == '_' || lower == '-')
                clean.push_back(lower);
        }
        while (!clean.empty() && (clean.front() == '_' || clean.front() == '-'))
            clean.erase(clean.begin());
        if (clean.empty())
            clean = "material";
        clean = clean.substr(0, 52);
        for (int n = 1; n < 100000; ++n)
        {
            const std::string candidate = n == 1 ? clean : clean + "_" + std::to_string(n);
            if (isValidMaterialId(candidate) && !catalog.find(candidate).has_value())
                return candidate;
        }
        return clean;
    }

    /** The material as it is saved, applied and exported: the name trimmed. */
    MaterialDefinition finalMaterial() const
    {
        auto material = working.material;
        material.name = std::string(text(material.name).trim().toRawUTF8());
        return material;
    }

    /** The first problem of the material; `field` (if given) gets the control that holds it, or nullptr. */
    juce::String findProblem(juce::Component** field = nullptr) const
    {
        const auto found = [field](juce::Component* control, const char* message) -> juce::String
        {
            if (field != nullptr)
                *field = control;
            return message;
        };
        if (field != nullptr)
            *field = nullptr;
        if (isReadOnly())
            return {};
        const auto& m = working.material;
        if (!isValidMaterialId(m.id))
            return found(const_cast<juce::TextEditor*>(&idEditor), "The ID may use a-z, 0-9, _ and - (up to 63).");
        if ((working.draft || m.id != working.loadedId) && catalog.find(m.id).has_value())
            return found(const_cast<juce::TextEditor*>(&idEditor), "This ID is already in use.");
        const auto name = text(m.name).trim();
        if (name.isEmpty())
            return found(const_cast<juce::TextEditor*>(&nameEditor), "Enter a name.");
        if (name.getNumBytesAsUTF8() > kMaterialNameMaxBytes)
            return found(const_cast<juce::TextEditor*>(&nameEditor), "The name is too long.");
        if (m.surfaces == 0)
            return found(const_cast<juce::TextButton*>(&surfaceChips[0]), "Pick at least one surface.");
        if (m.placement.rule == PlacementRule::Band && !(m.placement.heightToM > m.placement.heightFromM))
        {
            juce::Component* top = nullptr;
            for (const auto& row : params)
                if (juce::String(row->key) == "heightTo")
                    top = const_cast<StepSlider*>(&row->slider);
            return found(top, "Band: the top must be above the bottom.");
        }
        // The format's own checks as a backstop for everything the controls cannot rule out.
        MaterialLibrary library;
        const auto added = library.add(finalMaterial());
        if (!added.ok())
            return firstError(added.diagnostics);
        return {};
    }

    /** Gives the --danger edge to the control of the current problem and takes it from the last one. */
    void markProblemField()
    {
        juce::Component* now = problem.isNotEmpty() ? problemField : nullptr;
        if (markedField != nullptr && markedField != now)
            NoCheatsLookAndFeel::setInvalid(*markedField, false);
        markedField = now;
        if (now != nullptr)
            NoCheatsLookAndFeel::setInvalid(*now, true);
    }

    void setStatus(const juce::String& message, StatusKind kind, bool announce = false)
    {
        statusText = message;
        statusKind = kind;
        statusLine.setText(message, juce::dontSendNotification);
        statusLine.setTooltip(message);
        statusLine.setColour(juce::Label::textColourId,
                             colour(kind == StatusKind::error ? tk::danger : kind == StatusKind::success ? tk::success : tk::textSecondary));
        statusLine.repaint();
        if (announce && message.isNotEmpty())
            juce::AccessibilityHandler::postAnnouncement(message, juce::AccessibilityHandler::AnnouncementPriority::medium);
    }

    juce::Result succeed(const juce::String& message)
    {
        statusIsProblem = false;
        setStatus(message, StatusKind::success, true);
        return juce::Result::ok();
    }

    juce::Result fail(const juce::String& message)
    {
        // The problem of the material stays the status until it is solved (revalidate() clears it).
        statusIsProblem = problem.isNotEmpty() && message == problem;
        markProblemField();
        setStatus(message, StatusKind::error, true);
        if (statusIsProblem && problemField != nullptr)
            ensureVisible(*problemField);
        return juce::Result::fail(message);
    }

    /**
     * Scrolls the body so that `control` lies in the visible part (a small dock shows only a few
     * rows); nothing happens if it is visible already or not part of the body.
     */
    void ensureVisible(juce::Component& control)
    {
        if (!body.isParentOf(&control))
            return;
        const auto area = body.getLocalArea(&control, control.getLocalBounds());
        const auto view = viewport.getViewArea();
        if (area.getY() < view.getY())
            viewport.setViewPosition(view.getX(), std::max(0, area.getY() - kGap));
        else if (area.getBottom() > view.getBottom())
            viewport.setViewPosition(view.getX(), area.getBottom() + kGap - view.getHeight());
    }

    /** Recomputes the problem, the status line (if it shows a problem) and the buttons. */
    void revalidate()
    {
        const auto before = problem;
        problem = findProblem(&problemField);
        markProblemField();
        if (problem.isNotEmpty())
        {
            statusIsProblem = true;
            setStatus(problem, StatusKind::error);
            // A new problem brings its control into view (the user may have scrolled away from it); an
            // unchanged one does not, so that scrolling by hand is not fought.
            if (problem != before && problemField != nullptr)
                ensureVisible(*problemField);
        }
        else if (statusIsProblem)
        {
            statusIsProblem = false;
            setStatus({}, StatusKind::info);
        }
        updateButtons();
    }

    void edited()
    {
        if (loading)
            return;
        working.dirty = true;
        if (!statusIsProblem && statusText.isNotEmpty())
            setStatus({}, StatusKind::info); // the message of the last action is history after an edit
        revalidate();
    }

    juce::String applyTooltip() const
    {
        if (isReadOnly())
            return "Built-in materials are always available in every scene.";
        if (problem.isNotEmpty())
            return "Fix the problem shown below first.";
        if (!sceneAvailable)
        {
            switch (sceneBlock)
            {
                case RoomEditBlock::roomFile:
                    return "A room file has no scene to change.";
                case RoomEditBlock::notEditableSource:
                    return "This room cannot be changed.";
                default:
                    return "Load a preset or a scene first.";
            }
        }
        return "Embed this material in the scene (the room is built again).";
    }

    void updateButtons()
    {
        const bool readOnly = isReadOnly();
        const bool valid = problem.isEmpty();
        saveButton.setEnabled(!readOnly && valid);
        applyButton.setEnabled(!readOnly && valid && sceneAvailable);
        exportButton.setEnabled(valid);
        duplicateButton.setEnabled(true);
        applyButton.setTooltip(applyTooltip());
        saveButton.setTooltip(readOnly ? "Built-in materials are part of NoWave and are not saved. Duplicate it first."
                                       : "Save to your materials folder (one JSON file per material).");
    }

    // ------------------------------------------------------------------------------- the list
    int rowOf(const std::string& id) const
    {
        for (std::size_t i = 0; i < rows.size(); ++i)
            if (rows[i].material.id == id)
                return static_cast<int>(i);
        return -1;
    }

    void rebuildRows()
    {
        const auto all = catalog.entries();
        rows.clear();
        for (const auto origin : { CatalogEntry::Origin::scene, CatalogEntry::Origin::user, CatalogEntry::Origin::builtIn })
            for (const auto& entry : all)
                if (entry.origin == origin)
                    rows.push_back(entry);
        syncSelection(true);
    }

    /** Shows the row of the material being edited as selected; `contentChanged` refreshes the rows. */
    void syncSelection(bool contentChanged)
    {
        const juce::ScopedValueSetter<bool> guard(suppressSelection, true);
        if (contentChanged)
            list.updateContent();
        const int row = working.draft ? -1 : rowOf(working.loadedId);
        if (row >= 0)
        {
            list.selectRow(row, false, true);
            list.scrollToEnsureRowIsOnscreen(row);
        }
        else
            list.deselectAllRows();
        list.repaint();
    }

    int getNumRows() override
    {
        return static_cast<int>(rows.size());
    }

    void paintListBoxItem(int row, juce::Graphics& g, int width, int height, bool selected) override
    {
        if (row < 0 || row >= static_cast<int>(rows.size()))
            return;
        const auto& entry = rows[static_cast<std::size_t>(row)];
        if (selected)
        {
            g.setColour(colour(tk::fill2));
            g.fillRect(0, 0, width, height);
            g.setColour(colour(tk::accent));
            g.fillRect(0, 0, 2, height);
        }

        // Absorption as six small bars: a glance at the material's character.
        constexpr int bars = 6, barWidth = 3, barGap = 2, sparkWidth = bars * barWidth + (bars - 1) * barGap, sparkHeight = 16;
        const int sparkX = width - kPad - sparkWidth;
        const int sparkTop = (height - sparkHeight) / 2;
        for (int i = 0; i < bars; ++i)
        {
            const int x = sparkX + i * (barWidth + barGap);
            g.setColour(colour(tk::surface3));
            g.fillRect(x, sparkTop, barWidth, sparkHeight);
            const int h = std::max(1, static_cast<int>(std::lround(juce::jlimit(0.0f, 1.0f, entry.material.absorption[static_cast<std::size_t>(i)]) * sparkHeight)));
            g.setColour(colour(tk::accent));
            g.fillRect(x, sparkTop + sparkHeight - h, barWidth, h);
        }

        constexpr int tagWidth = 52;
        const int tagX = sparkX - kGap - tagWidth;
        g.setColour(colour(selected ? tk::textSecondary : tk::textDim));
        g.setFont(typography::text(tk::sizeCaption));
        g.drawText(originName(entry.origin), tagX, 0, tagWidth, height, juce::Justification::centredRight, false);

        g.setColour(colour(tk::textPrimary));
        g.setFont(typography::text(tk::sizeCallout));
        g.drawText(text(entry.material.name), kPad, 0, std::max(0, tagX - kPad - kGap), height, juce::Justification::centredLeft, true);
    }

    static juce::String originName(CatalogEntry::Origin origin)
    {
        switch (origin)
        {
            case CatalogEntry::Origin::scene:
                return "Scene";
            case CatalogEntry::Origin::user:
                return "User";
            default:
                return "Built-in";
        }
    }

    juce::String getNameForRow(int row) override
    {
        if (row < 0 || row >= static_cast<int>(rows.size()))
            return {};
        const auto& entry = rows[static_cast<std::size_t>(row)];
        return text(entry.material.name) + ", " + originName(entry.origin);
    }

    juce::String getTooltipForRow(int row) override
    {
        if (row < 0 || row >= static_cast<int>(rows.size()))
            return {};
        const auto& entry = rows[static_cast<std::size_t>(row)];
        return text(entry.material.id) + " (" + originName(entry.origin) + ")";
    }

    void selectedRowsChanged(int lastRowSelected) override
    {
        if (suppressSelection || lastRowSelected < 0 || lastRowSelected >= static_cast<int>(rows.size()))
            return;
        const CatalogEntry entry = rows[static_cast<std::size_t>(lastRowSelected)];
        if (!working.draft && working.loadedId == entry.material.id)
            return;
        askDiscard([this, entry] { loadEntry(entry); }, [this] { syncSelection(false); });
    }

    // -------------------------------------------------------------------------- loading controls
    void loadEntry(const CatalogEntry& entry)
    {
        working = { entry.material, entry.origin, false, entry.material.id, false };
        statusIsProblem = false;
        setStatus({}, StatusKind::info);
        loadControls();
        syncSelection(false);
    }

    void startDraft(MaterialDefinition material)
    {
        working = { std::move(material), CatalogEntry::Origin::user, true, std::string(), false };
        loadControls();
        syncSelection(false);
    }

    void rebuildTextureChoices()
    {
        textureChoices.clear();
        std::set<std::string> seen;
        const auto& library = MaterialLibrary::builtIn();
        for (std::size_t i = 0; i < library.size(); ++i)
        {
            const auto& texture = library.at(i).texture;
            if (texture && seen.insert(texture->asset).second && TextureLibrary::isEmbedded(texture->asset + "_color.jpg"))
                textureChoices.push_back(*texture);
        }
        std::sort(textureChoices.begin(), textureChoices.end(),
                  [](const TextureReference& a, const TextureReference& b) { return a.asset < b.asset; });
        // A texture of the material that this program does not ship stays selectable.
        if (const auto& own = working.material.texture)
            if (std::none_of(textureChoices.begin(), textureChoices.end(),
                             [&own](const TextureReference& t) { return t.asset == own->asset; }))
                textureChoices.push_back(*own);

        textureBox.clear(juce::dontSendNotification);
        textureBox.addItem("None", 1);
        for (std::size_t i = 0; i < textureChoices.size(); ++i)
            textureBox.addItem(text(textureChoices[i].asset), static_cast<int>(i) + 2);
    }

    void loadControls()
    {
        const juce::ScopedValueSetter<bool> guard(loading, true);
        const auto& m = working.material;
        const bool editable = !isReadOnly();

        nameEditor.setText(text(m.name), false);
        idEditor.setText(text(m.id), false);
        classBox.setSelectedId(static_cast<int>(m.materialClass) + 1, juce::dontSendNotification);
        constexpr std::array<uint8_t, 4> bits { Wall, Floor, Ceiling, Furniture };
        for (std::size_t i = 0; i < bits.size(); ++i)
            surfaceChips[i].setToggleState((m.surfaces & bits[i]) != 0, juce::dontSendNotification);
        for (std::size_t band = 0; band < 6; ++band)
        {
            absorption[band]->setValue(m.absorption[band], juce::dontSendNotification);
            scattering[band]->setValue(m.scattering[band], juce::dontSendNotification);
        }
        styleBox.setSelectedId(static_cast<int>(m.viewportStyle) + 1, juce::dontSendNotification);

        rebuildTextureChoices();
        int textureId = 1;
        if (m.texture)
            for (std::size_t i = 0; i < textureChoices.size(); ++i)
                if (textureChoices[i].asset == m.texture->asset)
                    textureId = static_cast<int>(i) + 2;
        textureBox.setSelectedId(textureId, juce::dontSendNotification);
        tileSlider.setValue(m.texture ? m.texture->tileSizeM : 1.0, juce::dontSendNotification);

        ruleBox.setSelectedId(static_cast<int>(m.placement.rule) + 1, juce::dontSendNotification);
        openingBox.setSelectedId(static_cast<int>(m.placement.opening) + 1, juce::dontSendNotification);
        for (auto& row : params)
            row->slider.setValue(row->get(m.placement), juce::dontSendNotification);

        // Read-only: every control is shown but dimmed and inert.
        for (auto* component : std::initializer_list<juce::Component*> { &nameEditor, &idEditor, &classBox, &styleBox,
                                                                         &textureBox, &ruleBox, &openingBox })
            component->setEnabled(editable);
        for (auto& chip : surfaceChips)
            chip.setEnabled(editable);
        for (std::size_t band = 0; band < 6; ++band)
        {
            absorption[band]->setEnabled(editable);
            scattering[band]->setEnabled(editable);
        }
        tileSlider.setEnabled(editable && m.texture.has_value());
        for (auto& row : params)
            row->slider.setEnabled(editable);
        readOnlyHint.setVisible(!editable);

        showPlacementParams();
        revalidate();
    }

    void showPlacementParams()
    {
        const auto& placement = working.material.placement;
        for (auto& row : params)
        {
            const bool visible = row->shown(placement);
            row->label.setVisible(visible);
            row->slider.setVisible(visible);
        }
        const bool openings = placement.rule == PlacementRule::Openings;
        openingLabel.setVisible(openings);
        openingBox.setVisible(openings);
        relayout();
    }

    // --------------------------------------------------------------------------------- layout
    int layoutBody(int width)
    {
        body.separators.clear();
        const int contentWidth = std::max(0, width - 2 * kPad);
        int y = kPad;

        list.setBounds(kPad, y, contentWidth, listHeight);
        y += listHeight + kGap;
        {
            const int buttonWidth = (contentWidth - 3 * kGap) / 4;
            int x = kPad;
            int index = 0;
            for (auto* button : { &newButton, &duplicateButton, &importButton, &exportButton })
            {
                const int w = ++index == 4 ? kPad + contentWidth - x : buttonWidth;
                button->setBounds(x, y, w, kControl);
                x += buttonWidth + kGap;
            }
        }
        y += kControl + kSectionGap;
        body.separators.push_back(y - kSectionGap / 2);

        const auto labelled = [&](TextLine& label, juce::Component& control)
        {
            label.setBounds(kPad, y, kLabelWidth, kControl);
            control.setBounds(kPad + kLabelWidth, y, contentWidth - kLabelWidth, kControl);
            y += kControl + kGap;
        };
        if (readOnlyHint.isVisible())
        {
            readOnlyHint.setBounds(kPad, y, contentWidth, kTitleHeight);
            y += kTitleHeight + kGap;
        }
        labelled(nameLabel, nameEditor);
        labelled(idLabel, idEditor);
        labelled(classLabel, classBox);
        surfacesLabel.setBounds(kPad, y, contentWidth, kTitleHeight);
        y += kTitleHeight;
        {
            const int chipGap = tk::space1;
            const int chipWidth = (contentWidth - 3 * chipGap) / 4;
            int x = kPad;
            for (std::size_t i = 0; i < surfaceChips.size(); ++i)
            {
                const int w = i == 3 ? kPad + contentWidth - x : chipWidth;
                surfaceChips[i].setBounds(x, y, w, kControl);
                x += chipWidth + chipGap;
            }
        }
        y += kControl + kSectionGap;
        body.separators.push_back(y - kSectionGap / 2);

        const auto bandBlock = [&](TextLine& title, std::array<TextLine, 6>& labels, std::array<std::unique_ptr<StepSlider>, 6>& sliders)
        {
            title.setBounds(kPad, y, contentWidth, kTitleHeight);
            y += kTitleHeight;
            const int cell = contentWidth / 6;
            for (int band = 0; band < 6; ++band)
            {
                const int x = kPad + band * cell;
                labels[static_cast<std::size_t>(band)].setBounds(x, y, cell, kBandLabelHeight);
                sliders[static_cast<std::size_t>(band)]->setBounds(x, y + kBandLabelHeight, cell, kBandSliderHeight);
            }
            y += kBandLabelHeight + kBandSliderHeight + kSectionGap;
        };
        bandBlock(absorptionTitle, absorptionBands, absorption);
        bandBlock(scatteringTitle, scatteringBands, scattering);
        body.separators.push_back(y - kSectionGap / 2);

        lookTitle.setBounds(kPad, y, contentWidth, kTitleHeight);
        y += kTitleHeight;
        labelled(styleLabel, styleBox);
        labelled(textureLabel, textureBox);
        labelled(tileLabel, tileSlider);
        y += kSectionGap - kGap;
        body.separators.push_back(y - kSectionGap / 2);

        placementTitle.setBounds(kPad, y, contentWidth, kTitleHeight);
        y += kTitleHeight;
        labelled(ruleLabel, ruleBox);
        if (openingBox.isVisible())
            labelled(openingLabel, openingBox);
        for (auto& row : params)
            if (row->slider.isVisible())
                labelled(row->label, row->slider);
        y += kPad - kGap;

        body.setSize(width, y);
        return y;
    }

    int footerHeight() const
    {
        return kStatusHeight + kControl + 3 * kGap;
    }

    void layoutPanel()
    {
        const auto area = owner.getLocalBounds();
        const int footer = std::min(footerHeight(), area.getHeight());
        auto top = area.withTrimmedBottom(footer);
        auto bottom = area.withTrimmedTop(top.getHeight());

        viewport.setBounds(top);
        const int rowsShown = area.getHeight() < kSmallPanelHeight ? 3 : area.getHeight() < 700 ? 5 : 6;
        listHeight = rowsShown * kListRowHeight + 2;

        const int scrollbar = viewport.getScrollBarThickness();
        int height = layoutBody(top.getWidth());
        if (height > top.getHeight())
            height = layoutBody(std::max(0, top.getWidth() - scrollbar));

        bottom.reduce(kPad, kGap);
        statusLine.setBounds(bottom.removeFromTop(kStatusHeight));
        bottom.removeFromTop(kGap);
        const int buttonWidth = (bottom.getWidth() - kGap) / 2;
        saveButton.setBounds(bottom.removeFromLeft(buttonWidth));
        bottom.removeFromLeft(kGap);
        applyButton.setBounds(bottom);
    }

    void relayout()
    {
        if (owner.getWidth() > 0 && owner.getHeight() > 0)
            layoutPanel();
    }

    void globalFocusChanged(juce::Component* focused) override
    {
        if (focused == nullptr || !body.isParentOf(focused))
            return;
        ensureVisible(*focused);
    }

    // ---------------------------------------------------------------------------------- catalogue
    void refresh()
    {
        const auto warnings = catalog.reload();
        const auto view = processor.getRoomView();
        lastScene = view.scene;
        sceneAvailable = view.scene != nullptr;
        sceneBlock = view.block;
        catalog.setScene(lastScene);
        rebuildRows();
        updateButtons();
        folderWarning = warnings.empty() ? juce::String()
                                         : juce::String(static_cast<int>(warnings.size()))
                                               + (warnings.size() == 1 ? " file" : " files")
                                               + " in your materials folder could not be used.";
        showFolderWarning();
    }

    void showFolderWarning()
    {
        if (folderWarning.isNotEmpty() && !statusIsProblem)
            setStatus(folderWarning, StatusKind::info);
    }

    /** Twice a second while the panel is shown: another room or new scene materials. */
    void timerCallback() override
    {
        const auto view = processor.getRoomView();
        const bool changed = view.scene != lastScene;
        sceneAvailable = view.scene != nullptr;
        sceneBlock = view.block;
        if (changed)
        {
            lastScene = view.scene;
            catalog.setScene(lastScene);
            rebuildRows();
        }
        updateButtons();
    }

    void visibilityChanged(bool visible)
    {
        if (visible)
        {
            refresh();
            startTimer(500);
        }
        else
            stopTimer();
    }

    // --------------------------------------------------------------------------------- actions
    void askDiscard(std::function<void()> proceed, std::function<void()> cancel)
    {
        if (!working.dirty)
        {
            proceed();
            return;
        }
        auto answer = [alive = juce::Component::SafePointer<juce::Component>(&owner), proceed = std::move(proceed),
                       cancel = std::move(cancel)](bool discard)
        {
            if (alive == nullptr)
                return;
            if (discard)
                proceed();
            else
                cancel();
        };
        if (owner.confirmDiscard)
            owner.confirmDiscard(std::move(answer));
        else
            answer(true);
    }

    juce::Result newMaterial()
    {
        const auto& defaults = MaterialLibrary::builtIn().classDefaults(MaterialClass::Generic);
        MaterialDefinition material;
        material.id = uniqueId("new_material");
        material.name = "New material";
        material.materialClass = MaterialClass::Generic;
        material.absorption = defaults.absorption;
        material.scattering = defaults.scatteringFloor;
        material.viewportStyle = defaults.viewportStyle;
        material.placement = defaults.placement;
        material.provenance = Provenance::User;
        startDraft(std::move(material));
        return succeed("New material. Save it to keep it.");
    }

    juce::Result duplicateMaterial()
    {
        auto material = working.material;
        material.id = uniqueId((material.id.empty() ? std::string("material") : material.id) + "_copy");
        material.name = cutToBytes(text(material.name).trim() + " copy", kMaterialNameMaxBytes);
        material.provenance = Provenance::User;
        material.estimatedFields = 0;
        // A copy must not take over the name matching of imported materials from the original.
        material.keywords.clear();
        material.matchPriority = 0;
        startDraft(std::move(material));
        return succeed("Copy made. Save it to keep it.");
    }

    juce::Result saveMaterial()
    {
        if (isReadOnly())
            return fail("Built-in materials cannot be saved. Duplicate it first.");
        problem = findProblem(&problemField);
        if (problem.isNotEmpty())
            return fail(problem);
        const auto material = finalMaterial();
        const auto saved = catalog.saveUser(material);
        if (!saved.ok())
            return fail(firstError(saved.diagnostics));

        working.material = material;
        working.draft = false;
        working.loadedId = material.id;
        working.dirty = false;
        const auto entry = catalog.find(material.id);
        working.origin = entry ? entry->origin : CatalogEntry::Origin::user;
        rebuildRows();
        loadControls();
        // The scene's own copy of an id wins over the user file until it is applied again.
        if (entry && entry->origin == CatalogEntry::Origin::scene
            && writeMaterialJson(entry->material) != writeMaterialJson(material))
            return succeed("Saved. The scene keeps its older copy: use Apply.");
        return succeed("Saved to your materials.");
    }

    juce::Result applyToScene()
    {
        if (isReadOnly())
            return fail("Built-in materials are always available.");
        problem = findProblem(&problemField);
        if (problem.isNotEmpty())
            return fail(problem);
        const auto view = processor.getRoomView();
        if (view.scene == nullptr)
        {
            switch (view.block)
            {
                case RoomEditBlock::roomFile:
                    return fail("A room file has no scene to change.");
                case RoomEditBlock::notEditableSource:
                    return fail("This room cannot be changed.");
                default:
                    return fail("Load a preset or a scene first.");
            }
        }

        const auto material = finalMaterial();
        SceneDocument document = *view.scene;
        bool replaced = false;
        for (auto& embedded : document.materials)
            if (embedded.id == material.id)
            {
                embedded = material;
                replaced = true;
                break;
            }
        if (!replaced)
        {
            if (document.materials.size() >= kMaxSceneMaterials)
                return fail("The scene cannot embed more materials.");
            document.materials.push_back(material);
        }
        if (const auto result = processor.setRoomScene(document); result.failed())
            return fail(sentence(std::string(result.getErrorMessage().toRawUTF8())));

        const auto after = processor.getRoomView();
        lastScene = after.scene;
        sceneAvailable = after.scene != nullptr;
        catalog.setScene(lastScene);
        working.material = material;
        working.draft = false;
        working.loadedId = material.id;
        working.origin = CatalogEntry::Origin::scene;
        working.dirty = false;
        rebuildRows();
        loadControls();
        return succeed(replaced ? "Updated in the scene." : "Added to the scene.");
    }

    juce::Result importMaterial(const juce::File& file)
    {
        constexpr auto kLimit = static_cast<juce::int64>(kMaterialJsonMaxBytes);
        if (!file.existsAsFile())
            return fail("The file cannot be read.");
        if (file.getSize() > kLimit)
            return fail("The file is larger than 256 KiB.");
        juce::FileInputStream stream(file);
        if (!stream.openedOk())
            return fail("The file cannot be read.");
        std::string content(kMaterialJsonMaxBytes + 1, '\0'); // the stream may deliver more than getSize() said
        const int count = stream.read(content.data(), static_cast<int>(content.size()));
        if (count < 0)
            return fail("The file cannot be read.");
        if (static_cast<std::size_t>(count) > kMaterialJsonMaxBytes)
            return fail("The file is larger than 256 KiB.");
        content.resize(static_cast<std::size_t>(count));

        auto parsed = parseMaterialJson(content);
        if (!parsed.ok())
            return fail("Cannot import. " + firstError(parsed.diagnostics));
        MaterialDefinition material = std::move(*parsed.value);
        const bool renamed = catalog.find(material.id).has_value();
        if (renamed)
            material.id = uniqueId(material.id);
        startDraft(std::move(material));
        return succeed(renamed ? "Imported with a new ID. Save it to keep it." : "Imported. Save it to keep it.");
    }

    juce::Result exportMaterial(const juce::File& file)
    {
        problem = findProblem(&problemField);
        if (problem.isNotEmpty())
            return fail(problem);
        const auto json = writeMaterialJson(isReadOnly() ? working.material : finalMaterial());
        juce::TemporaryFile temporary(file);
        if (!temporary.getFile().replaceWithData(json.data(), json.size()) || !temporary.overwriteTargetFileWithTemporary())
            return fail("The file cannot be written.");
        return succeed("Exported.");
    }

    void launchImport()
    {
        chooser = std::make_unique<juce::FileChooser>(
            "Import material", juce::File::getSpecialLocation(juce::File::userDocumentsDirectory), "*.json");
        chooser->launchAsync(juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles,
                             [alive = juce::Component::SafePointer<juce::Component>(&owner), this](const juce::FileChooser& result)
                             {
                                 if (alive == nullptr || result.getResults().isEmpty())
                                     return;
                                 importMaterial(result.getResult());
                             });
    }

    void launchExport()
    {
        chooser = std::make_unique<juce::FileChooser>(
            "Export material",
            juce::File::getSpecialLocation(juce::File::userDocumentsDirectory).getChildFile(text(working.material.id) + ".json"),
            "*.json");
        chooser->launchAsync(juce::FileBrowserComponent::saveMode | juce::FileBrowserComponent::canSelectFiles
                                 | juce::FileBrowserComponent::warnAboutOverwriting,
                             [alive = juce::Component::SafePointer<juce::Component>(&owner), this](const juce::FileChooser& result)
                             {
                                 if (alive == nullptr || result.getResults().isEmpty())
                                     return;
                                 exportMaterial(result.getResult());
                             });
    }

    bool selectMaterial(const juce::String& id)
    {
        const auto entry = catalog.find(std::string(id.toRawUTF8()));
        if (!entry)
            return false;
        loadEntry(*entry);
        return true;
    }
};

// ------------------------------------------------------------------------------------ the panel
MaterialEditorPanel::MaterialEditorPanel(NoWaveAudioProcessor& processor, MaterialCatalog& catalog)
    : ui(std::make_unique<Ui>(*this, processor, catalog))
{
    setTitle("Materials");
    confirmDiscard = [safe = juce::Component::SafePointer<juce::Component>(this)](std::function<void(bool)> answer)
    {
        juce::AlertWindow::showAsync(
            juce::MessageBoxOptions::makeOptionsOkCancel(juce::MessageBoxIconType::QuestionIcon, "Discard changes?",
                                                         "The changes to this material are not saved.", "Discard",
                                                         "Keep editing", safe.getComponent()),
            [answer = std::move(answer)](int result) { answer(result == 1); });
    };
}

MaterialEditorPanel::~MaterialEditorPanel() = default;

void MaterialEditorPanel::refresh()
{
    ui->refresh();
}

const MaterialDefinition& MaterialEditorPanel::getMaterial() const
{
    return ui->working.material;
}

bool MaterialEditorPanel::isReadOnly() const
{
    return ui->isReadOnly();
}

bool MaterialEditorPanel::isDraft() const
{
    return ui->working.draft;
}

bool MaterialEditorPanel::hasUnsavedChanges() const
{
    return ui->working.dirty;
}

juce::String MaterialEditorPanel::getStatus() const
{
    return ui->statusText;
}

bool MaterialEditorPanel::isStatusError() const
{
    return ui->statusKind == StatusKind::error;
}

bool MaterialEditorPanel::selectMaterial(const juce::String& id)
{
    return ui->selectMaterial(id);
}

juce::Result MaterialEditorPanel::newMaterial()
{
    return ui->newMaterial();
}

juce::Result MaterialEditorPanel::duplicateMaterial()
{
    return ui->duplicateMaterial();
}

juce::Result MaterialEditorPanel::saveMaterial()
{
    return ui->saveMaterial();
}

juce::Result MaterialEditorPanel::applyToScene()
{
    return ui->applyToScene();
}

juce::Result MaterialEditorPanel::importMaterial(const juce::File& file)
{
    return ui->importMaterial(file);
}

juce::Result MaterialEditorPanel::exportMaterial(const juce::File& file)
{
    return ui->exportMaterial(file);
}

void MaterialEditorPanel::resized()
{
    ui->layoutPanel();
}

void MaterialEditorPanel::visibilityChanged()
{
    ui->visibilityChanged(isVisible());
}
} // namespace nowave
