#include "ui/Viewport3DComponent.h"
#include "ui/Palette.h"
#include "viewport/Camera.h"
#include "viewport/EmitterModels.h"
#include "viewport/ModelCatalog.h"
#include "viewport/Picking.h"
#include "viewport/RoomDrawData.h"
#include "viewport/TextureAssignment.h"

#include <nowave/engine/SimulationSetup.h>
#include <nowave/material/MaterialLibrary.h>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <glm/geometric.hpp>
#include <glm/gtc/matrix_inverse.hpp>
#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/type_ptr.hpp>
#include <glm/mat3x3.hpp>
#include <glm/mat4x4.hpp>
#include <glm/vector_relational.hpp>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace nowave
{
namespace
{
constexpr float kCameraSpeed = 2.5f;     // metres per second
constexpr float kFastCameraSpeed = 7.5f; // metres per second while Shift is held

// Overlay shader: sources and receivers (lit, uniform colour), ray paths, sound cloud, direction
// display and the room wireframe (flat uniform colour). Vertex layout: GLVertex.
constexpr const char* kVertexShader = R"(
#version 330 core
layout (location = 0) in vec3 aPosition;
layout (location = 1) in vec3 aNormal;
layout (location = 2) in float aRayEnergy;
layout (location = 3) in vec3 aNormal2; // second face of a wireframe edge (equal to aNormal for an outline edge)

uniform mat4 uMvp;
uniform mat4 uModel;
uniform int uRayMode;
uniform float uPointScale;
uniform int uFaceCull; // 0 off; +1 / -1 keep what faces the eye if the counter-clockwise normal aNormal or aNormal2 looks to / away from it (room wireframe)
uniform vec3 uEye;

out vec3 vNormal;
out float vRayEnergy;

void main()
{
    vNormal = mat3(uModel) * aNormal;
    vRayEnergy = aRayEnergy;
    gl_Position = uMvp * vec4(aPosition, 1.0);
    if (uFaceCull != 0)
    {
        // An edge shared by two faces is drawn once and shows while one of them faces the eye.
        vec3 toEye = uEye - aPosition;
        float side = float(uFaceCull);
        if (dot(aNormal, toEye) * side <= 0.0 && dot(aNormal2, toEye) * side <= 0.0)
            gl_Position = vec4(2.0, 2.0, 2.0, 1.0); // outside the clip volume: the whole segment is clipped
    }
    if (uRayMode == 2 || uRayMode == 4)
        gl_PointSize = clamp(uPointScale / gl_Position.w, 2.0, 120.0);
}
)";

constexpr const char* kFragmentShader = R"(
#version 330 core
in vec3 vNormal;
in float vRayEnergy;

uniform vec3 uColor;
uniform float uAlpha;
uniform int uUseLighting;
uniform int uRayMode;
uniform vec3 uRamp[5];

out vec4 FragColor;

vec3 levelRamp(float t)
{
    float s = clamp(t, 0.0, 1.0) * 4.0;
    int i = min(int(s), 3);
    return mix(uRamp[i], uRamp[i + 1], s - float(i));
}

void main()
{
    if (uRayMode == 2)
    {
        // Soft additive sprite: density comes from overlap, brightness from the level.
        vec2 d = gl_PointCoord * 2.0 - 1.0;
        float r2 = dot(d, d);
        if (r2 > 1.0)
            discard;
        FragColor = vec4(levelRamp(vRayEnergy),
                         uAlpha * exp(-r2 * 2.5) * (0.1 + 0.9 * vRayEnergy));
        return;
    }
    if (uRayMode == 4)
    {
        vec2 d = gl_PointCoord * 2.0 - 1.0;
        if (dot(d, d) > 1.0)
            discard;
        FragColor = vec4(levelRamp(vRayEnergy), uAlpha);
        return;
    }
    if (uRayMode == 3)
    {
        FragColor = vec4(levelRamp(vRayEnergy), uAlpha);
        return;
    }
    if (uRayMode != 0)
    {
        FragColor = vec4(uColor, uAlpha * clamp(vRayEnergy, 0.0, 1.0));
        return;
    }

    if (uUseLighting == 0)
    {
        FragColor = vec4(uColor, uAlpha);
        return;
    }

    float lengthN = length(vNormal);
    vec3 n = lengthN > 0.0 ? vNormal / lengthN : vec3(0.0, 1.0, 0.0);
    float shade = 0.35 + 0.65 * abs(dot(n, normalize(vec3(0.4, 0.9, 0.3))));
    FragColor = vec4(uColor * shade, uAlpha);
}
)";

// Room shader (phase-4 plan 3.4): the surfaces of viewport::buildRoomDrawData and, since P4-07, the
// furniture and emitter models (same vertex layout). Vertex layout: viewport::DrawVertex (position,
// normal, layer, tileSizeM, tint). A layer >= 0 multiplies the tint with the colour map of that
// layer of the texture array, projected onto the surface in world metres (the planar projection
// of the former procedural shader) and repeated every tileSizeM; a layer < 0 draws the tint flat.
// Same light as before; gamma space as before (no sRGB). uNormalMatrix is the inverse transpose
// of mat3(uModel) (a model matrix scales unevenly).
constexpr const char* kRoomVertexShader = R"(
#version 330 core
layout (location = 0) in vec3 aPosition;
layout (location = 1) in vec3 aNormal;
layout (location = 2) in float aLayer;
layout (location = 3) in float aTileSize;
layout (location = 4) in vec4 aTint;

uniform mat4 uMvp;
uniform mat4 uModel;
uniform mat3 uNormalMatrix;

out vec3 vNormal;
out vec3 vWorldPos;
out vec4 vTint;
out float vTileSize;
flat out float vLayer;

void main()
{
    vWorldPos = (uModel * vec4(aPosition, 1.0)).xyz;
    vNormal = uNormalMatrix * aNormal;
    vTint = aTint;
    vTileSize = aTileSize;
    vLayer = aLayer;
    gl_Position = uMvp * vec4(aPosition, 1.0);
}
)";

constexpr const char* kRoomFragmentShader = R"(
#version 330 core
in vec3 vNormal;
in vec3 vWorldPos;
in vec4 vTint;
in float vTileSize;
flat in float vLayer;

uniform float uAlpha;
uniform sampler2DArray uTextures;

out vec4 FragColor;

vec2 surfaceUV(vec3 position, vec3 normal)
{
    vec3 n = abs(normal);
    if (n.y > 0.6)
        return position.xz;
    if (n.x > n.z)
        return position.zy;
    return position.xy;
}

void main()
{
    float lengthN = length(vNormal);
    vec3 n = lengthN > 0.0 ? vNormal / lengthN : vec3(0.0, 1.0, 0.0);
    float shade = 0.35 + 0.65 * abs(dot(n, normalize(vec3(0.4, 0.9, 0.3))));
    // Sampled outside the branch: mipmap derivatives need all fragments of a quad.
    vec3 texel = texture(uTextures, vec3(surfaceUV(vWorldPos, n) / max(vTileSize, 0.01), max(vLayer, 0.0))).rgb;
    vec3 base = vTint.rgb * (vLayer >= 0.0 ? texel : vec3(1.0));
    FragColor = vec4(base * shade, uAlpha * vTint.a);
}
)";

// Fallback room shader (invariant 7): no texture, the tint flat. The room is then built without
// layers, so every surface has its flat colour.
constexpr const char* kRoomFlatFragmentShader = R"(
#version 330 core
in vec3 vNormal;
in vec3 vWorldPos;
in vec4 vTint;
in float vTileSize;
flat in float vLayer;

uniform float uAlpha;

out vec4 FragColor;

void main()
{
    float lengthN = length(vNormal);
    vec3 n = lengthN > 0.0 ? vNormal / lengthN : vec3(0.0, 1.0, 0.0);
    float shade = 0.35 + 0.65 * abs(dot(n, normalize(vec3(0.4, 0.9, 0.3))));
    FragColor = vec4(vTint.rgb * shade, uAlpha * vTint.a);
}
)";

// Appended to the textured room shader by the test hook: a compile error on every GL driver.
constexpr const char* kForcedShaderError = "\n#error forced by Viewport3DComponent::setRoomShaderFailureForTesting\n";

/** Vertex of the overlay geometry (markers, direction arrows, ray paths, cloud). */
struct GLVertex
{
    float px, py, pz;
    float nx, ny, nz;
    float rayEnergy { 1.0f };
};

/** Vertex of the room wireframe: GLVertex plus the normal of the edge's second face (location 3). */
struct WireGLVertex
{
    float px, py, pz;
    float nx, ny, nz;
    float rayEnergy { 1.0f };
    float n2x, n2y, n2z;
};

/**
 * Compiles and links one program; on failure writes one log line (the driver's message, no paths)
 * and returns nullptr. Render thread, context active.
 */
std::unique_ptr<juce::OpenGLShaderProgram> buildProgram(juce::OpenGLContext& context, const juce::String& vertex,
                                                        const juce::String& fragment, const char* name)
{
    auto program = std::make_unique<juce::OpenGLShaderProgram>(context);
    if (program->addVertexShader(vertex) && program->addFragmentShader(fragment) && program->link())
        return program;
    juce::Logger::writeToLog(juce::String("NoWave viewport: the ") + name + " shader failed to build: "
                             + program->getLastError().trim());
    return nullptr;
}

constexpr float kDirectionLineM = 0.8f;   // length of the direction line of a source or receiver
constexpr float kRotateStepDeg = 15.0f;   // R in edit mode (plan 3.3)
constexpr float kOutlineGrowth = 1.03f;   // the selection outline lies just outside the hull
constexpr float kSameBoundsM = 0.001f;    // rooms with bounds this close count as the same room
constexpr float kMovedM = 0.0001f;        // a drag shorter than this is a click (no edit)
static_assert(kMaxSourceGroups == 4, "token::sourceGroups holds one colour per source group");

/** Points the attributes 0..4 of the bound VAO at viewport::DrawVertex (kRoomVertexShader). */
void setDrawVertexAttributes()
{
    using namespace juce::gl;
    using viewport::DrawVertex;
    // The overlay shader reads location 0 (position) of the same buffers (wireframe).
    glEnableVertexAttribArray(0);
    glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, sizeof(DrawVertex),
                          reinterpret_cast<const void*>(offsetof(DrawVertex, position)));
    glEnableVertexAttribArray(1);
    glVertexAttribPointer(1, 3, GL_FLOAT, GL_FALSE, sizeof(DrawVertex),
                          reinterpret_cast<const void*>(offsetof(DrawVertex, normal)));
    glEnableVertexAttribArray(2);
    glVertexAttribPointer(2, 1, GL_FLOAT, GL_FALSE, sizeof(DrawVertex),
                          reinterpret_cast<const void*>(offsetof(DrawVertex, layer)));
    glEnableVertexAttribArray(3);
    glVertexAttribPointer(3, 1, GL_FLOAT, GL_FALSE, sizeof(DrawVertex),
                          reinterpret_cast<const void*>(offsetof(DrawVertex, tileSizeM)));
    glEnableVertexAttribArray(4);
    glVertexAttribPointer(4, 4, GL_FLOAT, GL_FALSE, sizeof(DrawVertex),
                          reinterpret_cast<const void*>(offsetof(DrawVertex, tint)));
}

