// Material catalogue and material editor (phase-5 plan P5-10, Q11, label materialeditor). P5-01
// registered the file with the contract of the frozen catalogue interface (ui/MaterialCatalog.h);
// P5-10 adds the user folder, the scene materials, save, import, export, apply, the controls and the
// gallery [.ui-gallery] (entwurf/material-*.png). The user folder is always a temporary folder here,
// never the app data folder.

#include "PluginEditor.h"
#include "PluginProcessor.h"
#include "PluginTestSupport.h"
#include "ui/MaterialCatalog.h"
#include "ui/MaterialEditorPanel.h"
#include "ui/NoCheatsLookAndFeel.h"
#include "ui/Palette.h"
#include "ui/SidePanelHost.h"

#include <nowave/generator/RoomPresets.h>
#include <nowave/material/MaterialJson.h>
#include <nowave/material/MaterialLibrary.h>

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <functional>
#include <limits>
#include <map>
#include <string>
#include <vector>

namespace
{
/** A fresh temporary folder (not created), removed at the end of the scope. */
struct TempUserFolder
{
    juce::File folder;
    explicit TempUserFolder(const char* tag = "plain")
        : folder(juce::File::getSpecialLocation(juce::File::tempDirectory)
                     .getChildFile(juce::String("nowave_p510_") + tag))
    {
        folder.deleteRecursively();
    }
    ~TempUserFolder() { folder.deleteRecursively(); }
    std::filesystem::path path() const { return std::filesystem::path(folder.getFullPathName().toWideCharPointer()); }
    juce::File file(const juce::String& name) const { return folder.getChildFile(name); }
};

/** Sets NOWAVE_USER_DATA_DIR for the scope and clears it afterwards. */
struct ScopedUserDataDir
{
    explicit ScopedUserDataDir(const juce::String& value)
    {
#if JUCE_WINDOWS
        _putenv_s(nowave::kUserDataDirEnvironmentVariable, value.toRawUTF8());
#else
        setenv(nowave::kUserDataDirEnvironmentVariable, value.toRawUTF8(), 1);
#endif
    }
    ~ScopedUserDataDir()
    {
#if JUCE_WINDOWS
        _putenv_s(nowave::kUserDataDirEnvironmentVariable, "");
#else
        unsetenv(nowave::kUserDataDirEnvironmentVariable);
#endif
    }
};

/** A valid user material. */
nowave::MaterialDefinition userMaterial(const std::string& id, const std::string& name = "Test oak")
{
    nowave::MaterialDefinition material;
    material.id = id;
    material.name = name;
    material.materialClass = nowave::MaterialClass::WoodSolid;
    material.absorption = { 0.10f, 0.12f, 0.14f, 0.16f, 0.18f, 0.20f };
    material.scattering = { 0.05f, 0.06f, 0.07f, 0.08f, 0.09f, 0.10f };
    material.viewportStyle = nowave::SurfaceTexture::Wood;
    material.provenance = nowave::Provenance::User;
    return material;
}

bool near(double a, double b)
{
    return std::abs(a - b) < 1e-6;
}

std::string canonical(const nowave::MaterialDefinition& material)
{
    return nowave::writeMaterialJson(material);
}

/** JUCE's findChildWithID sees direct children only; the controls live in the scrolled body. */
juce::Component* findDeep(juce::Component& root, const char* id)
{
    for (auto* child : root.getChildren())
    {
        if (child->getComponentID() == id)
            return child;
        if (auto* found = findDeep(*child, id))
            return found;
    }
    return nullptr;
}

template <class T>
T& control(juce::Component& root, const char* id)
{
    auto* found = dynamic_cast<T*>(findDeep(root, id));
    REQUIRE(found != nullptr);
    return *found;
}

void setText(juce::TextEditor& editor, const juce::String& value)
{
    editor.setText(value, false);
    REQUIRE(static_cast<bool>(editor.onTextChange));
    editor.onTextChange(); // the callback of a typed change
}

void setSlider(juce::Component& root, const char* id, double value)
{
    control<juce::Slider>(root, id).setValue(value, juce::sendNotificationSync);
}

void setCombo(juce::Component& root, const char* id, int itemId)
{
    control<juce::ComboBox>(root, id).setSelectedId(itemId, juce::sendNotificationSync);
}

bool contains(const juce::String& message, const TempUserFolder& temp)
{
    return message.containsIgnoreCase("nowave_p510") || message.contains(":\\") || message.contains(":/")
           || message.containsIgnoreCase(temp.folder.getFileName());
}

juce::MemoryBlock stateOf(NoWaveAudioProcessor& processor)
{
    juce::MemoryBlock block;
    processor.getStateInformation(block);
    return block;
}

/** The built-in material the tests copy; its id, so that nothing depends on a particular material. */
const nowave::MaterialDefinition& someBuiltIn()
{
    return nowave::MaterialLibrary::builtIn().at(0);
}

/** The first catalogue row that is a built-in material is the one the panel starts on. */
struct PanelRig
{
    TempUserFolder temp;
    NoWaveAudioProcessor processor;
    nowave::MaterialCatalog catalog;
    nowave::NoCheatsLookAndFeel laf;
    nowave::MaterialEditorPanel panel;

    explicit PanelRig(const char* tag, bool preset = true)
        : temp(tag), processor(), catalog(temp.path()), laf(), panel((prepare(preset), processor), catalog)
    {
        panel.setLookAndFeel(&laf);
        panel.setSize(339, 700);
        panel.confirmDiscard = [this](std::function<void(bool)> answer)
        {
            ++confirmCalls;
            answer(confirmAnswer);
        };
    }
    ~PanelRig() { panel.setLookAndFeel(nullptr); }

    int confirmCalls = 0;
    bool confirmAnswer = true;

private:
    void prepare(bool preset)
    {
        processor.setDevice(nowave::DeviceId::cpu());
        if (preset)
            REQUIRE(processor.loadRoomPreset(nowave::RoomPresetId::Studio).wasOk());
        else
            processor.setRoomMesh(nowave::RoomPresets::createMesh(nowave::RoomPresetId::Studio), "file", "x");
    }
};

/** Panel rig on a processor without any room. */
struct EmptyRig
{
    TempUserFolder temp;
    NoWaveAudioProcessor processor;
    nowave::MaterialCatalog catalog;
    nowave::MaterialEditorPanel panel;

    explicit EmptyRig(const char* tag)
        : temp(tag), processor(), catalog(temp.path()), panel((processor.setDevice(nowave::DeviceId::cpu()), processor), catalog)
    {
        panel.setSize(339, 700);
    }
};
} // namespace

TEST_CASE("Material catalogue contract: every built-in material once, read-only, user folder from the caller",
          "[plugin][materialeditor]")
{
    const TempUserFolder temp("contract");
    nowave::MaterialCatalog catalog(temp.path());
    CHECK((catalog.userDirectory() == temp.path())); // no decomposition: Catch2 does not print paths
    CHECK(catalog.reload().empty()); // a missing user folder is not an error

    const auto& builtIn = nowave::MaterialLibrary::builtIn();
    REQUIRE(builtIn.size() > 0u);
    std::map<std::string, int> seen;
    for (const auto& entry : catalog.entries())
    {
        ++seen[entry.material.id];
        if (builtIn.isBuiltIn(entry.material.id))
            CHECK(entry.origin == nowave::CatalogEntry::Origin::builtIn);
    }
    for (std::size_t i = 0; i < builtIn.size(); ++i)
    {
        INFO(builtIn.at(i).id);
        CHECK(seen[builtIn.at(i).id] == 1);
    }

    const auto& first = builtIn.at(0);
    const auto found = catalog.find(first.id);
    REQUIRE(found.has_value());
    CHECK(found->origin == nowave::CatalogEntry::Origin::builtIn);
    CHECK(found->material.name == first.name);
    CHECK_FALSE(catalog.find("no_such_material_p501").has_value());

    // Built-in ids cannot be saved as user materials.
    const auto saved = catalog.saveUser(first);
    CHECK_FALSE(saved.ok());
    CHECK_FALSE(temp.file(juce::String(first.id) + ".json").exists());

    catalog.setScene(nullptr);
    CHECK(seen.size() == catalog.entries().size());
}

