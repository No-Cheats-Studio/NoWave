// Generator side panel (phase-5 plan P5-09, Q21, label generator): prefill, edit, generate, export,
// the furniture confirmation (P5-Q5), limits, layout at the dock width, keyboard and accessibility,
// and the picture set [.ui-gallery][generator] (entwurf/generator-*.png). The panel adds no parameter
// (Q21): the parameter list is compared before and after every action.

#include "PluginEditor.h"
#include "PluginProcessor.h"
#include "PluginTestSupport.h"
#include "ui/EditorLayout.h"
#include "ui/GeneratorPanel.h"
#include "ui/IconButton.h"
#include "ui/MaterialCatalog.h"
#include "ui/NoCheatsLookAndFeel.h"
#include "ui/Palette.h"
#include "ui/SidePanelHost.h"

#include <nowave/generator/FurnitureCatalog.h>
#include <nowave/generator/GeneratorLimits.h>
#include <nowave/generator/RoomPresets.h>
#include <nowave/generator/SceneJson.h>
#include <nowave/material/MaterialLibrary.h>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <array>
#include <filesystem>
#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace
{
using nowave::GeneratorPanel;

/** The panel on a processor (CPU device) and a catalogue without a user folder. */
struct PanelFixture
{
    explicit PanelFixture(bool studioRoom = true)
    {
        processor.setDevice(nowave::DeviceId::cpu());
        if (studioRoom)
            REQUIRE(processor.loadRoomPreset(nowave::RoomPresetId::Studio).wasOk());
        panel = std::make_unique<GeneratorPanel>(processor, catalog);
        panel->setSize(339, 700);
    }

    template <class T>
    T& control(const juce::String& id)
    {
        auto* found = dynamic_cast<T*>(panel->findControl(id));
        INFO(id);
        REQUIRE(found != nullptr);
        return *found;
    }
    juce::TextEditor& text(const juce::String& id) { return control<juce::TextEditor>(id); }
    juce::ComboBox& combo(const juce::String& id) { return control<juce::ComboBox>(id); }
    juce::Button& button(const juce::String& id) { return control<juce::Button>(id); }
    juce::Slider& slider(const juce::String& id) { return control<juce::Slider>(id); }

    /** Types into a field and takes it with Return (the keyboard path of every number and the name). */
    void type(const juce::String& id, const juce::String& value)
    {
        auto& field = text(id);
        field.setText(value, false);
        REQUIRE(static_cast<bool>(field.onReturnKey));
        field.onReturnKey();
    }

    /** A click as the user makes it: a switch toggles (and tells its listener), any other button runs its action. */
    void click(const juce::String& id)
    {
        auto& b = button(id);
        if (b.getClickingTogglesState())
            b.setToggleState(!b.getToggleState(), juce::sendNotificationSync);
        else if (b.onClick)
            b.onClick();
    }

    void choose(const juce::String& id, const juce::String& itemText)
    {
        auto& box = combo(id);
        for (int i = 0; i < box.getNumItems(); ++i)
            if (box.getItemText(i) == itemText && box.getItemId(i) > 0)
            {
                box.setSelectedItemIndex(i, juce::sendNotificationSync);
                return;
            }
        FAIL("no item " << itemText);
    }

    std::vector<juce::String> parameterIds() const
    {
        std::vector<juce::String> ids;
        for (auto* parameter : processor.getParameters())
            if (auto* withId = dynamic_cast<juce::AudioProcessorParameterWithID*>(parameter))
                ids.push_back(withId->getParameterID());
        return ids;
    }

    nowave::SceneDocument roomScene() const
    {
        const auto view = processor.getRoomView();
        REQUIRE(view.scene != nullptr);
        return *view.scene;
    }

    NoWaveAudioProcessor processor;
    nowave::MaterialCatalog catalog { std::filesystem::path() };
    std::unique_ptr<GeneratorPanel> panel;
};

nowave::SceneDocument studioDocument()
{
    const auto studio = nowave::RoomPresets::sceneDocument(nowave::RoomPresetId::Studio);
    REQUIRE(studio.ok());
    return *studio.value;
}

std::string json(const nowave::SceneDocument& document)
{
    return nowave::writeSceneJson(document);
}

std::string fileBytes(const juce::File& file)
{
    juce::MemoryBlock block;
    REQUIRE(file.loadFileAsData(block));
    return std::string(static_cast<const char*>(block.getData()), block.getSize());
}

juce::File scratchFolder()
{
    const auto folder = juce::File::getSpecialLocation(juce::File::tempDirectory).getChildFile("nowave_p509_generator");
    folder.deleteRecursively();
    REQUIRE(folder.createDirectory());
    return folder;
}

std::string materialName(const std::string& id)
{
    const auto* material = nowave::MaterialLibrary::builtIn().find(id);
    REQUIRE(material != nullptr);
    return material->name;
}

/** Every control that takes a click or a key inside `parent` (the controls are leaves). */
void collectControls(juce::Component& parent, std::vector<juce::Component*>& out)
{
    for (auto* child : parent.getChildren())
    {
        if (!child->isVisible())
            continue;
        if (dynamic_cast<juce::TextEditor*>(child) != nullptr || dynamic_cast<juce::ComboBox*>(child) != nullptr
            || dynamic_cast<juce::Button*>(child) != nullptr || dynamic_cast<juce::Slider*>(child) != nullptr)
            out.push_back(child);
        else
            collectControls(*child, out);
    }
}

juce::Viewport& viewportOf(GeneratorPanel& panel)
{
    auto* viewport = dynamic_cast<juce::Viewport*>(panel.getChildComponent(0));
    REQUIRE(viewport != nullptr);
    return *viewport;
}
} // namespace