/** Points the attributes 0..2 of the bound VAO at GLVertex (overlay shader); `stride` of a larger vertex type. */
void setGlVertexAttributes(GLsizei stride = static_cast<GLsizei>(sizeof(GLVertex)))
{
    using namespace juce::gl;
    glEnableVertexAttribArray(0);
    glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, stride, nullptr);
    glEnableVertexAttribArray(1);
    glVertexAttribPointer(1, 3, GL_FLOAT, GL_FALSE, stride, reinterpret_cast<const void*>(3 * sizeof(float)));
    glEnableVertexAttribArray(2);
    glVertexAttribPointer(2, 1, GL_FLOAT, GL_FALSE, stride, reinterpret_cast<const void*>(6 * sizeof(float)));
}

/** Points the attributes 0..3 of the bound VAO at WireGLVertex (overlay shader with uFaceCull). */
void setWireVertexAttributes()
{
    using namespace juce::gl;
    setGlVertexAttributes(static_cast<GLsizei>(sizeof(WireGLVertex)));
    glEnableVertexAttribArray(3);
    glVertexAttribPointer(3, 3, GL_FLOAT, GL_FALSE, sizeof(WireGLVertex),
                          reinterpret_cast<const void*>(7 * sizeof(float)));
}

/** The parts of a setup that place models and lines; equal keys draw the same. */
std::vector<float> setupKey(const MultiSourceSetup& setup)
{
    std::vector<float> key;
    const auto add = [&key](const EmitterPose& pose)
    {
        key.insert(key.end(), { pose.position.x, pose.position.y, pose.position.z, pose.yawDegrees, pose.pitchDegrees });
    };
    const EmitterTypeSetup& main = setup.receiverAndMain;
    key.push_back(static_cast<float>(main.outputType));
    key.push_back(static_cast<float>(main.inputType));
    add(main.source);
    add(main.receiver);
    for (const EmitterPose& pose : main.paSources)
        add(pose);
    for (const EmitterPose& pose : main.paReceivers)
        add(pose);
    for (std::size_t g = 1; g < setup.groups.size(); ++g)
    {
        const SourceGroupSetup& group = setup.groups[g];
        key.push_back(group.enabled ? 1.0f : 0.0f);
        key.push_back(static_cast<float>(group.type));
        add(group.pose);
        for (const EmitterPose& pose : group.paPoses)
            add(pose);
    }
    return key;
}

/** Hull of a piece in world space (the frame of viewport::furniturePlacements, at least 5 cm). */
glm::mat4 hullTransform(const FurnitureInstance& piece)
{
    constexpr float kMinimumM = 0.05f;
    return glm::translate(glm::mat4(1.0f), piece.transform.position)
           * glm::rotate(glm::mat4(1.0f), glm::radians(piece.transform.yawDegrees), { 0.0f, 1.0f, 0.0f })
           * glm::scale(glm::mat4(1.0f), { std::max(2.0f * piece.footprintHalfSize.x, kMinimumM),
                                           std::max(piece.height, kMinimumM),
                                           std::max(2.0f * piece.footprintHalfSize.y, kMinimumM) });
}

/** True if the viewport draws the piece as a model (then its triangles leave the room batch). */
bool hasModel(const FurnitureInstance& piece)
{
    return !viewport::furniturePlacements(std::span<const FurnitureInstance>(&piece, 1)).empty();
}

bool sameBounds(const BoundingBox& a, const BoundingBox& b)
{
    return glm::all(glm::lessThanEqual(glm::abs(a.min - b.min), glm::vec3(kSameBoundsM)))
           && glm::all(glm::lessThanEqual(glm::abs(a.max - b.max), glm::vec3(kSameBoundsM)));
}

/** grabOffset of viewport::dragOnFloor: from the piece centre to where the ray meets its floor plane. */
glm::vec2 grabOffsetOf(const viewport::Ray& ray, const FurnitureInstance& piece)
{
    const glm::vec3 centre = piece.transform.position;
    if (std::abs(ray.direction.y) < 1.0e-6f)
        return glm::vec2(0.0f);
    const float t = (centre.y - ray.origin.y) / ray.direction.y;
    if (!(t >= 0.0f) || !std::isfinite(t))
        return glm::vec2(0.0f);
    const glm::vec3 hit = ray.origin + t * ray.direction;
    return { hit.x - centre.x, hit.z - centre.z };
}

/**
 * Where "Add..." puts a new piece of `item` (P5-11): the point where `centreRay` (through the middle
 * of the view) meets the floor plane of `room`, else the room centre; turned 0 degrees and clamped
 * into the room box with the item's footprint (its model has the size of buildScene's stand-in, see
 * viewport/ModelCatalog.h; an item without a model is clamped as a point).
 */
FurnitureTransform placementOf(std::string_view item, const viewport::Ray& centreRay, const BoundingBox& room)
{
    const glm::vec3 centre = room.center();
    glm::vec2 floorPoint(centre.x, centre.z);
    if (std::abs(centreRay.direction.y) >= 1.0e-6f)
    {
        const float t = (room.min.y - centreRay.origin.y) / centreRay.direction.y;
        const glm::vec3 hit = centreRay.origin + t * centreRay.direction;
        if (t > 0.0f && std::isfinite(hit.x) && std::isfinite(hit.z))
            floorPoint = { hit.x, hit.z };
    }
    FurnitureInstance probe;
    probe.item = std::string(item);
    if (const viewport::ModelMesh* model = viewport::furnitureModel(item))
        probe.footprintHalfSize = 0.5f * glm::vec2(model->referenceSizeM.x, model->referenceSizeM.z);
    FurnitureTransform transform;
    transform.position = { floorPoint.x, 0.0f, floorPoint.y }; // y: on the floor (FurnitureTransform)
    return viewport::clampIntoRoom(probe, transform, room);
}
} // namespace

Viewport3DComponent::Viewport3DComponent(const ParameterPointers& paramPointers,
                                         RayPathProvider pathProvider,
                                         RoomViewProvider viewProvider,
                                         SetupProvider emitterSetupProvider,
                                         std::function<void()> onChangeRoomRequested)
    : params(paramPointers),
      rayPathProvider(std::move(pathProvider)),
      roomViewProvider(std::move(viewProvider)),
      setupProvider(std::move(emitterSetupProvider)),
      levelLegend(paramPointers.soundView)
{
    addChildComponent(levelLegend);
    roomNameLabel.setText("No Room Loaded", juce::dontSendNotification);
    roomNameLabel.setFont(juce::FontOptions(14.0f, juce::Font::bold));
    roomNameLabel.setColour(juce::Label::textColourId, juce::Colour(token::textPrimary));
    roomNameLabel.setColour(juce::Label::backgroundColourId, juce::Colour(token::scrim));
    addAndMakeVisible(roomNameLabel);

    cameraHintLabel.setFont(juce::FontOptions(11.5f));
    cameraHintLabel.setColour(juce::Label::textColourId, juce::Colour(token::textSecondary));
    cameraHintLabel.setColour(juce::Label::backgroundColourId, juce::Colour(token::scrim));
    cameraHintLabel.setJustificationType(juce::Justification::centred);
    cameraHintLabel.setInterceptsMouseClicks(false, false);
    addAndMakeVisible(cameraHintLabel);
    updateHint();

    toolbar.onFurnishingChanged = [this](bool enabled)
    {
        RoomEdit edit;
        edit.kind = RoomEdit::Kind::SetFurnishing;
        edit.enabled = enabled;
        submitEdit(edit);
    };
    toolbar.onReset = [this]
    {
        RoomEdit edit;
        edit.kind = RoomEdit::Kind::Reset;
        submitEdit(edit);
    };
    toolbar.onEditModeChanged = [this](bool)
    {
        clearSelection();
        updateHint();
    };
    toolbar.onAddFurniture = [this](const std::string& item) { addFurniture(item); };
    addAndMakeVisible(toolbar);

    changeRoomButton.setColour(juce::TextButton::buttonColourId, juce::Colour(token::panelElevated));
    changeRoomButton.setColour(juce::TextButton::textColourOffId, juce::Colour(token::textPrimary));
    changeRoomButton.onClick = std::move(onChangeRoomRequested);
    addAndMakeVisible(changeRoomButton);

    setWantsKeyboardFocus(true);
    setMouseClickGrabsKeyboardFocus(true);
    openGLContext.setOpenGLVersionRequired(juce::OpenGLContext::openGL3_2);
    openGLContext.setRenderer(this);
    openGLContext.setContinuousRepainting(true);
    openGLContext.attachTo(*this);

    // The owner sets the callbacks first and then calls refresh(); until then the poller does.
    poller = std::make_unique<Poller>(*this);
}

Viewport3DComponent::~Viewport3DComponent()
{
    poller.reset();
    openGLContext.detach();
}

void Viewport3DComponent::refresh()
{
    if (roomViewProvider)
    {
        RoomView view = roomViewProvider();
        if (!hasShownView || view.generation != shownGeneration)
            takeOverRoomView(std::move(view));
    }
    if (setupProvider)
    {
        const MultiSourceSetup setup = setupProvider();
        std::vector<float> key = setupKey(setup);
        if (!haveSetup || key != shownSetupKey)
        {
            shownSetupKey = std::move(key);
            lastSetup = setup;
            haveSetup = true;
            rebuildEmitters(setup);
        }
    }
}

void Viewport3DComponent::takeOverRoomView(RoomView view)
{
    hasShownView = true;
    shownGeneration = view.generation;
    // The camera moves to the room centre only for another room (other bounds): an edit, a state
    // with the same room or the furniture switch keep it where the user put it.
    const bool otherRoom = view.mesh != nullptr && view.mesh->isValid()
                           && (shownMesh == nullptr || !shownMesh->isValid() || !sameBounds(shownMesh->bounds, view.mesh->bounds));
    draggingPiece = false;
    previewActive = false;
    toolbar.setRoom(view.block, view.furnishingEnabled);
    showMesh(view.mesh, view.editable ? view.furniture : nullptr, otherRoom);
    if (selectedPiece() == nullptr)
        selectedId.clear();
    rebuildFurnitureScene();
    if (onRoomViewChanged)
        onRoomViewChanged(view);
}

