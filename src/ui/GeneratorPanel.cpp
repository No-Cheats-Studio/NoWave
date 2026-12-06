// Generator side panel, see ui/GeneratorPanel.h.
//
// Component ids (tests and the screenshot harness find the controls through findControl):
//   name, seed, width, length, height, plan.walls, plan.rotation, patch   room fields
//   walls.add, floor.add, ceiling.add                                       "add material" buttons
//   <surface>.<n>.material|percent|fill|remove                              row n (from 0) of walls, floor, ceiling
//   furnish.enabled, furnish.style, furnish.density, furnish.seed           furnishing
//   status, generate, export                                                footer

#include "ui/GeneratorPanel.h"

#include "PluginProcessor.h"
#include "ui/IconButton.h"
#include "ui/MaterialCatalog.h"
#include "ui/Palette.h"
#include "ui/TextLine.h"
#include "ui/Typography.h"

#include <nowave/generator/FurnitureCatalog.h>
#include <nowave/generator/GeneratorLimits.h>
#include <nowave/generator/RoomPresets.h>
#include <nowave/generator/SceneJson.h>
#include <nowave/material/MaterialLibrary.h>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <string>
#include <utility>

namespace nowave
{
namespace
{
namespace tk = nowave::token;
using typography::Weight;

constexpr int kPad = tk::space4;             // left padding of the content; also the title's
constexpr int kRightPad = tk::space2;        // right padding; the scroll bar gutter (12 px) comes after it
constexpr int kField = tk::controlHeightS;   // height of every field and row control
constexpr int kCaptionHeight = 12;
constexpr int kCaptionGap = tk::space1;
constexpr int kCaptionedHeight = kCaptionHeight + kCaptionGap + kField;
constexpr int kHeadingHeight = 20;
constexpr int kRowGap = tk::space1;          // between share rows
constexpr int kFieldGap = tk::space2;        // between columns
constexpr int kLineGap = tk::space3;         // between field rows
constexpr int kSectionGap = tk::space3;      // above and below the hairline between sections
constexpr int kPercentWidth = 56;
constexpr int kFillWidth = 40;
constexpr int kIconSize = tk::controlHeightS;
constexpr int kFooterHeight = tk::space3 + 16 + tk::space2 + tk::controlHeightM + tk::space3;
constexpr int kStatusHeight = 16;
constexpr int kExportWidth = 120;
constexpr int kSwitchWidth = 36;
constexpr int kRefreshMs = 400;
constexpr int kMaxNameBytes = 127; // the scene format's limit (kSceneNameMaxBytes)
constexpr double kPercentTolerance = 0.0001;

juce::Colour colour(uint32_t argb)
{
    return juce::Colour(argb);
}

juce::String text(const char* utf8)
{
    return juce::String::fromUTF8(utf8);
}

juce::String fromStd(const std::string& utf8)
{
    return juce::String::fromUTF8(utf8.c_str());
}

/** 6.0 -> "6", 0.5 -> "0.5", 16.67 -> "16.67" (at most `decimals` places). */
juce::String formatNumber(double value, int decimals)
{
    auto result = juce::String(value, decimals);
    if (decimals > 0 && result.containsChar('.'))
        result = result.trimCharactersAtEnd("0").trimCharactersAtEnd(".");
    return result == "-0" ? juce::String("0") : result;
}

bool isNumber(const juce::String& s)
{
    if (!s.containsAnyOf("0123456789"))
        return false;
    if (s.indexOfChar('.') != s.lastIndexOfChar('.'))
        return false;
    const auto first = s[0];
    if (first == '+' || first == '-')
        return s.substring(1).containsOnly("0123456789.");
    return s.containsOnly("0123456789.");
}

juce::Path plusIcon()
{
    juce::Path p;
    p.startNewSubPath(12.0f, 5.0f);
    p.lineTo(12.0f, 19.0f);
    p.startNewSubPath(5.0f, 12.0f);
    p.lineTo(19.0f, 12.0f);
    return p;
}

void styleLine(TextLine& line, const juce::Font& font, uint32_t argb)
{
    line.setTextFont(font);
    line.setColour(juce::Label::textColourId, colour(argb));
    line.setInterceptsMouseClicks(false, false);
}

TextLine& makeCaption(juce::Component& parent, TextLine& line, const juce::String& caption)
{
    line.setText(caption, juce::dontSendNotification);
    styleLine(line, typography::text(tk::sizeCaption), tk::textDim);
    parent.addAndMakeVisible(line);
    return line;
}

/** A material that could not be found in the catalogue: shown by its id (the build names the error). */
struct Choice
{
    std::string id;
    juce::String name;
    CatalogEntry::Origin origin = CatalogEntry::Origin::scene;
    std::uint8_t surfaces = kAllSurfaces;
};

nowave::SceneDocument fallbackDocument()
{
    nowave::SceneDocument document;
    document.name = "Room";
    document.room.width = 6.0f;
    document.room.length = 5.0f;
    document.room.height = 3.0f;
    const auto& library = nowave::MaterialLibrary::builtIn();
    const std::string id = library.size() > 0 ? library.at(0).id : std::string("plasterboard");
    nowave::MaterialShare share;
    share.materialId = id;
    share.fill = true;
    document.room.walls = { share };
    document.room.floor = { share };
    document.room.ceiling = { share };
    document.furnishing.style = "none";
    return document;
}

/** The part of a document that decides how the room and its furniture are generated. */
std::string generatorPartJson(nowave::SceneDocument document)
{
    document.name.clear();
    document.description.clear();
    document.overrides.clear();
    document.added.clear();
    return nowave::writeSceneJson(document);
}

/** The first error of a document as a sentence: capital letter, the surface it is about, no JSON pointer. */
juce::String firstProblem(const std::vector<nowave::Diagnostic>& diagnostics)
{
    for (const auto& diagnostic : diagnostics)
    {
        if (diagnostic.severity != nowave::Diagnostic::Severity::Error)
            continue;
        auto message = fromStd(diagnostic.message);
        message = message.substring(0, 1).toUpperCase() + message.substring(1);
        const auto& path = diagnostic.path;
        const char* surface = path.rfind("/room/walls", 0) == 0     ? "Walls: "
                              : path.rfind("/room/floor", 0) == 0   ? "Floor: "
                              : path.rfind("/room/ceiling", 0) == 0 ? "Ceiling: "
                                                                    : "";
        return surface + message;
    }
    return "The scene is not valid.";
}

juce::String capitalised(const std::string_view key)
{
    auto result = juce::String::fromUTF8(key.data(), static_cast<int>(key.size())).replaceCharacter('_', ' ');
    return result.substring(0, 1).toUpperCase() + result.substring(1);
}
} // namespace

// === NumberField ============================================================================================

/** A text field for one number: range, decimals and step; clamps, rounds and reverts bad text. */
class GeneratorPanel::NumberField : public juce::TextEditor
{
public:
    NumberField(const juce::String& id, const juce::String& title, const juce::String& tip, double minimum,
                double maximum, int decimalPlaces, double stepSize)
        : lo(minimum), hi(maximum), decimals(decimalPlaces), step(stepSize)
    {
        setComponentID(id);
        setTitle(title);
        setDescription(tip);
        setTooltip(tip);
        setMultiLine(false);
        setReturnKeyStartsNewLine(false);
        setSelectAllWhenFocused(true);
        setEscapeAndReturnKeysConsumed(false); // Esc reaches the dock and closes the panel
        setInputRestrictions(14, decimals > 0 || lo < 0.0 ? "0123456789.,+-" : "0123456789");
        applyLook();
        onReturnKey = [this] { commit(); };
        onEscapeKey = [this] { showValue(); };
        onFocusLost = [this] { commit(); };
    }

