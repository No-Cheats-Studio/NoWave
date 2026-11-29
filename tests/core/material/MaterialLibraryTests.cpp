// [material][library]: placeholder from P2-01. P2-02 replaces it with the tests of the material
// library, name matching and the user folder; until then it pins the stub contract and the
// special members of the pimpl.
#include <nowave/material/MaterialLibrary.h>

#include <catch2/catch_test_macros.hpp>

#include <stdexcept>
#include <utility>

using namespace nowave;

TEST_CASE("Material library: placeholder until P2-02 (stub reports not_implemented)", "[material][library]")
{
    MaterialLibrary library;
    CHECK(library.size() == 0u);
    CHECK(library.find("plaster") == nullptr);
    CHECK(library.match("Oak_Floor.001") == nullptr);
    CHECK_THROWS_AS(library.at(0), std::out_of_range);

    const Result<std::size_t> added = library.add(MaterialDefinition {});
    CHECK_FALSE(added.ok());
    REQUIRE(added.diagnostics.size() == 1);
    CHECK(added.diagnostics.front().code == "not_implemented");

    MaterialLibrary copy(library);
    MaterialLibrary moved(std::move(copy));
    copy = moved;
    CHECK(copy.size() == 0u);
    CHECK(moved.size() == 0u);
}