void Viewport3DComponent::setRoomMesh(std::shared_ptr<const RoomMesh> mesh)
{
    // The camera starts in the room centre. Done here on the message thread (until P4-01 at the
    // upload on the render thread), so a setCameraPose() after setRoomMesh() is never overwritten.
    const bool valid = mesh != nullptr && mesh->isValid();
    toolbar.setRoom(mesh != nullptr ? RoomEditBlock::notEditableSource : RoomEditBlock::noRoom, false);
    selectedId.clear();
    draggingPiece = false;
    previewActive = false;
    showMesh(std::move(mesh), nullptr, valid);
    rebuildFurnitureScene();
}

void Viewport3DComponent::showMesh(std::shared_ptr<const RoomMesh> mesh,
                                   std::shared_ptr<const std::vector<FurnitureInstance>> furniture, bool centreCamera)
{
    if (centreCamera && mesh != nullptr)
    {
        const glm::vec3 center = mesh->bounds.center();
        cameraX.store(center.x);
        cameraY.store(center.y);
        cameraZ.store(center.z);
    }
    shownMesh = mesh;
    shownFurniture = furniture;
    {
        const std::lock_guard<std::mutex> lock(meshMutex);
        pendingMesh = std::move(mesh);
        pendingFurniture = std::move(furniture);
        meshDirty = true;
    }
    roomNameLabel.setText(shownMesh != nullptr ? "Room: " + juce::String(shownMesh->name) : juce::String("No Room Loaded"),
                          juce::dontSendNotification);

    // The emitter models stand on the floor of the room.
    const float floorY = shownMesh != nullptr && shownMesh->isValid() ? shownMesh->bounds.min.y : 0.0f;
    if (floorY != shownFloorY)
    {
        shownFloorY = floorY;
        if (haveSetup)
            rebuildEmitters(lastSetup);
    }
}

std::size_t Viewport3DComponent::getShownTriangleCount() const noexcept
{
    return shownMesh != nullptr ? shownMesh->triangles.size() : 0;
}

void Viewport3DComponent::rebuildFurnitureScene()
{
    auto scene = std::make_shared<FurnitureScene>();
    if (shownFurniture != nullptr)
    {
        for (const FurnitureInstance& piece : *shownFurniture)
        {
            const bool selected = !selectedId.empty() && piece.id == selectedId;
            FurnitureInstance shown = piece;
            if (selected && previewActive)
                shown.transform = previewTransform; // drag preview, until the edit comes back
            for (viewport::Placement& placement : viewport::furniturePlacements(std::span<const FurnitureInstance>(&shown, 1)))
                scene->pieces.push_back({ std::move(placement.model), placement.transform });
            if (selected)
                scene->selection = hullTransform(shown);
        }
    }
    const std::lock_guard<std::mutex> lock(sceneMutex);
    furnitureScene = std::move(scene);
}

void Viewport3DComponent::rebuildEmitters(const MultiSourceSetup& setup)
{
    auto scene = std::make_shared<EmitterScene>();
    viewport::EmitterColours colours;
    for (std::size_t g = 0; g < colours.sourceGroups.size(); ++g)
        colours.sourceGroups[g] = glm::vec4(palette::rgb(token::sourceGroups[g]), 1.0f);
    colours.receiver = glm::vec4(palette::rgb(token::groupReceiver), 1.0f);
    scene->models = viewport::emitterDrawData(setup, shownFloorY, colours).vertices;
    scene->hulls = viewport::emitterHulls(scene->models, viewport::emitterPlacements(setup, shownFloorY));

    // Direction lines from the engine's emitters (a speaker box or the ears have two).
    auto layout = std::make_shared<EmitterLayout>(makeSlottedEmitterLayout(setup));
    const auto addLine = [&scene](const Emitter& emitter, uint32_t colour)
    {
        const float length = glm::length(emitter.direction);
        if (!(length > 0.0f))
            return;
        scene->lines.push_back({ emitter.position, emitter.position + emitter.direction * (kDirectionLineM / length),
                                 palette::rgb(colour) });
    };
    for (std::size_t i = 0; i < layout->sources.size(); ++i)
    {
        const bool active = layout->slots.empty() || (i < layout->slots.size() && layout->slots[i].active);
        if (!active)
            continue;
        const int group = layout->slots.empty() ? 0 : std::min<int>(layout->slots[i].group, kMaxSourceGroups - 1);
        addLine(layout->sources[i], token::sourceGroups[group]);
    }
    for (const Emitter& receiver : layout->receivers)
        addLine(receiver, token::groupReceiver);
    scene->layout = std::move(layout);

    const std::lock_guard<std::mutex> lock(sceneMutex);
    emitterScene = std::move(scene);
    emittersDirty = true;
}

std::shared_ptr<const Viewport3DComponent::EmitterScene> Viewport3DComponent::currentEmitters() const
{
    const std::lock_guard<std::mutex> lock(sceneMutex);
    return emitterScene;
}

std::shared_ptr<const Viewport3DComponent::FurnitureScene> Viewport3DComponent::currentFurniture() const
{
    const std::lock_guard<std::mutex> lock(sceneMutex);
    return furnitureScene;
}

const FurnitureInstance* Viewport3DComponent::selectedPiece() const
{
    if (selectedId.empty() || shownFurniture == nullptr)
        return nullptr;
    const auto it = std::find_if(shownFurniture->begin(), shownFurniture->end(),
                                 [this](const FurnitureInstance& piece) { return piece.id == selectedId; });
    return it != shownFurniture->end() ? &*it : nullptr;
}

void Viewport3DComponent::setEditMode(bool editing)
{
    toolbar.setEditMode(editing);
}

void Viewport3DComponent::clearSelection()
{
    selectedId.clear();
    draggingPiece = false;
    previewActive = false;
    rebuildFurnitureScene();
}

juce::Result Viewport3DComponent::submitEdit(const RoomEdit& edit)
{
    const juce::Result result = onRoomEdit ? onRoomEdit(edit) : juce::Result::fail("The furniture cannot be changed here.");
    if (result.failed())
    {
        previewActive = false;
        draggingPiece = false;
    }
    // Take the processor's room again even if the generation did not change (an edit without effect,
    // a failure): the preview ends and the toolbar shows the processor's furniture switch.
    hasShownView = false;
    refresh();
    return result;
}

juce::Result Viewport3DComponent::addFurniture(const std::string& item)
{
    if (!toolbar.canChangeFurniture() || shownMesh == nullptr || !shownMesh->isValid())
        return juce::Result::fail(toolbar.isRoomEditable() ? juce::String("Switch the furniture on to add furniture.")
                                                           : toolbarTooltip(toolbar.getRoomBlock()));
    std::vector<std::string> before;
    if (shownFurniture != nullptr)
        for (const FurnitureInstance& piece : *shownFurniture)
            before.push_back(piece.id);

    RoomEdit edit;
    edit.kind = RoomEdit::Kind::Add;
    edit.item = item;
    const juce::Point<float> middle(0.5f * static_cast<float>(getWidth()), 0.5f * static_cast<float>(getHeight()));
    edit.transform = placementOf(item, rayAt(middle), shownMesh->bounds);
    const juce::Result result = submitEdit(edit);
    if (result.failed())
        return result;

    // The new piece: the added piece of that item that was not in the room before.
    std::string added;
    if (shownFurniture != nullptr)
        for (const FurnitureInstance& piece : *shownFurniture)
            if (piece.manual && piece.item == item && std::find(before.begin(), before.end(), piece.id) == before.end())
            {
                added = piece.id;
                break;
            }
    setEditMode(true); // clears the selection when it turns edit mode on
    if (!added.empty())
    {
        selectedId = added;
        rebuildFurnitureScene();
    }
    if (isShowing()) // R and Del act on the new piece at once
        grabKeyboardFocus();
    return result;
}

void Viewport3DComponent::updateHint()
{
    cameraHintLabel.setText(isEditMode() ? "Edit: click a piece, drag to move, R turns 15 degrees, Del removes, Esc deselects"
                                         : "Hold LMB: WASD move, drag look, Space up, Ctrl down",
                            juce::dontSendNotification);
}

viewport::Ray Viewport3DComponent::rayAt(juce::Point<float> position) const
{
    const float width = static_cast<float>(std::max(1, getWidth()));
    const float height = static_cast<float>(std::max(1, getHeight()));
    const glm::vec2 ndc(2.0f * position.x / width - 1.0f, 1.0f - 2.0f * position.y / height);
    return viewport::rayThrough(getCameraPose(), width / height, ndc);
}

void Viewport3DComponent::setCameraPose(const viewport::CameraPose& pose)
{
    cameraX.store(pose.position.x);
    cameraY.store(pose.position.y);
    cameraZ.store(pose.position.z);
    yawDeg.store(pose.yawDeg);
    pitchDeg.store(pose.pitchDeg);
    fovDeg.store(std::clamp(pose.fovDeg, 1.0f, 170.0f));
}

viewport::CameraPose Viewport3DComponent::getCameraPose() const noexcept
{
    viewport::CameraPose pose;
    pose.position = glm::vec3(cameraX.load(), cameraY.load(), cameraZ.load());
    pose.yawDeg = yawDeg.load();
    pose.pitchDeg = pitchDeg.load();
    pose.fovDeg = fovDeg.load();
    return pose;
}

void Viewport3DComponent::requestCapture(int width, int height, CaptureCallback callback)
{
    if (callback == nullptr)
        return;

    if (width < 1 || height < 1 || width > kMaxCaptureSize || height > kMaxCaptureSize)
    {
        juce::MessageManager::callAsync([callback = std::move(callback)] { callback(juce::Image()); });
        return;
    }

    const std::lock_guard<std::mutex> lock(captureMutex);
    captureRequests.push_back({ width, height, std::move(callback) });
}

Viewport3DComponent::RoomShading Viewport3DComponent::getRoomShading() const noexcept
{
    return roomShading.load();
}

Viewport3DComponent::TextureStats Viewport3DComponent::getTextureStats() const
{
    const std::lock_guard<std::mutex> lock(textureStatsMutex);
    return textureStats;
}

void Viewport3DComponent::setRoomShaderFailureForTesting(bool fail) noexcept
{
    failRoomShaderForTesting.store(fail);
}

void Viewport3DComponent::paint(juce::Graphics& g)
{
    juce::ignoreUnused(g);
}

