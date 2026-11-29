// [material][data]: placeholder from P2-01. P2-03 replaces it with the data tests of the 24
// built-in materials, 18 classes and the reference list; until then the built-in set is empty.
#include <nowave/material/MaterialLibrary.h>

#include <catch2/catch_test_macros.hpp>

using namespace nowave;

TEST_CASE("Material data: placeholder until P2-03 (no built-in materials yet)", "[material][data]")
{
    CHECK(MaterialLibrary::builtIn().size() == 0u);
    CHECK(MaterialLibrary::builtInDiagnostics().empty());
    CHECK(kMaterialClassCount == 18);
}
