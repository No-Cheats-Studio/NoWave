#include "viewport/ModelCatalog.h"

#include "viewport/ModelKit.h"

#include <nowave/generator/FurnitureCatalog.h>

#include <glm/gtc/matrix_transform.hpp>

#include <array>
#include <cmath>
#include <map>
#include <string>

namespace nowave::viewport
{
namespace
{
using modelkit::HullBuilder;
using V = glm::vec3;
using Colour = glm::vec4;

// ---------------------------------------------------------------------------------------------
// Part colours. Furniture is coloured by material (the built-in material ids of the catalogue:
// solid_wood, wood_panel, upholstery, metal, glass_window, mineral_wool, audience); the second
// tone of a material is used for contrast between neighbouring parts. White (1, 1, 1, 1) is
// reserved for the group colour of the emitter models and never appears in furniture.
// ---------------------------------------------------------------------------------------------
constexpr Colour kPlaceholderTint { 0.72f, 0.72f, 0.72f, 1.0f };
constexpr Colour kGroupTint { 1.0f, 1.0f, 1.0f, 1.0f };

constexpr Colour kSolidWood { 0.52f, 0.37f, 0.25f, 1.0f };
constexpr Colour kDarkWood { 0.32f, 0.23f, 0.17f, 1.0f };
// Legs, posts and the sides of the mixing console (P5-12): a pale ash. The dark tone of the legs
// vanished on the parquet of the studio and the living room (P4-09); this is the second tone.
constexpr Colour kLegWood { 0.84f, 0.68f, 0.50f, 1.0f };
constexpr Colour kWoodPanel { 0.70f, 0.58f, 0.43f, 1.0f };
constexpr Colour kWoodPanelLight { 0.78f, 0.67f, 0.52f, 1.0f };
constexpr Colour kFabric { 0.38f, 0.45f, 0.58f, 1.0f };
constexpr Colour kFabricLight { 0.49f, 0.56f, 0.69f, 1.0f };
constexpr Colour kLinen { 0.86f, 0.87f, 0.89f, 1.0f };
constexpr Colour kMetal { 0.62f, 0.65f, 0.70f, 1.0f };
constexpr Colour kMetalDark { 0.30f, 0.32f, 0.37f, 1.0f };
constexpr Colour kBlack { 0.14f, 0.15f, 0.18f, 1.0f };
constexpr Colour kGlass { 0.50f, 0.68f, 0.80f, 1.0f };
constexpr Colour kWool { 0.80f, 0.70f, 0.42f, 1.0f };
constexpr Colour kWoolDark { 0.40f, 0.36f, 0.26f, 1.0f };
constexpr Colour kKeyWhite { 0.90f, 0.91f, 0.92f, 1.0f };
constexpr Colour kCarBody { 0.62f, 0.34f, 0.32f, 1.0f };
constexpr Colour kLampFront { 0.95f, 0.92f, 0.75f, 1.0f };
constexpr Colour kLampRear { 0.82f, 0.20f, 0.20f, 1.0f };
constexpr Colour kLedGreen { 0.30f, 0.85f, 0.45f, 1.0f };
constexpr Colour kLedAmber { 0.95f, 0.70f, 0.20f, 1.0f };
constexpr Colour kSkin { 0.86f, 0.74f, 0.65f, 1.0f };
constexpr Colour kClothA { 0.55f, 0.36f, 0.40f, 1.0f };
constexpr Colour kClothB { 0.36f, 0.50f, 0.45f, 1.0f };
constexpr Colour kClothC { 0.62f, 0.55f, 0.36f, 1.0f };
constexpr Colour kTrousers { 0.22f, 0.24f, 0.30f, 1.0f };
constexpr Colour kDriver { 0.24f, 0.24f, 0.28f, 1.0f };

constexpr std::array<Colour, 6> kBookColours { {
    { 0.64f, 0.30f, 0.28f, 1.0f },
    { 0.30f, 0.45f, 0.62f, 1.0f },
    { 0.78f, 0.66f, 0.32f, 1.0f },
    { 0.34f, 0.55f, 0.42f, 1.0f },
    { 0.56f, 0.40f, 0.62f, 1.0f },
    { 0.82f, 0.80f, 0.74f, 1.0f },
} };

constexpr int kRoundSegments = 12;
constexpr int kThinSegments = 8;

/** Four legs of a square section below a piece: centres at (+-x, +-z). */
void legs4(HullBuilder& b, float x, float z, float thickness, float height, Colour tint)
{
    const float h = 0.5f * thickness;
    for (const float sx : { -1.0f, 1.0f })
        for (const float sz : { -1.0f, 1.0f })
            b.box({ sx * x - h, 0.0f, sz * z - h }, { sx * x + h, height, sz * z + h }, tint);
}

/** Leg of a tripod from the collar `top` down to the floor at (footX, footZ): the lowest rim point of the cap touches y = 0. */
void tripodLeg(HullBuilder& b, V top, float footX, float footZ, float radius, int segments, Colour tint)
{
    const float horizontal = std::hypot(footX - top.x, footZ - top.z);
    const float footY = radius * horizontal / std::hypot(horizontal, top.y);
    b.strut(top, { footX, footY, footZ }, radius, segments, tint);
}

// ---------------------------------------------------------------------------------------------
// Furniture. Sizes are the hull of the stand-in (width x, height y, depth z in metres); the shapes
// are designed in these sizes and keep their proportions when the piece is scaled. Front = -z,
// back = +z. Every shape touches its hull on all sides except the hull height of a floor piece
// at y = 0 (checked by the tests). Triangle budget: 600.
// ---------------------------------------------------------------------------------------------

void armchair(HullBuilder& b)
{
    legs4(b, 0.38f, 0.38f, 0.06f, 0.10f, kLegWood);
    b.box({ -0.425f, 0.10f, -0.425f }, { -0.275f, 0.62f, 0.425f }, kFabric);           // arms
    b.box({ 0.275f, 0.10f, -0.425f }, { 0.425f, 0.62f, 0.425f }, kFabric);
    b.box({ -0.275f, 0.10f, -0.425f }, { 0.275f, 0.30f, 0.425f }, kFabric);            // seat frame
    b.box({ -0.27f, 0.30f, -0.42f }, { 0.27f, 0.45f, 0.20f }, kFabricLight);           // seat cushion
    b.box({ -0.425f, 0.30f, 0.225f }, { 0.425f, 0.85f, 0.425f }, kFabric);             // back
    b.box({ -0.27f, 0.45f, 0.10f }, { 0.27f, 0.80f, 0.225f }, kFabricLight);           // back cushion
}

void audienceRow(HullBuilder& b)
{
    b.box({ -1.0f, 0.36f, -0.20f }, { 1.0f, 0.42f, 0.25f }, kDarkWood);                // seat bench
    b.box({ -1.0f, 0.42f, 0.22f }, { 1.0f, 0.62f, 0.25f }, kDarkWood);                 // bench back
    const std::array<Colour, 3> cloth { kClothA, kClothB, kClothC };
    for (int i = 0; i < 5; ++i)
    {
        const float x = -0.8f + 0.4f * static_cast<float>(i);
        const Colour top = cloth[static_cast<std::size_t>(i) % cloth.size()];
        b.box({ x - 0.14f, 0.0f, -0.25f }, { x - 0.04f, 0.40f, -0.14f }, kTrousers);   // shins
        b.box({ x + 0.04f, 0.0f, -0.25f }, { x + 0.14f, 0.40f, -0.14f }, kTrousers);
        b.box({ x - 0.15f, 0.40f, -0.25f }, { x + 0.15f, 0.50f, 0.06f }, kTrousers);   // thighs
        b.box({ x - 0.17f, 0.50f, 0.02f }, { x + 0.17f, 0.80f, 0.22f }, top);          // torso
        b.sphere({ x, 0.82f, 0.12f }, { 0.08f, 0.08f, 0.09f }, 8, 4, kSkin);           // head
    }
}

void bed(HullBuilder& b)
{
    legs4(b, 0.77f, 0.97f, 0.06f, 0.12f, kLegWood);
    b.box({ -0.80f, 0.12f, -1.0f }, { 0.80f, 0.30f, 0.90f }, kSolidWood);              // frame
    b.box({ -0.76f, 0.30f, -0.96f }, { 0.76f, 0.50f, 0.88f }, kLinen);                 // mattress
    b.box({ -0.78f, 0.50f, -0.96f }, { 0.78f, 0.55f, 0.20f }, kFabric);                // duvet
    b.box({ -0.70f, 0.50f, 0.50f }, { -0.05f, 0.60f, 0.86f }, kLinen);                 // pillows
    b.box({ 0.05f, 0.50f, 0.50f }, { 0.70f, 0.60f, 0.86f }, kLinen);
    b.box({ -0.80f, 0.12f, 0.90f }, { 0.80f, 1.0f, 1.0f }, kWoodPanel);                // headboard
}

void bench(HullBuilder& b)
{
    b.box({ -0.75f, 0.40f, -0.20f }, { 0.75f, 0.45f, 0.20f }, kSolidWood);             // seat board
    b.box({ -0.70f, 0.0f, -0.17f }, { -0.64f, 0.40f, 0.17f }, kLegWood);               // slab legs
    b.box({ 0.64f, 0.0f, -0.17f }, { 0.70f, 0.40f, 0.17f }, kLegWood);
    b.box({ -0.64f, 0.22f, -0.015f }, { 0.64f, 0.26f, 0.015f }, kLegWood);             // stretcher
}

void bookshelf(HullBuilder& b)
{
    b.box({ -0.50f, 0.0f, -0.15f }, { -0.47f, 2.0f, 0.15f }, kWoodPanel);              // sides
    b.box({ 0.47f, 0.0f, -0.15f }, { 0.50f, 2.0f, 0.15f }, kWoodPanel);
    b.box({ -0.50f, 1.97f, -0.15f }, { 0.50f, 2.0f, 0.15f }, kWoodPanel);              // top
    b.box({ -0.47f, 0.0f, -0.15f }, { 0.47f, 0.06f, 0.15f }, kDarkWood);               // plinth
    b.box({ -0.47f, 0.06f, 0.13f }, { 0.47f, 1.97f, 0.15f }, kWoodPanelLight);         // back
    constexpr std::array<float, 6> widths { 0.035f, 0.05f, 0.04f, 0.055f, 0.03f, 0.045f };
    constexpr std::array<float, 6> heights { 0.27f, 0.22f, 0.25f, 0.19f, 0.26f, 0.23f };
    float floorY = 0.06f;
    for (int level = 0; level < 5; ++level)
    {
        if (level < 4)
            b.box({ -0.47f, floorY + 0.37f, -0.13f }, { 0.47f, floorY + 0.40f, 0.13f }, kWoodPanel); // shelf board
        float x = -0.44f;
        for (std::size_t i = 0; i < widths.size(); ++i)
        {
            const std::size_t k = (i + static_cast<std::size_t>(level) * 2) % kBookColours.size();
            const float h = std::min(heights[(i + static_cast<std::size_t>(level)) % heights.size()], level == 4 ? 0.28f : 0.34f);
            b.box({ x, floorY, -0.09f }, { x + widths[i], floorY + h, 0.11f }, kBookColours[k]);
            x += widths[i] + 0.004f;
        }
        if (level == 1 || level == 3)
            b.box({ 0.10f, floorY, -0.12f }, { 0.40f, floorY + 0.24f, 0.12f }, kFabric); // a storage box
        floorY += 0.40f;
    }
}

void cabinetLow(HullBuilder& b)
{
    b.box({ -0.65f, 0.0f, -0.20f }, { 0.65f, 0.10f, 0.20f }, kDarkWood);               // plinth
    b.box({ -0.69f, 0.10f, -0.19f }, { 0.69f, 0.77f, 0.225f }, kSolidWood);            // carcass
    b.box({ -0.70f, 0.77f, -0.225f }, { 0.70f, 0.80f, 0.225f }, kSolidWood);           // top
    constexpr std::array<std::array<float, 2>, 3> doors { { { -0.68f, -0.235f }, { -0.225f, 0.225f }, { 0.235f, 0.68f } } };
    for (const auto& d : doors)
        b.box({ d[0], 0.12f, -0.21f }, { d[1], 0.75f, -0.19f }, kWoodPanelLight);
    b.box({ -0.28f, 0.40f, -0.225f }, { -0.26f, 0.60f, -0.21f }, kMetal);              // handles
    b.box({ 0.26f, 0.40f, -0.225f }, { 0.28f, 0.60f, -0.21f }, kMetal);
    b.box({ -0.01f, 0.60f, -0.225f }, { 0.01f, 0.64f, -0.21f }, kMetal);
}

void car(HullBuilder& b)
{
    for (const float sx : { -1.0f, 1.0f })
        for (const float sz : { -1.0f, 1.0f })
        {
            const float x = sx * 0.79f, z = sz * 1.35f;
            b.strut({ x - 0.10f, 0.32f, z }, { x + 0.10f, 0.32f, z }, 0.32f, kRoundSegments, kBlack);   // wheels
            b.strut({ x - 0.11f, 0.32f, z }, { x + 0.11f, 0.32f, z }, 0.14f, kRoundSegments, kMetal);   // rims
        }
    b.box({ -0.85f, 0.18f, -2.10f }, { 0.85f, 0.28f, 2.10f }, kBlack);                  // underbody
    b.box({ -0.90f, 0.28f, -2.16f }, { 0.90f, 0.80f, 2.16f }, kCarBody);                // body
    b.box({ -0.90f, 0.28f, -2.20f }, { 0.90f, 0.50f, -2.16f }, kBlack);                 // bumpers
    b.box({ -0.90f, 0.28f, 2.16f }, { 0.90f, 0.50f, 2.20f }, kBlack);
    b.box({ -0.80f, 0.56f, -2.20f }, { -0.50f, 0.68f, -2.16f }, kLampFront);            // lamps
    b.box({ 0.50f, 0.56f, -2.20f }, { 0.80f, 0.68f, -2.16f }, kLampFront);
    b.box({ -0.80f, 0.56f, 2.16f }, { -0.50f, 0.68f, 2.20f }, kLampRear);
    b.box({ 0.50f, 0.56f, 2.16f }, { 0.80f, 0.68f, 2.20f }, kLampRear);
    b.box({ -0.80f, 0.80f, -0.80f }, { 0.80f, 1.30f, 1.20f }, kGlass);                  // cabin
    b.box({ -0.80f, 1.30f, -0.90f }, { 0.80f, 1.35f, 1.30f }, kCarBody);                // roof
    for (const float sx : { -1.0f, 1.0f })                                              // pillars
    {
        const float x0 = sx > 0.0f ? 0.74f : -0.80f, x1 = sx > 0.0f ? 0.80f : -0.74f;
        b.box({ x0, 0.80f, -0.90f }, { x1, 1.30f, -0.80f }, kCarBody);
        b.box({ x0, 0.80f, 1.20f }, { x1, 1.30f, 1.30f }, kCarBody);
    }
}

void chair(HullBuilder& b)
{
    b.box({ -0.205f, 0.0f, -0.205f }, { -0.165f, 0.42f, -0.165f }, kLegWood);          // front legs
    b.box({ 0.165f, 0.0f, -0.205f }, { 0.205f, 0.42f, -0.165f }, kLegWood);
    b.box({ -0.225f, 0.0f, 0.175f }, { -0.185f, 0.90f, 0.225f }, kLegWood);            // back posts
    b.box({ 0.185f, 0.0f, 0.175f }, { 0.225f, 0.90f, 0.225f }, kLegWood);
    b.box({ -0.225f, 0.42f, -0.225f }, { 0.225f, 0.46f, 0.20f }, kSolidWood);          // seat
    b.box({ -0.20f, 0.46f, -0.20f }, { 0.20f, 0.49f, 0.17f }, kFabric);                // pad
    b.box({ -0.185f, 0.52f, 0.185f }, { 0.185f, 0.80f, 0.215f }, kSolidWood);          // back panel
    b.box({ -0.225f, 0.82f, 0.175f }, { 0.225f, 0.90f, 0.225f }, kSolidWood);          // top rail
}

void coffeeTable(HullBuilder& b)
{
    legs4(b, 0.44f, 0.21f, 0.05f, 0.34f, kLegWood);
    b.box({ -0.50f, 0.34f, -0.275f }, { 0.50f, 0.38f, 0.275f }, kSolidWood);           // top
    b.box({ -0.44f, 0.12f, -0.20f }, { 0.44f, 0.15f, 0.20f }, kWoodPanel);             // lower shelf
}

void cornerBassTrap(HullBuilder& b)
{
    // Four mineral wool modules between dark frame plates, in the corner prism of the stand-in.
    constexpr float plate = 0.04f, module = 0.45f;
    for (int k = 0; k < 5; ++k)
    {
        const float y = static_cast<float>(k) * (plate + module);
        b.prism({ -0.30f, y, -0.30f }, { 0.30f, y + plate, 0.30f }, false, false, kWoolDark);
        if (k < 4)
            b.prism({ -0.30f, y + plate, -0.30f }, { 0.30f, y + plate + module, 0.30f }, false, false, kWool);
    }
}

void desk(HullBuilder& b)
{
    b.box({ -0.70f, 0.72f, -0.35f }, { 0.70f, 0.76f, 0.35f }, kWoodPanel);             // top
    b.box({ 0.30f, 0.0f, -0.30f }, { 0.68f, 0.72f, 0.30f }, kSolidWood);               // drawer pedestal
    for (int i = 0; i < 3; ++i)
    {
        const float y0 = 0.04f + 0.23f * static_cast<float>(i), y1 = y0 + 0.20f;
        b.box({ 0.32f, y0, -0.315f }, { 0.66f, y1, -0.30f }, kWoodPanelLight);         // drawer fronts
        b.box({ 0.45f, 0.5f * (y0 + y1) - 0.01f, -0.325f }, { 0.53f, 0.5f * (y0 + y1) + 0.01f, -0.315f }, kMetal);
    }
    b.box({ -0.675f, 0.0f, -0.30f }, { -0.625f, 0.72f, 0.30f }, kSolidWood);           // side panel
    b.box({ -0.625f, 0.25f, 0.26f }, { 0.30f, 0.72f, 0.30f }, kSolidWood);             // modesty panel
}

void diningTable(HullBuilder& b)
{
    legs4(b, 0.65f, 0.30f, 0.07f, 0.72f, kLegWood);
    b.box({ -0.80f, 0.72f, -0.45f }, { 0.80f, 0.76f, 0.45f }, kSolidWood);             // top
    for (const float sz : { -1.0f, 1.0f })                                              // aprons
        b.box({ -0.615f, 0.62f, sz * 0.30f - 0.012f }, { 0.615f, 0.72f, sz * 0.30f + 0.012f }, kSolidWood);
    for (const float sx : { -1.0f, 1.0f })
        b.box({ sx * 0.65f - 0.012f, 0.62f, -0.265f }, { sx * 0.65f + 0.012f, 0.72f, 0.265f }, kSolidWood);
}

void equipmentRack(HullBuilder& b)
{
    b.box({ -0.30f, 0.0f, -0.30f }, { -0.28f, 1.80f, 0.30f }, kMetalDark);             // sides
    b.box({ 0.28f, 0.0f, -0.30f }, { 0.30f, 1.80f, 0.30f }, kMetalDark);
    b.box({ -0.28f, 1.78f, -0.30f }, { 0.28f, 1.80f, 0.30f }, kMetalDark);             // top
    b.box({ -0.28f, 0.0f, -0.30f }, { 0.28f, 0.06f, 0.30f }, kMetalDark);              // base
    b.box({ -0.28f, 0.06f, 0.27f }, { 0.28f, 1.78f, 0.30f }, kBlack);                  // back
    b.box({ -0.28f, 0.06f, -0.30f }, { -0.26f, 1.78f, -0.27f }, kMetal);               // front rails
    b.box({ 0.26f, 0.06f, -0.30f }, { 0.28f, 1.78f, -0.27f }, kMetal);
    struct Unit
    {
        float y0, y1;
        bool vent;
    };
    constexpr std::array<Unit, 12> units { { { 0.10f, 0.18f, false }, { 0.20f, 0.28f, false }, { 0.30f, 0.38f, false },
                                             { 0.40f, 0.60f, true },  { 0.62f, 0.70f, false }, { 0.72f, 0.80f, false },
                                             { 0.82f, 1.02f, true },  { 1.04f, 1.12f, false }, { 1.14f, 1.22f, false },
                                             { 1.24f, 1.44f, true },  { 1.46f, 1.54f, false }, { 1.56f, 1.64f, false } } };
    for (const Unit& u : units)
    {
        b.box({ -0.26f, u.y0, -0.295f }, { 0.26f, u.y1, -0.27f }, u.vent ? kMetalDark : kBlack);
        if (!u.vent && u.y1 < 1.30f)
        {
            b.box({ -0.23f, u.y0 + 0.025f, -0.30f }, { -0.20f, u.y0 + 0.055f, -0.295f }, kLedGreen);
            b.box({ -0.17f, u.y0 + 0.025f, -0.30f }, { -0.14f, u.y0 + 0.055f, -0.295f }, kLedAmber);
        }
    }
}

void grandPiano(HullBuilder& b)
{
    // The case narrows to the tail in steps (the bass side stays straight); lid on top.
    struct Segment
    {
        float z0, z1, xMax;
    };
    constexpr std::array<Segment, 4> segments { { { 0.0f, 0.40f, 0.75f }, { -0.40f, 0.0f, 0.65f },
                                                   { -0.80f, -0.40f, 0.45f }, { -1.0f, -0.80f, 0.15f } } };
    for (const Segment& s : segments)
    {
        b.box({ -0.75f, 0.66f, s.z0 }, { s.xMax, 0.88f, s.z1 }, kDarkWood);            // case
        b.box({ -0.75f, 0.88f, s.z0 }, { s.xMax, 0.95f, s.z1 }, kSolidWood);           // lid
    }
    b.box({ -0.65f, 0.66f, 0.40f }, { 0.65f, 0.70f, 0.60f }, kDarkWood);               // key bed
    b.box({ -0.65f, 0.70f, 0.40f }, { -0.62f, 0.80f, 0.60f }, kDarkWood);              // key cheeks
    b.box({ 0.62f, 0.70f, 0.40f }, { 0.65f, 0.80f, 0.60f }, kDarkWood);
    b.box({ -0.62f, 0.70f, 0.42f }, { 0.62f, 0.725f, 0.60f }, kKeyWhite);              // keys
    for (const float x : { -0.50f, -0.38f, -0.14f, -0.02f, 0.22f, 0.34f })
        b.box({ x - 0.012f, 0.725f, 0.49f }, { x + 0.012f, 0.745f, 0.60f }, kBlack);
    for (const V leg : { V { -0.66f, 0.0f, 0.33f }, V { 0.66f, 0.0f, 0.33f }, V { -0.55f, 0.0f, -0.86f } })
        b.cylinder(leg, 0.66f, { 0.045f, 0.045f }, kThinSegments, kDarkWood);
    b.box({ -0.40f, 0.44f, 0.64f }, { 0.40f, 0.50f, 1.0f }, kFabric);                  // stool seat
    for (const float x : { -0.36f, 0.36f })
        for (const float z : { 0.68f, 0.96f })
            b.box({ x - 0.02f, 0.0f, z - 0.02f }, { x + 0.02f, 0.44f, z + 0.02f }, kDarkWood);
}

void mixingConsole(HullBuilder& b)
{
    b.box({ -0.75f, 0.0f, -0.40f }, { -0.68f, 0.70f, 0.40f }, kLegWood);               // sides
    b.box({ 0.68f, 0.0f, -0.40f }, { 0.75f, 0.70f, 0.40f }, kLegWood);
    b.box({ -0.75f, 0.70f, -0.40f }, { 0.75f, 0.76f, 0.40f }, kMetalDark);             // surface
    b.box({ -0.72f, 0.76f, -0.40f }, { 0.72f, 0.95f, -0.14f }, kBlack);                // meter bridge
    for (int i = 0; i < 8; ++i)
    {
        const float xc = -0.60f + 0.17f * static_cast<float>(i);
        b.box({ xc - 0.06f, 0.76f, -0.10f }, { xc + 0.06f, 0.765f, 0.36f }, kBlack);   // channel strips
        b.box({ xc - 0.015f, 0.765f, 0.10f }, { xc + 0.015f, 0.785f, 0.15f }, kKeyWhite); // faders
        b.box({ xc - 0.02f, 0.765f, -0.05f }, { xc + 0.02f, 0.78f, -0.01f },
              i % 3 == 0 ? kLedAmber : (i % 3 == 1 ? kFabricLight : kLampRear));       // knobs
        b.box({ xc - 0.03f, 0.80f, -0.14f }, { xc + 0.03f, 0.90f, -0.135f }, kLedGreen); // meters
    }
}

void monitorStand(HullBuilder& b)
{
    b.cylinder({ 0.0f, 0.0f, 0.0f }, 0.03f, { 0.15f, 0.15f }, kRoundSegments, kMetalDark); // base
    b.cylinder({ 0.0f, 0.03f, 0.0f }, 0.97f, { 0.03f, 0.03f }, kThinSegments, kMetal);     // pole
    b.box({ -0.15f, 1.0f, -0.14f }, { 0.15f, 1.4f, 0.15f }, kBlack);                       // monitor wedge
    b.strut({ 0.0f, 1.14f, -0.15f }, { 0.0f, 1.14f, -0.14f }, 0.10f, kRoundSegments, kDriver);
    b.strut({ 0.0f, 1.30f, -0.15f }, { 0.0f, 1.30f, -0.14f }, 0.035f, kThinSegments, kMetal);
}

void pianoUpright(HullBuilder& b)
{
    b.box({ -0.72f, 0.0f, -0.22f }, { 0.72f, 0.10f, 0.28f }, kDarkWood);               // plinth
    b.box({ -0.75f, 0.10f, -0.20f }, { 0.75f, 0.65f, 0.30f }, kSolidWood);             // lower case
    b.box({ -0.75f, 0.65f, -0.30f }, { 0.75f, 0.70f, -0.05f }, kDarkWood);             // key slip
    b.box({ -0.62f, 0.70f, -0.28f }, { 0.62f, 0.725f, -0.07f }, kKeyWhite);            // keys
    for (const float x : { -0.50f, -0.38f, -0.14f, -0.02f, 0.22f, 0.34f })
        b.box({ x - 0.012f, 0.725f, -0.28f }, { x + 0.012f, 0.745f, -0.17f }, kBlack);
    b.box({ -0.75f, 0.70f, -0.05f }, { 0.75f, 1.22f, 0.30f }, kSolidWood);             // upper case
    b.box({ -0.75f, 1.22f, -0.10f }, { 0.75f, 1.25f, 0.30f }, kDarkWood);              // lid
    b.box({ -0.55f, 0.94f, -0.14f }, { 0.55f, 0.97f, -0.05f }, kDarkWood);             // music desk
    b.box({ -0.12f, 0.02f, -0.25f }, { -0.04f, 0.04f, -0.15f }, kMetal);               // pedals
    b.box({ 0.04f, 0.02f, -0.25f }, { 0.12f, 0.04f, -0.15f }, kMetal);
}

void receptionDesk(HullBuilder& b)
{
    b.box({ -0.95f, 0.0f, -0.30f }, { 0.95f, 0.08f, 0.30f }, kBlack);                  // plinth
    b.box({ -1.0f, 0.08f, -0.30f }, { 1.0f, 1.05f, 0.36f }, kSolidWood);               // body
    b.box({ -1.10f, 1.05f, -0.40f }, { 1.10f, 1.10f, 0.40f }, kDarkWood);              // counter top
    for (int i = 0; i < 4; ++i)
    {
        const float x0 = -0.96f + 0.49f * static_cast<float>(i);
        b.box({ x0, 0.14f, -0.33f }, { x0 + 0.45f, 0.98f, -0.30f }, kWoodPanelLight);  // facade panels
    }
}

void schoolDesk(HullBuilder& b)
{
    b.box({ -0.30f, 0.72f, -0.45f }, { 0.30f, 0.76f, 0.05f }, kWoodPanel);             // desk top
    for (const float x : { -0.245f, 0.245f })
        for (const float z : { -0.42f, -0.03f })
            b.box({ x - 0.015f, 0.0f, z - 0.015f }, { x + 0.015f, 0.72f, z + 0.015f }, kMetalDark);
    b.box({ -0.25f, 0.50f, -0.40f }, { 0.25f, 0.53f, 0.0f }, kSolidWood);              // book rack
    b.box({ -0.20f, 0.42f, 0.05f }, { 0.20f, 0.46f, 0.45f }, kWoodPanel);              // seat
    b.box({ -0.20f, 0.50f, 0.42f }, { 0.20f, 0.72f, 0.45f }, kWoodPanel);              // backrest
    for (const float x : { -0.17f, 0.17f })
    {
        b.box({ x - 0.015f, 0.0f, 0.075f }, { x + 0.015f, 0.42f, 0.105f }, kMetalDark);
        b.box({ x - 0.015f, 0.0f, 0.39f }, { x + 0.015f, 0.42f, 0.42f }, kMetalDark);
        b.box({ x - 0.015f, 0.42f, 0.40f }, { x + 0.015f, 0.72f, 0.44f }, kMetalDark); // back posts
    }
}

void sofa(HullBuilder& b)
{
    legs4(b, 0.93f, 0.40f, 0.06f, 0.10f, kLegWood);
    b.box({ -1.0f, 0.10f, -0.45f }, { -0.80f, 0.70f, 0.45f }, kFabric);                // arms
    b.box({ 0.80f, 0.10f, -0.45f }, { 1.0f, 0.70f, 0.45f }, kFabric);
    b.box({ -0.80f, 0.10f, -0.45f }, { 0.80f, 0.40f, 0.45f }, kFabric);                // frame
    b.box({ -0.80f, 0.40f, 0.20f }, { 0.80f, 0.85f, 0.45f }, kFabric);                 // back
    b.box({ -0.80f, 0.40f, -0.44f }, { -0.005f, 0.50f, 0.20f }, kFabricLight);         // seat cushions
    b.box({ 0.005f, 0.40f, -0.44f }, { 0.80f, 0.50f, 0.20f }, kFabricLight);
    b.box({ -0.78f, 0.50f, 0.04f }, { -0.02f, 0.80f, 0.20f }, kFabricLight);           // back cushions
    b.box({ 0.02f, 0.50f, 0.04f }, { 0.78f, 0.80f, 0.20f }, kFabricLight);
}

void stageRiser(HullBuilder& b)
{
    b.box({ -1.45f, 0.0f, -0.95f }, { 1.45f, 0.06f, 0.95f }, kBlack);                  // feet
    b.box({ -1.47f, 0.06f, -0.97f }, { 1.47f, 0.54f, 0.97f }, kMetalDark);             // skirt
    b.box({ -1.50f, 0.54f, -1.0f }, { 1.50f, 0.60f, 1.0f }, kWoodPanelLight);          // deck
    for (int i = 0; i < 5; ++i)
    {
        const float x = -1.2f + 0.6f * static_cast<float>(i);
        b.box({ x - 0.015f, 0.08f, -0.99f }, { x + 0.015f, 0.52f, -0.97f }, kMetal);   // trim strips
    }
}

void teacherDesk(HullBuilder& b)
{
    b.box({ -0.75f, 0.72f, -0.40f }, { 0.75f, 0.76f, 0.40f }, kSolidWood);             // top
    b.box({ -0.30f, 0.25f, 0.30f }, { 0.30f, 0.72f, 0.33f }, kWoodPanel);              // modesty panel
    for (const float sx : { -1.0f, 1.0f })
    {
        const float x0 = sx < 0.0f ? -0.70f : 0.30f, x1 = x0 + 0.40f;
        b.box({ x0, 0.0f, -0.33f }, { x1, 0.72f, 0.33f }, kWoodPanel);                 // pedestals
        for (int i = 0; i < 3; ++i)
        {
            const float y0 = 0.04f + 0.23f * static_cast<float>(i), y1 = y0 + 0.20f;
            b.box({ x0 + 0.02f, y0, -0.345f }, { x1 - 0.02f, y1, -0.33f }, kWoodPanelLight);
            b.box({ 0.5f * (x0 + x1) - 0.04f, 0.5f * (y0 + y1) - 0.01f, -0.355f },
                  { 0.5f * (x0 + x1) + 0.04f, 0.5f * (y0 + y1) + 0.01f, -0.345f }, kMetal);
        }
    }
}

void wardrobe(HullBuilder& b)
{
    b.box({ -0.57f, 0.0f, -0.27f }, { 0.57f, 0.08f, 0.27f }, kDarkWood);               // plinth
    b.box({ -0.60f, 0.08f, -0.26f }, { 0.60f, 2.05f, 0.30f }, kWoodPanel);             // body
    b.box({ -0.60f, 2.05f, -0.30f }, { 0.60f, 2.10f, 0.30f }, kSolidWood);             // cornice
    for (const float sx : { -1.0f, 1.0f })
    {
        const float x0 = sx < 0.0f ? -0.595f : 0.005f, x1 = x0 + 0.59f;
        b.box({ x0, 0.10f, -0.285f }, { x1, 2.03f, -0.26f }, kWoodPanelLight);         // doors
        b.box({ x0 + 0.05f, 0.15f, -0.29f }, { x1 - 0.05f, 1.05f, -0.285f }, kWoodPanel);  // door panels
        b.box({ x0 + 0.05f, 1.15f, -0.29f }, { x1 - 0.05f, 1.98f, -0.285f }, kWoodPanel);
        const float hx = sx < 0.0f ? -0.07f : 0.05f;
        b.box({ hx, 0.95f, -0.30f }, { hx + 0.02f, 1.25f, -0.285f }, kMetal);          // handles
    }
}

struct FurnitureShape
{
    std::string_view key;
    glm::vec3 sizeM; // hull of the stand-in: width x, height y, depth z
    void (*build)(HullBuilder&);
};

constexpr std::array<FurnitureShape, 23> kFurnitureShapes { {
    { "armchair", { 0.85f, 0.85f, 0.85f }, armchair },
    { "audience_row", { 2.0f, 0.9f, 0.5f }, audienceRow },
    { "bed", { 1.6f, 1.0f, 2.0f }, bed },
    { "bench", { 1.5f, 0.45f, 0.4f }, bench },
    { "bookshelf", { 1.0f, 2.0f, 0.3f }, bookshelf },
    { "cabinet_low", { 1.4f, 0.8f, 0.45f }, cabinetLow },
    { "car", { 1.8f, 1.35f, 4.4f }, car },
    { "chair", { 0.45f, 0.9f, 0.45f }, chair },
    { "coffee_table", { 1.0f, 0.38f, 0.55f }, coffeeTable },
    { "corner_bass_trap", { 0.6f, 2.0f, 0.6f }, cornerBassTrap },
    { "desk", { 1.4f, 0.76f, 0.7f }, desk },
    { "dining_table", { 1.6f, 0.76f, 0.9f }, diningTable },
    { "equipment_rack", { 0.6f, 1.8f, 0.6f }, equipmentRack },
    { "grand_piano", { 1.5f, 0.95f, 2.0f }, grandPiano },
    { "mixing_console", { 1.5f, 0.95f, 0.8f }, mixingConsole },
    { "monitor_stand", { 0.3f, 1.4f, 0.3f }, monitorStand },
    { "piano_upright", { 1.5f, 1.25f, 0.6f }, pianoUpright },
    { "reception_desk", { 2.2f, 1.1f, 0.8f }, receptionDesk },
    { "school_desk", { 0.6f, 0.76f, 0.9f }, schoolDesk },
    { "sofa", { 2.0f, 0.85f, 0.9f }, sofa },
    { "stage_riser", { 3.0f, 0.6f, 2.0f }, stageRiser },
    { "teacher_desk", { 1.5f, 0.76f, 0.8f }, teacherDesk },
    { "wardrobe", { 1.2f, 2.1f, 0.6f }, wardrobe },
} };

// ---------------------------------------------------------------------------------------------
// Sources and receivers. The hull is sized for a point 1.5 m above the floor (the default pose);
// emitterPlacements() stretches y for other heights. Colour: parts with the group tint (1, 1, 1, 1)
// take the source group colour, or the receiver colour for the receivers; the rest keeps its tint.
// Front (the direction of the source or microphone) = -z.
// ---------------------------------------------------------------------------------------------

constexpr std::size_t kEmitterModelCount = 6;

void person(HullBuilder& b)
{
    b.box({ -0.17f, 0.0f, -0.15f }, { -0.05f, 0.07f, 0.08f }, kBlack);                 // shoes
    b.box({ 0.05f, 0.0f, -0.15f }, { 0.17f, 0.07f, 0.08f }, kBlack);
    b.box({ -0.155f, 0.07f, -0.07f }, { -0.025f, 0.82f, 0.07f }, kTrousers);           // legs
    b.box({ 0.025f, 0.07f, -0.07f }, { 0.155f, 0.82f, 0.07f }, kTrousers);
    b.box({ -0.165f, 0.80f, -0.085f }, { 0.165f, 1.00f, 0.085f }, kTrousers);          // hips
    b.box({ -0.19f, 1.00f, -0.10f }, { 0.19f, 1.33f, 0.10f }, kGroupTint);             // torso
    b.box({ -0.25f, 0.80f, -0.05f }, { -0.19f, 1.32f, 0.05f }, kGroupTint);            // arms
    b.box({ 0.19f, 0.80f, -0.05f }, { 0.25f, 1.32f, 0.05f }, kGroupTint);
    b.box({ -0.25f, 0.74f, -0.05f }, { -0.19f, 0.80f, 0.05f }, kSkin);                 // hands
    b.box({ 0.19f, 0.74f, -0.05f }, { 0.25f, 0.80f, 0.05f }, kSkin);
    b.cylinder({ 0.0f, 1.33f, 0.0f }, 0.09f, { 0.04f, 0.04f }, kThinSegments, kSkin);  // neck
    b.sphere({ 0.0f, 1.515f, 0.0f }, { 0.085f, 0.105f, 0.10f }, kRoundSegments, 6, kSkin); // head
}

void speakerBox(HullBuilder& b)
{
    b.cylinder({ 0.0f, 0.0f, 0.0f }, 0.025f, { 0.20f, 0.175f }, kRoundSegments, kMetalDark); // stand base
    b.cylinder({ 0.0f, 0.025f, 0.0f }, 1.255f, { 0.02f, 0.02f }, kThinSegments, kMetal);     // pole
    b.box({ -0.20f, 1.28f, -0.15f }, { 0.20f, 1.72f, 0.175f }, kGroupTint);                  // cabinet
    b.box({ -0.185f, 1.295f, -0.16f }, { 0.185f, 1.705f, -0.15f }, kBlack);                  // baffle
    b.strut({ 0.0f, 1.50f, -0.168f }, { 0.0f, 1.50f, -0.160f }, 0.13f, 14, kDriver);         // woofer
    b.strut({ 0.0f, 1.50f, -0.175f }, { 0.0f, 1.50f, -0.168f }, 0.045f, kThinSegments, kBlack); // dust cap
    b.strut({ 0.0f, 1.64f, -0.170f }, { 0.0f, 1.64f, -0.160f }, 0.03f, kThinSegments, kMetal);  // tweeter
}

void paTopOnStand(HullBuilder& b)
{
    tripodLeg(b, { 0.0f, 0.80f, 0.0f }, -0.20f, -0.15f, 0.012f, kThinSegments, kMetalDark); // tripod
    tripodLeg(b, { 0.0f, 0.80f, 0.0f }, 0.20f, -0.15f, 0.012f, kThinSegments, kMetalDark);
    tripodLeg(b, { 0.0f, 0.80f, 0.0f }, 0.0f, 0.18f, 0.012f, kThinSegments, kMetalDark);
    b.cylinder({ 0.0f, 0.74f, 0.0f }, 0.10f, { 0.035f, 0.035f }, kThinSegments, kMetalDark);       // collar
    b.strut({ 0.0f, 0.84f, 0.0f }, { 0.0f, 1.33f, 0.0f }, 0.02f, kThinSegments, kMetal);           // pole
    b.box({ -0.225f, 1.325f, -0.18f }, { 0.225f, 1.875f, 0.20f }, kGroupTint);                     // cabinet
    b.box({ -0.20f, 1.345f, -0.19f }, { 0.20f, 1.855f, -0.18f }, kBlack);                          // baffle
    b.strut({ 0.0f, 1.45f, -0.198f }, { 0.0f, 1.45f, -0.190f }, 0.12f, 14, kDriver);               // woofer
    b.strut({ 0.0f, 1.45f, -0.200f }, { 0.0f, 1.45f, -0.198f }, 0.04f, kThinSegments, kBlack);     // dust cap
    b.box({ -0.12f, 1.65f, -0.20f }, { 0.12f, 1.83f, -0.19f }, kMetal);                            // horn
}

void micOnStand(HullBuilder& b)
{
    tripodLeg(b, { 0.0f, 0.55f, 0.0f }, -0.19f, 0.10f, 0.010f, 6, kMetalDark);              // tripod
    tripodLeg(b, { 0.0f, 0.55f, 0.0f }, 0.19f, 0.10f, 0.010f, 6, kMetalDark);
    tripodLeg(b, { 0.0f, 0.55f, 0.0f }, 0.0f, -0.19f, 0.010f, 6, kMetalDark);
    b.cylinder({ 0.0f, 0.52f, 0.0f }, 0.06f, { 0.03f, 0.03f }, kThinSegments, kMetalDark);         // clutch
    b.strut({ 0.0f, 0.55f, 0.0f }, { 0.0f, 1.46f, 0.0f }, 0.012f, kThinSegments, kMetal);          // pole
    b.box({ -0.02f, 1.44f, -0.02f }, { 0.02f, 1.50f, 0.02f }, kMetalDark);                         // holder
    b.strut({ 0.0f, 1.50f, 0.0f }, { 0.0f, 1.50f, -0.14f }, 0.02f, kThinSegments, kGroupTint);     // body
    b.sphere({ 0.0f, 1.50f, -0.17f }, { 0.03f, 0.03f, 0.03f }, 10, 5, kGroupTint);                 // capsule
}

void dummyHead(HullBuilder& b)
{
    tripodLeg(b, { 0.0f, 0.50f, 0.0f }, -0.17f, 0.10f, 0.010f, 6, kMetalDark);              // tripod
    tripodLeg(b, { 0.0f, 0.50f, 0.0f }, 0.17f, 0.10f, 0.010f, 6, kMetalDark);
    tripodLeg(b, { 0.0f, 0.50f, 0.0f }, 0.0f, -0.17f, 0.010f, 6, kMetalDark);
    b.strut({ 0.0f, 0.50f, 0.0f }, { 0.0f, 1.31f, 0.0f }, 0.015f, kThinSegments, kMetal);          // pole
    b.cylinder({ 0.0f, 1.30f, 0.0f }, 0.10f, { 0.035f, 0.035f }, kThinSegments, kMetalDark);       // neck
    b.sphere({ 0.0f, 1.50f, 0.0f }, { 0.078f, 0.115f, 0.095f }, kRoundSegments, 8, kGroupTint);    // head
    b.strut({ -0.100f, 1.50f, 0.005f }, { -0.066f, 1.50f, 0.005f }, 0.032f, kThinSegments, kDriver); // ears
    b.strut({ 0.066f, 1.50f, 0.005f }, { 0.100f, 1.50f, 0.005f }, 0.032f, kThinSegments, kDriver);
    b.box({ -0.012f, 1.46f, -0.115f }, { 0.012f, 1.51f, -0.085f }, kGroupTint);                    // nose
}

void micPair(HullBuilder& b)
{
    constexpr float s = 0.70710678f; // the capsules point +-45 degrees away from the front (ORTF-like)
    tripodLeg(b, { 0.0f, 0.50f, 0.02f }, -0.14f, 0.12f, 0.010f, 6, kMetalDark);             // tripod
    tripodLeg(b, { 0.0f, 0.50f, 0.02f }, 0.14f, 0.12f, 0.010f, 6, kMetalDark);
    tripodLeg(b, { 0.0f, 0.50f, 0.02f }, 0.0f, -0.14f, 0.010f, 6, kMetalDark);
    b.strut({ 0.0f, 0.50f, 0.02f }, { 0.0f, 1.46f, 0.02f }, 0.012f, kThinSegments, kMetal);        // pole
    b.box({ -0.06f, 1.455f, 0.0f }, { 0.06f, 1.485f, 0.04f }, kMetalDark);                         // bar
    for (const float side : { -1.0f, 1.0f })
    {
        const V base { side * 0.04f, 1.50f, 0.02f }, dir { side * s, 0.0f, -s };
        b.strut(base, base + 0.10f * dir, 0.02f, kThinSegments, kGroupTint);                       // body
        b.sphere(base + 0.115f * dir, { 0.025f, 0.025f, 0.025f }, 10, 5, kGroupTint);              // capsule
    }
}

struct EmitterSpec
{
    std::string_view key;
    glm::vec3 sizeM;    // hull: width x, reference height y (point at 1.5 m), depth z
    glm::vec3 anchorM;  // acoustic point in metres in the frame of the hull
    glm::vec2 bandM;    // y range in metres that changes length for another point height (P4-07)
    void (*build)(HullBuilder&);
};

// Stretch bands (P4-06b-E3, P4-07): only parts that a real stand would extend. Person: the legs
// below the hands; speaker box: the pole between base and cabinet; PA top, microphone, dummy head
// and microphone pair: the pole between the tripod (with collar or clutch) and the holder. Shoes,
// tripods, heads, boxes and capsules lie outside the band and keep their size.
constexpr std::array<EmitterSpec, kEmitterModelCount> kEmitterSpecs { {
    { "emitter:person", { 0.50f, 1.62f, 0.30f }, { 0.0f, 1.482f, -0.09f }, { 0.07f, 0.72f }, person },
    { "emitter:speaker-box", { 0.40f, 1.72f, 0.35f }, { 0.0f, 1.50f, -0.175f }, { 0.025f, 1.28f }, speakerBox },
    { "emitter:pa-top-on-stand", { 0.45f, 1.875f, 0.40f }, { 0.0f, 1.50f, -0.20f }, { 0.84f, 1.325f }, paTopOnStand },
    { "emitter:mic-on-stand", { 0.40f, 1.53f, 0.40f }, { 0.0f, 1.50f, -0.17f }, { 0.58f, 1.44f }, micOnStand },
    { "emitter:dummy-head", { 0.36f, 1.615f, 0.36f }, { 0.0f, 1.50f, 0.0f }, { 0.52f, 1.30f }, dummyHead },
    { "emitter:mic-pair", { 0.30f, 1.525f, 0.30f }, { 0.0f, 1.50f, -0.0613f }, { 0.52f, 1.45f }, micPair },
} };

const EmitterSpec& specOf(EmitterModel model) noexcept
{
    const auto index = static_cast<std::size_t>(model);
    return kEmitterSpecs[index < kEmitterModelCount ? index : kEmitterModelCount - 1];
}

/** Placeholder: one box that fills the normalised hull (x, z -0.5..0.5, y 0..1). */
ModelMesh hullBox(glm::vec4 tint)
{
    ModelMesh mesh;
    modelkit::appendBox(mesh.vertices, glm::translate(glm::mat4(1.0f), { 0.0f, 0.5f, 0.0f }), tint);
    return mesh;
}

struct Catalogue
{
    std::map<std::string, ModelMesh, std::less<>> furniture;
    std::array<ModelMesh, kEmitterModelCount> emitters;