// === Q21 and prefill ======================================================================================

TEST_CASE("Generator panel: adds no parameter and builds and exports without touching them (Q21)",
          "[plugin][generator]")
{
    PanelFixture f;
    const auto before = f.parameterIds();
    f.type("width", "7");
    f.panel->generate();
    CHECK(f.panel->getStatusText() == "Room generated.");
    const auto folder = scratchFolder();
    CHECK(f.panel->exportTo(folder.getChildFile("a.json")).wasOk());
    f.panel.reset();
    CHECK(f.parameterIds() == before);
    folder.deleteRecursively();
}

TEST_CASE("Generator panel: prefilled from the room's scene, else from the studio preset", "[plugin][generator]")
{
    SECTION("no room: the studio preset, field by field")
    {
        PanelFixture f(false);
        const auto studio = studioDocument();
        CHECK(json(f.panel->getDraft()) == json(studio));
        CHECK_FALSE(f.panel->hasUnsavedChanges());
        CHECK(f.panel->getStatusText().isEmpty());
        CHECK_FALSE(f.panel->isStatusError());

        CHECK(f.text("name").getText() == "Treated Studio");
        CHECK(f.text("width").getText() == "6");
        CHECK(f.text("length").getText() == "5.5");
        CHECK(f.text("height").getText() == "3");
        CHECK(f.text("seed").getText() == "11");
        CHECK(f.text("plan.walls").getText() == "4");
        CHECK(f.text("plan.rotation").getText() == "0");
        CHECK(f.text("patch").getText() == "0.5");
        CHECK(f.button("furnish.enabled").getToggleState());
        CHECK(f.combo("furnish.style").getText() == "Studio");
        CHECK(f.slider("furnish.density").getValue() == Catch::Approx(0.6).margin(1e-6));
        CHECK(f.text("furnish.seed").getText() == "7");

        const auto check = [&](const char* surface, const std::vector<nowave::MaterialShare>& shares)
        {
            for (std::size_t i = 0; i < shares.size(); ++i)
            {
                const auto id = juce::String(surface) + "." + juce::String(static_cast<int>(i));
                INFO(id);
                CHECK(f.combo(id + ".material").getText().toStdString() == materialName(shares[i].materialId));
                CHECK(f.button(id + ".fill").getToggleState() == shares[i].fill);
                CHECK(f.text(id + ".percent").isEnabled() == !shares[i].fill);
            }
            CHECK(f.panel->findControl(juce::String(surface) + "." + juce::String(static_cast<int>(shares.size())) + ".material")
                  == nullptr);
        };
        check("walls", studio.room.walls);
        check("floor", studio.room.floor);
        check("ceiling", studio.room.ceiling);
        CHECK(f.text("walls.0.percent").getText() == "8.3");
        CHECK(f.text("walls.3.percent").getText() == "59.53"); // the fill share shows what is left (100 - 8.3 - 15.5 - 16.67)
    }

    SECTION("a room without a document (a mesh): the studio preset")
    {
        PanelFixture f(false);
        f.processor.setRoomMesh(nowave::RoomPresets::createMesh(nowave::RoomPresetId::ConcertHall), "preset", "concert_hall");
        REQUIRE(f.processor.getRoomView().scene == nullptr);
        f.panel->reloadFromRoom();
        CHECK(json(f.panel->getDraft()) == json(studioDocument()));
    }

    SECTION("a scene or preset room: its own document")
    {
        PanelFixture f(false);
        REQUIRE(f.processor.loadRoomPreset(nowave::RoomPresetId::ConcertHall).wasOk());
        f.panel->reloadFromRoom();
        CHECK(json(f.panel->getDraft()) == json(f.roomScene()));
        CHECK(f.panel->getDraft().name != "Treated Studio");
        CHECK_FALSE(f.panel->hasUnsavedChanges());
    }
}

// === Generate ===============================================================================================

