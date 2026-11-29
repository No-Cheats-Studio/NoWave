// [generator][furnishing]: placeholder from P2-01. P2-06 replaces it with the tests of the
// furniture catalogue, styles, placement and geometry (plan 3.7); until then the catalogue is empty.
#include <nowave/generator/FurnitureCatalog.h>

#include "generator/Furnishing.h"

#include <catch2/catch_test_macros.hpp>

using namespace nowave;
using namespace nowave::generator;

TEST_CASE("Furnishing: placeholder until P2-06 (empty catalogue, no furniture)", "[generator][furnishing]")
{
    CHECK(furnitureStyleKeys().empty());
    CHECK(furnitureItemKeys().empty());
    CHECK(builtInFurnitureCatalog().items.empty());

    const FurnishingResult result = furnish(FurnishingInput {}, builtInFurnitureCatalog());
    CHECK(result.placed.empty());
}