    double getValue() const noexcept { return value; }

    /** Sets the value without telling anyone (a prefill). */
    void setValue(double newValue)
    {
        value = normalised(newValue);
        showValue();
    }

    /** Shows `shown` instead of the value (a share with "fill" shows what is left); the value stays. */
    void showOnly(double shown) { setText(formatNumber(shown, decimals), false); }

    /** What a typed number does: clamp, round, store, tell (the keyboard and the tests). */
    void enterValue(double typed)
    {
        const double next = normalised(typed);
        const bool changed = next != value;
        value = next;
        showValue();
        if (changed && onValue)
            onValue(value);
    }

    /** Takes the typed text as a number (Return, leaving the field). */
    void commit()
    {
        if (!isEnabled())
            return; // a share with "fill" shows what is left, not its own value
        const auto typed = getText().trim().replaceCharacter(',', '.');
        if (typed == formatNumber(value, decimals))
            return; // the display of the stored value: keep the exact stored number
        if (!isNumber(typed))
        {
            showValue();
            return;
        }
        enterValue(typed.getDoubleValue());
    }

    bool keyPressed(const juce::KeyPress& key) override
    {
        const bool up = key.isKeyCode(juce::KeyPress::upKey);
        if ((up || key.isKeyCode(juce::KeyPress::downKey)) && !isReadOnly())
        {
            commit();
            enterValue(value + (up ? 1.0 : -1.0) * step * (key.getModifiers().isShiftDown() ? 10.0 : 1.0));
            return true;
        }
        return juce::TextEditor::keyPressed(key);
    }

    void lookAndFeelChanged() override
    {
        juce::TextEditor::lookAndFeelChanged();
        applyLook();
    }

    std::function<void(double)> onValue; // after the user changed the value

private:
    double normalised(double v) const
    {
        const double scale = std::pow(10.0, decimals);
        return std::clamp(std::round(v * scale) / scale, lo, hi);
    }
    void showValue() { setText(formatNumber(value, decimals), false); }
    void applyLook()
    {
        setFont(typography::mono(tk::sizeFootnote));
        setJustification(juce::Justification::centredLeft);
        setBorder(juce::BorderSize<int>(0));
        setIndents(tk::space2, 0);
    }

    double lo, hi;
    int decimals;
    double step;
    double value = 0.0;
};

// === ShareRow, SurfaceBlock, Content, Controls ==============================================================

/** One material share: material, percent, fill, remove. */
class GeneratorPanel::ShareRow : public juce::Component
{
public:
    ShareRow(const juce::String& surface, int index)
        : percent(surface + "." + juce::String(index) + ".percent", {}, "Share of the surface in percent, 0 to 100",
                  0.0, nowave::kMaxSharePercent, 2, 1.0),
          remove("Remove material", icons::close(), 14.0f)
    {
        const auto prefix = surface + "." + juce::String(index);
        material.setComponentID(prefix + ".material");
        material.setTitle(juce::String(surface) + " material " + juce::String(index + 1));
        material.setTextWhenNothingSelected("Material");
        addAndMakeVisible(material);

        percent.setTitle(juce::String(surface) + " percent " + juce::String(index + 1));
        addAndMakeVisible(percent);

        fill.setComponentID(prefix + ".fill");
        fill.setTitle(juce::String(surface) + " fill " + juce::String(index + 1));
        fill.setTooltip("This material takes the rest of the surface");
        fill.setClickingTogglesState(true);
        addAndMakeVisible(fill);

        remove.setComponentID(prefix + ".remove");
        remove.setTitle(juce::String(surface) + " remove material " + juce::String(index + 1));
        remove.setTooltip("Remove this material");
        addAndMakeVisible(remove);
    }

    void resized() override
    {
        auto area = getLocalBounds();
        remove.setBounds(area.removeFromRight(kIconSize));
        area.removeFromRight(kRowGap);
        fill.setBounds(area.removeFromRight(kFillWidth));
        area.removeFromRight(kRowGap);
        percent.setBounds(area.removeFromRight(kPercentWidth));
        area.removeFromRight(kRowGap);
        material.setBounds(area);
    }

    juce::ComboBox material;
    NumberField percent;
    juce::TextButton fill { "Fill" };
    IconButton remove;
};

/** The surface of one list of shares (walls, floor or ceiling). */
struct GeneratorPanel::SurfaceBlock
{
    enum class Kind
    {
        walls,
        floor,
        ceiling
    };

    SurfaceBlock(Kind surfaceKind, const juce::String& surfaceKey, const juce::String& surfaceTitle, std::uint8_t surfaceMask)
        : kind(surfaceKind), key(surfaceKey), title(surfaceTitle), mask(surfaceMask),
          add("Add material", plusIcon(), 16.0f)
    {
    }