void Viewport3DComponent::resized()
{
    // Top: room name, toolbar, "Change Room" in one row; a narrow view (P5-08a: down to 320 px) puts
    // the toolbar into a second row, so no control is cut or covered.
    constexpr int kMargin = 12, kRowHeight = 28, kGap = 8, kRowGap = 4;
    constexpr int kChangeRoomWidth = 120, kMinNameWidth = 120, kMaxNameWidth = 280;
    const auto inner = getLocalBounds().reduced(kMargin);
    auto topBar = inner.withHeight(kRowHeight);
    changeRoomButton.setBounds(topBar.removeFromRight(kChangeRoomWidth));
    topBar.removeFromRight(kGap);
    const int toolbarWidth = juce::jmin(ViewportToolbar::kPreferredWidth, inner.getWidth());
    int belowTopBar = kRowHeight;
    if (topBar.getWidth() >= kMinNameWidth + kGap + toolbarWidth)
    {
        roomNameLabel.setBounds(topBar.removeFromLeft(juce::jmin(kMaxNameWidth, topBar.getWidth() - toolbarWidth - kGap)));
        topBar.removeFromLeft(kGap);
        toolbar.setBounds(topBar.removeFromLeft(toolbarWidth));
    }
    else
    {
        roomNameLabel.setBounds(topBar.removeFromLeft(juce::jmin(kMaxNameWidth, topBar.getWidth())));
        toolbar.setBounds(inner.getX(), inner.getY() + kRowHeight + kRowGap, toolbarWidth, kRowHeight);
        belowTopBar += kRowGap + kRowHeight;
    }
    cameraHintLabel.setBounds(inner.withTrimmedTop(inner.getHeight() - 24).removeFromLeft(520));
    // The legend covers part of the room, so it keeps to the right edge and is as short as the scale
    // reads (P5-14b: 150 px instead of 220, no layout change).
    constexpr int kLegendHeight = 150;
    levelLegend.setBounds(inner.withTrimmedLeft(juce::jmax(0, inner.getWidth() - 92)).withTrimmedTop(belowTopBar + 12)
                              .withHeight(juce::jmin(kLegendHeight, getHeight() - 100 - (belowTopBar - kRowHeight))));
}

void Viewport3DComponent::mouseDown(const juce::MouseEvent& event)
{
    lastDragPos = event.getPosition();
    if (!event.mods.isLeftButtonDown())
        return;
    if (isShowing()) // R and Del reach the viewport (JUCE asserts a focus grab off screen)
        grabKeyboardFocus();

    if (isEditMode() && shownFurniture != nullptr)
    {
        const viewport::Ray ray = rayAt(event.position);
        if (const auto hit = viewport::pickFurniture(ray, *shownFurniture))
        {
            const FurnitureInstance& piece = (*shownFurniture)[*hit];
            selectedId = piece.id;
            draggingPiece = true;
            previewActive = false;
            previewTransform = piece.transform;
            grabOffset = grabOffsetOf(ray, piece);
            rebuildFurnitureScene();
            return; // no camera navigation while a piece is held
        }
        clearSelection();
    }
    cameraNavigationHeld = true;
    startTimerHz(60);
}

void Viewport3DComponent::mouseUp(const juce::MouseEvent& event)
{
    juce::ignoreUnused(event);
    cameraNavigationHeld = false;
    stopTimer();
    if (!draggingPiece)
        return;

    draggingPiece = false;
    const FurnitureInstance* piece = selectedPiece();
    if (piece != nullptr && previewActive
        && glm::distance(previewTransform.position, piece->transform.position) > kMovedM)
    {
        RoomEdit edit;
        edit.kind = RoomEdit::Kind::Move;
        edit.id = piece->id;
        edit.transform = previewTransform;
        submitEdit(edit); // the preview stays until the moved room is back
        return;
    }
    previewActive = false;
    rebuildFurnitureScene();
}

void Viewport3DComponent::mouseDrag(const juce::MouseEvent& event)
{
    if (!event.mods.isLeftButtonDown())
        return;

    if (draggingPiece)
    {
        const FurnitureInstance* piece = selectedPiece();
        if (piece == nullptr || shownMesh == nullptr)
            return;
        previewTransform = viewport::dragOnFloor(rayAt(event.position), *piece, grabOffset, shownMesh->bounds);
        previewActive = true;
        rebuildFurnitureScene();
        return;
    }
    if (!cameraNavigationHeld)
        return;

    const auto pos = event.getPosition();
    const float dx = static_cast<float>(pos.x - lastDragPos.x);
    const float dy = static_cast<float>(pos.y - lastDragPos.y);
    lastDragPos = pos;

    constexpr float sensitivity = 0.25f;
    yawDeg.store(yawDeg.load() + dx * sensitivity);
    const float nextPitch = std::clamp(pitchDeg.load() - dy * sensitivity, -89.0f, 89.0f);
    pitchDeg.store(nextPitch);
}

bool Viewport3DComponent::keyPressed(const juce::KeyPress& key)
{
    if (!isEditMode())
        return false;
    if (key.isKeyCode(juce::KeyPress::escapeKey))
    {
        if (selectedId.empty())
            return false;
        clearSelection();
        return true;
    }
    const FurnitureInstance* piece = selectedPiece();
    if (piece == nullptr || draggingPiece)
        return false;

    const auto mods = key.getModifiers();
    const bool plain = !mods.isCtrlDown() && !mods.isAltDown() && !mods.isCommandDown();
    if (plain && juce::CharacterFunctions::toLowerCase(static_cast<juce::juce_wchar>(key.getKeyCode())) == 'r')
    {
        RoomEdit edit;
        edit.kind = RoomEdit::Kind::Move;
        edit.id = piece->id;
        edit.transform = piece->transform;
        edit.transform.yawDegrees = std::fmod(piece->transform.yawDegrees + kRotateStepDeg, 360.0f);
        // Turned in place, the footprint may reach through a wall: kept in the room box like a drag.
        if (shownMesh != nullptr)
            edit.transform = viewport::clampIntoRoom(*piece, edit.transform, shownMesh->bounds);
        submitEdit(edit);
        return true;
    }
    if (key.isKeyCode(juce::KeyPress::deleteKey) || key.isKeyCode(juce::KeyPress::backspaceKey))
    {
        RoomEdit edit;
        edit.kind = RoomEdit::Kind::Remove;
        edit.id = piece->id;
        selectedId.clear();
        submitEdit(edit);
        return true;
    }
    return false;
}

void Viewport3DComponent::timerCallback()
{
    if (!cameraNavigationHeld)
    {
        stopTimer();
        return;
    }

    const float yaw = glm::radians(yawDeg.load());
    const glm::vec3 forward(std::sin(yaw), 0.0f, -std::cos(yaw));
    const glm::vec3 right(std::cos(yaw), 0.0f, std::sin(yaw));
    glm::vec3 movement(0.0f);

    if (juce::KeyPress::isKeyCurrentlyDown('w'))
        movement += forward;
    if (juce::KeyPress::isKeyCurrentlyDown('s'))
        movement -= forward;
    if (juce::KeyPress::isKeyCurrentlyDown('d'))
        movement += right;
    if (juce::KeyPress::isKeyCurrentlyDown('a'))
        movement -= right;
    if (juce::KeyPress::isKeyCurrentlyDown(juce::KeyPress::spaceKey))
        movement.y += 1.0f;
    if (juce::ModifierKeys::getCurrentModifiers().isCtrlDown())
        movement.y -= 1.0f;

    const float length = glm::length(movement);
    if (length > 0.0f)
    {
        const bool fast = juce::ModifierKeys::getCurrentModifiers().isShiftDown();
        const float speedMetresPerSecond = fast ? kFastCameraSpeed : kCameraSpeed;
        movement *= (speedMetresPerSecond / 60.0f) / length;
        cameraX.store(cameraX.load() + movement.x);
        cameraY.store(cameraY.load() + movement.y);
        cameraZ.store(cameraZ.load() + movement.z);
    }
}

void Viewport3DComponent::newOpenGLContextCreated()
{
    using namespace juce::gl;

    // Compile and link results are checked (until P4-04 a failed link drew nothing, without a log).
    shader = buildProgram(openGLContext, kVertexShader, kFragmentShader, "overlay");
    if (shader != nullptr)
    {
        uMvpLoc = glGetUniformLocation(shader->getProgramID(), "uMvp");
        uModelLoc = glGetUniformLocation(shader->getProgramID(), "uModel");
        uColorLoc = glGetUniformLocation(shader->getProgramID(), "uColor");
        uAlphaLoc = glGetUniformLocation(shader->getProgramID(), "uAlpha");
        uUseLightingLoc = glGetUniformLocation(shader->getProgramID(), "uUseLighting");
        uRayModeLoc = glGetUniformLocation(shader->getProgramID(), "uRayMode");
        uPointScaleLoc = glGetUniformLocation(shader->getProgramID(), "uPointScale");
        uFaceCullLoc = glGetUniformLocation(shader->getProgramID(), "uFaceCull");
        uEyeLoc = glGetUniformLocation(shader->getProgramID(), "uEye");

        std::array<float, 15> ramp {};
        for (size_t i = 0; i < 5; ++i)
        {
            const auto colour = palette::rgb(token::levelRamp[i]);
            ramp[i * 3] = colour.r;
            ramp[i * 3 + 1] = colour.g;
            ramp[i * 3 + 2] = colour.b;
        }
        shader->use();
        glUniform3fv(glGetUniformLocation(shader->getProgramID(), "uRamp"), 5, ramp.data());
    }
    createRoomShader();

    createRayGeometry();
    createOutlineGeometry();

    // A new context (also after a re-attach) uploads the room, its textures and the models again.
    {
        const std::lock_guard<std::mutex> lock(meshMutex);
        meshDirty = true;
    }
    const std::lock_guard<std::mutex> lock(sceneMutex);
    emittersDirty = true;
}

void Viewport3DComponent::createRoomShader()
{
    using namespace juce::gl;

    juce::String textured(kRoomFragmentShader);
    if (failRoomShaderForTesting.load())
        textured << kForcedShaderError;
    roomShader = buildProgram(openGLContext, kRoomVertexShader, textured, "textured room");
    RoomShading shading = RoomShading::Textured;
    if (roomShader == nullptr)
    {
        roomShader = buildProgram(openGLContext, kRoomVertexShader, kRoomFlatFragmentShader, "flat room");
        shading = roomShader != nullptr ? RoomShading::Flat : RoomShading::None;
    }
    if (roomShader != nullptr)
    {
        const GLuint program = roomShader->getProgramID();
        roomMvpLoc = glGetUniformLocation(program, "uMvp");
        roomModelLoc = glGetUniformLocation(program, "uModel");
        roomNormalLoc = glGetUniformLocation(program, "uNormalMatrix");
        roomAlphaLoc = glGetUniformLocation(program, "uAlpha");
        roomTexturesLoc = glGetUniformLocation(program, "uTextures"); // -1 in the flat shader
        roomShader->use();
        if (roomTexturesLoc >= 0)
            glUniform1i(roomTexturesLoc, 0); // texture unit 0
    }
    roomShading.store(shading);
}

void Viewport3DComponent::openGLContextClosing()
{
    destroyBuffers();
    textureLibrary.release();
    shader.reset();
    roomShader.reset();
    roomShading.store(RoomShading::None);
}