TEST_CASE("Generator panel: Generate builds the document from the fields", "[plugin][generator]")
{
    PanelFixture f;
    const auto generation = f.processor.getRoomView().generation;

    f.type("name", "  P509 room ");
    f.type("seed", "99");
    f.type("width", "7.5");
    f.type("length", "8,25"); // a decimal comma works too
    f.type("height", "3.5");
    f.type("plan.walls", "6");
    f.type("plan.rotation", "15");
    f.type("patch", "0.75");
    f.choose("furnish.style", "Concert");
    f.slider("furnish.density").setValue(0.3, juce::sendNotificationSync);
    f.type("furnish.seed", "5");
    f.type("walls.0.percent", "12.5");
    CHECK(f.panel->hasUnsavedChanges());
    CHECK(f.panel->getStatusText() == "Unsaved changes");
    CHECK(f.processor.getRoomView().generation == generation); // nothing is applied before "Generate"

    f.panel->generate();
    CHECK(f.panel->getStatusText() == "Room generated.");
    CHECK_FALSE(f.panel->isStatusError());
    CHECK_FALSE(f.panel->hasUnsavedChanges());

    const auto view = f.processor.getRoomView();
    REQUIRE(view.scene != nullptr);
    CHECK(view.generation != generation);
    CHECK(view.block == nowave::RoomEditBlock::none);
    const auto& scene = *view.scene;
    CHECK(scene.name == "P509 room"); // trimmed
    CHECK(scene.room.seed == 99u);
    CHECK(scene.room.width == 7.5f);
    CHECK(scene.room.length == 8.25f);
    CHECK(scene.room.height == 3.5f);
    CHECK(scene.room.floorPlan.walls == 6);
    CHECK(scene.room.floorPlan.rotationDegrees == 15.0f);
    CHECK(scene.room.patchSizeM == 0.75f);
    CHECK(scene.furnishing.style == "concert");
    CHECK(scene.furnishing.density == Catch::Approx(0.3f).margin(1e-6));
    CHECK(scene.furnishing.seed == 5u);
    CHECK(scene.room.walls[0].percent == 12.5f);
    CHECK(json(scene) == json(f.panel->getDraft()));
    REQUIRE(view.mesh != nullptr);

    // The next edit takes the note away.
    f.type("width", "7");
    CHECK(f.panel->getStatusText() == "Unsaved changes");
}

TEST_CASE("Generator panel: a share keeps its placement rule and everything else that was not edited (R3-N2)",
          "[plugin][generator]")
{
    PanelFixture f;
    auto expected = studioDocument();
    REQUIRE(expected.room.walls[0].placement.has_value());
    REQUIRE(expected.room.walls[1].placement.has_value());

    f.type("walls.0.percent", "12");
    expected.room.walls[0].percent = 12.0f;
    auto& other = f.combo("walls.1.material");
    for (int i = 0; i < other.getNumItems(); ++i)
        if (other.getItemId(i) > 0 && other.getItemText(i).toStdString() != materialName(expected.room.walls[1].materialId))
        {
            const auto& choice = nowave::MaterialLibrary::builtIn();
            for (std::size_t m = 0; m < choice.size(); ++m)
                if (choice.at(m).name == other.getItemText(i).toStdString())
                    expected.room.walls[1].materialId = choice.at(m).id;
            other.setSelectedItemIndex(i, juce::sendNotificationSync);
            break;
        }
    REQUIRE(expected.room.walls[1].materialId != studioDocument().room.walls[1].materialId);

    f.panel->generate();
    const auto after = f.roomScene();
    CHECK(json(after) == json(expected));
    REQUIRE(after.room.walls[1].placement.has_value());
    CHECK(after.room.walls[1].placement->rule == studioDocument().room.walls[1].placement->rule);
    CHECK(after.room.walls[1].placement->walls == studioDocument().room.walls[1].placement->walls);
    CHECK(after.room.floor[0].placement.has_value() == studioDocument().room.floor[0].placement.has_value());
}

TEST_CASE("Generator panel: numbers are clamped to their limits and bad text goes back", "[plugin][generator]")
{
    PanelFixture f;
    f.type("width", "500");
    CHECK(f.text("width").getText() == "100");
    CHECK(f.panel->getDraft().room.width == nowave::kMaxRoomWidthM);
    f.type("width", "0.2");
    CHECK(f.text("width").getText() == "1");
    f.type("width", "2.346");
    CHECK(f.text("width").getText() == "2.35");
    f.type("height", "1");
    CHECK(f.panel->getDraft().room.height == nowave::kMinRoomHeightM);
    f.type("plan.walls", "99");
    CHECK(f.panel->getDraft().room.floorPlan.walls == nowave::kMaxFloorPlanWalls);
    f.type("plan.walls", "2");
    CHECK(f.panel->getDraft().room.floorPlan.walls == nowave::kMinFloorPlanWalls);
    f.type("plan.rotation", "-999");
    CHECK(f.panel->getDraft().room.floorPlan.rotationDegrees == -nowave::kMaxFloorPlanRotationDegrees);
    f.type("patch", "100");
    CHECK(f.panel->getDraft().room.patchSizeM == nowave::kMaxPatchSizeM);
    f.type("seed", "4294967296");
    CHECK(f.panel->getDraft().room.seed == 4294967295u);
    f.type("walls.0.percent", "150");
    CHECK(f.panel->getDraft().room.walls[0].percent == nowave::kMaxSharePercent);

    const auto good = f.panel->getDraft().room.length;
    f.text("length").setText("abc", false); // letters are not accepted by the field (nothing is left) ...
    f.text("length").onReturnKey();
    f.text("length").setText(".", false);   // ... and a dot alone is no number
    f.text("length").onReturnKey();
    CHECK(f.panel->getDraft().room.length == good);
    CHECK(f.text("length").getText() == "5.5");
}

TEST_CASE("Generator panel: Up and Down change a number, Esc is passed on", "[plugin][generator]")
{
    PanelFixture f;
    auto& width = f.text("width");
    CHECK(width.keyPressed(juce::KeyPress(juce::KeyPress::upKey)));
    CHECK(width.getText() == "6.1");
    CHECK(f.panel->getDraft().room.width == 6.1f);
    CHECK(width.keyPressed(juce::KeyPress(juce::KeyPress::downKey, juce::ModifierKeys::shiftModifier, 0)));
    CHECK(width.getText() == "5.1"); // Shift: ten steps
    CHECK(f.panel->hasUnsavedChanges());
    // The dock closes the panel on Esc: the field does not swallow it.
    CHECK_FALSE(width.keyPressed(juce::KeyPress(juce::KeyPress::escapeKey)));
}