TEST_CASE("Material catalogue: a saved user material is written canonically and read back equal", "[plugin][materialeditor]")
{
    const TempUserFolder temp("saveload");
    nowave::MaterialCatalog catalog(temp.path());
    auto material = userMaterial("oak_floor");
    material.absorption[2] = 0.123456f; // more precision than the file keeps
    material.scattering[5] = 0.987654f;

    const auto saved = catalog.saveUser(material);
    REQUIRE(saved.ok());
    CHECK(temp.file("oak_floor.json").existsAsFile());
    CHECK(temp.file("oak_floor.json").loadFileAsString().toStdString() == canonical(material));

    // The catalogue lists it as the next reload reads it.
    const auto listed = catalog.find("oak_floor");
    REQUIRE(listed.has_value());
    CHECK(listed->origin == nowave::CatalogEntry::Origin::user);
    CHECK(canonical(listed->material) == canonical(material));

    nowave::MaterialCatalog fresh(temp.path());
    CHECK(fresh.reload().empty());
    const auto loaded = fresh.find("oak_floor");
    REQUIRE(loaded.has_value());
    CHECK(loaded->origin == nowave::CatalogEntry::Origin::user);
    CHECK(canonical(loaded->material) == canonical(material));
    CHECK(near(loaded->material.absorption[2], 0.1235));

    // Saving again replaces the file; the user materials follow the built-in ones, sorted by id.
    material.name = "Other name";
    REQUIRE(catalog.saveUser(material).ok());
    REQUIRE(catalog.saveUser(userMaterial("ash_floor")).ok());
    const auto entries = catalog.entries();
    REQUIRE(entries.size() == nowave::MaterialLibrary::builtIn().size() + 2u);
    CHECK(entries[entries.size() - 2].material.id == "ash_floor");
    CHECK(entries[entries.size() - 1].material.id == "oak_floor");
    CHECK(entries[entries.size() - 1].material.name == "Other name");
}

TEST_CASE("Material catalogue: invalid materials are refused and nothing is written", "[plugin][materialeditor]")
{
    const TempUserFolder temp("invalid");
    nowave::MaterialCatalog catalog(temp.path());

    std::vector<std::pair<const char*, nowave::MaterialDefinition>> cases;
    const auto add = [&cases](const char* what, auto change)
    {
        auto material = userMaterial("ok_id");
        change(material);
        cases.emplace_back(what, std::move(material));
    };
    add("absorption above 1", [](auto& m) { m.absorption[2] = 1.5f; });
    add("negative scattering", [](auto& m) { m.scattering[0] = -0.1f; });
    add("NaN absorption", [](auto& m) { m.absorption[1] = std::numeric_limits<float>::quiet_NaN(); });
    add("capital letters in the id", [](auto& m) { m.id = "Bad Id"; });
    add("path in the id", [](auto& m) { m.id = "../evil"; });
    add("device name as id", [](auto& m) { m.id = "con"; });
    add("empty id", [](auto& m) { m.id.clear(); });
    add("empty name", [](auto& m) { m.name.clear(); });
    add("no surface", [](auto& m) { m.surfaces = 0; });
    add("band with top below bottom", [](auto& m)
        {
            m.placement.rule = nowave::PlacementRule::Band;
            m.placement.heightFromM = 2.0f;
            m.placement.heightToM = 1.0f;
        });
    add("tile size out of range", [](auto& m)
        {
            m.texture = nowave::TextureReference { "ambientCG", "Wood049", "CC0-1.0", "https://ambientcg.com/view?id=Wood049", 99.0f };
        });

    for (const auto& [what, material] : cases)
    {
        INFO(what);
        const auto saved = catalog.saveUser(material);
        CHECK_FALSE(saved.ok());
        CHECK_FALSE(saved.diagnostics.empty());
        for (const auto& diagnostic : saved.diagnostics)
            CHECK_FALSE(contains(juce::String(diagnostic.message), temp));
    }
    CHECK_FALSE(temp.folder.exists()); // not even the folder
    CHECK_FALSE(temp.folder.getParentDirectory().getChildFile("evil.json").exists());

    // No user folder at all.
    nowave::MaterialCatalog none{ std::filesystem::path() };
    CHECK_FALSE(none.saveUser(userMaterial("fine")).ok());
    CHECK(none.entries().size() == nowave::MaterialLibrary::builtIn().size());
}

TEST_CASE("Material catalogue: a folder error is reported without the path", "[plugin][materialeditor]")
{
    const TempUserFolder temp("blocked");
    REQUIRE(temp.folder.getParentDirectory().exists());
    // The "folder" of the catalogue lies below a regular file: it can never be created.
    const auto blocker = temp.folder.getParentDirectory().getChildFile("nowave_p510_blocker.txt");
    REQUIRE(blocker.replaceWithText("x"));
    nowave::MaterialCatalog catalog(std::filesystem::path(blocker.getChildFile("materials").getFullPathName().toWideCharPointer()));
    const auto saved = catalog.saveUser(userMaterial("oak_floor"));
    CHECK_FALSE(saved.ok());
    REQUIRE_FALSE(saved.diagnostics.empty());
    for (const auto& diagnostic : saved.diagnostics)
    {
        INFO(diagnostic.message);
        CHECK_FALSE(juce::String(diagnostic.message).containsIgnoreCase("nowave_p510"));
        CHECK_FALSE(juce::String(diagnostic.message).contains(":\\"));
    }
    static_cast<void>(blocker.deleteFile());
}

TEST_CASE("Material catalogue: hostile files in the user folder are skipped with a warning and no path", "[plugin][materialeditor]")
{
    const TempUserFolder temp("hostile");
    REQUIRE(temp.folder.createDirectory());
    REQUIRE(temp.file("good.json").replaceWithText(juce::String(canonical(userMaterial("good_one")))));
    REQUIRE(temp.file("garbage.json").replaceWithData("\xff\xfe\x00\x01{{{", 8));
    REQUIRE(temp.file("empty.json").replaceWithText(""));
    REQUIRE(temp.file("notes.txt").replaceWithText("not a material"));
    // Larger than the format allows (256 KiB), valid JSON otherwise.
    juce::String huge = "{\"format\":\"nowave-material\",\"version\":1,\"id\":\"huge\",\"name\":\"";
    huge << juce::String::repeatedString("x", static_cast<int>(nowave::kMaterialJsonMaxBytes) + 1024) << "\"}";
    REQUIRE(temp.file("huge.json").replaceWithText(huge));
    // A built-in id in a user file.
    auto builtInCopy = someBuiltIn();
    REQUIRE(temp.file("builtin.json").replaceWithText(juce::String(canonical(builtInCopy))));
    // Deeply nested JSON.
    REQUIRE(temp.file("deep.json").replaceWithText(juce::String::repeatedString("[", 50000)));

    nowave::MaterialCatalog catalog(temp.path());
    const auto warnings = catalog.reload();
    CHECK(warnings.size() >= 5u);
    for (const auto& warning : warnings)
    {
        INFO(warning.message);
        CHECK_FALSE(contains(juce::String(warning.message), temp));
    }
    const auto entries = catalog.entries();
    int users = 0;
    for (const auto& entry : entries)
        users += entry.origin == nowave::CatalogEntry::Origin::user ? 1 : 0;
    CHECK(users == 1);
    CHECK(catalog.find("good_one").has_value());
    CHECK_FALSE(catalog.find("huge").has_value());
}

TEST_CASE("Material catalogue: scene materials are listed last and shadow user materials of the same id", "[plugin][materialeditor]")
{
    const TempUserFolder temp("scene");
    nowave::MaterialCatalog catalog(temp.path());
    REQUIRE(catalog.saveUser(userMaterial("shared_id", "From the folder")).ok());
    REQUIRE(catalog.saveUser(userMaterial("only_user")).ok());

    auto document = std::make_shared<nowave::SceneDocument>();
    document->materials.push_back(userMaterial("shared_id", "From the scene"));
    document->materials.push_back(userMaterial("only_scene"));
    catalog.setScene(document);

    const auto entries = catalog.entries();
    std::map<std::string, int> seen;
    for (const auto& entry : entries)
        ++seen[entry.material.id];
    for (const auto& [id, count] : seen)
    {
        INFO(id);
        CHECK(count == 1); // unique
    }
    const auto shared = catalog.find("shared_id");
    REQUIRE(shared.has_value());
    CHECK(shared->origin == nowave::CatalogEntry::Origin::scene);
    CHECK(shared->material.name == "From the scene");
    CHECK(catalog.find("only_user")->origin == nowave::CatalogEntry::Origin::user);
    CHECK(catalog.find("only_scene")->origin == nowave::CatalogEntry::Origin::scene);

    // Order: built-in, user, scene.
    auto lastBuiltIn = std::size_t(0), firstUser = entries.size(), firstScene = entries.size();
    for (std::size_t i = 0; i < entries.size(); ++i)
    {
        if (entries[i].origin == nowave::CatalogEntry::Origin::builtIn)
            lastBuiltIn = i;
        else if (entries[i].origin == nowave::CatalogEntry::Origin::user)
            firstUser = std::min(firstUser, i);
        else
            firstScene = std::min(firstScene, i);
    }
    CHECK(lastBuiltIn < firstUser);
    CHECK(firstUser < firstScene);

    catalog.setScene(nullptr);
    CHECK(catalog.find("shared_id")->origin == nowave::CatalogEntry::Origin::user);
    CHECK_FALSE(catalog.find("only_scene").has_value());
}