void Viewport3DComponent::createRayGeometry()
{
    using namespace juce::gl;

    glGenVertexArrays(1, &rayPathVao);
    glGenBuffers(1, &rayPathVbo);
    glBindVertexArray(rayPathVao);
    glBindBuffer(GL_ARRAY_BUFFER, rayPathVbo);
    glBufferData(GL_ARRAY_BUFFER, 0, nullptr, GL_DYNAMIC_DRAW);
    glEnableVertexAttribArray(0);
    glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, sizeof(GLVertex), nullptr);
    glEnableVertexAttribArray(1);
    glVertexAttribPointer(1, 3, GL_FLOAT, GL_FALSE, sizeof(GLVertex),
                          reinterpret_cast<const void*>(3 * sizeof(float)));
    glEnableVertexAttribArray(2);
    glVertexAttribPointer(2, 1, GL_FLOAT, GL_FALSE, sizeof(GLVertex),
                          reinterpret_cast<const void*>(6 * sizeof(float)));
    glBindVertexArray(0);
}

void Viewport3DComponent::createOutlineGeometry()
{
    using namespace juce::gl;

    // The 12 edges of the model hull (x and z -0.5..0.5, y 0..1) as lines: the selection outline.
    std::vector<GLVertex> vertices;
    const auto corner = [](int i)
    {
        return glm::vec3((i & 1) != 0 ? 0.5f : -0.5f, (i & 2) != 0 ? 1.0f : 0.0f, (i & 4) != 0 ? 0.5f : -0.5f);
    };
    for (int a = 0; a < 8; ++a)
        for (const int bit : { 1, 2, 4 })
            if ((a & bit) == 0)
            {
                const glm::vec3 from = corner(a), to = corner(a | bit);
                vertices.push_back({ from.x, from.y, from.z, 0.0f, 1.0f, 0.0f });
                vertices.push_back({ to.x, to.y, to.z, 0.0f, 1.0f, 0.0f });
            }
    outlineVertexCount = static_cast<GLsizei>(vertices.size());

    glGenVertexArrays(1, &outlineVao);
    glGenBuffers(1, &outlineVbo);
    glBindVertexArray(outlineVao);
    glBindBuffer(GL_ARRAY_BUFFER, outlineVbo);
    glBufferData(GL_ARRAY_BUFFER, static_cast<GLsizeiptr>(vertices.size() * sizeof(GLVertex)), vertices.data(),
                 GL_STATIC_DRAW);
    setGlVertexAttributes();
    glBindVertexArray(0);
}

void Viewport3DComponent::uploadPendingMeshIfNeeded()
{
    using namespace juce::gl;

    std::shared_ptr<const RoomMesh> meshCopy;
    std::shared_ptr<const std::vector<FurnitureInstance>> furnitureCopy;
    {
        const std::lock_guard<std::mutex> lock(meshMutex);
        if (!meshDirty)
            return;
        meshCopy = pendingMesh;
        furnitureCopy = pendingFurniture;
        meshDirty = false;
    }

    if (roomVbo != 0)
    {
        glDeleteBuffers(1, &roomVbo);
        roomVbo = 0;
    }
    if (roomVao != 0)
    {
        glDeleteVertexArrays(1, &roomVao);
        roomVao = 0;
    }
    roomVertexCount = 0;
    roomOpaqueCount = 0;
    roomCulling = 0;
    if (wireVbo != 0)
    {
        glDeleteBuffers(1, &wireVbo);
        wireVbo = 0;
    }
    if (wireVao != 0)
    {
        glDeleteVertexArrays(1, &wireVao);
        wireVao = 0;
    }
    wireVertexCount = 0;

    if (meshCopy == nullptr || !meshCopy->isValid())
    {
        textureLibrary.upload({}); // no room: free the texture array
        return;
    }

    roomBoundsMin = meshCopy->bounds.min;
    roomBoundsMax = meshCopy->bounds.max;
    switch (viewport::roomFacing(*meshCopy))
    {
        case viewport::RoomFacing::Inward: roomCulling = 1; break;
        case viewport::RoomFacing::Outward: roomCulling = 2; break;
        case viewport::RoomFacing::Unknown: roomCulling = 0; break;
    }

    // Pieces drawn as models leave the room batch (plan P4-07 step 2); the others keep their
    // stand-in triangles.
    std::vector<FurnitureInstance> hidden;
    if (furnitureCopy != nullptr)
        for (const FurnitureInstance& piece : *furnitureCopy)
            if (hasModel(piece))
                hidden.push_back(piece);

    // Room surfaces with their colour maps (phase-4 plan 3.4). A map that is not embedded
    // (nowave-cli) or fails to decode or upload gets no layer: the room is built again without it,
    // at most twice, then without any map (invariant 7). The flat fallback shader takes no maps.
    using viewport::TextureAssignment;
    const bool textured = roomShading.load() == RoomShading::Textured;
    std::vector<std::string> failed;
    const auto build = [&meshCopy, &hidden, &failed](bool withMaps)
    {
        TextureAssignment textures(MaterialLibrary::builtIn(),
                                   [withMaps, &failed](std::string_view file)
                                   {
                                       return withMaps && TextureLibrary::isEmbedded(file)
                                              && std::find(failed.begin(), failed.end(), file) == failed.end();
                                   });
        return viewport::buildRoomDrawData(*meshCopy, hidden, textures);
    };

    bool layersChanged = false;
    double decodeMilliseconds = 0.0;
    double uploadMilliseconds = 0.0;
    const auto upload = [&](const viewport::DrawBatch& drawn)
    {
        const TextureLibrary::UploadReport report = textureLibrary.upload(drawn.layers);
        layersChanged = layersChanged || report.changed;
        decodeMilliseconds += report.decodeMilliseconds;
        uploadMilliseconds += report.uploadMilliseconds;
        failed.insert(failed.end(), report.failed.begin(), report.failed.end());
        return report.failed.empty();
    };

    viewport::DrawBatch batch = build(textured);
    if (!upload(batch))
    {
        batch = build(textured); // without the failed maps
        if (!upload(batch))
        {
            batch = build(false);
            upload(batch);
        }
    }
    {
        const std::lock_guard<std::mutex> lock(textureStatsMutex);
        textureStats.layers = static_cast<int>(textureLibrary.layers().size());
        textureStats.failed = static_cast<int>(failed.size());
        if (layersChanged) // an unchanged layer list keeps the timings of its upload
        {
            textureStats.decodeMilliseconds = decodeMilliseconds;
            textureStats.uploadMilliseconds = uploadMilliseconds;
        }
    }

    if (batch.vertices.empty())
        return;

    // Opaque triangles first, glass (tint alpha < 1) at the end: drawn last, without depth writes.
    using viewport::DrawVertex;
    std::vector<DrawVertex> vertices;
    vertices.reserve(batch.vertices.size());
    for (const bool opaquePass : { true, false })
        for (std::size_t v = 0; v + 2 < batch.vertices.size(); v += 3)
            if ((batch.vertices[v].tint.a >= 1.0f) == opaquePass)
            {
                vertices.insert(vertices.end(), batch.vertices.begin() + static_cast<std::ptrdiff_t>(v),
                                batch.vertices.begin() + static_cast<std::ptrdiff_t>(v + 3));
                if (opaquePass)
                    roomOpaqueCount += 3;
            }
    roomVertexCount = static_cast<GLsizei>(vertices.size());

    glGenVertexArrays(1, &roomVao);
    glGenBuffers(1, &roomVbo);
    glBindVertexArray(roomVao);
    glBindBuffer(GL_ARRAY_BUFFER, roomVbo);
    glBufferData(GL_ARRAY_BUFFER,
                 static_cast<GLsizeiptr>(vertices.size() * sizeof(DrawVertex)),
                 vertices.data(),
                 GL_STATIC_DRAW);
    setDrawVertexAttributes();
    glBindVertexArray(0);

    // Wireframe: only the polygon edges of the same triangles, not the diagonals of a wall's
    // triangulation (P4-07-E3). Each segment carries the normals of its two faces (an edge between
    // two planes is drawn once, P5-12); the overlay shader shows it while one of them faces the eye
    // (doll's house, like the surfaces).
    const std::vector<viewport::WireVertex> wire = viewport::buildRoomWireframe(vertices);
    if (!wire.empty())
    {
        std::vector<WireGLVertex> wireVertices;
        wireVertices.reserve(wire.size());
        for (const viewport::WireVertex& v : wire)
            wireVertices.push_back({ v.position.x, v.position.y, v.position.z, v.faceNormal.x, v.faceNormal.y,
                                     v.faceNormal.z, 1.0f, v.faceNormal2.x, v.faceNormal2.y, v.faceNormal2.z });
        wireVertexCount = static_cast<GLsizei>(wireVertices.size());
        glGenVertexArrays(1, &wireVao);
        glGenBuffers(1, &wireVbo);
        glBindVertexArray(wireVao);
        glBindBuffer(GL_ARRAY_BUFFER, wireVbo);
        glBufferData(GL_ARRAY_BUFFER, static_cast<GLsizeiptr>(wireVertices.size() * sizeof(WireGLVertex)),
                     wireVertices.data(), GL_STATIC_DRAW);
        setWireVertexAttributes();
        glBindVertexArray(0);
    }
}

void Viewport3DComponent::uploadEmittersIfNeeded()
{
    using namespace juce::gl;

    std::shared_ptr<const EmitterScene> scene;
    {
        const std::lock_guard<std::mutex> lock(sceneMutex);
        if (!emittersDirty)
            return;
        emittersDirty = false;
        scene = emitterScene;
    }

    if (emitterVao == 0)
    {
        glGenVertexArrays(1, &emitterVao);
        glGenBuffers(1, &emitterVbo);
        glBindVertexArray(emitterVao);
        glBindBuffer(GL_ARRAY_BUFFER, emitterVbo);
        setDrawVertexAttributes();
        glGenVertexArrays(1, &lineVao);
        glGenBuffers(1, &lineVbo);
        glBindVertexArray(lineVao);
        glBindBuffer(GL_ARRAY_BUFFER, lineVbo);
        setGlVertexAttributes();
        glBindVertexArray(0);
    }

    std::vector<GLVertex> lines;
    lineColours.clear();
    if (scene != nullptr)
        for (const EmitterScene::Line& line : scene->lines)
        {
            lines.push_back({ line.from.x, line.from.y, line.from.z, 0.0f, 1.0f, 0.0f });
            lines.push_back({ line.to.x, line.to.y, line.to.z, 0.0f, 1.0f, 0.0f });
            lineColours.push_back(line.colour);
        }
    emitterVertexCount = scene != nullptr ? static_cast<GLsizei>(scene->models.size()) : 0;
    emitterHulls = scene != nullptr ? scene->hulls : std::vector<viewport::EmitterHull> {};

    glBindBuffer(GL_ARRAY_BUFFER, emitterVbo);
    glBufferData(GL_ARRAY_BUFFER, static_cast<GLsizeiptr>(emitterVertexCount) * static_cast<GLsizeiptr>(sizeof(viewport::DrawVertex)),
                 emitterVertexCount > 0 ? scene->models.data() : nullptr, GL_DYNAMIC_DRAW);
    glBindBuffer(GL_ARRAY_BUFFER, lineVbo);
    glBufferData(GL_ARRAY_BUFFER, static_cast<GLsizeiptr>(lines.size() * sizeof(GLVertex)),
                 lines.empty() ? nullptr : lines.data(), GL_DYNAMIC_DRAW);
    glBindBuffer(GL_ARRAY_BUFFER, 0);
}