TEST_CASE("Generator panel: a share list over 100 percent is refused with a short text, the room stays",
          "[plugin][generator]")
{
    PanelFixture f;
    const auto generation = f.processor.getRoomView().generation;
    const auto parameters = f.parameterIds();
    f.type("walls.0.percent", "90");
    f.type("walls.1.percent", "50");
    f.panel->generate();
    CHECK(f.panel->isStatusError());
    const auto message = f.panel->getStatusText();
    INFO(message);
    CHECK(message.isNotEmpty());
    CHECK(message.startsWith("Walls: The shares add up")); // a sentence about the surface, no JSON pointer
    CHECK_FALSE(message.contains("/room"));
    for (const char* forbidden : { ":\\", ":/", ".json", "\\\\" })
        CHECK_FALSE(message.contains(forbidden));
    CHECK(f.processor.getRoomView().generation == generation);
    CHECK(f.panel->hasUnsavedChanges());
    CHECK(f.parameterIds() == parameters);

    // The next edit clears the error; putting the shares right generates.
    f.type("walls.1.percent", "5");
    CHECK_FALSE(f.panel->isStatusError());
    f.type("walls.0.percent", "20");
    f.panel->generate();
    CHECK(f.panel->getStatusText() == "Room generated.");

    // A name is required.
    f.type("name", "   ");
    f.panel->generate();
    CHECK(f.panel->isStatusError());
    CHECK(f.panel->getStatusText() == "Enter a name for the scene.");
}

TEST_CASE("Generator panel: the share lists - add, remove, one fill, a surface needs a material", "[plugin][generator]")
{
    PanelFixture f;
    const auto rows = [&](const char* surface)
    {
        int n = 0;
        while (f.panel->findControl(juce::String(surface) + "." + juce::String(n) + ".material") != nullptr)
            ++n;
        return n;
    };

    SECTION("fill moves to the share that is switched on")
    {
        CHECK(f.button("walls.3.fill").getToggleState());
        f.click("walls.0.fill");
        CHECK(f.button("walls.0.fill").getToggleState());
        CHECK_FALSE(f.button("walls.3.fill").getToggleState());
        CHECK_FALSE(f.text("walls.0.percent").isEnabled());
        CHECK(f.text("walls.3.percent").isEnabled());
        int fills = 0;
        for (const auto& share : f.panel->getDraft().room.walls)
            fills += share.fill ? 1 : 0;
        CHECK(fills == 1);
        CHECK(f.panel->hasUnsavedChanges());
    }

    SECTION("add and remove")
    {
        const int count = rows("floor");
        f.click("floor.add");
        CHECK(rows("floor") == count + 1);
        CHECK(f.panel->getDraft().room.floor.size() == static_cast<std::size_t>(count + 1));
        CHECK(f.panel->hasUnsavedChanges());
        f.click(juce::String("floor.") + juce::String(count) + ".remove");
        CHECK(rows("floor") == count);
        CHECK_FALSE(f.panel->hasUnsavedChanges()); // back to the document it started from
    }

    SECTION("at most 16 shares")
    {
        while (rows("ceiling") < static_cast<int>(nowave::kMaxSharesPerSurface))
            f.click("ceiling.add");
        CHECK_FALSE(f.button("ceiling.add").isEnabled());
        f.click("ceiling.0.remove");
        CHECK(f.button("ceiling.add").isEnabled());
    }

    SECTION("a surface without a material does not generate")
    {
        while (rows("floor") > 0)
            f.click("floor.0.remove");
        f.panel->generate();
        CHECK(f.panel->isStatusError());
        CHECK_FALSE(f.panel->getStatusText().contains(":\\"));
    }

    SECTION("the total of a surface follows the shares and turns red above 100")
    {
        auto& total = f.control<juce::Label>("walls.total");
        CHECK(total.getText() == "100 %"); // a fill share takes the rest
        CHECK(total.findColour(juce::Label::textColourId) == juce::Colour(nowave::token::textSecondary));
        f.type("walls.0.percent", "60");
        f.type("walls.1.percent", "30"); // with the 16.67 % of the third share: 106.67 %
        CHECK(total.getText() == "106.67 %");
        CHECK(total.findColour(juce::Label::textColourId) == juce::Colour(nowave::token::danger));
        CHECK(f.text("walls.3.percent").getText() == "0"); // nothing is left for the fill share
        f.type("walls.1.percent", "5");
        CHECK(total.getText() == "100 %");
        CHECK(total.findColour(juce::Label::textColourId) == juce::Colour(nowave::token::textSecondary));
        CHECK(f.text("walls.3.percent").getText() == "18.33"); // what is left
        CHECK(f.control<juce::Label>("floor.total").getText() == "100 %");
    }
}

// === Export =================================================================================================