    Kind kind;
    juce::String key;
    juce::String title;
    std::uint8_t mask;
    TextLine heading;
    TextLine total;
    IconButton add;
    std::vector<std::unique_ptr<ShareRow>> rows;
};

class GeneratorPanel::Content : public juce::Component
{
public:
    void paint(juce::Graphics& g) override
    {
        g.setColour(colour(tk::separator));
        for (const int y : separators)
            g.fillRect(kPad, y, std::max(0, getWidth() - kPad - kRightPad), 1);
    }

    std::vector<int> separators;
};

struct GeneratorPanel::Controls
{
    Controls()
        : seed("seed", "Room seed", "Seed of the material distribution, 0 to 4294967295", 0.0, 4294967295.0, 0, 1.0),
          width("width", "Width", "Width (x) of the room, 1 to 100 m", nowave::kMinRoomWidthM, nowave::kMaxRoomWidthM, 2, 0.1),
          length("length", "Length", "Length (z) of the room, 1 to 100 m", nowave::kMinRoomWidthM, nowave::kMaxRoomWidthM, 2, 0.1),
          height("height", "Height", "Height (y) of the room, 1.8 to 40 m", nowave::kMinRoomHeightM, nowave::kMaxRoomHeightM, 2, 0.1),
          planWalls("plan.walls", "Floor plan sides", "Walls of the floor plan, 3 to 32 (4 is a rectangle)",
                    nowave::kMinFloorPlanWalls, nowave::kMaxFloorPlanWalls, 0, 1.0),
          planRotation("plan.rotation", "Floor plan rotation", "Rotation of the floor plan in degrees, -360 to 360",
                       -nowave::kMaxFloorPlanRotationDegrees, nowave::kMaxFloorPlanRotationDegrees, 1, 1.0),
          patchSize("patch", "Patch size", "Size of a surface cell, 0.25 to 4 m (smaller is finer and slower)",
                    nowave::kMinPatchSizeM, nowave::kMaxPatchSizeM, 2, 0.05),
          furnishSeed("furnish.seed", "Furnishing seed", "Seed of the furniture layout, 0 to 4294967295", 0.0, 4294967295.0, 0, 1.0)
    {
    }

    juce::Viewport viewport;
    Content content;

    TextLine roomHeading, nameCaption, seedCaption, widthCaption, lengthCaption, heightCaption, sidesCaption,
        rotationCaption, patchCaption;
    juce::TextEditor nameField;
    NumberField seed, width, length, height, planWalls, planRotation, patchSize;

    std::vector<std::unique_ptr<SurfaceBlock>> surfaces;

    TextLine furnishingHeading, styleCaption, furnishSeedCaption, densityCaption;
    juce::ToggleButton furnishSwitch;
    juce::ComboBox styleBox;
    NumberField furnishSeed;
    juce::Slider density { juce::Slider::LinearHorizontal, juce::Slider::TextBoxRight };

    TextLine status;
    juce::TextButton generateButton { "Generate" };
    juce::TextButton exportButton { "Export JSON..." };