TEST_CASE("Material editor panel: created on a processor and a catalogue", "[plugin][materialeditor]")
{
    const TempUserFolder temp("created");
    NoWaveAudioProcessor processor;
    processor.setDevice(nowave::DeviceId::cpu());
    nowave::MaterialCatalog catalog(temp.path());
    const auto parameters = processor.getParameters().size();
    {
        nowave::MaterialEditorPanel panel(processor, catalog);
        panel.setSize(340, 600);
        CHECK(processor.getParameters().size() == parameters);
    }
    CHECK_FALSE(temp.folder.exists()); // creating the panel writes nothing
}

TEST_CASE("Material editor panel: user and scene materials come first, a built-in material starts read-only", "[plugin][materialeditor]")
{
    PanelRig rig("list");
    REQUIRE(rig.catalog.saveUser(userMaterial("my_user")).ok());
    auto document = *nowave::RoomPresets::sceneDocument(nowave::RoomPresetId::Studio).value;
    document.materials.push_back(userMaterial("my_scene"));
    REQUIRE(rig.processor.setRoomScene(document).wasOk());
    rig.panel.refresh();

    auto& list = control<juce::ListBox>(rig.panel, "catalogue");
    auto* model = list.getListBoxModel();
    REQUIRE(model != nullptr);
    CHECK(model->getNumRows() == static_cast<int>(rig.catalog.entries().size()));
    CHECK(model->getNameForRow(0).contains("Scene"));
    CHECK(model->getNameForRow(1).contains("User"));
    CHECK(model->getNameForRow(2).contains("Built-in"));
    CHECK(model->getTooltipForRow(0).contains("my_scene"));

    // Every row can be shown; the last row is the built-in material with the greatest id.
    for (int row = 0; row < model->getNumRows(); ++row)
        list.selectRow(row);
    const auto& builtIn = nowave::MaterialLibrary::builtIn();
    CHECK(rig.panel.getMaterial().id == builtIn.at(builtIn.size() - 1).id);
    CHECK(rig.panel.isReadOnly());
}

TEST_CASE("Material editor panel: a built-in material cannot be changed, only duplicated", "[plugin][materialeditor]")
{
    PanelRig rig("readonly");
    REQUIRE(rig.panel.selectMaterial(juce::String(someBuiltIn().id)));
    CHECK(rig.panel.isReadOnly());
    CHECK_FALSE(rig.panel.isDraft());
    CHECK_FALSE(rig.panel.hasUnsavedChanges());
    CHECK(rig.panel.getMaterial().id == someBuiltIn().id);

    // Every editing control is inert and the commit buttons are off.
    CHECK_FALSE(control<juce::TextEditor>(rig.panel, "name").isEnabled());
    CHECK_FALSE(control<juce::TextEditor>(rig.panel, "id").isEnabled());
    CHECK_FALSE(control<juce::ComboBox>(rig.panel, "class").isEnabled());
    CHECK_FALSE(control<juce::Slider>(rig.panel, "absorption-0").isEnabled());
    CHECK_FALSE(control<juce::Slider>(rig.panel, "scattering-5").isEnabled());
    CHECK_FALSE(control<juce::TextButton>(rig.panel, "save").isEnabled());
    CHECK_FALSE(control<juce::TextButton>(rig.panel, "apply").isEnabled());
    CHECK(control<juce::TextButton>(rig.panel, "duplicate").isEnabled());
    CHECK(control<juce::TextButton>(rig.panel, "export").isEnabled());

    // The methods refuse as well; nothing is written and the material is as before.
    CHECK(rig.panel.saveMaterial().failed());
    CHECK(rig.panel.applyToScene().failed());
    CHECK(rig.panel.isStatusError());
    CHECK_FALSE(rig.temp.folder.exists());
    CHECK(canonical(rig.panel.getMaterial()) == canonical(someBuiltIn()));
}

TEST_CASE("Material editor panel: Duplicate makes an editable copy with a free id", "[plugin][materialeditor]")
{
    PanelRig rig("duplicate");
    const auto original = someBuiltIn();
    REQUIRE(rig.panel.selectMaterial(juce::String(original.id)));
    REQUIRE(rig.panel.duplicateMaterial().wasOk());
    CHECK(rig.panel.isDraft());
    CHECK_FALSE(rig.panel.isReadOnly());
    CHECK(rig.panel.getMaterial().id == original.id + "_copy");
    CHECK(rig.panel.getMaterial().name == original.name + " copy");
    CHECK(rig.panel.getMaterial().keywords.empty());
    CHECK(rig.panel.getMaterial().provenance == nowave::Provenance::User);
    CHECK(rig.panel.getMaterial().absorption == original.absorption);
    CHECK(control<juce::TextEditor>(rig.panel, "name").isEnabled());
    CHECK(control<juce::TextButton>(rig.panel, "save").isEnabled());

    // Saved, the next copy of the original gets the next free id.
    REQUIRE(rig.panel.saveMaterial().wasOk());
    CHECK(rig.temp.file(juce::String(original.id) + "_copy.json").existsAsFile());
    REQUIRE(rig.panel.selectMaterial(juce::String(original.id)));
    REQUIRE(rig.panel.duplicateMaterial().wasOk());
    CHECK(rig.panel.getMaterial().id == original.id + "_copy_2");

    // A draft copy of a draft, edits included.
    setText(control<juce::TextEditor>(rig.panel, "name"), "Edited");
    REQUIRE(rig.panel.duplicateMaterial().wasOk());
    CHECK(rig.panel.getMaterial().name == "Edited copy");
    CHECK(rig.panel.getMaterial().id == original.id + "_copy_2_copy");
}

TEST_CASE("Material editor panel: the controls edit every field of the material and Save writes the file", "[plugin][materialeditor]")
{
    PanelRig rig("edit");
    REQUIRE(rig.panel.selectMaterial(juce::String(someBuiltIn().id)));
    REQUIRE(rig.panel.duplicateMaterial().wasOk());
    auto& panel = rig.panel;

    setText(control<juce::TextEditor>(panel, "name"), "  Walnut panel  ");
    setText(control<juce::TextEditor>(panel, "id"), "walnut_panel");
    setCombo(panel, "class", static_cast<int>(nowave::MaterialClass::WoodPanel) + 1);
    for (std::size_t band = 0; band < 6; ++band)
    {
        setSlider(panel, ("absorption-" + std::to_string(band)).c_str(), 0.1 + 0.1 * static_cast<double>(band));
        setSlider(panel, ("scattering-" + std::to_string(band)).c_str(), 0.9 - 0.1 * static_cast<double>(band));
    }
    setSlider(panel, "absorption-3", 0.457); // the slider steps by 0.001
    control<juce::TextButton>(panel, "surface-floor").setToggleState(false, juce::dontSendNotification);
    control<juce::TextButton>(panel, "surface-floor").onClick();
    control<juce::TextButton>(panel, "surface-wall").setToggleState(true, juce::dontSendNotification);
    control<juce::TextButton>(panel, "surface-wall").onClick();
    setCombo(panel, "style", static_cast<int>(nowave::SurfaceTexture::Carpet) + 1);

    auto& textureBox = control<juce::ComboBox>(panel, "texture");
    REQUIRE(textureBox.getNumItems() > 1); // None and the embedded colour maps
    setCombo(panel, "texture", 2);
    REQUIRE(panel.getMaterial().texture.has_value());
    CHECK(panel.getMaterial().texture->license == "CC0-1.0");
    CHECK(control<juce::Slider>(panel, "tile").isEnabled());
    setSlider(panel, "tile", 2.5);

    setCombo(panel, "rule", static_cast<int>(nowave::PlacementRule::Band) + 1);
    setSlider(panel, "placement-heightFrom", 0.3);
    setSlider(panel, "placement-heightTo", 1.2);

    const auto& edited = panel.getMaterial();
    CHECK(edited.id == "walnut_panel");
    CHECK(edited.materialClass == nowave::MaterialClass::WoodPanel);
    CHECK(near(edited.absorption[3], 0.457));
    CHECK(near(edited.absorption[0], 0.1));
    CHECK(near(edited.scattering[5], 0.4));
    CHECK((edited.surfaces & nowave::Floor) == 0);
    CHECK((edited.surfaces & nowave::Wall) != 0);
    CHECK(edited.viewportStyle == nowave::SurfaceTexture::Carpet);
    CHECK(near(edited.texture->tileSizeM, 2.5));
    CHECK(edited.placement.rule == nowave::PlacementRule::Band);
    CHECK(near(edited.placement.heightFromM, 0.3));
    CHECK(near(edited.placement.heightToM, 1.2));
    CHECK(edited.provenance == nowave::Provenance::User);
    CHECK(panel.hasUnsavedChanges());
    CHECK(panel.getStatus().isEmpty());

    REQUIRE(panel.saveMaterial().wasOk());
    CHECK_FALSE(panel.hasUnsavedChanges());
    CHECK_FALSE(panel.isDraft());
    CHECK(panel.getStatus() == "Saved to your materials.");
    const auto file = rig.temp.file("walnut_panel.json");
    REQUIRE(file.existsAsFile());

    // Save then load: the same material (name trimmed), byte for byte after the canonical writer.
    nowave::MaterialCatalog fresh(rig.temp.path());
    CHECK(fresh.reload().empty());
    const auto loaded = fresh.find("walnut_panel");
    REQUIRE(loaded.has_value());
    CHECK(loaded->material.name == "Walnut panel");
    auto expected = panel.getMaterial();
    CHECK(canonical(loaded->material) == canonical(expected));
    CHECK(file.loadFileAsString().toStdString() == canonical(expected));
    CHECK(loaded->material.placement.rule == nowave::PlacementRule::Band);
    CHECK(loaded->material.texture.has_value());

    // The panel shows the saved material as a catalogue row now.
    CHECK(control<juce::ListBox>(panel, "catalogue").getListBoxModel()->getNumRows()
          == static_cast<int>(rig.catalog.entries().size()));
}