TEST_CASE("Generator panel: Export writes writeSceneJson of the document Generate would store", "[plugin][generator]")
{
    PanelFixture f;
    const auto folder = scratchFolder();

    SECTION("unchanged: the room's document byte for byte")
    {
        const auto file = folder.getChildFile("studio.json");
        REQUIRE(f.panel->exportTo(file).wasOk());
        CHECK(fileBytes(file) == json(f.roomScene()));
        CHECK(f.panel->getStatusText() == "Scene exported.");
        CHECK_FALSE(f.panel->isStatusError());
    }

    SECTION("edited: the same bytes Generate stores")
    {
        f.type("width", "7.5");
        f.type("name", "Exported room");
        const auto file = folder.getChildFile("edited.json");
        REQUIRE(f.panel->exportTo(file).wasOk());
        auto expected = studioDocument();
        expected.room.width = 7.5f;
        expected.name = "Exported room";
        CHECK(fileBytes(file) == json(expected));
        CHECK(f.processor.getRoomView().scene->room.width == 6.0f); // export does not change the room
        f.panel->generate();
        CHECK(fileBytes(file) == json(f.roomScene()));
        // The file is a scene file: it reads again (parseSceneJson, as "Open..." does).
        CHECK(nowave::parseSceneJson(fileBytes(file)).ok());
    }

    SECTION("an existing file is replaced")
    {
        const auto file = folder.getChildFile("old.json");
        REQUIRE(file.replaceWithText("old content that is longer than nothing"));
        REQUIRE(f.panel->exportTo(file).wasOk());
        CHECK(fileBytes(file) == json(f.roomScene()));
    }

    SECTION("a file that cannot be written: a short text without the path")
    {
        const auto file = folder.getChildFile("no_such_folder_p509").getChildFile("x.json");
        const auto result = f.panel->exportTo(file);
        CHECK(result.failed());
        CHECK(result.getErrorMessage() == "The file could not be written.");
        CHECK(f.panel->isStatusError());
        CHECK(f.panel->getStatusText() == "The file could not be written.");
        CHECK_FALSE(f.panel->getStatusText().contains("no_such_folder_p509"));
        CHECK(f.panel->exportTo(juce::File()).failed());
    }

    SECTION("an invalid document is not written")
    {
        f.type("name", "");
        const auto file = folder.getChildFile("invalid.json");
        CHECK(f.panel->exportTo(file).failed());
        CHECK_FALSE(file.exists());
        CHECK(f.panel->isStatusError());
    }
    folder.deleteRecursively();
}

// === Furniture changes (P5-Q5) ===============================================================================

TEST_CASE("Generator panel: generating again asks before furniture changes are dropped (P5-Q5)", "[plugin][generator]")
{
    PanelFixture f;
    {
        const auto view = f.processor.getRoomView();
        REQUIRE(view.furniture != nullptr);
        REQUIRE_FALSE(view.furniture->empty());
        nowave::RoomEdit edit;
        edit.kind = nowave::RoomEdit::Kind::Move;
        edit.id = view.furniture->front().id;
        edit.transform = view.furniture->front().transform;
        edit.transform.position.x += 0.2f;
        REQUIRE(f.processor.editRoom(edit).wasOk());
    }
    f.panel->refresh(); // no edits in the panel: it follows the room
    REQUIRE(f.processor.getRoomView().scene->overrides.size() == 1u);
    REQUIRE(f.panel->getDraft().overrides.size() == 1u);
    CHECK_FALSE(f.panel->hasUnsavedChanges());

    int asked = 0;
    juce::String question;
    std::function<void(bool)> pending;
    f.panel->setConfirmFunction(
        [&](const juce::String& message, std::function<void(bool)> answer)
        {
            ++asked;
            question = message;
            pending = std::move(answer);
        });
    const auto generation = f.processor.getRoomView().generation;

    SECTION("the name alone keeps the changes and asks nothing")
    {
        f.type("name", "Renamed");
        f.panel->generate();
        CHECK(asked == 0);
        const auto scene = f.roomScene();
        CHECK(scene.name == "Renamed");
        CHECK(scene.overrides.size() == 1u);
        CHECK(f.panel->getStatusText() == "Room generated.");
    }

    SECTION("other settings ask; Cancel leaves everything as it was; Generate drops the changes")
    {
        f.type("width", "7");
        f.panel->generate();
        CHECK(asked == 1);
        CHECK(question.isNotEmpty());
        CHECK(question.contains("1 furniture change"));
        CHECK_FALSE(question.contains(":\\"));
        CHECK(f.processor.getRoomView().generation == generation); // nothing happens before the answer

        pending(false);
        CHECK(f.processor.getRoomView().generation == generation);
        CHECK(f.roomScene().overrides.size() == 1u);
        CHECK(f.roomScene().room.width == 6.0f);
        CHECK(f.panel->hasUnsavedChanges()); // the edit is still there

        f.panel->generate();
        CHECK(asked == 2);
        pending(true);
        const auto scene = f.roomScene();
        CHECK(scene.room.width == 7.0f);
        CHECK(scene.overrides.empty());
        CHECK(scene.added.empty());
        CHECK(f.panel->getStatusText() == "Room generated.");
        CHECK_FALSE(f.panel->hasUnsavedChanges());

        // No changes left: the next generate asks nothing.
        f.type("width", "7.5");
        f.panel->generate();
        CHECK(asked == 2);
        CHECK(f.roomScene().room.width == 7.5f);
    }

    SECTION("an answer that comes after the panel is gone does nothing")
    {
        f.type("width", "7");
        f.panel->generate();
        REQUIRE(asked == 1);
        f.panel.reset();
        pending(true);
        CHECK(f.processor.getRoomView().generation == generation);
        CHECK(f.roomScene().room.width == 6.0f);
    }

    SECTION("a question that is answered at once")
    {
        f.panel->setConfirmFunction([&](const juce::String&, std::function<void(bool)> answer) { ++asked; answer(true); });
        f.type("length", "9");
        f.panel->generate();
        CHECK(asked == 1);
        CHECK(f.roomScene().room.length == 9.0f);
        CHECK(f.roomScene().overrides.empty());
    }

    SECTION("furniture the viewport moved after the panel took its draft is not lost by a rename")
    {
        const auto view = f.processor.getRoomView();
        nowave::RoomEdit edit;
        edit.kind = nowave::RoomEdit::Kind::Move;
        edit.id = (*view.furniture)[1].id;
        edit.transform = (*view.furniture)[1].transform;
        edit.transform.position.z -= 0.3f;
        REQUIRE(f.processor.editRoom(edit).wasOk());
        REQUIRE(f.processor.getRoomView().scene->overrides.size() == 2u);
        f.type("name", "Renamed again"); // edited, so the panel did not follow the room
        f.panel->generate();
        CHECK(asked == 0);
        CHECK(f.roomScene().overrides.size() == 2u);
    }
}