const Viewport3DComponent::ModelBuffer* Viewport3DComponent::modelBuffer(const std::string& key)
{
    using namespace juce::gl;

    if (const auto it = modelBuffers.find(key); it != modelBuffers.end())
        return it->second.count > 0 ? &it->second : nullptr;

    // One vertex buffer per model, made at its first use and kept for the context (the catalogue
    // is immutable). An unknown key is remembered as empty.
    ModelBuffer& buffer = modelBuffers[key];
    const viewport::ModelMesh* model = viewport::modelForKey(key);
    if (model == nullptr || model->vertices.empty())
        return nullptr;
    glGenVertexArrays(1, &buffer.vao);
    glGenBuffers(1, &buffer.vbo);
    glBindVertexArray(buffer.vao);
    glBindBuffer(GL_ARRAY_BUFFER, buffer.vbo);
    glBufferData(GL_ARRAY_BUFFER, static_cast<GLsizeiptr>(model->vertices.size() * sizeof(viewport::DrawVertex)),
                 model->vertices.data(), GL_STATIC_DRAW);
    setDrawVertexAttributes();
    glBindVertexArray(0);
    buffer.count = static_cast<GLsizei>(model->vertices.size());
    return &buffer;
}

void Viewport3DComponent::uploadRayPathsIfNeeded()
{
    using namespace juce::gl;

    const auto choice = [](const std::atomic<float>* p, int fallback)
    {
        return p != nullptr ? static_cast<int>(std::round(p->load(std::memory_order_relaxed)))
                            : fallback;
    };
    const bool cloudOn = choice(params.soundView, static_cast<int>(SoundViewMode::Cloud)) !=
                         static_cast<int>(SoundViewMode::Off);
    const bool raysOn = params.showRayPaths != nullptr &&
                        params.showRayPaths->load(std::memory_order_relaxed) >= 0.5f;
    const auto band = static_cast<SoundViewBand>(
        choice(params.soundViewBand, static_cast<int>(SoundViewBand::Broadband)));
    const auto arrival = static_cast<ArrivalFilter>(
        choice(params.soundViewArrival, static_cast<int>(ArrivalFilter::All)));
    const auto emitters = currentEmitters();
    std::vector<glm::vec3> receivers;
    if (emitters != nullptr && emitters->layout != nullptr)
        for (const Emitter& receiver : emitters->layout->receivers)
            receivers.push_back(receiver.position);

    const auto newSnapshot = rayPathProvider ? rayPathProvider() : nullptr;
    if (newSnapshot == rayPathSnapshot && cloudOn == uploadedCloud && raysOn == uploadedRays &&
        band == uploadedBand && arrival == uploadedArrival && receivers == uploadedReceivers)
        return;

    rayPathSnapshot = newSnapshot;
    uploadedCloud = cloudOn;
    uploadedRays = raysOn;
    uploadedBand = band;
    uploadedArrival = arrival;
    uploadedReceivers = receivers;
    rayPathVertexCount = 0;
    rayPathFirst.fill(0);
    rayPathCounts.fill(0);
    cloudPointFirst = cloudPointCount = 0;
    arrowFirst = arrowCount = 0;
    heatPointFirst = heatPointCount = 0;

    std::vector<GLVertex> vertices;
    if (rayPathSnapshot != nullptr && (cloudOn || raysOn))
    {
        // Primary segments (reflectionIndex >= 0) follow the ray path; helper segments
        // (reflectionIndex < 0) end at a receiver and encode the reflection count as -1 - index.
        const auto reflections = [](const RaySegment& s)
        {
            return s.reflectionIndex >= 0 ? s.reflectionIndex : -1 - s.reflectionIndex;
        };
        const auto passesArrival = [arrival, &reflections](const RaySegment& s)
        {
            const int r = reflections(s);
            switch (arrival)
            {
                case ArrivalFilter::Direct: return r == 0;
                case ArrivalFilter::Early:  return r >= 1 && r <= kEarlyReflectionMax;
                case ArrivalFilter::Late:   return r > kEarlyReflectionMax;
                case ArrivalFilter::All:    break;
            }
            return true;
        };
        // Six octave bands mapped to the three view bands (phase-1 A3): Low = mean of 125/250 Hz,
        // Mid = 500 Hz/1 kHz, High = 2/4 kHz, Broadband = mean of all six.
        const auto power = [band](const RaySegment& s)
        {
            switch (band)
            {
                case SoundViewBand::Low:  return 0.5f * (s.energy[0] + s.energy[1]);
                case SoundViewBand::Mid:  return 0.5f * (s.energy[2] + s.energy[3]);
                case SoundViewBand::High: return 0.5f * (s.energy[4] + s.energy[5]);
                case SoundViewBand::Broadband: break;
            }
            return (s.energy[0] + s.energy[1] + s.energy[2] + s.energy[3] + s.energy[4]
                    + s.energy[5]) / 6.0f;
        };
        const auto toT = [](float db)
        {
            return (db - palette::kLevelFloorDb) /
                   (palette::kLevelCeilingDb - palette::kLevelFloorDb);
        };
        const auto vec = [](const float* p) { return glm::vec3(p[0], p[1], p[2]); };

        if (raysOn)
        {
            std::array<std::vector<GLVertex>, 3> energyBins;
            for (const auto& segment : *rayPathSnapshot)
            {
                if (!passesArrival(segment))
                    continue;
                const float energy = std::clamp(
                    (segment.start[3] + segment.end[3]) * 0.5f, 0.0f, 1.0f);
                const size_t bin = energy < 0.15f ? 0u : (energy < 0.5f ? 1u : 2u);
                energyBins[bin].push_back({ segment.start[0], segment.start[1], segment.start[2],
                                            0.0f, 1.0f, 0.0f, energy });
                energyBins[bin].push_back({ segment.end[0], segment.end[1], segment.end[2],
                                            0.0f, 1.0f, 0.0f, energy });
            }
            for (size_t bin = 0; bin < energyBins.size(); ++bin)
            {
                rayPathFirst[bin] = static_cast<GLint>(vertices.size());
                rayPathCounts[bin] = static_cast<GLsizei>(energyBins[bin].size());
                vertices.insert(vertices.end(), energyBins[bin].begin(), energyBins[bin].end());
            }
        }

        if (cloudOn)
        {
            // Energy-density field: every ray segment deposits power * path length into the
            // voxels it crosses. Level = 10 log10(4 pi * sum(P dL) / (V * rays)), which gives
            // 0 dB for the direct sound at 1 m. The summed power-weighted direction is the
            // direction the sound travels through the voxel.
            const glm::vec3 lo = roomBoundsMin - glm::vec3(0.01f);
            const glm::vec3 hi = roomBoundsMax + glm::vec3(0.01f);
            const glm::vec3 extent = glm::max(hi - lo, glm::vec3(0.1f));
            const float h = std::max(0.2f, std::max({ extent.x, extent.y, extent.z }) / 56.0f);
            const glm::ivec3 dim = glm::max(glm::ivec3(glm::ceil(extent / h)), glm::ivec3(1));
            const size_t cells = static_cast<size_t>(dim.x) * dim.y * dim.z;
            std::vector<float> energy(cells, 0.0f);
            std::vector<glm::vec3> flow(cells, glm::vec3(0.0f));

            for (const auto& s : *rayPathSnapshot)
            {
                if (s.reflectionIndex < 0 || !passesArrival(s))
                    continue;
                const float p = power(s);
                if (p <= 0.0f)
                    continue;
                const glm::vec3 a = vec(s.start);
                const glm::vec3 b = vec(s.end);
                const float length = glm::distance(a, b);
                if (length < 1.0e-4f)
                    continue;
                const glm::vec3 dir = (b - a) / length;
                const int steps = std::max(1, static_cast<int>(std::ceil(length / (h * 0.5f))));
                const float stepLength = length / static_cast<float>(steps);
                for (int i = 0; i < steps; ++i)
                {
                    const glm::vec3 pos = a + dir * ((static_cast<float>(i) + 0.5f) * stepLength);
                    const glm::ivec3 v = glm::ivec3(glm::floor((pos - lo) / h));
                    if (v.x < 0 || v.y < 0 || v.z < 0 || v.x >= dim.x || v.y >= dim.y || v.z >= dim.z)
                        continue;
                    const size_t index = (static_cast<size_t>(v.z) * dim.y + v.y) * dim.x + v.x;
                    energy[index] += p * stepLength;
                    flow[index] += dir * (p * stepLength);
                }
            }

            // Rays are counted per source; the sources add up in the field.
            const float rayCount = std::max(1.0f, params.rayDensity != nullptr
                                                      ? params.rayDensity->load()
                                                      : static_cast<float>(kDefaultRayCount));
            const float scaleFactor = 4.0f * juce::MathConstants<float>::pi /
                                      (h * h * h * rayCount);

            std::vector<GLVertex> sprites, arrows;
            constexpr float minT = 0.02f;
            const auto cellCentre = [&](int x, int y, int z)
            {
                return lo + (glm::vec3(static_cast<float>(x), static_cast<float>(y),
                                       static_cast<float>(z)) + 0.5f) * h;
            };
            for (int z = 0; z < dim.z; ++z)
            {
                for (int y = 0; y < dim.y; ++y)
                {
                    for (int x = 0; x < dim.x; ++x)
                    {
                        const size_t index = (static_cast<size_t>(z) * dim.y + y) * dim.x + x;
                        if (energy[index] <= 0.0f)
                            continue;
                        const float t = std::clamp(
                            toT(10.0f * std::log10(energy[index] * scaleFactor)), 0.0f, 1.0f);
                        if (t < minT)
                            continue;
                        const glm::vec3 c = cellCentre(x, y, z);
                        sprites.push_back({ c.x, c.y, c.z, 0.0f, 1.0f, 0.0f, t });

                        // Arrow: direction of travel; length shows how directional the field is.
                        const float flowLength = glm::length(flow[index]);
                        const float coherence = flowLength / (energy[index] * 1.0f);
                        if (flowLength < 1.0e-9f || coherence < 0.15f)
                            continue;
                        const glm::vec3 d = flow[index] / flowLength;
                        const glm::vec3 tip = c + d * (h * 0.5f * (0.3f + 0.7f * coherence));
                        const glm::vec3 tail = c - d * (h * 0.5f * (0.3f + 0.7f * coherence));
                        const glm::vec3 side = glm::normalize(
                            glm::cross(d, std::abs(d.y) < 0.9f ? glm::vec3(0, 1, 0) : glm::vec3(1, 0, 0)));
                        const glm::vec3 headBase = tip - d * (h * 0.22f);
                        const glm::vec3 wing = side * (h * 0.12f);
                        const auto line = [&](const glm::vec3& p0, const glm::vec3& p1)
                        {
                            arrows.push_back({ p0.x, p0.y, p0.z, 0.0f, 1.0f, 0.0f, t });
                            arrows.push_back({ p1.x, p1.y, p1.z, 0.0f, 1.0f, 0.0f, t });
                        };
                        line(tail, tip);
                        line(tip, headBase + wing);
                        line(tip, headBase - wing);
                    }
                }
            }
            cloudPointFirst = static_cast<GLint>(vertices.size());
            cloudPointCount = static_cast<GLsizei>(sprites.size());
            vertices.insert(vertices.end(), sprites.begin(), sprites.end());
            arrowFirst = static_cast<GLint>(vertices.size());
            arrowCount = static_cast<GLsizei>(arrows.size());
            vertices.insert(vertices.end(), arrows.begin(), arrows.end());
            cloudCellSize = h;

            // Direction display at the listener: arrival level per direction on a small sphere.
            constexpr int azimuthBins = 24;
            constexpr int elevationBins = 12;
            constexpr float sphereRadius = 0.6f;
            heatPointFirst = static_cast<GLint>(vertices.size());
            for (const auto& receiver : receivers)
            {
                std::array<double, azimuthBins * elevationBins> bins {};
                for (const auto& s : *rayPathSnapshot)
                {
                    if (s.reflectionIndex >= 0 || !passesArrival(s) ||
                        glm::distance(vec(s.end), receiver) > 0.05f)
                        continue;
                    const glm::vec3 toSource = vec(s.start) - receiver;
                    if (glm::length(toSource) < 1.0e-4f)
                        continue;
                    const glm::vec3 d = glm::normalize(toSource);
                    const float azimuth = std::atan2(d.x, -d.z);
                    const float elevation = std::asin(std::clamp(d.y, -1.0f, 1.0f));
                    const int az = std::clamp(static_cast<int>(
                        (azimuth / juce::MathConstants<float>::twoPi + 0.5f) * azimuthBins),
                        0, azimuthBins - 1);
                    const int el = std::clamp(static_cast<int>(
                        (elevation / juce::MathConstants<float>::pi + 0.5f) * elevationBins),
                        0, elevationBins - 1);
                    bins[static_cast<size_t>(el * azimuthBins + az)] += power(s);
                }
                for (int el = 0; el < elevationBins; ++el)
                {
                    for (int az = 0; az < azimuthBins; ++az)
                    {
                        const double p = bins[static_cast<size_t>(el * azimuthBins + az)];
                        if (p <= 0.0)
                            continue;
                        const float t = std::clamp(
                            toT(10.0f * static_cast<float>(std::log10(p))), 0.0f, 1.0f);
                        if (t < minT)
                            continue;
                        const float azimuth = ((static_cast<float>(az) + 0.5f) / azimuthBins - 0.5f) *
                                              juce::MathConstants<float>::twoPi;
                        const float elevation = ((static_cast<float>(el) + 0.5f) / elevationBins - 0.5f) *
                                                juce::MathConstants<float>::pi;
                        const glm::vec3 d(std::cos(elevation) * std::sin(azimuth),
                                          std::sin(elevation),
                                          -std::cos(elevation) * std::cos(azimuth));
                        const glm::vec3 pos = receiver + d * sphereRadius;
                        vertices.push_back({ pos.x, pos.y, pos.z, 0.0f, 1.0f, 0.0f, t });
                    }
                }
            }
            heatPointCount = static_cast<GLsizei>(vertices.size()) - heatPointFirst;
        }
    }

    rayPathVertexCount = static_cast<GLsizei>(vertices.size());
    glBindBuffer(GL_ARRAY_BUFFER, rayPathVbo);
    glBufferData(GL_ARRAY_BUFFER,
                 static_cast<GLsizeiptr>(vertices.size() * sizeof(GLVertex)),
                 vertices.empty() ? nullptr : vertices.data(),
                 GL_DYNAMIC_DRAW);
    glBindBuffer(GL_ARRAY_BUFFER, 0);
}