TEST_CASE("Material editor panel: a placement rule shows only its own parameters", "[plugin][materialeditor]")
{
    PanelRig rig("rules");
    REQUIRE(rig.panel.duplicateMaterial().wasOk());
    auto& panel = rig.panel;
    const auto visible = [&panel](const char* id)
    {
        auto* component = findDeep(panel, id);
        return component != nullptr && component->isVisible();
    };
    const std::array<const char*, 9> keys { "placement-heightFrom", "placement-heightTo", "placement-panelWidth",
                                            "placement-panelHeight", "placement-spacing", "placement-sill",
                                            "placement-cornerMargin", "placement-cluster", "placement-gridPeriod" };
    const auto shown = [&] {
        std::vector<std::string> names;
        for (const auto* key : keys)
            if (visible(key))
                names.emplace_back(key + std::string("placement-").size());
        return names;
    };

    setCombo(panel, "rule", static_cast<int>(nowave::PlacementRule::Fill) + 1);
    CHECK(shown().empty());
    setCombo(panel, "rule", static_cast<int>(nowave::PlacementRule::Band) + 1);
    CHECK(shown() == std::vector<std::string> { "heightFrom", "heightTo" });
    setCombo(panel, "rule", static_cast<int>(nowave::PlacementRule::Panels) + 1);
    CHECK(shown() == std::vector<std::string> { "heightFrom", "panelWidth", "panelHeight", "spacing" });
    setCombo(panel, "rule", static_cast<int>(nowave::PlacementRule::Openings) + 1);
    CHECK(shown() == std::vector<std::string> { "panelWidth", "panelHeight", "sill", "cornerMargin" });
    CHECK(visible("opening"));
    setCombo(panel, "opening", static_cast<int>(nowave::OpeningKind::Door) + 1);
    CHECK(shown() == std::vector<std::string> { "panelWidth", "panelHeight", "cornerMargin" }); // a door has no sill
    setCombo(panel, "rule", static_cast<int>(nowave::PlacementRule::Scatter) + 1);
    CHECK(shown() == std::vector<std::string> { "cluster" });
    CHECK_FALSE(visible("opening"));
    setSlider(panel, "placement-cluster", 7);
    CHECK(panel.getMaterial().placement.clusterCells == 7);
    setCombo(panel, "rule", static_cast<int>(nowave::PlacementRule::Grid) + 1);
    CHECK(shown() == std::vector<std::string> { "gridPeriod" });
    setSlider(panel, "placement-gridPeriod", 5);
    CHECK(panel.getMaterial().placement.gridPeriod == 5);
}

TEST_CASE("Material editor panel: values the format forbids are named and block Save, Apply and Export", "[plugin][materialeditor]")
{
    PanelRig rig("problems");
    REQUIRE(rig.panel.duplicateMaterial().wasOk());
    auto& panel = rig.panel;
    auto& save = control<juce::TextButton>(panel, "save");
    auto& apply = control<juce::TextButton>(panel, "apply");
    auto& exporter = control<juce::TextButton>(panel, "export");
    auto& idEditor = control<juce::TextEditor>(panel, "id");
    const auto validId = panel.getMaterial().id;
    REQUIRE(save.isEnabled());
    REQUIRE(apply.isEnabled());

    const auto expectBlocked = [&](const char* what)
    {
        INFO(what);
        CHECK(panel.isStatusError());
        CHECK(panel.getStatus().isNotEmpty());
        CHECK_FALSE(save.isEnabled());
        CHECK_FALSE(apply.isEnabled());
        CHECK_FALSE(exporter.isEnabled());
        CHECK(panel.saveMaterial().failed());
        CHECK(panel.applyToScene().failed());
        CHECK_FALSE(rig.temp.folder.exists());
    };
    const auto expectFine = [&]
    {
        CHECK_FALSE(panel.isStatusError());
        CHECK(panel.getStatus().isEmpty());
        CHECK(save.isEnabled());
        CHECK(apply.isEnabled());
        CHECK(exporter.isEnabled());
    };

    for (const char* bad : { "Bad Id", "has space", "con", "", "-leading", "a/b" })
    {
        setText(idEditor, bad);
        expectBlocked(bad);
        setText(idEditor, juce::String(validId));
        expectFine();
    }
    setText(idEditor, "brick_rough"); // taken by a built-in material
    expectBlocked("built-in id");
    CHECK(panel.getStatus().contains("in use"));
    setText(idEditor, juce::String(validId));

    setText(control<juce::TextEditor>(panel, "name"), "   ");
    expectBlocked("blank name");
    setText(control<juce::TextEditor>(panel, "name"), "Fine");
    expectFine();

    // A name of 127 characters with two bytes each is over the byte limit.
    setText(control<juce::TextEditor>(panel, "name"), juce::String::repeatedString(juce::String::fromUTF8("\xc3\xa4"), 100));
    expectBlocked("name over 127 bytes");
    setText(control<juce::TextEditor>(panel, "name"), "Fine");

    for (const char* id : { "surface-wall", "surface-floor", "surface-ceiling", "surface-furniture" })
    {
        auto& chip = control<juce::TextButton>(panel, id);
        if (chip.getToggleState())
        {
            chip.setToggleState(false, juce::dontSendNotification);
            chip.onClick();
        }
    }
    expectBlocked("no surface");
    auto& wall = control<juce::TextButton>(panel, "surface-wall");
    wall.setToggleState(true, juce::dontSendNotification);
    wall.onClick();
    expectFine();

    setCombo(panel, "rule", static_cast<int>(nowave::PlacementRule::Band) + 1);
    setSlider(panel, "placement-heightFrom", 2.0);
    setSlider(panel, "placement-heightTo", 1.0);
    expectBlocked("band with top below bottom");
    setSlider(panel, "placement-heightTo", 2.5);
    expectFine();

    // Sliders cannot leave the format's range.
    auto& absorption = control<juce::Slider>(panel, "absorption-0");
    absorption.setValue(7.0, juce::sendNotificationSync);
    CHECK(near(panel.getMaterial().absorption[0], 1.0));
    absorption.setValue(-3.0, juce::sendNotificationSync);
    CHECK(near(panel.getMaterial().absorption[0], 0.0));
    expectFine();

    // The ID of the material shown is its own, not "in use".
    REQUIRE(panel.saveMaterial().wasOk());
    CHECK(rig.temp.file(juce::String(validId) + ".json").existsAsFile());
    REQUIRE(panel.selectMaterial(juce::String(validId)));
    CHECK(save.isEnabled());
    CHECK(panel.getStatus().isEmpty());
}

TEST_CASE("Material editor panel: arrow keys step the band sliders, the wheel does not change them", "[plugin][materialeditor]")
{
    PanelRig rig("keys");
    REQUIRE(rig.panel.duplicateMaterial().wasOk());
    auto& slider = control<juce::Slider>(rig.panel, "absorption-2");
    slider.setValue(0.5, juce::sendNotificationSync);
    const auto press = [&slider](int code, juce::ModifierKeys modifiers = {}) { return slider.keyPressed(juce::KeyPress(code, modifiers, 0)); };
    CHECK(press(juce::KeyPress::upKey));
    CHECK(near(slider.getValue(), 0.51));
    CHECK(press(juce::KeyPress::leftKey));
    CHECK(near(slider.getValue(), 0.5));
    CHECK(press(juce::KeyPress::rightKey, juce::ModifierKeys::shiftModifier));
    CHECK(near(slider.getValue(), 0.501));
    CHECK(press(juce::KeyPress::homeKey));
    CHECK(near(slider.getValue(), 0.0));
    CHECK(press(juce::KeyPress::endKey));
    CHECK(near(slider.getValue(), 1.0));
    CHECK(near(rig.panel.getMaterial().absorption[2], 1.0));
    CHECK_FALSE(slider.isScrollWheelEnabled());
}