TEST_CASE("Generator panel: generating over a room opened from a file asks once (P5-14)", "[plugin][generator]")
{
    PanelFixture f(false);
    f.processor.setRoomMesh(nowave::RoomPresets::createMesh(nowave::RoomPresetId::Studio), "file", "room.obj");
    f.panel->reloadFromRoom();
    REQUIRE(f.processor.getRoomView().block == nowave::RoomEditBlock::roomFile);
    const auto generation = f.processor.getRoomView().generation;

    int asked = 0;
    juce::String question;
    std::function<void(bool)> pending;
    f.panel->setConfirmFunction(
        [&](const juce::String& message, std::function<void(bool)> answer)
        {
            ++asked;
            question = message;
            pending = std::move(answer);
        });

    f.panel->generate();
    REQUIRE(asked == 1);
    CHECK(question.contains("room you opened from a file"));
    CHECK_FALSE(question.contains(":\\"));
    CHECK_FALSE(question.contains("room.obj")); // no file name or path in the question
    CHECK(f.processor.getRoomView().generation == generation); // nothing happens before the answer

    pending(false); // Cancel: the file room stays
    CHECK(f.processor.getRoomView().generation == generation);
    CHECK(f.processor.getRoomView().block == nowave::RoomEditBlock::roomFile);

    f.panel->generate(); // asks again after a Cancel
    REQUIRE(asked == 2);
    pending(true);
    CHECK(f.processor.getRoomView().block == nowave::RoomEditBlock::none); // now a generated scene
    CHECK(f.processor.getRoomView().generation != generation);
    CHECK(f.panel->getStatusText() == "Room generated.");

    f.type("width", "7"); // once: the room is a scene now, generating asks nothing
    f.panel->generate();
    CHECK(asked == 2);
    CHECK(f.roomScene().room.width == 7.0f);
}

// === Unsaved changes and following the room =================================================================

TEST_CASE("Generator panel: unsaved changes follow the edits", "[plugin][generator]")
{
    PanelFixture f;
    CHECK_FALSE(f.panel->hasUnsavedChanges());
    f.type("width", "7");
    CHECK(f.panel->hasUnsavedChanges());
    CHECK(f.panel->getStatusText() == "Unsaved changes");
    f.type("width", "6");
    CHECK_FALSE(f.panel->hasUnsavedChanges()); // back to the same document
    CHECK(f.panel->getStatusText().isEmpty());
    f.slider("furnish.density").setValue(0.2, juce::sendNotificationSync);
    CHECK(f.panel->hasUnsavedChanges());
    f.panel->reloadFromRoom();
    CHECK_FALSE(f.panel->hasUnsavedChanges());
    CHECK(f.slider("furnish.density").getValue() == Catch::Approx(0.6).margin(1e-6));
}

TEST_CASE("Generator panel: without edits it follows the room, with edits it keeps them", "[plugin][generator]")
{
    PanelFixture f;
    SECTION("no edits")
    {
        REQUIRE(f.processor.loadRoomPreset(nowave::RoomPresetId::ConcertHall).wasOk());
        f.panel->refresh();
        CHECK(json(f.panel->getDraft()) == json(f.roomScene()));
        CHECK(f.text("name").getText().toStdString() == f.roomScene().name);
    }
    SECTION("edits stay until the user drops them")
    {
        f.type("width", "7");
        REQUIRE(f.processor.loadRoomPreset(nowave::RoomPresetId::ConcertHall).wasOk());
        f.panel->refresh();
        CHECK(f.panel->getDraft().room.width == 7.0f);
        CHECK(f.panel->getDraft().name == "Treated Studio");
        f.panel->reloadFromRoom();
        CHECK(json(f.panel->getDraft()) == json(f.roomScene()));
    }
}