    Catalogue()
    {
        for (const std::string_view item : furnitureItemKeys())
            furniture.emplace(std::string(item), hullBox(kPlaceholderTint)); // an item without a shape stays a box
        for (const FurnitureShape& shape : kFurnitureShapes)
        {
            const auto it = furniture.find(shape.key);
            if (it == furniture.end())
                continue; // a shape of an item that left the catalogue
            ModelMesh mesh;
            HullBuilder builder(mesh.vertices, shape.sizeM);
            shape.build(builder);
            mesh.referenceSizeM = shape.sizeM;
            it->second = std::move(mesh);
        }
        for (std::size_t i = 0; i < kEmitterModelCount; ++i)
        {
            const EmitterSpec& spec = kEmitterSpecs[i];
            HullBuilder builder(emitters[i].vertices, spec.sizeM);
            spec.build(builder);
            emitters[i].anchor = builder.toHull(spec.anchorM);
            emitters[i].footprintM = { spec.sizeM.x, spec.sizeM.z };
            emitters[i].referenceSizeM = spec.sizeM;
            emitters[i].stretchBand = spec.bandM / spec.sizeM.y;
        }
    }
};

const Catalogue& catalogue()
{
    static const Catalogue instance; // thread-safe initialisation, immutable afterwards
    return instance;
}
} // namespace

const ModelMesh* furnitureModel(std::string_view item) noexcept
{
    const Catalogue& c = catalogue();
    const auto it = c.furniture.find(item);
    return it == c.furniture.end() ? nullptr : &it->second;
}

const ModelMesh& emitterModel(EmitterModel model) noexcept
{
    const auto index = static_cast<std::size_t>(model);
    return catalogue().emitters[index < kEmitterModelCount ? index : kEmitterModelCount - 1];
}

std::string_view emitterModelKey(EmitterModel model) noexcept
{
    return specOf(model).key;
}

const ModelMesh* modelForKey(std::string_view key) noexcept
{
    for (std::size_t i = 0; i < kEmitterModelCount; ++i)
        if (kEmitterSpecs[i].key == key)
            return &catalogue().emitters[i];
    return furnitureModel(key);
}

std::vector<Placement> furniturePlacements(std::span<const FurnitureInstance> furniture)
{
    std::vector<Placement> placements;
    placements.reserve(furniture.size());
    for (const FurnitureInstance& piece : furniture)
    {
        if (!(piece.height > 0.0f) || !(piece.footprintHalfSize.x > 0.0f) || !(piece.footprintHalfSize.y > 0.0f)
            || furnitureModel(piece.item) == nullptr)
            continue;
        Placement p;
        p.model = piece.item;
        p.colourGroup = -1;
        // Same rotation as the generator's furniture geometry: x -> (cos, 0, -sin), z -> (sin, 0, cos).
        p.transform = glm::translate(glm::mat4(1.0f), piece.transform.position)
                      * glm::rotate(glm::mat4(1.0f), glm::radians(piece.transform.yawDegrees), { 0.0f, 1.0f, 0.0f })
                      * glm::scale(glm::mat4(1.0f), { 2.0f * piece.footprintHalfSize.x, piece.height,
                                                      2.0f * piece.footprintHalfSize.y });
        placements.push_back(std::move(p));
    }
    return placements;
}
} // namespace nowave::viewport