TEST_CASE("Material editor panel: Apply embeds the material in the scene, updates it, and survives the state round trip",
          "[plugin][materialeditor]")
{
    PanelRig rig("apply");
    auto& processor = rig.processor;
    const auto before = processor.getRoomView();
    REQUIRE(before.scene != nullptr);
    CHECK(before.scene->materials.empty());

    REQUIRE(rig.panel.selectMaterial(juce::String(someBuiltIn().id)));
    REQUIRE(rig.panel.duplicateMaterial().wasOk());
    setText(control<juce::TextEditor>(rig.panel, "id"), "studio_felt");
    setText(control<juce::TextEditor>(rig.panel, "name"), "Studio felt");
    setSlider(rig.panel, "absorption-4", 0.77);
    REQUIRE(rig.panel.applyToScene().wasOk());
    CHECK(rig.panel.getStatus() == "Added to the scene.");

    auto view = processor.getRoomView();
    REQUIRE(view.scene != nullptr);
    CHECK(view.scene != before.scene);
    REQUIRE(view.scene->materials.size() == 1u);
    CHECK(view.scene->materials[0].id == "studio_felt");
    CHECK(near(view.scene->materials[0].absorption[4], 0.77));
    CHECK(view.scene->name == before.scene->name); // only the material changed
    CHECK(view.scene->room.walls.size() == before.scene->room.walls.size());
    CHECK(view.scene->overrides.size() == before.scene->overrides.size());
    CHECK(view.scene->added.size() == before.scene->added.size());

    // The catalogue shows it as a scene material now; saving it to the folder does not change that.
    CHECK(rig.catalog.find("studio_felt")->origin == nowave::CatalogEntry::Origin::scene);
    CHECK_FALSE(rig.panel.hasUnsavedChanges());
    CHECK_FALSE(rig.panel.isDraft());
    CHECK_FALSE(rig.temp.folder.exists()); // Apply alone saves nothing

    // Apply again with a change: replaced, not added twice.
    setSlider(rig.panel, "absorption-4", 0.55);
    REQUIRE(rig.panel.applyToScene().wasOk());
    CHECK(rig.panel.getStatus() == "Updated in the scene.");
    view = processor.getRoomView();
    REQUIRE(view.scene->materials.size() == 1u);
    CHECK(near(view.scene->materials[0].absorption[4], 0.55));

    // State round trip: save, load, the material is still embedded, byte for byte.
    const auto saved = stateOf(processor);
    NoWaveAudioProcessor fresh;
    fresh.setDevice(nowave::DeviceId::cpu());
    fresh.setStateInformation(saved.getData(), static_cast<int>(saved.getSize()));
    const auto restored = fresh.getRoomView();
    REQUIRE(restored.scene != nullptr);
    REQUIRE(restored.scene->materials.size() == 1u);
    CHECK(canonical(restored.scene->materials[0]) == canonical(rig.panel.getMaterial()));
    CHECK(stateOf(fresh) == saved);
}

TEST_CASE("Material editor panel: an embedded material is part of the built room (assumption 1 of P5-10)", "[plugin][materialeditor]")
{
    NoWaveAudioProcessor processor;
    processor.setDevice(nowave::DeviceId::cpu());
    auto document = *nowave::RoomPresets::sceneDocument(nowave::RoomPresetId::Studio).value;
    auto material = userMaterial("felt_floor", "Felt floor");
    material.absorption = { 0.31f, 0.32f, 0.33f, 0.34f, 0.35f, 0.36f };
    document.materials.push_back(material);
    nowave::MaterialShare share;
    share.materialId = "felt_floor";
    share.fill = true;
    document.room.floor = { share };
    REQUIRE(processor.setRoomScene(document).wasOk());

    const auto view = processor.getRoomView();
    REQUIRE(view.mesh != nullptr);
    const auto slot = std::find_if(view.mesh->materials.begin(), view.mesh->materials.end(),
                                   [](const nowave::AcousticMaterial& m) { return m.id == "felt_floor"; });
    REQUIRE(slot != view.mesh->materials.end());
    CHECK(slot->name == "Felt floor");
    CHECK(slot->absorption == material.absorption);
    // And a triangle uses the slot.
    const auto index = static_cast<std::uint32_t>(slot - view.mesh->materials.begin());
    CHECK(std::any_of(view.mesh->triangles.begin(), view.mesh->triangles.end(),
                      [index](const auto& triangle) { return triangle.materialId == index; }));

    // Applying a changed definition rebuilds the room with the new absorption.
    nowave::MaterialCatalog catalog{ std::filesystem::path() };
    nowave::MaterialEditorPanel panel(processor, catalog);
    panel.setSize(339, 700);
    REQUIRE(panel.selectMaterial("felt_floor"));
    setSlider(panel, "absorption-0", 0.9);
    REQUIRE(panel.applyToScene().wasOk());
    const auto rebuilt = processor.getRoomView();
    const auto slot2 = std::find_if(rebuilt.mesh->materials.begin(), rebuilt.mesh->materials.end(),
                                    [](const nowave::AcousticMaterial& m) { return m.id == "felt_floor"; });
    REQUIRE(slot2 != rebuilt.mesh->materials.end());
    CHECK(near(slot2->absorption[0], 0.9));
}

TEST_CASE("Material editor panel: Apply is refused without an editable scene and says why", "[plugin][materialeditor]")
{
    {
        EmptyRig rig("noroom");
        REQUIRE(rig.panel.duplicateMaterial().wasOk());
        CHECK_FALSE(control<juce::TextButton>(rig.panel, "apply").isEnabled());
        CHECK(control<juce::TextButton>(rig.panel, "apply").getTooltip().contains("Load a preset"));
        const auto result = rig.panel.applyToScene();
        CHECK(result.failed());
        CHECK(rig.panel.getStatus().contains("Load a preset"));
    }
    {
        PanelRig rig("file", false);
        REQUIRE(rig.panel.duplicateMaterial().wasOk());
        const auto generation = rig.processor.getRoomView().generation;
        CHECK_FALSE(control<juce::TextButton>(rig.panel, "apply").isEnabled());
        CHECK(rig.panel.applyToScene().failed());
        CHECK(rig.panel.getStatus().contains("room file"));
        CHECK(rig.processor.getRoomView().generation == generation); // the room is untouched
    }
}

TEST_CASE("Material editor panel: export writes canonical JSON, import reads it back as a draft", "[plugin][materialeditor]")
{
    PanelRig rig("exchange");
    REQUIRE(rig.temp.folder.createDirectory());
    const auto original = someBuiltIn();
    REQUIRE(rig.panel.selectMaterial(juce::String(original.id)));
    const auto file = rig.temp.file("exported.json");
    REQUIRE(rig.panel.exportMaterial(file).wasOk());
    CHECK(file.loadFileAsString().toStdString() == canonical(original));
    CHECK(rig.panel.getStatus() == "Exported.");
    CHECK(rig.panel.exportMaterial(file).wasOk()); // replaces

    // Import: a draft; the id belongs to a built-in material, so it gets a free one.
    REQUIRE(rig.panel.importMaterial(file).wasOk());
    CHECK(rig.panel.isDraft());
    CHECK_FALSE(rig.panel.isReadOnly());
    CHECK(rig.panel.getMaterial().id == original.id + "_2");
    CHECK(rig.panel.getMaterial().absorption == original.absorption);
    CHECK(rig.panel.getMaterial().name == original.name);
    CHECK(rig.panel.getStatus().contains("new ID"));
    CHECK(rig.panel.saveMaterial().wasOk());
    CHECK(rig.temp.file(juce::String(original.id) + "_2.json").existsAsFile());

    // A user material with a free id keeps it.
    const auto own = rig.temp.file("own.json");
    REQUIRE(own.replaceWithText(juce::String(canonical(userMaterial("fresh_one")))));
    REQUIRE(rig.panel.importMaterial(own).wasOk());
    CHECK(rig.panel.getMaterial().id == "fresh_one");
    CHECK(rig.panel.getStatus() == "Imported. Save it to keep it.");

    // A draft with a problem cannot be exported.
    setText(control<juce::TextEditor>(rig.panel, "id"), "Bad Id");
    CHECK(rig.panel.exportMaterial(rig.temp.file("blocked.json")).failed());
    CHECK_FALSE(rig.temp.file("blocked.json").exists());
}