TEST_CASE("Generator panel: materials of the scene are offered and embedded again", "[plugin][generator]")
{
    PanelFixture f(false);
    auto document = studioDocument();
    auto custom = *nowave::MaterialLibrary::builtIn().find("brick_rough");
    custom.id = "p509_custom";
    custom.name = "P509 custom";
    custom.provenance = nowave::Provenance::User;
    document.materials.push_back(custom);
    document.room.walls.back().materialId = "p509_custom";
    REQUIRE(f.processor.setRoomScene(document).wasOk());
    f.panel->reloadFromRoom();

    CHECK(f.combo("walls.3.material").getText() == "P509 custom");
    bool offered = false;
    for (int i = 0; i < f.combo("walls.0.material").getNumItems(); ++i)
        offered = offered || f.combo("walls.0.material").getItemText(i) == "P509 custom";
    CHECK(offered);
    CHECK_FALSE(f.panel->hasUnsavedChanges());

    f.type("width", "6.5");
    f.panel->generate();
    const auto scene = f.roomScene();
    CHECK(scene.room.width == 6.5f);
    REQUIRE(scene.materials.size() == 1u);
    CHECK(scene.materials[0].id == "p509_custom");
    CHECK(scene.room.walls.back().materialId == "p509_custom");
}

// === Layout, keyboard, accessibility ======================================================================

TEST_CASE("Generator panel: every control fits the dock width, nothing overlaps, the footer stays visible",
          "[plugin][generator]")
{
    PanelFixture f;
    for (const int width : { nowave::layout::kPanelWidth - 1, nowave::layout::kPanelWidth })
        for (const int height : { 1040, 680, 520, 300 })
        {
            INFO(width << "x" << height);
            f.panel->setSize(width, height);
            auto& viewport = viewportOf(*f.panel);
            auto* content = viewport.getViewedComponent();
            REQUIRE(content != nullptr);

            // No horizontal overflow: the content is no wider than the viewport, no horizontal scroll bar.
            CHECK(content->getWidth() <= viewport.getWidth());
            CHECK_FALSE(viewport.getHorizontalScrollBar().isVisible());

            std::vector<juce::Component*> controls;
            collectControls(*content, controls);
            CHECK(controls.size() > 30);
            std::vector<juce::Rectangle<int>> rects;
            for (auto* control : controls)
            {
                const auto area = content->getLocalArea(control, control->getLocalBounds());
                INFO(control->getComponentID());
                CHECK(area.getX() >= 0);
                CHECK(area.getY() >= 0);
                CHECK(area.getRight() <= content->getWidth());
                CHECK(area.getBottom() <= content->getHeight());
                CHECK(area.getHeight() >= 24);
                CHECK(area.getWidth() >= 24);
                for (const auto& other : rects)
                    CHECK_FALSE(area.intersects(other));
                rects.push_back(area);
            }

            // The footer: both buttons and the status line lie inside the panel and below the scroll area.
            auto& generate = f.button("generate");
            auto& exportButton = f.button("export");
            const auto bounds = f.panel->getLocalBounds();
            CHECK(bounds.contains(generate.getBounds()));
            CHECK(bounds.contains(exportButton.getBounds()));
            CHECK(bounds.contains(f.panel->findControl("status")->getBounds()));
            CHECK_FALSE(generate.getBounds().intersects(exportButton.getBounds()));
            CHECK(generate.getY() >= viewport.getBottom());
            CHECK(generate.getWidth() >= 120);
            CHECK(exportButton.getWidth() >= 100);
            CHECK(generate.getHeight() >= 24);
            CHECK(viewport.getHeight() + 80 <= height); // the footer is fixed, the rest scrolls
        }
}

TEST_CASE("Generator panel: Tab goes through the fields in reading order to the buttons", "[plugin][generator]")
{
    PanelFixture f;
    std::unique_ptr<juce::ComponentTraverser> traverser(f.panel->createFocusTraverser());
    REQUIRE(traverser != nullptr);
    std::vector<juce::String> order;
    auto* current = f.panel->findControl("name");
    REQUIRE(current != nullptr);
    order.push_back(current->getComponentID());
    for (int i = 0; i < 400; ++i)
    {
        current = traverser->getNextComponent(current);
        if (current == nullptr)
            break;
        // A text editor holds an inner component; only the controls with an id count.
        if (current->getComponentID().isEmpty())
            continue;
        if (std::find(order.begin(), order.end(), current->getComponentID()) != order.end())
            break;
        order.push_back(current->getComponentID());
    }
    const auto index = [&](const char* id)
    {
        const auto at = std::find(order.begin(), order.end(), juce::String(id));
        INFO(id);
        REQUIRE(at != order.end());
        return static_cast<int>(at - order.begin());
    };
    CHECK(index("name") < index("seed"));
    CHECK(index("seed") < index("width"));
    CHECK(index("width") < index("length"));
    CHECK(index("length") < index("height"));
    CHECK(index("height") < index("plan.walls"));
    CHECK(index("patch") < index("walls.0.material"));
    CHECK(index("walls.0.material") < index("walls.0.percent"));
    CHECK(index("walls.0.percent") < index("walls.0.fill"));
    CHECK(index("walls.0.fill") < index("walls.0.remove"));
    CHECK(index("walls.add") < index("walls.0.material")); // the add button sits in the heading row
    CHECK(index("walls.3.remove") < index("floor.add"));
    CHECK(index("floor.add") < index("floor.0.material"));
    CHECK(index("ceiling.add") < index("furnish.enabled"));
    CHECK(index("furnish.enabled") < index("furnish.style"));
    CHECK(index("furnish.density") < index("generate"));
    CHECK(index("generate") < index("export"));
}