void Viewport3DComponent::destroyBuffers()
{
    using namespace juce::gl;

    const auto release = [](GLuint& vao, GLuint& vbo)
    {
        if (vbo != 0)
            glDeleteBuffers(1, &vbo);
        if (vao != 0)
            glDeleteVertexArrays(1, &vao);
        vao = 0;
        vbo = 0;
    };
    release(roomVao, roomVbo);
    roomVertexCount = roomOpaqueCount = 0;
    release(wireVao, wireVbo);
    wireVertexCount = 0;
    release(emitterVao, emitterVbo);
    emitterVertexCount = 0;
    emitterHulls.clear();
    release(lineVao, lineVbo);
    lineColours.clear();
    release(outlineVao, outlineVbo);
    outlineVertexCount = 0;
    release(rayPathVao, rayPathVbo);
    rayPathVertexCount = 0;
    rayPathSnapshot.reset();
    for (auto& [key, buffer] : modelBuffers)
        release(buffer.vao, buffer.vbo);
    modelBuffers.clear();
}

void Viewport3DComponent::renderOpenGL()
{
    if (shader == nullptr && roomShader == nullptr)
    {
        renderPendingCaptures(false);
        return;
    }

    uploadPendingMeshIfNeeded();
    uploadEmittersIfNeeded();
    renderPendingCaptures(true);

    const float scale = static_cast<float>(openGLContext.getRenderingScale());
    const int width = std::max(1, static_cast<int>(static_cast<float>(getWidth()) * scale));
    const int height = std::max(1, static_cast<int>(static_cast<float>(getHeight()) * scale));
    renderScale = scale;
    drawScene(width, height);
}

void Viewport3DComponent::renderPendingCaptures(bool canDraw)
{
    std::vector<CaptureRequest> requests;
    {
        const std::lock_guard<std::mutex> lock(captureMutex);
        requests.swap(captureRequests);
    }

    for (auto& request : requests)
    {
        juce::Image image = canDraw ? renderCapture(request.width, request.height) : juce::Image();
        juce::MessageManager::callAsync([callback = std::move(request.callback), image] { callback(image); });
    }
}

juce::Image Viewport3DComponent::renderCapture(int width, int height)
{
    using namespace juce::gl;

    // JUCE's framebuffer has a colour texture only; the room needs depth testing as on screen, so
    // a depth renderbuffer is attached. Everything is released before returning (context active).
    const auto previousTarget = static_cast<GLuint>(juce::OpenGLFrameBuffer::getCurrentFrameBufferTarget());
    juce::OpenGLFrameBuffer frameBuffer;
    if (!frameBuffer.initialise(openGLContext, width, height))
        return {};

    renderScale = 1.0f; // a capture has the size of the view in logical pixels
    juce::Image image;
    GLuint depthBuffer = 0;
    glBindFramebuffer(GL_FRAMEBUFFER, frameBuffer.getFrameBufferID());
    glGenRenderbuffers(1, &depthBuffer);
    glBindRenderbuffer(GL_RENDERBUFFER, depthBuffer);
    glRenderbufferStorage(GL_RENDERBUFFER, GL_DEPTH_COMPONENT24, width, height);
    glBindRenderbuffer(GL_RENDERBUFFER, 0);
    glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_RENDERBUFFER, depthBuffer);

    if (glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE)
    {
        drawScene(width, height);

        std::vector<juce::PixelARGB> pixels(static_cast<size_t>(width) * static_cast<size_t>(height));
        if (frameBuffer.readPixels(pixels.data(), juce::Rectangle<int>(0, 0, width, height)))
        {
            // Software image: it is created here and used on the message thread. Opaque like on
            // screen (the window ignores the framebuffer's alpha); GL rows run bottom-up.
            image = juce::Image(juce::Image::RGB, width, height, false, juce::SoftwareImageType());
            const juce::Image::BitmapData data(image, juce::Image::BitmapData::writeOnly);
            for (int y = 0; y < height; ++y)
            {
                const auto* row = pixels.data() + static_cast<size_t>(height - 1 - y) * static_cast<size_t>(width);
                for (int x = 0; x < width; ++x)
                    data.setPixelColour(x, y, juce::Colour(row[x].getRed(), row[x].getGreen(), row[x].getBlue()));
            }
        }
    }

    glBindFramebuffer(GL_FRAMEBUFFER, previousTarget);
    glDeleteRenderbuffers(1, &depthBuffer);
    return image;
}