TEST_CASE("Material editor panel: hostile import files are refused with a short message, no path and no crash",
          "[plugin][materialeditor]")
{
    PanelRig rig("hostileimport");
    REQUIRE(rig.temp.folder.createDirectory());
    REQUIRE(rig.panel.duplicateMaterial().wasOk());
    const auto id = rig.panel.getMaterial().id;
    const auto name = rig.panel.getMaterial().name;

    struct Case
    {
        const char* what;
        std::function<juce::File()> make;
        const char* expected; // part of the message, "" = any
    };
    const auto write = [&rig](const char* fileName, const juce::MemoryBlock& data)
    {
        const auto file = rig.temp.file(fileName);
        REQUIRE(file.replaceWithData(data.getData(), data.getSize()));
        return file;
    };
    const auto text = [&write](const char* fileName, const juce::String& content)
    {
        const auto utf8 = content.toStdString();
        return write(fileName, juce::MemoryBlock(utf8.data(), utf8.size()));
    };

    const std::vector<Case> cases {
        { "just over the limit", [&] { return text("over.json", juce::String::repeatedString(" ", static_cast<int>(nowave::kMaterialJsonMaxBytes) + 1)); }, "256 KiB" },
        { "16 MiB", [&] { return text("huge.json", juce::String::repeatedString("x", 16 * 1024 * 1024)); }, "256 KiB" },
        { "truncated JSON", [&] { return text("cut.json", "{\"format\":\"nowave-material\",\"version\":1,\"id\":\"a"); }, "not valid JSON" },
        { "deep nesting", [&] { return text("deep.json", juce::String::repeatedString("[", 100000)); }, "Cannot import" },
        { "binary", [&] { return write("bin.json", juce::MemoryBlock("\xff\xfe\x00\x01\x80\x81", 6)); }, "Cannot import" },
        { "empty", [&] { auto empty = rig.temp.file("empty.json"); REQUIRE(empty.create().wasOk()); return empty; }, "Cannot import" },
        { "wrong format", [&] { return text("wrong.json", "{\"format\":\"something-else\",\"version\":1}"); }, "Cannot import" },
        { "absorption out of range",
          [&] { return text("range.json", juce::String(canonical(userMaterial("range_one"))).replace("0.1", "7.5")); }, "Cannot import" },
        { "a folder", [&] { auto folder = rig.temp.file("dir.json"); REQUIRE(folder.createDirectory()); return folder; }, "cannot be read" },
        { "a missing file", [&] { return rig.temp.file("missing.json"); }, "cannot be read" },
    };
    for (const auto& item : cases)
    {
        INFO(item.what);
        const auto file = item.make();
        const auto result = rig.panel.importMaterial(file);
        CHECK(result.failed());
        const auto message = rig.panel.getStatus();
        CHECK(rig.panel.isStatusError());
        CHECK(message.contains(item.expected));
        CHECK(message.length() <= 120);
        CHECK_FALSE(contains(message, rig.temp));
        CHECK_FALSE(contains(result.getErrorMessage(), rig.temp));
        // The material being edited is untouched.
        CHECK(rig.panel.getMaterial().id == id);
        CHECK(rig.panel.getMaterial().name == name);
        CHECK(rig.panel.isDraft());
    }
}

TEST_CASE("Material editor panel: leaving edits asks first, Keep editing stays, Discard goes", "[plugin][materialeditor]")
{
    PanelRig rig("discard");
    REQUIRE(rig.catalog.saveUser(userMaterial("user_one")).ok());
    rig.panel.refresh();
    auto& list = control<juce::ListBox>(rig.panel, "catalogue");
    const auto rowOf = [&](const juce::String& id)
    {
        for (int row = 0; row < list.getListBoxModel()->getNumRows(); ++row)
            if (list.getListBoxModel()->getTooltipForRow(row).startsWith(id + " ("))
                return row;
        return -1;
    };
    REQUIRE(rig.panel.selectMaterial("user_one"));
    const int userRow = rowOf("user_one");
    const int otherRow = rowOf(juce::String(someBuiltIn().id));
    REQUIRE(userRow >= 0);
    REQUIRE(otherRow >= 0);

    // No edits: no question.
    list.selectRow(otherRow);
    CHECK(rig.confirmCalls == 0);
    CHECK(rig.panel.getMaterial().id == someBuiltIn().id);
    list.selectRow(userRow);
    CHECK(rig.confirmCalls == 0);
    CHECK(rig.panel.getMaterial().id == "user_one");

    // An edit, then another row: the answer decides.
    setSlider(rig.panel, "absorption-0", 0.9);
    REQUIRE(rig.panel.hasUnsavedChanges());
    rig.confirmAnswer = false;
    list.selectRow(otherRow);
    CHECK(rig.confirmCalls == 1);
    CHECK(rig.panel.getMaterial().id == "user_one");
    CHECK(near(rig.panel.getMaterial().absorption[0], 0.9)); // edits kept
    CHECK(list.getSelectedRow() == userRow);               // and the list shows the material being edited
    CHECK(rig.panel.hasUnsavedChanges());

    rig.confirmAnswer = true;
    list.selectRow(otherRow);
    CHECK(rig.confirmCalls == 2);
    CHECK(rig.panel.getMaterial().id == someBuiltIn().id);
    CHECK_FALSE(rig.panel.hasUnsavedChanges());
    // The edit was not saved.
    CHECK(near(rig.catalog.find("user_one")->material.absorption[0], 0.1));

    // Saving clears the question.
    REQUIRE(rig.panel.selectMaterial("user_one"));
    setSlider(rig.panel, "absorption-0", 0.9);
    REQUIRE(rig.panel.saveMaterial().wasOk());
    list.selectRow(otherRow);
    CHECK(rig.confirmCalls == 2);
}

TEST_CASE("Material editor panel: Save keeps the scene's own copy visible as such", "[plugin][materialeditor]")
{
    PanelRig rig("shadow");
    REQUIRE(rig.panel.duplicateMaterial().wasOk());
    setText(control<juce::TextEditor>(rig.panel, "id"), "two_homes");
    REQUIRE(rig.panel.applyToScene().wasOk());
    setSlider(rig.panel, "absorption-0", 0.9);
    REQUIRE(rig.panel.saveMaterial().wasOk());
    CHECK(rig.panel.getStatus().contains("scene keeps"));
    CHECK(rig.temp.file("two_homes.json").existsAsFile());
    // Apply brings the scene up to date.
    REQUIRE(rig.panel.applyToScene().wasOk());
    CHECK(near(rig.processor.getRoomView().scene->materials[0].absorption[0], 0.9));
}

TEST_CASE("Material editor panel: New starts from the generic defaults", "[plugin][materialeditor]")
{
    PanelRig rig("new");
    REQUIRE(rig.panel.newMaterial().wasOk());
    CHECK(rig.panel.isDraft());
    CHECK(rig.panel.getMaterial().materialClass == nowave::MaterialClass::Generic);
    CHECK(rig.panel.getMaterial().id == "new_material");
    CHECK(control<juce::TextButton>(rig.panel, "save").isEnabled());
    REQUIRE(rig.panel.saveMaterial().wasOk());
    REQUIRE(rig.panel.newMaterial().wasOk());
    CHECK(rig.panel.getMaterial().id == "new_material_2");
}

// === Layout, sizes, keyboard ==============================================================================

namespace
{
/** The button text fits with 6 px on each side (no "Dupli..."). */
bool textFits(juce::TextButton& button)
{
    const auto font = button.getLookAndFeel().getTextButtonFont(button, button.getHeight());
    juce::GlyphArrangement glyphs;
    glyphs.addLineOfText(font, button.getButtonText(), 0.0f, 0.0f);
    return glyphs.getBoundingBox(0, -1, true).getWidth() + 12.0f <= static_cast<float>(button.getWidth());
}

/** Every visible control of the panel (buttons, sliders, combo boxes, text editors) with its component id. */
std::vector<juce::Component*> interactiveControls(juce::Component& panel)
{
    std::vector<juce::Component*> found;
    std::function<void(juce::Component&)> visit = [&](juce::Component& parent)
    {
        for (auto* child : parent.getChildren())
        {
            if (!child->isVisible())
                continue;
            const bool control = dynamic_cast<juce::Button*>(child) != nullptr || dynamic_cast<juce::Slider*>(child) != nullptr
                                 || dynamic_cast<juce::ComboBox*>(child) != nullptr
                                 || dynamic_cast<juce::TextEditor*>(child) != nullptr
                                 || dynamic_cast<juce::ListBox*>(child) != nullptr;
            if (control && child->getComponentID().isNotEmpty())
                found.push_back(child);
            if (dynamic_cast<juce::Slider*>(child) == nullptr && dynamic_cast<juce::ComboBox*>(child) == nullptr
                && dynamic_cast<juce::ListBox*>(child) == nullptr)
                visit(*child);
        }
    };
    visit(panel);
    return found;
}
} // namespace