TEST_CASE("Generator panel: every control has a name, a click target of 24 px and the status line a role",
          "[plugin][generator]")
{
    PanelFixture f;
    f.panel->setSize(339, 1040);
    std::vector<juce::Component*> controls;
    collectControls(*f.panel, controls);
    REQUIRE(controls.size() > 30);
    for (auto* control : controls)
    {
        INFO(control->getComponentID() << " / " << control->getTitle());
        CHECK(control->getTitle().isNotEmpty());
        CHECK(control->getComponentID().isNotEmpty());
        CHECK(control->getHeight() >= 24);
        CHECK(control->getWidth() >= 24);
        CHECK(control->isAccessible());
    }
    // Every text field and button explains itself in a tooltip or its title.
    for (const char* id : { "width", "length", "height", "plan.walls", "plan.rotation", "patch", "seed", "furnish.seed" })
    {
        auto* field = dynamic_cast<juce::SettableTooltipClient*>(f.panel->findControl(id));
        REQUIRE(field != nullptr);
        CHECK(field->getTooltip().isNotEmpty());
    }
    CHECK(f.button("generate").getTooltip().isNotEmpty());
    CHECK(f.button("export").getTooltip().isNotEmpty());
}

// === Picture set (hidden): entwurf/generator-*.png ===========================================================

TEST_CASE("Generator panel gallery: the dock at 1920x1080, 1536x864, 1366x768 and 1280x720, states and the question",
          "[.ui-gallery][generator]")
{
    const auto tag = juce::SystemStats::getEnvironmentVariable("NOWAVE_GENERATOR_TAG", "nachher");
    struct Size
    {
        int width, height;
    };
    const std::array<Size, 4> sizes { { { 1920, 1080 }, { 1536, 864 }, { 1366, 768 }, { 1280, 720 } } };
    for (const auto& size : sizes)
    {
        const auto label = juce::String(size.width) + "x" + juce::String(size.height);
        INFO(label);
        {
            NoWaveAudioProcessor processor;
            processor.setDevice(nowave::DeviceId::cpu());
            REQUIRE(processor.loadRoomPreset(nowave::RoomPresetId::Studio).wasOk());
            NoWaveAudioProcessorEditor editor(processor);
            editor.setSize(size.width, size.height);
            editor.getSidePanels().openPanel("generator");
            CHECK(nowave::plugintest::writeSnapshot(editor, "generator-" + tag + "-editor-" + label) != juce::File());
        }
        {
            NoWaveAudioProcessor processor;
            processor.setDevice(nowave::DeviceId::cpu());
            REQUIRE(processor.loadRoomPreset(nowave::RoomPresetId::Studio).wasOk());
            nowave::MaterialCatalog catalog { std::filesystem::path() };
            juce::SharedResourcePointer<nowave::NoCheatsLookAndFeel> look;
            nowave::SidePanelHost host;
            auto panel = std::make_unique<GeneratorPanel>(processor, catalog);
            auto* raw = panel.get();
            host.addPanel("generator", "Generator", nowave::icons::generator(), std::move(panel));
            host.setLookAndFeel(&look.get());
            host.setSize(nowave::layout::kRailWidth + nowave::layout::kPanelWidth, size.height - nowave::layout::kTopBarHeight);
            host.openPanel("generator");
            CHECK(nowave::plugintest::writeSnapshot(host, "generator-" + tag + "-dock-" + label) != juce::File());

            if (size.height == 720)
            {
                auto& viewport = viewportOf(*raw);
                viewport.setViewPosition(0, viewport.getViewedComponent()->getHeight() - viewport.getViewHeight());
                CHECK(nowave::plugintest::writeSnapshot(host, "generator-" + tag + "-dock-scrolled-" + label) != juce::File());
                viewport.setViewPosition(0, 0);

                // Edited and refused: a total over 100 %, the error and the red total.
                auto* percent = dynamic_cast<juce::TextEditor*>(raw->findControl("walls.0.percent"));
                REQUIRE(percent != nullptr);
                percent->setText("90", false);
                percent->onReturnKey();
                auto* second = dynamic_cast<juce::TextEditor*>(raw->findControl("walls.1.percent"));
                second->setText("50", false);
                second->onReturnKey();
                CHECK(nowave::plugintest::writeSnapshot(host, "generator-" + tag + "-dock-unsaved-" + label) != juce::File());
                viewport.setViewPosition(0, 0);
                raw->generate();
                CHECK(raw->isStatusError());
                CHECK(nowave::plugintest::writeSnapshot(host, "generator-" + tag + "-dock-error-" + label) != juce::File());
            }
            host.setLookAndFeel(nullptr);
        }
    }

    // The question before furniture changes are dropped (P5-Q5), as the look and feel draws it.
    {
        juce::SharedResourcePointer<nowave::NoCheatsLookAndFeel> look;
        std::unique_ptr<juce::AlertWindow> window(look->createAlertWindow(
            "Replace furniture changes?", "Generating again drops your 3 furniture changes: the pieces get new ids.", "Generate",
            "Cancel", {}, juce::MessageBoxIconType::NoIcon, 2, nullptr));
        REQUIRE(window != nullptr);
        window->setLookAndFeel(&look.get());
        window->sendLookAndFeelChange();
        CHECK(nowave::plugintest::writeSnapshot(*window, "generator-" + tag + "-dialog") != juce::File());
        window->setLookAndFeel(nullptr);
    }
}