void Viewport3DComponent::drawScene(int width, int height)
{
    using namespace juce::gl;

    glViewport(0, 0, width, height);
    // Review R4b N7: since 14313ae the palette colours of background, wireframe and rays were
    // computed but never set (black background, white wireframe and rays).
    const glm::vec3 clear = palette::rgb(token::bg);
    glClearColor(clear.r, clear.g, clear.b, 1.0f);
    glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
    glEnable(GL_DEPTH_TEST);
    glDepthFunc(GL_LEQUAL); // lines drawn after the surfaces they lie on pass (P4-04-E1)
    glEnable(GL_BLEND);
    glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);

    const float aspect = static_cast<float>(width) / static_cast<float>(height);
    const viewport::CameraPose pose = getCameraPose();
    const glm::mat4 vp = viewport::viewProjection(pose, aspect);
    const float tanHalfFov = std::tan(glm::radians(pose.fovDeg * 0.5f));
    const glm::mat4 identity(1.0f);
    const bool haveRoom = roomVao != 0 && roomVertexCount > 0;
    const auto furniture = currentFurniture();

    // Doll's house (P4-04-E1): the room's back faces are culled, so from outside the walls between
    // the camera and the room vanish and from inside every wall shows its front.
    const auto cullRoom = [this](bool on)
    {
        if (!on || roomCulling == 0)
        {
            glDisable(GL_CULL_FACE);
            return;
        }
        glEnable(GL_CULL_FACE);
        glCullFace(GL_BACK);
        glFrontFace(roomCulling == 1 ? GL_CCW : GL_CW);
    };

    if (roomShader != nullptr)
    {
        roomShader->use();
        const auto setModel = [this, &vp](const glm::mat4& model)
        {
            const glm::mat4 mvp = vp * model;
            const glm::mat3 normalMatrix = glm::inverseTranspose(glm::mat3(model));
            glUniformMatrix4fv(roomMvpLoc, 1, GL_FALSE, glm::value_ptr(mvp));
            glUniformMatrix4fv(roomModelLoc, 1, GL_FALSE, glm::value_ptr(model));
            glUniformMatrix3fv(roomNormalLoc, 1, GL_FALSE, glm::value_ptr(normalMatrix));
        };
        glUniform1f(roomAlphaLoc, 1.0f); // opaque (P4-04-E1); glass keeps its tint alpha
        glActiveTexture(GL_TEXTURE0);
        glBindTexture(GL_TEXTURE_2D_ARRAY, textureLibrary.textureId());
        glPolygonMode(GL_FRONT_AND_BACK, GL_FILL);
        // Surfaces a little further back than their lines (wireframe, outline) at the same depth.
        glEnable(GL_POLYGON_OFFSET_FILL);
        glPolygonOffset(1.0f, 1.0f);

        if (haveRoom && roomOpaqueCount > 0)
        {
            cullRoom(true);
            setModel(identity);
            glBindVertexArray(roomVao);
            glDrawArrays(GL_TRIANGLES, 0, roomOpaqueCount);
        }
        cullRoom(false);

        // Furniture: one buffer per model, one draw per piece with its matrix.
        if (furniture != nullptr)
            for (const FurnitureScene::Piece& piece : furniture->pieces)
                if (const ModelBuffer* buffer = modelBuffer(piece.model))
                {
                    setModel(piece.transform);
                    glBindVertexArray(buffer->vao);
                    glDrawArrays(GL_TRIANGLES, 0, buffer->count);
                }

        // Sources and receivers (already in world space). Each model grows about its acoustic point to
        // at least kMinEmitterScreenPx on the screen, so it stays readable in the overview of a large
        // room (P5-12); furniture is never enlarged. Without hulls (no consistent batch) one draw.
        if (emitterVao != 0 && emitterVertexCount > 0)
        {
            glBindVertexArray(emitterVao);
            if (emitterHulls.empty())
            {
                setModel(identity);
                glDrawArrays(GL_TRIANGLES, 0, emitterVertexCount);
            }
            else
                for (const viewport::EmitterHull& hull : emitterHulls)
                {
                    const float grow = viewport::emitterScale(hull, pose.position, pose.fovDeg,
                                                              static_cast<float>(height),
                                                              viewport::kMinEmitterScreenPx * renderScale);
                    setModel(viewport::emitterEnlargement(hull, grow));
                    glDrawArrays(GL_TRIANGLES, static_cast<GLint>(hull.first), static_cast<GLsizei>(hull.count));
                }
        }
        glDisable(GL_POLYGON_OFFSET_FILL);
        glBindVertexArray(0);
        glBindTexture(GL_TEXTURE_2D_ARRAY, 0);
    }

    if (shader != nullptr)
    {
        shader->use();
        glUniform1i(uRayModeLoc, 0);
        glUniform1i(uUseLightingLoc, 0);
        if (haveRoom)
        {
            // Subtle wireframe on the surfaces (culled like them).
            glUniformMatrix4fv(uMvpLoc, 1, GL_FALSE, glm::value_ptr(vp));
            glUniformMatrix4fv(uModelLoc, 1, GL_FALSE, glm::value_ptr(identity));
            const glm::vec3 wire = palette::rgb(token::roomWireframe);
            glUniform3f(uColorLoc, wire.r, wire.g, wire.b);
            glUniform1f(uAlphaLoc, 0.45f);
            if (wireVao != 0 && wireVertexCount > 0)
            {
                // Polygon edges as lines, culled with their face in the shader (roomCulling 1: the
                // counter-clockwise side is the front, 2: the clockwise side).
                glUniform1i(uFaceCullLoc, roomCulling == 0 ? 0 : (roomCulling == 1 ? 1 : -1));
                glUniform3f(uEyeLoc, pose.position.x, pose.position.y, pose.position.z);
                glBindVertexArray(wireVao);
                glDrawArrays(GL_LINES, 0, wireVertexCount);
                glUniform1i(uFaceCullLoc, 0);
            }
        }
        if (furniture != nullptr && furniture->selection.has_value() && outlineVao != 0)
        {
            // Selection: the hull of the piece, slightly larger, in the selection colour.
            const glm::mat4 model = *furniture->selection * glm::translate(glm::mat4(1.0f), { 0.0f, 0.5f, 0.0f })
                                    * glm::scale(glm::mat4(1.0f), glm::vec3(kOutlineGrowth))
                                    * glm::translate(glm::mat4(1.0f), { 0.0f, -0.5f, 0.0f });
            const glm::mat4 mvp = vp * model;
            glUniformMatrix4fv(uMvpLoc, 1, GL_FALSE, glm::value_ptr(mvp));
            glUniformMatrix4fv(uModelLoc, 1, GL_FALSE, glm::value_ptr(model));
            const glm::vec3 colour = palette::rgb(token::selection);
            glUniform3f(uColorLoc, colour.r, colour.g, colour.b);
            glUniform1f(uAlphaLoc, 1.0f);
            GLfloat widths[2] { 1.0f, 1.0f };
            glGetFloatv(GL_ALIASED_LINE_WIDTH_RANGE, widths);
            glLineWidth(std::clamp(2.0f, widths[0], widths[1]));
            glBindVertexArray(outlineVao);
            glDrawArrays(GL_LINES, 0, outlineVertexCount);
            glLineWidth(1.0f);
        }
        glBindVertexArray(0);
    }

    // Glass after everything opaque, blended, without depth writes (no sorting among the panes).
    if (roomShader != nullptr && haveRoom && roomVertexCount > roomOpaqueCount)
    {
        roomShader->use();
        const glm::mat3 normalMatrix(1.0f);
        glUniformMatrix4fv(roomMvpLoc, 1, GL_FALSE, glm::value_ptr(vp));
        glUniformMatrix4fv(roomModelLoc, 1, GL_FALSE, glm::value_ptr(identity));
        glUniformMatrix3fv(roomNormalLoc, 1, GL_FALSE, glm::value_ptr(normalMatrix));
        glUniform1f(roomAlphaLoc, 1.0f);
        glActiveTexture(GL_TEXTURE0);
        glBindTexture(GL_TEXTURE_2D_ARRAY, textureLibrary.textureId());
        cullRoom(true);
        glDepthMask(GL_FALSE);
        glBindVertexArray(roomVao);
        glDrawArrays(GL_TRIANGLES, roomOpaqueCount, roomVertexCount - roomOpaqueCount);
        glDepthMask(GL_TRUE);
        cullRoom(false);
        glBindVertexArray(0);
        glBindTexture(GL_TEXTURE_2D_ARRAY, 0);
    }

    if (shader == nullptr)
        return; // rays, cloud and direction lines need the overlay shader
    shader->use();

    const bool showRays = params.showRayPaths != nullptr &&
                          params.showRayPaths->load(std::memory_order_relaxed) >= 0.5f;
    const bool showCloud = params.soundView != nullptr &&
                           static_cast<int>(std::round(params.soundView->load(std::memory_order_relaxed))) !=
                               static_cast<int>(SoundViewMode::Off);
    if (showRays || showCloud)
    {
        uploadRayPathsIfNeeded();
        if (rayPathVao != 0 && rayPathVertexCount > 0)
        {
            glUniformMatrix4fv(uMvpLoc, 1, GL_FALSE, glm::value_ptr(vp));
            glUniformMatrix4fv(uModelLoc, 1, GL_FALSE, glm::value_ptr(identity));
            glUniform1i(uUseLightingLoc, 0);
            glBindVertexArray(rayPathVao);

            GLfloat supportedWidths[2] { 1.0f, 1.0f };
            glGetFloatv(GL_ALIASED_LINE_WIDTH_RANGE, supportedWidths);

            if (showCloud && cloudPointCount > 0)
            {
                // Soft additive sprites sized to one voxel: colour = level in dB.
                const float focalPx = static_cast<float>(height) / (2.0f * tanHalfFov);
                glEnable(GL_PROGRAM_POINT_SIZE);
                glUniform1i(uRayModeLoc, 2);
                glBlendFunc(GL_SRC_ALPHA, GL_ONE);
                glDepthMask(GL_FALSE);
                glUniform1f(uAlphaLoc, 0.35f);
                glUniform1f(uPointScaleLoc, cloudCellSize * focalPx * 1.6f);
                glDrawArrays(GL_POINTS, cloudPointFirst, cloudPointCount);
                glDepthMask(GL_TRUE);
                glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
                glDisable(GL_PROGRAM_POINT_SIZE);
            }

            glDisable(GL_DEPTH_TEST);
            if (showRays)
            {
                const glm::vec3 rayColour = palette::rgb(token::groupReceiver); // N7, see above
                glUniform3f(uColorLoc, rayColour.r, rayColour.g, rayColour.b);
                glUniform1f(uAlphaLoc, 0.9f);
                glUniform1i(uRayModeLoc, 1);
                const GLfloat widths[] { 1.0f, 1.5f, 2.0f };
                for (size_t bin = 0; bin < rayPathCounts.size(); ++bin)
                {
                    if (rayPathCounts[bin] == 0)
                        continue;
                    glLineWidth(std::clamp(widths[bin], supportedWidths[0], supportedWidths[1]));
                    glDrawArrays(GL_LINES, rayPathFirst[bin], rayPathCounts[bin]);
                }
            }
            if (showCloud)
            {
                glUniform1i(uRayModeLoc, 3);
                glUniform1f(uAlphaLoc, 0.95f);
                if (arrowCount > 0)
                {
                    glLineWidth(std::clamp(1.5f, supportedWidths[0], supportedWidths[1]));
                    glDrawArrays(GL_LINES, arrowFirst, arrowCount);
                }
                if (heatPointCount > 0)
                {
                    glEnable(GL_PROGRAM_POINT_SIZE);
                    glUniform1i(uRayModeLoc, 4);
                    glUniform1f(uPointScaleLoc, 0.09f * static_cast<float>(height) / (2.0f * tanHalfFov));
                    glDrawArrays(GL_POINTS, heatPointFirst, heatPointCount);
                    glDisable(GL_PROGRAM_POINT_SIZE);
                }
            }
            glLineWidth(1.0f);
            glEnable(GL_DEPTH_TEST);
            glBindVertexArray(0);
        }
    }
    // Direction of every source and receiver: a thin line in its colour.
    if (lineVao != 0 && !lineColours.empty())
    {
        glUniformMatrix4fv(uMvpLoc, 1, GL_FALSE, glm::value_ptr(vp));
        glUniformMatrix4fv(uModelLoc, 1, GL_FALSE, glm::value_ptr(identity));
        glUniform1i(uRayModeLoc, 0);
        glUniform1i(uUseLightingLoc, 0);
        glUniform1f(uAlphaLoc, 1.0f);
        GLfloat widths[2] { 1.0f, 1.0f };
        glGetFloatv(GL_ALIASED_LINE_WIDTH_RANGE, widths);
        glLineWidth(std::clamp(1.5f, widths[0], widths[1]));
        glBindVertexArray(lineVao);
        for (std::size_t i = 0; i < lineColours.size(); ++i)
        {
            glUniform3f(uColorLoc, lineColours[i].r, lineColours[i].g, lineColours[i].b);
            glDrawArrays(GL_LINES, static_cast<GLint>(2 * i), 2);
        }
        glLineWidth(1.0f);
        glBindVertexArray(0);
    }
}
} // namespace nowave