TEST_CASE("Material editor panel: nothing overflows, overlaps or hides at the editor sizes, controls are at least 24 px",
          "[plugin][materialeditor]")
{
    PanelRig rig("layout");
    auto& panel = rig.panel;
    auto* scroll = dynamic_cast<juce::Viewport*>(findDeep(panel, "scroll"));
    REQUIRE(scroll != nullptr);
    auto* body = scroll->getViewedComponent();
    REQUIRE(body != nullptr);

    // Panel heights of the dock at the four common sizes and at the minimum: the editor height minus the top bar and the
    // title row (wide editors), or minus the bar below the dock as well (880 x 560).
    for (const int height : { 1000, 784, 688, 640, 220 })
    {
        for (const auto* state : { "built-in", "draft with openings", "draft with a problem" })
        {
            INFO("panel height " << height << ", " << state);
            REQUIRE(panel.selectMaterial(juce::String(someBuiltIn().id)));
            if (juce::String(state) != "built-in")
            {
                REQUIRE(panel.duplicateMaterial().wasOk());
                setCombo(panel, "rule", static_cast<int>(nowave::PlacementRule::Openings) + 1);
            }
            if (juce::String(state) == "draft with a problem")
                setText(control<juce::TextEditor>(panel, "id"), "Bad Id");
            panel.setSize(339, height);

            // Footer and viewport are inside the panel; the body is exactly as wide as the viewport shows.
            for (const char* id : { "save", "apply" })
            {
                auto* button = dynamic_cast<juce::TextButton*>(findDeep(panel, id));
                REQUIRE(button != nullptr);
                CHECK(panel.getLocalBounds().contains(button->getBounds()));
                CHECK(textFits(*button));
                CHECK(button->getY() >= scroll->getBottom());
            }
            auto* status = findDeep(panel, "status");
            REQUIRE(status != nullptr);
            CHECK(status->getY() >= scroll->getBottom());
            CHECK(status->getBottom() <= findDeep(panel, "save")->getY());
            CHECK(panel.getLocalBounds().contains(status->getBounds()));
            CHECK(body->getWidth() <= scroll->getMaximumVisibleWidth());
            CHECK(body->getWidth() >= 339 - 16);

            const auto controls = interactiveControls(panel);
            REQUIRE(controls.size() > 20u);
            for (auto* item : controls)
            {
                INFO(item->getComponentID());
                const auto area = item->getParentComponent() == body ? item->getBounds() : panel.getLocalArea(item->getParentComponent(), item->getBounds());
                if (item->getParentComponent() == body)
                {
                    CHECK(area.getX() >= 0);
                    CHECK(area.getRight() <= body->getWidth());
                    CHECK(area.getRight() <= scroll->getMaximumVisibleWidth());
                }
                CHECK(item->getWidth() >= 24);
                CHECK(item->getHeight() >= 24);
                if (item->isEnabled()) // a disabled control (a built-in material) leaves the Tab order by design
                    CHECK(item->getWantsKeyboardFocus());
            }
            // No two controls overlap.
            for (std::size_t a = 0; a < controls.size(); ++a)
                for (std::size_t b = a + 1; b < controls.size(); ++b)
                {
                    if (controls[a]->getParentComponent() != controls[b]->getParentComponent())
                        continue;
                    INFO(controls[a]->getComponentID() << " / " << controls[b]->getComponentID());
                    CHECK_FALSE(controls[a]->getBounds().intersects(controls[b]->getBounds()));
                }
            // The four action buttons keep their text (no "Dupli...").
            for (const char* id : { "new", "duplicate", "import", "export", "surface-wall", "surface-floor",
                                    "surface-ceiling", "surface-furniture" })
            {
                auto* button = dynamic_cast<juce::TextButton*>(findDeep(panel, id));
                REQUIRE(button != nullptr);
                INFO(id);
                CHECK(textFits(*button));
            }
            // The body scrolls instead of growing wider; every control can be scrolled into view.
            CHECK(body->getHeight() > 0);
        }
    }
}

TEST_CASE("Material editor panel: a new problem scrolls its control into view in a small dock (P5-14)",
          "[plugin][materialeditor]")
{
    PanelRig rig("scrollproblem");
    auto& panel = rig.panel;
    panel.setSize(339, 300); // the dock at 880 x 560: only a few rows show
    auto& scroll = control<juce::Viewport>(panel, "scroll");
    REQUIRE(panel.duplicateMaterial().wasOk());
    REQUIRE(scroll.getViewedComponent()->getHeight() > scroll.getMaximumVisibleHeight() + 200); // there is something to scroll

    const auto visible = [&scroll](juce::Component& item)
    {
        const auto area = scroll.getViewedComponent()->getLocalArea(&item, item.getLocalBounds());
        return scroll.getViewArea().contains(area);
    };
    const auto scrollToEnd = [&scroll] { scroll.setViewPosition(0, scroll.getViewedComponent()->getHeight()); };

    SECTION("a bad ID: the ID field comes into view at every dock height")
    {
        // Dock heights of the common editors (1920 x 1080 ... 1280 x 720) and of 880 x 560.
        for (const int height : { 220, 300, 420, 640, 688, 784 })
        {
            INFO("panel height " << height);
            panel.setSize(339, height);
            auto& idField = control<juce::TextEditor>(panel, "id");
            setText(idField, "good_id");
            REQUIRE_FALSE(panel.isStatusError());
            scrollToEnd();
            if (height <= 420)
                REQUIRE_FALSE(visible(idField)); // a small dock: the problem would be out of sight
            setText(idField, "Bad Id");
            REQUIRE(panel.isStatusError());
            CHECK(visible(idField));
        }
    }
    SECTION("no surface: the first surface button comes into view")
    {
        scrollToEnd();
        for (const char* id : { "surface-wall", "surface-floor", "surface-ceiling", "surface-furniture" })
        {
            auto& chip = control<juce::TextButton>(panel, id);
            if (chip.getToggleState())
            {
                scrollToEnd();
                chip.setToggleState(false, juce::dontSendNotification); // a click: the state, then the action
                REQUIRE(static_cast<bool>(chip.onClick));
                chip.onClick();
            }
        }
        REQUIRE(panel.isStatusError());
        CHECK(visible(control<juce::TextButton>(panel, "surface-wall")));
    }
    SECTION("a band with its top below its bottom: the top slider comes into view")
    {
        setCombo(panel, "rule", static_cast<int>(nowave::PlacementRule::Band) + 1);
        auto& from = control<juce::Slider>(panel, "placement-heightFrom");
        auto& to = control<juce::Slider>(panel, "placement-heightTo");
        from.setValue(from.getMinimum(), juce::sendNotificationSync);
        to.setValue(to.getMaximum(), juce::sendNotificationSync);
        REQUIRE_FALSE(panel.isStatusError()); // a valid band: the top is above the bottom
        scroll.setViewPosition(0, 0);
        REQUIRE_FALSE(visible(to));
        to.setValue(to.getMinimum(), juce::sendNotificationSync);
        REQUIRE(panel.isStatusError());
        CHECK(visible(to));
    }
    SECTION("an unchanged problem does not pull the view back while the user scrolls")
    {
        auto& idField = control<juce::TextEditor>(panel, "id");
        setText(idField, "Bad Id");
        REQUIRE(visible(idField));
        scrollToEnd();
        setSlider(panel, "absorption-0", 0.5); // another edit; the problem is the same
        CHECK_FALSE(visible(idField));
    }
}

