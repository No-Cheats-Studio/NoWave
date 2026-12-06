// Material catalogue and material editor (phase-5 plan P5-10, Q11, label materialeditor). P5-01
// registers the file with the contract of the frozen catalogue interface (ui/MaterialCatalog.h);
// P5-10 adds the user folder, the scene materials, save, import, export and apply. The user folder
// is always a temporary folder here, never the app data folder.

#include "PluginProcessor.h"
#include "ui/MaterialCatalog.h"
#include "ui/MaterialEditorPanel.h"

#include <nowave/material/MaterialLibrary.h>

#include <catch2/catch_test_macros.hpp>

#include <filesystem>
#include <map>
#include <string>

namespace
{
/** A fresh temporary user folder (not created), removed at the end of the scope. */
struct TempUserFolder
{
    juce::File folder = juce::File::getSpecialLocation(juce::File::tempDirectory).getChildFile("nowave_p501_materials");
    TempUserFolder() { folder.deleteRecursively(); }
    ~TempUserFolder() { folder.deleteRecursively(); }
    std::filesystem::path path() const { return std::filesystem::path(folder.getFullPathName().toWideCharPointer()); }
};
} // namespace

TEST_CASE("Material catalogue contract: every built-in material once, read-only, user folder from the caller",
          "[plugin][materialeditor]")
{
    const TempUserFolder temp;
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
    CHECK_FALSE(temp.folder.getChildFile(juce::String(first.id) + ".json").exists());

    catalog.setScene(nullptr);
    CHECK(seen.size() == catalog.entries().size());
}

TEST_CASE("Material editor panel: created on a processor and a catalogue", "[plugin][materialeditor]")
{
    const TempUserFolder temp;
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