    std::vector<Choice> choices;
};

/** Style, seed and density only count while the furnishing is on. */
void GeneratorPanel::setFurnishingControlsEnabled(Controls& u, bool enabled)
{
    for (juce::Component* control : { static_cast<juce::Component*>(&u.styleBox), static_cast<juce::Component*>(&u.furnishSeed),
                                      static_cast<juce::Component*>(&u.density) })
        control->setEnabled(enabled);
    u.furnishSeedCaption.setEnabled(enabled);
    u.styleCaption.setEnabled(enabled);
    u.densityCaption.setEnabled(enabled);
}

// === GeneratorPanel =========================================================================================

GeneratorPanel::GeneratorPanel(NoWaveAudioProcessor& processor, MaterialCatalog& catalog)
    : audioProcessor(processor), materials(catalog), ui(std::make_unique<Controls>())
{
    auto& u = *ui;
    setWantsKeyboardFocus(false);
    setTitle("Generator");

    u.viewport.setViewedComponent(&u.content, false);
    u.viewport.setScrollBarsShown(true, false);
    u.viewport.setScrollBarThickness(tk::space3);
    u.viewport.setSingleStepSizes(kField, kField * 4);
    addAndMakeVisible(u.viewport);

    auto& c = u.content;

    // Room
    u.roomHeading.setText("Room", juce::dontSendNotification);
    styleLine(u.roomHeading, typography::text(tk::sizeFootnote, Weight::medium), tk::textSecondary);
    c.addAndMakeVisible(u.roomHeading);
    makeCaption(c, u.nameCaption, "Name");
    makeCaption(c, u.seedCaption, "Seed");
    makeCaption(c, u.widthCaption, "Width (m)");
    makeCaption(c, u.lengthCaption, "Length (m)");
    makeCaption(c, u.heightCaption, "Height (m)");
    makeCaption(c, u.sidesCaption, "Sides");
    makeCaption(c, u.rotationCaption, text("Rotation (\xC2\xB0)"));
    makeCaption(c, u.patchCaption, "Patch (m)");

    u.nameField.setComponentID("name");
    u.nameField.setTitle("Name");
    u.nameField.setDescription("Name of the scene, shown in the status bar");
    u.nameField.setTooltip("Name of the scene");
    u.nameField.setMultiLine(false);
    u.nameField.setReturnKeyStartsNewLine(false);
    u.nameField.setSelectAllWhenFocused(true);
    u.nameField.setEscapeAndReturnKeysConsumed(false);
    u.nameField.setFont(typography::text(tk::sizeCallout));
    u.nameField.setJustification(juce::Justification::centredLeft);
    u.nameField.setBorder(juce::BorderSize<int>(0));
    u.nameField.setIndents(tk::space2, 0);
    u.nameField.onReturnKey = [this] { commitName(); };
    u.nameField.onFocusLost = [this] { commitName(); };
    u.nameField.onEscapeKey = [this] { ui->nameField.setText(fromStd(draft.name), false); };
    c.addAndMakeVisible(u.nameField);

    const auto wire = [&](NumberField& field, std::function<void(double)> apply)
    {
        field.onValue = [this, apply = std::move(apply)](double v)
        {
            apply(v);
            editedDraft();
        };
        c.addAndMakeVisible(field);
    };
    wire(u.seed, [this](double v) { draft.room.seed = static_cast<std::uint32_t>(v); });
    wire(u.width, [this](double v) { draft.room.width = static_cast<float>(v); });
    wire(u.length, [this](double v) { draft.room.length = static_cast<float>(v); });
    wire(u.height, [this](double v) { draft.room.height = static_cast<float>(v); });
    wire(u.planWalls, [this](double v) { draft.room.floorPlan.walls = static_cast<std::int32_t>(v); });
    wire(u.planRotation, [this](double v) { draft.room.floorPlan.rotationDegrees = static_cast<float>(v); });
    wire(u.patchSize, [this](double v) { draft.room.patchSizeM = static_cast<float>(v); });

    // Surfaces
    const auto addSurface = [&](SurfaceBlock::Kind kind, const char* key, const char* title, std::uint8_t mask)
    {
        auto block = std::make_unique<SurfaceBlock>(kind, key, title, mask);
        block->heading.setText(title, juce::dontSendNotification);
        styleLine(block->heading, typography::text(tk::sizeFootnote, Weight::medium), tk::textSecondary);
        block->total.setJustificationType(juce::Justification::centredRight);
        styleLine(block->total, typography::mono(tk::sizeFootnote), tk::textSecondary);
        block->total.setComponentID(juce::String(key) + ".total");
        block->add.setComponentID(juce::String(key) + ".add");
        block->add.setTitle(juce::String("Add ") + key + " material");
        block->add.setTooltip(juce::String("Add a material to the ") + juce::String(key).toLowerCase());
        auto* raw = block.get();
        block->add.onClick = [this, raw] { addShare(*raw); };
        c.addAndMakeVisible(block->heading);
        c.addAndMakeVisible(block->total);
        c.addAndMakeVisible(block->add);
        u.surfaces.push_back(std::move(block));
    };
    addSurface(SurfaceBlock::Kind::walls, "walls", "Walls", static_cast<std::uint8_t>(nowave::Wall));
    addSurface(SurfaceBlock::Kind::floor, "floor", "Floor", static_cast<std::uint8_t>(nowave::Floor));
    addSurface(SurfaceBlock::Kind::ceiling, "ceiling", "Ceiling", static_cast<std::uint8_t>(nowave::Ceiling));

    // Furnishing
    u.furnishingHeading.setText("Furnishing", juce::dontSendNotification);
    styleLine(u.furnishingHeading, typography::text(tk::sizeFootnote, Weight::medium), tk::textSecondary);
    c.addAndMakeVisible(u.furnishingHeading);
    makeCaption(c, u.styleCaption, "Style");
    makeCaption(c, u.furnishSeedCaption, "Seed");
    makeCaption(c, u.densityCaption, "Density");

    u.furnishSwitch.setComponentID("furnish.enabled");
    u.furnishSwitch.setTitle("Furnishing");
    u.furnishSwitch.setTooltip("Furnish the room (off: the bare room)");
    u.furnishSwitch.onClick = [this]
    {
        draft.furnishing.enabled = ui->furnishSwitch.getToggleState();
        setFurnishingControlsEnabled(*ui, draft.furnishing.enabled);
        editedDraft();
    };
    c.addAndMakeVisible(u.furnishSwitch);

    u.styleBox.setComponentID("furnish.style");
    u.styleBox.setTitle("Furnishing style");
    u.styleBox.setTooltip("Which pieces fill the room");
    {
        int id = 1;
        for (const auto key : nowave::furnitureStyleKeys())
            u.styleBox.addItem(capitalised(key), id++);
    }
    u.styleBox.onChange = [this]
    {
        const auto keys = nowave::furnitureStyleKeys();
        const auto index = static_cast<std::size_t>(std::max(1, ui->styleBox.getSelectedId()) - 1);
        if (index < keys.size())
            draft.furnishing.style = std::string(keys[index]);
        editedDraft();
    };
    c.addAndMakeVisible(u.styleBox);

    wire(u.furnishSeed, [this](double v) { draft.furnishing.seed = static_cast<std::uint32_t>(v); });

    u.density.setComponentID("furnish.density");
    u.density.setTitle("Furnishing density");
    u.density.setTooltip("How full the room is, 0 to 100 %");
    u.density.setRange(0.0, static_cast<double>(nowave::kMaxFurnishingDensity), 0.01);
    u.density.setTextBoxStyle(juce::Slider::TextBoxRight, false, kPercentWidth, kField);
    u.density.textFromValueFunction = [](double v) { return juce::String(static_cast<int>(std::lround(v * 100.0))) + " %"; };
    u.density.valueFromTextFunction = [](const juce::String& s)
    { return std::clamp(s.retainCharacters("0123456789.").getDoubleValue() / 100.0, 0.0, 1.0); };
    u.density.onValueChange = [this]
    {
        draft.furnishing.density = static_cast<float>(ui->density.getValue());
        editedDraft();
    };
    c.addAndMakeVisible(u.density);

    // Footer
    u.status.setComponentID("status");
    styleLine(u.status, typography::text(tk::sizeFootnote), tk::textDim);
    u.status.setInterceptsMouseClicks(true, false);
    addAndMakeVisible(u.status);

    u.generateButton.setComponentID("generate");
    u.generateButton.setTitle("Generate");
    u.generateButton.setTooltip("Build the room from these settings and replace the current room");
    u.generateButton.onClick = [this] { generate(); };
    addAndMakeVisible(u.generateButton);

    u.exportButton.setComponentID("export");
    u.exportButton.setTitle("Export JSON");
    u.exportButton.setTooltip("Save these settings as a scene file (.json)");
    u.exportButton.setColour(juce::TextButton::buttonColourId, colour(tk::fill2));
    u.exportButton.onClick = [this] { exportWithChooser(); };
    addAndMakeVisible(u.exportButton);

    reloadFromRoom();
    juce::Desktop::getInstance().addFocusChangeListener(this);
    startTimer(kRefreshMs);
}

GeneratorPanel::~GeneratorPanel()
{
    juce::Desktop::getInstance().removeFocusChangeListener(this);
    stopTimer();
    // The viewport must not touch the content while the controls go.
    ui->viewport.setViewedComponent(nullptr, false);
}

void GeneratorPanel::setConfirmFunction(ConfirmFunction function)
{
    confirmFunction = std::move(function);
}

const nowave::SceneDocument& GeneratorPanel::getDraft() const noexcept
{
    return draft;
}

bool GeneratorPanel::hasUnsavedChanges() const noexcept
{
    return dirty;
}

juce::String GeneratorPanel::getStatusText() const
{
    return ui->status.getText();
}

bool GeneratorPanel::isStatusError() const noexcept
{
    return errorText.isNotEmpty();
}

juce::Component* GeneratorPanel::findControl(const juce::String& id) const
{
    if (id.isEmpty())
        return nullptr;
    const std::function<juce::Component*(juce::Component&)> search = [&](juce::Component& parent) -> juce::Component*
    {
        for (auto* child : parent.getChildren())
        {
            if (child->getComponentID() == id)
                return child;
            if (auto* found = search(*child))
                return found;
        }
        return nullptr;
    };
    return search(const_cast<GeneratorPanel&>(*this));
}

void GeneratorPanel::paint(juce::Graphics& g)
{
    g.setColour(colour(tk::separator));
    g.fillRect(0, getHeight() - kFooterHeight, getWidth(), 1);
}

void GeneratorPanel::resized()
{
    auto& u = *ui;
    auto area = getLocalBounds();
    auto footer = area.removeFromBottom(std::min(kFooterHeight, area.getHeight()));
    u.viewport.setBounds(area);
    layoutContent();

    footer.removeFromTop(tk::space3);
    footer.removeFromBottom(tk::space3);
    footer = footer.withTrimmedLeft(kPad).withTrimmedRight(kPad);
    u.status.setBounds(footer.removeFromTop(kStatusHeight));
    footer.removeFromTop(tk::space2);
    auto buttons = footer;
    u.exportButton.setBounds(buttons.removeFromRight(kExportWidth));
    buttons.removeFromRight(tk::space2);
    u.generateButton.setBounds(buttons);
}

void GeneratorPanel::visibilityChanged()
{
    if (!isShowing())
        return;
    if (rebuildMaterialChoices()) // e.g. the Materials panel saved a user material
    {
        for (auto& block : ui->surfaces)
            rebuildSurface(*block);
        layoutContent();
    }
    refresh();
}

void GeneratorPanel::timerCallback()
{
    if (isShowing())
        refresh();
}

void GeneratorPanel::globalFocusChanged(juce::Component* focused)
{
    if (focused == nullptr || !ui->content.isParentOf(focused))
        return;
    const auto area = ui->content.getLocalArea(focused, focused->getLocalBounds());
    auto position = ui->viewport.getViewPosition();
    const int viewHeight = ui->viewport.getViewHeight();
    if (area.getY() - kCaptionHeight - kCaptionGap < position.y)
        position.y = std::max(0, area.getY() - kPad);
    else if (area.getBottom() + kFieldGap > position.y + viewHeight)
        position.y = area.getBottom() + kFieldGap - viewHeight;
    ui->viewport.setViewPosition(position);
}

// --- Draft <-> controls ---------------------------------------------------------------------------------

void GeneratorPanel::reloadFromRoom()
{
    const auto view = audioProcessor.getRoomView();
    if (view.scene != nullptr)
    {
        draft = *view.scene;
    }
    else
    {
        auto studio = nowave::RoomPresets::sceneDocument(nowave::RoomPresetId::Studio);
        draft = studio.ok() ? std::move(*studio.value) : fallbackDocument();
    }
    baselineJson = nowave::writeSceneJson(draft);
    dirty = false;
    errorText.clear();
    noteText.clear();
    seenGeneration = view.generation;
    seenAnyRoom = true;
    applyDraftToControls();
}

void GeneratorPanel::refresh()
{
    const auto view = audioProcessor.getRoomView();
    if (seenAnyRoom && view.generation == seenGeneration)
        return;
    if (dirty)
        return; // keep the edits; the room is taken when there are none
    reloadFromRoom();
}

bool GeneratorPanel::rebuildMaterialChoices()
{
    auto& choices = ui->choices;
    const auto before = std::move(choices);
    choices.clear();
    const auto known = [&](const std::string& id)
    {
        return std::any_of(choices.begin(), choices.end(), [&](const Choice& choice) { return choice.id == id; });
    };
    for (const auto& entry : materials.entries())
        choices.push_back({ entry.material.id, fromStd(entry.material.name), entry.origin, entry.material.surfaces });
    for (const auto& material : draft.materials)
        if (!known(material.id))
            choices.push_back({ material.id, fromStd(material.name), CatalogEntry::Origin::scene, material.surfaces });
    for (const auto* shares : { &draft.room.walls, &draft.room.floor, &draft.room.ceiling })
        for (const auto& share : *shares)
            if (!known(share.materialId))
                choices.push_back({ share.materialId, fromStd(share.materialId), CatalogEntry::Origin::scene, nowave::kAllSurfaces });
    // The combo boxes address the choices by position: they have to be built again if the list changed.
    return before.size() != choices.size()
           || !std::equal(before.begin(), before.end(), choices.begin(),
                          [](const Choice& a, const Choice& b)
                          { return a.id == b.id && a.name == b.name && a.origin == b.origin && a.surfaces == b.surfaces; });
}

namespace
{
std::vector<nowave::MaterialShare>& sharesOf(nowave::SceneDocument& document, int kind)
{
    return kind == 0 ? document.room.walls : kind == 1 ? document.room.floor : document.room.ceiling;
}
} // namespace

void GeneratorPanel::applyDraftToControls()
{
    auto& u = *ui;
    rebuildMaterialChoices();

    u.nameField.setText(fromStd(draft.name), false);
    u.seed.setValue(static_cast<double>(draft.room.seed));
    u.width.setValue(static_cast<double>(draft.room.width));
    u.length.setValue(static_cast<double>(draft.room.length));
    u.height.setValue(static_cast<double>(draft.room.height));
    u.planWalls.setValue(static_cast<double>(draft.room.floorPlan.walls));
    u.planRotation.setValue(static_cast<double>(draft.room.floorPlan.rotationDegrees));
    u.patchSize.setValue(static_cast<double>(draft.room.patchSizeM));

    for (auto& block : u.surfaces)
        rebuildSurface(*block);

    u.furnishSwitch.setToggleState(draft.furnishing.enabled, juce::dontSendNotification);
    {
        const auto keys = nowave::furnitureStyleKeys();
        int selected = 0;
        for (std::size_t i = 0; i < keys.size(); ++i)
            if (keys[i] == draft.furnishing.style)
                selected = static_cast<int>(i) + 1;
        u.styleBox.setSelectedId(selected, juce::dontSendNotification);
    }
    u.furnishSeed.setValue(static_cast<double>(draft.furnishing.seed));
    u.density.setValue(static_cast<double>(draft.furnishing.density), juce::dontSendNotification);
    setFurnishingControlsEnabled(u, draft.furnishing.enabled);

    layoutContent();
    updateStatus();
}

void GeneratorPanel::rebuildSurface(SurfaceBlock& block)
{
    auto& u = *ui;
    block.rows.clear();
    auto& shares = sharesOf(draft, static_cast<int>(block.kind));
    for (std::size_t i = 0; i < shares.size(); ++i)
    {
        const int index = static_cast<int>(i);
        auto row = std::make_unique<ShareRow>(block.key, index);
        auto* panel = this;
        auto* surface = &block;

        // Material: grouped by origin, only those that fit this surface (and the one in use).
        auto& combo = row->material;
        const auto& selectedId = shares[i].materialId;
        int selectedItem = 0;
        for (const auto origin : { CatalogEntry::Origin::builtIn, CatalogEntry::Origin::user, CatalogEntry::Origin::scene })
        {
            bool heading = false;
            for (std::size_t k = 0; k < u.choices.size(); ++k)
            {
                const auto& choice = u.choices[k];
                if (choice.origin != origin || !((choice.surfaces & block.mask) != 0 || choice.id == selectedId))
                    continue;
                if (!heading)
                {
                    combo.addSectionHeading(origin == CatalogEntry::Origin::builtIn ? "Built-in"
                                            : origin == CatalogEntry::Origin::user  ? "User"
                                                                                    : "Scene");
                    heading = true;
                }
                combo.addItem(choice.name, static_cast<int>(k) + 1);
                if (choice.id == selectedId)
                    selectedItem = static_cast<int>(k) + 1;
            }
        }
        combo.setSelectedId(selectedItem, juce::dontSendNotification);
        if (selectedItem > 0)
            combo.setTooltip(u.choices[static_cast<std::size_t>(selectedItem - 1)].name);
        combo.onChange = [panel, surface, index, box = &combo]
        {
            auto& list = sharesOf(panel->draft, static_cast<int>(surface->kind));
            const int id = box->getSelectedId();
            if (index >= static_cast<int>(list.size()) || id < 1 || id > static_cast<int>(panel->ui->choices.size()))
                return;
            const auto& choice = panel->ui->choices[static_cast<std::size_t>(id - 1)];
            list[static_cast<std::size_t>(index)].materialId = choice.id;
            box->setTooltip(choice.name);
            panel->editedDraft();
        };

        row->percent.setValue(static_cast<double>(shares[i].percent));
        row->percent.onValue = [panel, surface, index](double v)
        {
            auto& list = sharesOf(panel->draft, static_cast<int>(surface->kind));
            if (index >= static_cast<int>(list.size()))
                return;
            list[static_cast<std::size_t>(index)].percent = static_cast<float>(v);
            panel->updateSurfaceNumbers(*surface);
            panel->editedDraft();
        };

        row->fill.setToggleState(shares[i].fill, juce::dontSendNotification);
        row->fill.onClick = [panel, surface, index]
        {
            auto& list = sharesOf(panel->draft, static_cast<int>(surface->kind));
            if (index >= static_cast<int>(list.size()))
                return;
            const bool on = surface->rows[static_cast<std::size_t>(index)]->fill.getToggleState();
            for (std::size_t k = 0; k < list.size(); ++k)
                list[k].fill = on && static_cast<int>(k) == index; // one share takes the rest
            for (std::size_t k = 0; k < surface->rows.size(); ++k)
                surface->rows[k]->fill.setToggleState(list[k].fill, juce::dontSendNotification);
            panel->updateSurfaceNumbers(*surface);
            panel->editedDraft();
        };

        row->remove.onClick = [panel, surface, index] { panel->removeShare(*surface, index); };

        u.content.addAndMakeVisible(*row);
        block.rows.push_back(std::move(row));
    }
    updateSurfaceNumbers(block);
    block.add.setEnabled(shares.size() < nowave::kMaxSharesPerSurface);
}

void GeneratorPanel::updateSurfaceNumbers(SurfaceBlock& block)
{
    const auto& shares = sharesOf(draft, static_cast<int>(block.kind));
    double sum = 0.0;
    bool hasFill = false;
    for (const auto& share : shares)
    {
        if (share.fill)
            hasFill = true;
        else
            sum += static_cast<double>(share.percent);
    }
    const double rest = std::max(0.0, 100.0 - sum);
    for (std::size_t i = 0; i < block.rows.size() && i < shares.size(); ++i)
    {
        auto& percent = block.rows[i]->percent;
        percent.setEnabled(!shares[i].fill);
        if (shares[i].fill)
            percent.showOnly(rest);
        else
            percent.setValue(static_cast<double>(shares[i].percent));
    }
    const bool over = sum > 100.0 + kPercentTolerance;
    block.total.setText(over || !hasFill ? formatNumber(sum, 2) + " %" : juce::String("100 %"), juce::dontSendNotification);
    block.total.setColour(juce::Label::textColourId, colour(over ? tk::danger : tk::textSecondary));
    block.total.setTooltip(over ? "The shares add up to more than 100 %" : "Total of the shares");
    block.total.setInterceptsMouseClicks(true, false);
}

void GeneratorPanel::addShare(SurfaceBlock& block)
{
    auto& shares = sharesOf(draft, static_cast<int>(block.kind));
    if (shares.size() >= nowave::kMaxSharesPerSurface)
        return;
    double sum = 0.0;
    for (const auto& share : shares)
        if (!share.fill)
            sum += static_cast<double>(share.percent);

    // The first material that fits the surface and is not in use yet.
    std::string chosen;
    for (const auto& choice : ui->choices)
    {
        if ((choice.surfaces & block.mask) == 0)
            continue;
        const bool used = std::any_of(shares.begin(), shares.end(),
                                      [&](const nowave::MaterialShare& share) { return share.materialId == choice.id; });
        if (!used)
        {
            chosen = choice.id;
            break;
        }
    }
    if (chosen.empty() && !ui->choices.empty())
        chosen = ui->choices.front().id;

    nowave::MaterialShare share;
    share.materialId = chosen;
    share.percent = static_cast<float>(std::clamp(100.0 - sum, 0.0, 10.0));
    shares.push_back(std::move(share));
    rebuildSurface(block);
    layoutContent();
    editedDraft();
    if (auto* row = block.rows.empty() ? nullptr : block.rows.back().get())
        row->material.grabKeyboardFocus();
}

void GeneratorPanel::removeShare(SurfaceBlock& block, int index)
{
    auto& shares = sharesOf(draft, static_cast<int>(block.kind));
    if (index < 0 || index >= static_cast<int>(shares.size()))
        return;
    shares.erase(shares.begin() + index);
    rebuildSurface(block);
    layoutContent();
    editedDraft();
    block.add.grabKeyboardFocus(); // the row with the focus is gone
}

void GeneratorPanel::commitName()
{
    const auto typed = ui->nameField.getText().toStdString();
    if (typed == draft.name)
        return;
    draft.name = typed;
    editedDraft();
}

void GeneratorPanel::commitPendingEdits()
{
    commitName();
    const std::function<void(juce::Component&)> visit = [&](juce::Component& parent)
    {
        for (auto* child : parent.getChildren())
        {
            if (auto* field = dynamic_cast<NumberField*>(child))
                field->commit();
            else
                visit(*child);
        }
    };
    visit(ui->content);
}

void GeneratorPanel::editedDraft()
{
    errorText.clear();
    noteText.clear();
    dirty = nowave::writeSceneJson(draft) != baselineJson;
    updateStatus();
}

void GeneratorPanel::updateStatus()
{
    auto& status = ui->status;
    juce::String message;
    uint32_t argb = tk::textDim;
    if (errorText.isNotEmpty())
    {
        message = errorText;
        argb = tk::danger;
    }
    else if (noteText.isNotEmpty())
    {
        message = noteText;
        argb = tk::success;
    }
    else if (dirty)
    {
        message = "Unsaved changes";
        argb = tk::warning;
    }
    status.setText(message, juce::dontSendNotification);
    status.setColour(juce::Label::textColourId, colour(argb));
    status.setTooltip(message);
    status.setTitle(message);
}

// --- Layout ----------------------------------------------------------------------------------------------

void GeneratorPanel::layoutContent()
{
    auto& u = *ui;
    const int width = std::max(1, u.viewport.getWidth() - u.viewport.getScrollBarThickness());
    const int x0 = kPad;
    const int inner = std::max(1, width - kPad - kRightPad);
    const int column = std::max(1, (inner - 2 * kFieldGap) / 3);
    const auto columnX = [&](int n) { return x0 + n * (column + kFieldGap); };
    u.content.separators.clear();

    int y = kPad;
    const auto captioned = [&](TextLine& caption, juce::Component& control, int x, int w, int top)
    {
        caption.setBounds(x, top, w, kCaptionHeight);
        control.setBounds(x, top + kCaptionHeight + kCaptionGap, w, kField);
    };
    const auto section = [&]
    {
        y += kSectionGap;
        u.content.separators.push_back(y);
        y += 1 + kSectionGap;
    };

    // Room
    u.roomHeading.setBounds(x0, y, inner, kHeadingHeight);
    y += kHeadingHeight + tk::space2;
    captioned(u.nameCaption, u.nameField, x0, 2 * column + kFieldGap, y);
    captioned(u.seedCaption, u.seed, columnX(2), column, y);
    y += kCaptionedHeight + kLineGap;
    captioned(u.widthCaption, u.width, columnX(0), column, y);
    captioned(u.lengthCaption, u.length, columnX(1), column, y);
    captioned(u.heightCaption, u.height, columnX(2), column, y);
    y += kCaptionedHeight + kLineGap;
    captioned(u.sidesCaption, u.planWalls, columnX(0), column, y);
    captioned(u.rotationCaption, u.planRotation, columnX(1), column, y);
    captioned(u.patchCaption, u.patchSize, columnX(2), column, y);
    y += kCaptionedHeight;

    // Surfaces
    for (auto& block : u.surfaces)
    {
        section();
        block->add.setBounds(x0 + inner - kIconSize, y, kIconSize, kIconSize);
        block->total.setBounds(x0 + inner - kIconSize - tk::space2 - 72, y, 72, kIconSize);
        block->heading.setBounds(x0, y, inner - kIconSize - 72 - 2 * tk::space2, kIconSize);
        y += kIconSize + kRowGap;
        for (auto& row : block->rows)
        {
            row->setBounds(x0, y, inner, kField);
            y += kField + kRowGap;
        }
        y -= kRowGap;
    }

    // Furnishing
    section();
    u.furnishingHeading.setBounds(x0, y, inner - kSwitchWidth, kIconSize);
    u.furnishSwitch.setBounds(x0 + inner - kSwitchWidth, y, kSwitchWidth, kIconSize);
    y += kIconSize + tk::space2;
    captioned(u.styleCaption, u.styleBox, x0, 2 * column + kFieldGap, y);
    captioned(u.furnishSeedCaption, u.furnishSeed, columnX(2), column, y);
    y += kCaptionedHeight + kLineGap;
    captioned(u.densityCaption, u.density, x0, inner, y);
    y += kCaptionedHeight + kPad;

    u.content.setSize(width, y);
    u.content.repaint();
}

// --- Generate and export -----------------------------------------------------------------------------------

nowave::SceneDocument GeneratorPanel::documentToStore(bool* dropsFurnitureChanges, int* furnitureChangeCount) const
{
    auto document = draft;
    while (!document.name.empty() && std::isspace(static_cast<unsigned char>(document.name.front())))
        document.name.erase(document.name.begin());
    while (!document.name.empty() && std::isspace(static_cast<unsigned char>(document.name.back())))
        document.name.pop_back();

    // Materials the shares use and the document does not carry yet are embedded (portable scene).
    const auto& library = nowave::MaterialLibrary::builtIn();
    for (const auto* shares : { &document.room.walls, &document.room.floor, &document.room.ceiling })
        for (const auto& share : *shares)
        {
            if (library.isBuiltIn(share.materialId))
                continue;
            const bool carried = std::any_of(document.materials.begin(), document.materials.end(),
                                             [&](const nowave::MaterialDefinition& m) { return m.id == share.materialId; });
            if (carried)
                continue;
            if (const auto entry = materials.find(share.materialId))
                document.materials.push_back(entry->material);
        }

    // Furniture changes belong to the room as it is now (the viewport may have changed them since the
    // panel took its draft); they stay unless the new settings generate other ids.
    const auto view = audioProcessor.getRoomView();
    document.overrides.clear();
    document.added.clear();
    bool drops = false;
    int count = 0;
    if (view.scene != nullptr)
    {
        count = static_cast<int>(view.scene->overrides.size() + view.scene->added.size());
        if (count > 0)
        {
            if (generatorPartJson(*view.scene) == generatorPartJson(document))
            {
                document.overrides = view.scene->overrides;
                document.added = view.scene->added;
            }
            else
            {
                drops = true;
            }
        }
    }
    if (dropsFurnitureChanges != nullptr)
        *dropsFurnitureChanges = drops;
    if (furnitureChangeCount != nullptr)
        *furnitureChangeCount = count;
    return document;
}

juce::Result GeneratorPanel::checkDocument(const nowave::SceneDocument& document) const
{
    if (document.name.empty())
        return juce::Result::fail("Enter a name for the scene.");
    if (document.name.size() > static_cast<std::size_t>(kMaxNameBytes))
        return juce::Result::fail("The name is too long.");
    const auto json = nowave::writeSceneJson(document);
    if (json.size() > nowave::kSceneJsonMaxBytes)
        return juce::Result::fail("The scene is larger than 4 MiB.");
    const auto parsed = nowave::parseSceneJson(json);
    if (!parsed.ok())
        return juce::Result::fail(firstProblem(parsed.diagnostics));
    return juce::Result::ok();
}

void GeneratorPanel::generate()
{
    commitPendingEdits();
    errorText.clear();
    noteText.clear();
    bool drops = false;
    int count = 0;
    const auto document = documentToStore(&drops, &count);
    if (const auto check = checkDocument(document); check.failed())
    {
        errorText = check.getErrorMessage();
        updateStatus();
        return;
    }
    // A room loaded from a file is only a mesh: generating replaces it with a generated scene (it
    // cannot come back except by opening the file again). Asked once per room: afterwards the room
    // is a scene, so the question about furniture changes (P5-Q5) is the only one left.
    const bool replacesFile = audioProcessor.getRoomView().block == RoomEditBlock::roomFile;
    if (!drops && !replacesFile)
    {
        applyGenerated();
        return;
    }

    const auto title = replacesFile ? juce::String("Replace the room file?") : juce::String("Replace furniture changes?");
    const auto message = replacesFile
                             ? juce::String("Generating replaces the room you opened from a file. Open the file again to get it back.")
                             : "Generating again drops your " + juce::String(count) + (count == 1 ? " furniture change" : " furniture changes")
                                   + ": the pieces get new ids.";
    auto answer = [safe = juce::Component::SafePointer<GeneratorPanel>(this)](bool generateAnyway)
    {
        if (generateAnyway && safe.getComponent() != nullptr)
            safe->applyGenerated();
    };
    if (confirmFunction)
    {
        confirmFunction(message, std::move(answer));
        return;
    }
    updateStatus();
    juce::AlertWindow::showAsync(juce::MessageBoxOptions::makeOptionsOkCancel(juce::MessageBoxIconType::NoIcon,
                                                                              title, message, "Generate",
                                                                              "Cancel", this),
                                 [answer](int button) { answer(button == 1); }); // 1: first button, 0: second
}

void GeneratorPanel::applyGenerated()
{
    errorText.clear();
    noteText.clear();
    const auto document = documentToStore(nullptr, nullptr);
    if (const auto check = checkDocument(document); check.failed())
    {
        errorText = check.getErrorMessage();
        updateStatus();
        return;
    }
    const auto result = audioProcessor.setRoomScene(document);
    if (result.failed())
    {
        errorText = result.getErrorMessage();
        updateStatus();
        return;
    }
    draft = document;
    baselineJson = nowave::writeSceneJson(draft);
    dirty = false;
    seenGeneration = audioProcessor.getRoomView().generation;
    applyDraftToControls();
    noteText = "Room generated.";
    updateStatus();
}

juce::Result GeneratorPanel::exportTo(const juce::File& file)
{
    commitPendingEdits();
    errorText.clear();
    noteText.clear();
    const auto document = documentToStore(nullptr, nullptr);
    if (const auto check = checkDocument(document); check.failed())
    {
        errorText = check.getErrorMessage();
        updateStatus();
        return check;
    }
    const auto json = nowave::writeSceneJson(document);
    if (file == juce::File() || !file.replaceWithData(json.data(), json.size()))
    {
        errorText = "The file could not be written.";
        updateStatus();
        return juce::Result::fail(errorText);
    }
    noteText = "Scene exported.";
    updateStatus();
    return juce::Result::ok();
}

void GeneratorPanel::exportWithChooser()
{
    const auto name = juce::File::createLegalFileName(fromStd(draft.name).trim());
    const auto start = juce::File::getSpecialLocation(juce::File::userDocumentsDirectory)
                           .getChildFile((name.isEmpty() ? juce::String("scene") : name) + ".json");
    fileChooser = std::make_unique<juce::FileChooser>("Export scene as JSON", start, "*.json");
    fileChooser->launchAsync(juce::FileBrowserComponent::saveMode | juce::FileBrowserComponent::canSelectFiles
                                 | juce::FileBrowserComponent::warnAboutOverwriting,
                             [safe = juce::Component::SafePointer<GeneratorPanel>(this)](const juce::FileChooser& chooser)
                             {
                                 auto file = chooser.getResult();
                                 if (file == juce::File() || safe.getComponent() == nullptr)
                                     return;
                                 if (!file.hasFileExtension("json"))
                                     file = file.withFileExtension("json");
                                 safe->exportTo(file);
                             });
}
} // namespace nowave