TEST_CASE("Material editor panel: the faulty field gets the danger edge, no other does (P5-14b)", "[plugin][materialeditor]")
{
    namespace tk = nowave::token;
    PanelRig rig("dangeredge");
    auto& panel = rig.panel;
    REQUIRE(panel.duplicateMaterial().wasOk());
    auto& idField = control<juce::TextEditor>(panel, "id");
    auto& nameField = control<juce::TextEditor>(panel, "name");

    const auto invalidCount = [&panel]
    {
        int count = 0;
        const std::function<void(juce::Component&)> walk = [&](juce::Component& root)
        {
            for (auto* child : root.getChildren())
            {
                count += nowave::NoCheatsLookAndFeel::isInvalid(*child) ? 1 : 0;
                walk(*child);
            }
        };
        walk(panel);
        return count;
    };
    // The edge as drawn: the pixel under the left border of the field, mid height.
    const auto edgePixel = [](juce::TextEditor& field)
    {
        const auto image = field.createComponentSnapshot(field.getLocalBounds(), true, 1.0f);
        return image.getPixelAt(0, field.getHeight() / 2);
    };

    REQUIRE_FALSE(panel.isStatusError());
    CHECK(invalidCount() == 0);
    CHECK(edgePixel(idField) == juce::Colour(tk::fieldBorder));

    SECTION("a bad ID marks the ID field, fixing it takes the mark away")
    {
        setText(idField, "Bad Id");
        REQUIRE(panel.isStatusError());
        CHECK(nowave::NoCheatsLookAndFeel::isInvalid(idField));
        CHECK_FALSE(nowave::NoCheatsLookAndFeel::isInvalid(nameField));
        CHECK(invalidCount() == 1);
        CHECK(edgePixel(idField) == juce::Colour(tk::danger)); // a token, not a literal
        setText(idField, "good_id");
        CHECK(invalidCount() == 0);
        CHECK(edgePixel(idField) == juce::Colour(tk::fieldBorder));
    }
    SECTION("the mark moves with the problem")
    {
        setText(idField, "Bad Id");
        setText(nameField, "   "); // the ID is still wrong: the first problem stays with the ID
        CHECK(nowave::NoCheatsLookAndFeel::isInvalid(idField));
        setText(idField, "good_id");
        CHECK(nowave::NoCheatsLookAndFeel::isInvalid(nameField));
        CHECK_FALSE(nowave::NoCheatsLookAndFeel::isInvalid(idField));
        CHECK(invalidCount() == 1);
        setText(nameField, "Fine");
        CHECK(invalidCount() == 0);
    }
    SECTION("a button (no surface) and a slider (band) are marked too")
    {
        for (const char* id : { "surface-wall", "surface-floor", "surface-ceiling", "surface-furniture" })
        {
            auto& chip = control<juce::TextButton>(panel, id);
            if (chip.getToggleState())
            {
                chip.setToggleState(false, juce::dontSendNotification);
                chip.onClick();
            }
        }
        REQUIRE(panel.isStatusError());
        CHECK(invalidCount() == 1);
        CHECK(nowave::NoCheatsLookAndFeel::isInvalid(control<juce::TextButton>(panel, "surface-wall")));
        control<juce::TextButton>(panel, "surface-wall").setToggleState(true, juce::dontSendNotification);
        control<juce::TextButton>(panel, "surface-wall").onClick();
        REQUIRE_FALSE(panel.isStatusError());
        CHECK(invalidCount() == 0);

        setCombo(panel, "rule", static_cast<int>(nowave::PlacementRule::Band) + 1);
        auto& to = control<juce::Slider>(panel, "placement-heightTo");
        to.setValue(to.getMinimum(), juce::sendNotificationSync);
        control<juce::Slider>(panel, "placement-heightFrom").setValue(control<juce::Slider>(panel, "placement-heightFrom").getMaximum(),
                                                                       juce::sendNotificationSync);
        REQUIRE(panel.isStatusError());
        CHECK(nowave::NoCheatsLookAndFeel::isInvalid(to));
        CHECK(invalidCount() == 1);
    }
    SECTION("a built-in material and a new material have no mark")
    {
        setText(idField, "Bad Id");
        REQUIRE(invalidCount() == 1);
        REQUIRE(panel.selectMaterial(juce::String(someBuiltIn().id)));
        CHECK(invalidCount() == 0);
    }
}

TEST_CASE("Material editor panel: Tab visits the controls in reading order", "[plugin][materialeditor]")
{
    PanelRig rig("tab");
    REQUIRE(rig.panel.duplicateMaterial().wasOk());
    setCombo(rig.panel, "texture", 2); // the tile size takes the focus only with a texture
    setCombo(rig.panel, "rule", static_cast<int>(nowave::PlacementRule::Openings) + 1);
    rig.panel.setSize(339, 700);
    const auto traverser = rig.panel.createKeyboardFocusTraverser();
    REQUIRE(traverser != nullptr);
    const auto all = traverser->getAllComponents(&rig.panel);
    std::vector<juce::String> ids;
    for (auto* component : all)
        if (component->getComponentID().isNotEmpty())
            ids.push_back(component->getComponentID());
    const std::vector<juce::String> order { "catalogue", "new", "duplicate", "import", "export", "name", "id", "class",
                                            "surface-wall", "surface-floor", "surface-ceiling", "surface-furniture",
                                            "absorption-0", "absorption-5", "scattering-0", "scattering-5", "style",
                                            "texture", "tile", "rule", "opening", "placement-panelWidth", "save", "apply" };
    int last = -1;
    for (const auto& id : order)
    {
        const auto where = std::find(ids.begin(), ids.end(), id);
        INFO(id);
        REQUIRE(where != ids.end());
        const int index = static_cast<int>(where - ids.begin());
        CHECK(index > last);
        last = index;
    }
}

TEST_CASE("Material editor panel: every control has an accessible name", "[plugin][materialeditor]")
{
    PanelRig rig("names");
    REQUIRE(rig.panel.duplicateMaterial().wasOk());
    setCombo(rig.panel, "rule", static_cast<int>(nowave::PlacementRule::Openings) + 1);
    rig.panel.setSize(339, 700);
    for (auto* control : interactiveControls(rig.panel))
    {
        INFO(control->getComponentID());
        const bool named = control->getTitle().isNotEmpty()
                           || (dynamic_cast<juce::Button*>(control) != nullptr
                               && dynamic_cast<juce::Button*>(control)->getButtonText().isNotEmpty());
        CHECK(named);
    }
}

// === Gallery (hidden): entwurf/material-nachher-*.png and material-<state>-*.png ==============================

TEST_CASE("Material editor gallery: the Materials panel in the editor at the common sizes", "[.ui-gallery][materialeditor]")
{
    struct Shot
    {
        int width, height;
    };
    const std::array<Shot, 5> sizes { { { 1920, 1080 }, { 1536, 864 }, { 1366, 768 }, { 1280, 720 }, { 880, 560 } } };
    const TempUserFolder temp("gallery");
    // The editor reads the default user folder: <NOWAVE_USER_DATA_DIR>/materials. The gallery points it at a
    // temporary folder, so it never reads or writes the real one.
    const ScopedUserDataDir environment(temp.folder.getFullPathName());
    {
        nowave::MaterialCatalog seed(temp.path() / "materials");
        auto walnut = userMaterial("walnut_panel", "Walnut panel");
        walnut.materialClass = nowave::MaterialClass::WoodPanel;
        walnut.placement.rule = nowave::PlacementRule::Openings;
        REQUIRE(seed.saveUser(walnut).ok());
        auto carpet = userMaterial("grey_carpet", "Grey carpet");
        carpet.materialClass = nowave::MaterialClass::Carpet;
        carpet.absorption = { 0.08f, 0.24f, 0.57f, 0.69f, 0.71f, 0.73f };
        REQUIRE(seed.saveUser(carpet).ok());
    }
    for (const auto& size : sizes)
    {
        const auto tag = juce::String(size.width) + "x" + juce::String(size.height);
        const auto shoot = [&](const char* state, auto prepare)
        {
            NoWaveAudioProcessor processor;
            processor.setDevice(nowave::DeviceId::cpu());
            REQUIRE(processor.loadRoomPreset(nowave::RoomPresetId::Studio).wasOk());
            // The editor reads the default user folder; tests never touch it, so the panel of the
            // gallery gets the temporary folder through its own catalogue.
            NoWaveAudioProcessorEditor editor(processor);
            editor.setSize(size.width, size.height);
            editor.getSidePanels().openPanel("materials");
            auto* panel = dynamic_cast<nowave::MaterialEditorPanel*>(editor.getSidePanels().getPanel("materials"));
            REQUIRE(panel != nullptr);
            prepare(*panel, processor);
            const auto file = nowave::plugintest::writeSnapshot(editor, juce::String("material-") + state + "-" + tag);
            INFO(state << " " << tag);
            CHECK(file != juce::File());
        };
        shoot("nachher", [](nowave::MaterialEditorPanel&, NoWaveAudioProcessor&) {});
        shoot("bearbeiten", [&](nowave::MaterialEditorPanel& panel, NoWaveAudioProcessor&)
              {
                  REQUIRE(panel.selectMaterial(juce::String(someBuiltIn().id)));
                  REQUIRE(panel.duplicateMaterial().wasOk());
                  setCombo(panel, "rule", static_cast<int>(nowave::PlacementRule::Openings) + 1);
                  setSlider(panel, "absorption-2", 0.62);
              });
        shoot("fehler", [&](nowave::MaterialEditorPanel& panel, NoWaveAudioProcessor&)
              {
                  REQUIRE(panel.duplicateMaterial().wasOk());
                  setText(*dynamic_cast<juce::TextEditor*>(findDeep(panel, "id")), "Bad Id");
              });
    }
}
