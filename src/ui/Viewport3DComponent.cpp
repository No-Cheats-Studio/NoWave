#include "ui/Viewport3DComponent.h"
#include "ui/Palette.h"
#include "viewport/Camera.h"

#include <nowave/engine/SimulationSetup.h>

#include <algorithm>
#include <cmath>
#include <glm/geometric.hpp>
#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/type_ptr.hpp>
#include <glm/mat4x4.hpp>
#include <vector>

namespace nowave
{
namespace
{
constexpr float kCameraSpeed = 2.5f;     // metres per second
constexpr float kFastCameraSpeed = 7.5f; // metres per second while Shift is held

constexpr const char* kVertexShader = R"(
#version 330 core
layout (location = 0) in vec3 aPosition;
layout (location = 1) in vec3 aNormal;
layout (location = 2) in float aSurfaceType;
layout (location = 3) in float aRayEnergy;

uniform mat4 uMvp;
uniform mat4 uModel;
uniform int uRayMode;
uniform float uPointScale;

out vec3 vNormal;
out vec3 vWorldPos;
flat out int vSurfaceType;
out float vRayEnergy;

void main()
{
    vec4 worldPos = uModel * vec4(aPosition, 1.0);
    vWorldPos = worldPos.xyz;
    vNormal = mat3(uModel) * aNormal;
    vSurfaceType = int(aSurfaceType + 0.5);
    vRayEnergy = aRayEnergy;
    gl_Position = uMvp * vec4(aPosition, 1.0);
    if (uRayMode == 2 || uRayMode == 4)
        gl_PointSize = clamp(uPointScale / gl_Position.w, 2.0, 120.0);
}
)";

constexpr const char* kFragmentShader = R"(
#version 330 core
in vec3 vNormal;
in vec3 vWorldPos;
flat in int vSurfaceType;
in float vRayEnergy;

uniform vec3 uColor;
uniform float uAlpha;
uniform int uUseLighting;
uniform int uUseMaterialTexture;
uniform int uRayMode;
uniform vec3 uRamp[5];

out vec4 FragColor;

vec3 levelRamp(float t)
{
    float s = clamp(t, 0.0, 1.0) * 4.0;
    int i = min(int(s), 3);
    return mix(uRamp[i], uRamp[i + 1], s - float(i));
}

float hash21(vec2 p)
{
    p = fract(p * vec2(123.34, 456.21));
    p += dot(p, p + 45.32);
    return fract(p.x * p.y);
}

float valueNoise(vec2 p)
{
    vec2 i = floor(p);
    vec2 f = fract(p);
    vec2 u = f * f * (3.0 - 2.0 * f);
    float a = hash21(i);
    float b = hash21(i + vec2(1.0, 0.0));
    float c = hash21(i + vec2(0.0, 1.0));
    float d = hash21(i + vec2(1.0, 1.0));
    return mix(mix(a, b, u.x), mix(c, d, u.x), u.y);
}

float fbm(vec2 p)
{
    return 0.6 * valueNoise(p) + 0.4 * valueNoise(p * 2.7 + vec2(3.1, 1.7));
}

vec2 surfaceUV(vec3 position, vec3 normal)
{
    vec3 n = abs(normalize(normal));
    if (n.y > 0.6)
        return position.xz;
    if (n.x > n.z)
        return position.zy;
    return position.xy;
}

// uv is in metres (see surfaceUV), so all scales below are real-world sizes.
vec3 proceduralMaterial(int type, vec2 uv)
{
    if (type == 1)
    {
        // Ashlar masonry: 0.60 x 0.30 m blocks, staggered courses, 12 mm joints
        vec2 blockSize = vec2(0.60, 0.30);
        vec2 blockUv = uv / blockSize;
        blockUv.x += mod(floor(blockUv.y), 2.0) * 0.5;
        vec2 cell = floor(blockUv);
        vec2 local = fract(blockUv);
        float edge = min(min(local.x, 1.0 - local.x) * blockSize.x,
                         min(local.y, 1.0 - local.y) * blockSize.y);
        float joint = 1.0 - smoothstep(0.004, 0.009, edge);
        float tone = hash21(cell + 17.0);
        float grain = fbm(uv * 8.0);
        vec3 stone = mix(vec3(0.33, 0.34, 0.36), vec3(0.62, 0.62, 0.60),
                         tone * 0.5 + grain * 0.35);
        return mix(stone, vec3(0.50, 0.49, 0.47), joint * 0.85);
    }
    if (type == 2)
    {
        // Curtain-wall panes 1.35 x 1.80 m with thin aluminium frames
        vec2 paneSize = vec2(1.35, 1.80);
        vec2 pane = fract(uv / paneSize);
        vec2 frameDist = min(pane, 1.0 - pane) * paneSize;
        float frame = 1.0 - smoothstep(0.02, 0.035, min(frameDist.x, frameDist.y));
        float sky = 0.5 + 0.5 * sin(uv.x * 0.9 + uv.y * 0.35);
        float haze = fbm(uv * 0.7);
        vec3 glass = mix(vec3(0.08, 0.25, 0.33), vec3(0.32, 0.55, 0.63),
                         sky * 0.4 + haze * 0.3);
        return mix(glass, vec3(0.07, 0.09, 0.10), frame);
    }
    if (type == 3)
    {
        // Running bond: 215 x 65 mm bricks with 10 mm mortar joints
        vec2 brickSize = vec2(0.215, 0.065);
        vec2 brickUv = uv / brickSize;
        brickUv.x += mod(floor(brickUv.y), 2.0) * 0.5;
        vec2 cell = floor(brickUv);
        vec2 local = fract(brickUv);
        vec2 edgeDist = min(local, 1.0 - local) * brickSize;
        float mortar = 1.0 - smoothstep(0.004, 0.008, min(edgeDist.x, edgeDist.y));
        float tone = hash21(cell + 3.7);
        float fleck = valueNoise(uv * 160.0);
        vec3 fired = mix(vec3(0.42, 0.17, 0.09), vec3(0.64, 0.31, 0.19),
                         tone * 0.7 + fleck * 0.3);
        return mix(fired, vec3(0.60, 0.58, 0.54), mortar);
    }
    if (type == 4)
    {
        // Floor-style planks, 0.14 m wide with fine seams and lengthwise grain
        float plankWidth = 0.14;
        float across = fract(uv.x / plankWidth);
        float seam = 1.0 - smoothstep(0.0, 0.0025, min(across, 1.0 - across) * plankWidth);
        float plankTone = hash21(vec2(floor(uv.x / plankWidth), 5.0));
        float streak = valueNoise(vec2(uv.x * 140.0, uv.y * 2.5));
        float figure = fbm(vec2(uv.x * 20.0, uv.y * 0.8));
        vec3 wood = mix(vec3(0.30, 0.16, 0.08), vec3(0.58, 0.36, 0.19),
                        plankTone * 0.5 + streak * 0.3 + figure * 0.2);
        return mix(wood, vec3(0.14, 0.07, 0.035), seam * 0.9);
    }
    if (type == 5)
    {
        // Velour: vertical folds about 0.12 m apart with a fine pile texture
        float fold = 0.5 + 0.5 * cos(uv.x * 52.0);
        float shade = 0.55 + 0.45 * fold;
        float pile = valueNoise(uv * vec2(110.0, 35.0));
        return vec3(0.36, 0.08, 0.13) * shade * (0.88 + 0.18 * pile);
    }
    if (type == 6)
    {
        // Mineral wool: irregular fibres at the centimetre scale, subtle tonal drift
        float tone = fbm(uv * 3.0);
        float fibres = valueNoise(uv * vec2(70.0, 45.0));
        float strands = valueNoise(uv * vec2(150.0, 100.0));
        vec3 base = mix(vec3(0.55, 0.46, 0.28), vec3(0.78, 0.68, 0.44), tone);
        return base * (0.80 + 0.14 * fibres + 0.08 * strands);
    }
    if (type == 7)
    {
        // Poured concrete: 2.4 x 1.2 m formwork panels with tie holes and surface mottling
        vec2 panel = fract(uv / vec2(2.4, 1.2));
        vec2 panelEdge = min(panel, 1.0 - panel) * vec2(2.4, 1.2);
        float seam = 1.0 - smoothstep(0.003, 0.008, min(panelEdge.x, panelEdge.y));
        float mottling = fbm(uv * 2.0);
        float pores = step(0.93, valueNoise(uv * 60.0));
        vec3 concrete = mix(vec3(0.38, 0.39, 0.40), vec3(0.58, 0.58, 0.57), mottling);
        concrete *= 1.0 - 0.18 * pores;
        return mix(concrete, vec3(0.24, 0.25, 0.26), seam * 0.8);
    }
    if (type == 8)
    {
        // Carpet: dense pile at the millimetre scale, subtle large-scale tonal drift
        float pile = valueNoise(uv * 220.0);
        float weave = 0.5 + 0.5 * sin(uv.x * 900.0) * sin(uv.y * 900.0);
        float drift = fbm(uv * 1.5);
        vec3 base = mix(vec3(0.20, 0.23, 0.30), vec3(0.28, 0.32, 0.40), drift);
        return base * (0.80 + 0.14 * pile + 0.08 * weave);
    }
    if (type == 9)
    {
        // Painted plaster: near-flat off-white with faint trowel marks
        float trowel = fbm(uv * 1.1);
        float grain = valueNoise(uv * 90.0);
        vec3 paint = mix(vec3(0.78, 0.76, 0.71), vec3(0.86, 0.84, 0.79), trowel);
        return paint * (0.97 + 0.04 * grain);
    }
    if (type == 10)
    {
        // Suspended ceiling: 0.60 x 0.60 m tiles in a metal grid, fine perforation
        vec2 tile = fract(uv / 0.6);
        vec2 gridDist = min(tile, 1.0 - tile) * 0.6;
        float grid = 1.0 - smoothstep(0.006, 0.012, min(gridDist.x, gridDist.y));
        vec2 hole = fract(uv * 55.0) - 0.5;
        float perforation = 1.0 - smoothstep(0.10, 0.16, length(hole));
        float tone = hash21(floor(uv / 0.6) + 11.0);
        vec3 board = mix(vec3(0.80, 0.80, 0.77), vec3(0.88, 0.88, 0.85), tone);
        board *= 1.0 - 0.22 * perforation;
        return mix(board, vec3(0.62, 0.64, 0.66), grid);
    }
    return vec3(0.42, 0.46, 0.52);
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

    vec3 n = normalize(vNormal);
    vec3 lightDir = normalize(vec3(0.4, 0.9, 0.3));
    float diff = abs(dot(n, lightDir));
    float shade = 0.35 + 0.65 * diff;
    vec3 baseColor = uUseMaterialTexture != 0
                         ? proceduralMaterial(vSurfaceType, surfaceUV(vWorldPos, n))
                         : vec3(1.0);
    float alpha = uAlpha * (vSurfaceType == 2 && uUseMaterialTexture != 0 ? 0.55 : 1.0);
    FragColor = vec4(baseColor * uColor * shade, alpha);
}
)";

struct GLVertex
{
    float px, py, pz;
    float nx, ny, nz;
    float surfaceType { 0.0f };
    float rayEnergy { 1.0f };
};
} // namespace

Viewport3DComponent::Viewport3DComponent(const ParameterPointers& paramPointers,
                                         RayPathProvider pathProvider,
                                         EmitterProvider pointProvider,
                                         std::function<void()> onChangeRoomRequested)
    : params(paramPointers),
      rayPathProvider(std::move(pathProvider)),
      emitterProvider(std::move(pointProvider)),
      levelLegend(paramPointers.soundView)
{
    addChildComponent(levelLegend);
    roomNameLabel.setText("No Room Loaded", juce::dontSendNotification);
    roomNameLabel.setFont(juce::FontOptions(14.0f, juce::Font::bold));
    roomNameLabel.setColour(juce::Label::textColourId, palette::text);
    roomNameLabel.setColour(juce::Label::backgroundColourId, palette::overlay);
    addAndMakeVisible(roomNameLabel);

    cameraHintLabel.setText("Hold LMB: WASD move, drag look, Space up, Ctrl down",
                            juce::dontSendNotification);
    cameraHintLabel.setFont(juce::FontOptions(11.5f));
    cameraHintLabel.setColour(juce::Label::textColourId, palette::textLabel);
    cameraHintLabel.setColour(juce::Label::backgroundColourId, palette::overlay);
    cameraHintLabel.setJustificationType(juce::Justification::centred);
    cameraHintLabel.setInterceptsMouseClicks(false, false);
    addAndMakeVisible(cameraHintLabel);

    changeRoomButton.setColour(juce::TextButton::buttonColourId, palette::viewportButton);
    changeRoomButton.setColour(juce::TextButton::textColourOffId, palette::text);
    changeRoomButton.onClick = std::move(onChangeRoomRequested);
    addAndMakeVisible(changeRoomButton);

    setWantsKeyboardFocus(true);
    setMouseClickGrabsKeyboardFocus(true);
    openGLContext.setOpenGLVersionRequired(juce::OpenGLContext::openGL3_2);
    openGLContext.setRenderer(this);
    openGLContext.setContinuousRepainting(true);
    openGLContext.attachTo(*this);

    refreshEmitters();
    emitterPoller = std::make_unique<EmitterPoller>(*this);
}

Viewport3DComponent::~Viewport3DComponent()
{
    openGLContext.detach();
}

void Viewport3DComponent::setRoomMesh(std::shared_ptr<const RoomMesh> mesh)
{
    // The camera starts in the room centre. Done here on the message thread (until P4-01 at the
    // upload on the render thread), so a setCameraPose() after setRoomMesh() is never overwritten.
    if (mesh != nullptr && mesh->isValid())
    {
        const glm::vec3 center = mesh->bounds.center();
        cameraX.store(center.x);
        cameraY.store(center.y);
        cameraZ.store(center.z);
    }

    {
        const std::lock_guard<std::mutex> lock(meshMutex);
        pendingMesh = std::move(mesh);
        meshDirty = true;
    }

    if (pendingMesh != nullptr)
    {
        roomNameLabel.setText("Room: " + juce::String(pendingMesh->name),
                              juce::dontSendNotification);
    }
    else
    {
        roomNameLabel.setText("No Room Loaded", juce::dontSendNotification);
    }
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

void Viewport3DComponent::paint(juce::Graphics& g)
{
    juce::ignoreUnused(g);
}

void Viewport3DComponent::resized()
{
    auto topBar = getLocalBounds().reduced(12).removeFromTop(28);
    changeRoomButton.setBounds(topBar.removeFromRight(120));
    topBar.removeFromRight(8);
    roomNameLabel.setBounds(topBar.removeFromLeft(280));
    cameraHintLabel.setBounds(getLocalBounds().reduced(12).removeFromBottom(24).removeFromLeft(400));
    levelLegend.setBounds(getLocalBounds().reduced(12).removeFromRight(92).withTrimmedTop(40)
                              .withHeight(juce::jmin(220, getHeight() - 100)));
}

void Viewport3DComponent::mouseDown(const juce::MouseEvent& event)
{
    lastDragPos = event.getPosition();
    if (event.mods.isLeftButtonDown())
    {
        cameraNavigationHeld = true;
        grabKeyboardFocus();
        startTimerHz(60);
    }
}

void Viewport3DComponent::mouseUp(const juce::MouseEvent& event)
{
    juce::ignoreUnused(event);
    cameraNavigationHeld = false;
    stopTimer();
}

void Viewport3DComponent::mouseDrag(const juce::MouseEvent& event)
{
    if (!event.mods.isLeftButtonDown())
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

    shader = std::make_unique<juce::OpenGLShaderProgram>(openGLContext);
    shader->addVertexShader(kVertexShader);
    shader->addFragmentShader(kFragmentShader);
    shader->link();

    uMvpLoc = glGetUniformLocation(shader->getProgramID(), "uMvp");
    uModelLoc = glGetUniformLocation(shader->getProgramID(), "uModel");
    uColorLoc = glGetUniformLocation(shader->getProgramID(), "uColor");
    uAlphaLoc = glGetUniformLocation(shader->getProgramID(), "uAlpha");
    uUseLightingLoc = glGetUniformLocation(shader->getProgramID(), "uUseLighting");
    uUseMaterialTextureLoc =
        glGetUniformLocation(shader->getProgramID(), "uUseMaterialTexture");
    uRayModeLoc = glGetUniformLocation(shader->getProgramID(), "uRayMode");
    uPointScaleLoc = glGetUniformLocation(shader->getProgramID(), "uPointScale");

    std::array<float, 15> ramp {};
    for (size_t i = 0; i < 5; ++i)
    {
        const auto colour = palette::rgb(palette::argb::levelRamp[i]);
        ramp[i * 3] = colour.r;
        ramp[i * 3 + 1] = colour.g;
        ramp[i * 3 + 2] = colour.b;
    }
    shader->use();
    glUniform3fv(glGetUniformLocation(shader->getProgramID(), "uRamp"), 5, ramp.data());

    createMarkerGeometry();
    createDirectionGeometry();
    createRayGeometry();
}

void Viewport3DComponent::openGLContextClosing()
{
    destroyBuffers();
    textureLibrary.release();
    shader.reset();
}

void Viewport3DComponent::createMarkerGeometry()
{
    using namespace juce::gl;

    // Octahedron marker (8 triangles, radius 0.25m)
    constexpr float r = 0.25f;
    const glm::vec3 top(0.0f, r, 0.0f);
    const glm::vec3 bot(0.0f, -r, 0.0f);
    const glm::vec3 px(r, 0.0f, 0.0f);
    const glm::vec3 nx(-r, 0.0f, 0.0f);
    const glm::vec3 pz(0.0f, 0.0f, r);
    const glm::vec3 nz(0.0f, 0.0f, -r);

    std::vector<GLVertex> verts;
    auto pushTri = [&](const glm::vec3& a, const glm::vec3& b, const glm::vec3& c)
    {
        const glm::vec3 n = glm::normalize(glm::cross(b - a, c - a));
        verts.push_back({ a.x, a.y, a.z, n.x, n.y, n.z });
        verts.push_back({ b.x, b.y, b.z, n.x, n.y, n.z });
        verts.push_back({ c.x, c.y, c.z, n.x, n.y, n.z });
    };

    pushTri(top, pz, px);
    pushTri(top, px, nz);
    pushTri(top, nz, nx);
    pushTri(top, nx, pz);

    pushTri(bot, px, pz);
    pushTri(bot, nz, px);
    pushTri(bot, nx, nz);
    pushTri(bot, pz, nx);

    markerVertexCount = static_cast<GLsizei>(verts.size());

    glGenVertexArrays(1, &markerVao);
    glGenBuffers(1, &markerVbo);
    glBindVertexArray(markerVao);
    glBindBuffer(GL_ARRAY_BUFFER, markerVbo);
    glBufferData(GL_ARRAY_BUFFER,
                 static_cast<GLsizeiptr>(verts.size() * sizeof(GLVertex)),
                 verts.data(),
                 GL_STATIC_DRAW);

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

void Viewport3DComponent::createDirectionGeometry()
{
    using namespace juce::gl;

    std::vector<GLVertex> verts;
    auto pushTri = [&](const glm::vec3& a, const glm::vec3& b, const glm::vec3& c)
    {
        const glm::vec3 normal = glm::normalize(glm::cross(b - a, c - a));
        verts.push_back({ a.x, a.y, a.z, normal.x, normal.y, normal.z });
        verts.push_back({ b.x, b.y, b.z, normal.x, normal.y, normal.z });
        verts.push_back({ c.x, c.y, c.z, normal.x, normal.y, normal.z });
    };

    constexpr int segments = 12;
    constexpr float shaftRadius = 0.035f;
    constexpr float shaftStart = -0.12f;
    constexpr float shaftEnd = -0.62f;
    constexpr float headRadius = 0.14f;
    constexpr float tipZ = -1.05f;
    for (int i = 0; i < segments; ++i)
    {
        const float a0 = juce::MathConstants<float>::twoPi *
                         static_cast<float>(i) / static_cast<float>(segments);
        const float a1 = juce::MathConstants<float>::twoPi *
                         static_cast<float>(i + 1) / static_cast<float>(segments);
        const glm::vec3 upper0(shaftRadius * std::cos(a0), shaftRadius * std::sin(a0), shaftStart);
        const glm::vec3 upper1(shaftRadius * std::cos(a1), shaftRadius * std::sin(a1), shaftStart);
        const glm::vec3 lower0(shaftRadius * std::cos(a0), shaftRadius * std::sin(a0), shaftEnd);
        const glm::vec3 lower1(shaftRadius * std::cos(a1), shaftRadius * std::sin(a1), shaftEnd);
        const glm::vec3 base0(headRadius * std::cos(a0), headRadius * std::sin(a0), shaftEnd);
        const glm::vec3 base1(headRadius * std::cos(a1), headRadius * std::sin(a1), shaftEnd);
        const glm::vec3 tip(0.0f, 0.0f, tipZ);

        pushTri(upper0, lower0, upper1);
        pushTri(upper1, lower0, lower1);
        pushTri(base0, tip, base1);
    }

    directionVertexCount = static_cast<GLsizei>(verts.size());
    glGenVertexArrays(1, &directionVao);
    glGenBuffers(1, &directionVbo);
    glBindVertexArray(directionVao);
    glBindBuffer(GL_ARRAY_BUFFER, directionVbo);
    glBufferData(GL_ARRAY_BUFFER,
                 static_cast<GLsizeiptr>(verts.size() * sizeof(GLVertex)),
                 verts.data(),
                 GL_STATIC_DRAW);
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
    glEnableVertexAttribArray(3);
    glVertexAttribPointer(3, 1, GL_FLOAT, GL_FALSE, sizeof(GLVertex),
                          reinterpret_cast<const void*>(7 * sizeof(float)));
    glBindVertexArray(0);
}

void Viewport3DComponent::uploadPendingMeshIfNeeded()
{
    using namespace juce::gl;

    std::shared_ptr<const RoomMesh> meshCopy;
    {
        const std::lock_guard<std::mutex> lock(meshMutex);
        if (!meshDirty)
            return;
        meshCopy = pendingMesh;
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

    if (meshCopy == nullptr || !meshCopy->isValid())
        return;

    roomBoundsMin = meshCopy->bounds.min;
    roomBoundsMax = meshCopy->bounds.max;

    std::vector<GLVertex> gpuVerts;
    gpuVerts.reserve(meshCopy->triangles.size() * 3);

    for (const auto& tri : meshCopy->triangles)
    {
        const Vertex& v0 = meshCopy->vertices[tri.i0];
        const Vertex& v1 = meshCopy->vertices[tri.i1];
        const Vertex& v2 = meshCopy->vertices[tri.i2];
        const float surfaceType = tri.materialId < meshCopy->materials.size()
                                      ? static_cast<float>(meshCopy->materials[tri.materialId].texture)
                                      : static_cast<float>(SurfaceTexture::Neutral);

        gpuVerts.push_back({ v0.position.x, v0.position.y, v0.position.z,
                             v0.normal.x, v0.normal.y, v0.normal.z, surfaceType });
        gpuVerts.push_back({ v1.position.x, v1.position.y, v1.position.z,
                             v1.normal.x, v1.normal.y, v1.normal.z, surfaceType });
        gpuVerts.push_back({ v2.position.x, v2.position.y, v2.position.z,
                             v2.normal.x, v2.normal.y, v2.normal.z, surfaceType });
    }

    roomVertexCount = static_cast<GLsizei>(gpuVerts.size());

    glGenVertexArrays(1, &roomVao);
    glGenBuffers(1, &roomVbo);
    glBindVertexArray(roomVao);
    glBindBuffer(GL_ARRAY_BUFFER, roomVbo);
    glBufferData(GL_ARRAY_BUFFER,
                 static_cast<GLsizeiptr>(gpuVerts.size() * sizeof(GLVertex)),
                 gpuVerts.data(),
                 GL_STATIC_DRAW);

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

void Viewport3DComponent::refreshEmitters()
{
    if (!emitterProvider)
        return;
    auto layout = std::make_shared<const EmitterLayout>(emitterProvider());
    const std::lock_guard<std::mutex> lock(emitterMutex);
    emitters = std::move(layout);
}

std::shared_ptr<const EmitterLayout> Viewport3DComponent::currentEmitters() const
{
    const std::lock_guard<std::mutex> lock(emitterMutex);
    return emitters;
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
    const auto emitterLayout = currentEmitters();
    std::vector<glm::vec3> receivers;
    if (emitterLayout != nullptr)
        for (const Emitter& receiver : emitterLayout->receivers)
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
                                            0.0f, 1.0f, 0.0f, 0.0f, energy });
                energyBins[bin].push_back({ segment.end[0], segment.end[1], segment.end[2],
                                            0.0f, 1.0f, 0.0f, 0.0f, energy });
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
                        sprites.push_back({ c.x, c.y, c.z, 0.0f, 1.0f, 0.0f, 0.0f, t });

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
                            arrows.push_back({ p0.x, p0.y, p0.z, 0.0f, 1.0f, 0.0f, 0.0f, t });
                            arrows.push_back({ p1.x, p1.y, p1.z, 0.0f, 1.0f, 0.0f, 0.0f, t });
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
                        vertices.push_back({ pos.x, pos.y, pos.z, 0.0f, 1.0f, 0.0f, 0.0f, t });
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
    if (markerVbo != 0)
    {
        glDeleteBuffers(1, &markerVbo);
        markerVbo = 0;
    }
    if (markerVao != 0)
    {
        glDeleteVertexArrays(1, &markerVao);
        markerVao = 0;
    }
    if (directionVbo != 0)
    {
        glDeleteBuffers(1, &directionVbo);
        directionVbo = 0;
    }
    if (directionVao != 0)
    {
        glDeleteVertexArrays(1, &directionVao);
        directionVao = 0;
    }
    if (rayPathVbo != 0)
    {
        glDeleteBuffers(1, &rayPathVbo);
        rayPathVbo = 0;
    }
    if (rayPathVao != 0)
    {
        glDeleteVertexArrays(1, &rayPathVao);
        rayPathVao = 0;
    }
}

void Viewport3DComponent::renderOpenGL()
{
    if (shader == nullptr)
    {
        renderPendingCaptures(false);
        return;
    }

    uploadPendingMeshIfNeeded();
    renderPendingCaptures(true);

    const float scale = static_cast<float>(openGLContext.getRenderingScale());
    const int width = std::max(1, static_cast<int>(static_cast<float>(getWidth()) * scale));
    const int height = std::max(1, static_cast<int>(static_cast<float>(getHeight()) * scale));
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
    const glm::vec3 clear = palette::rgb(palette::argb::background);
    glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
    glEnable(GL_DEPTH_TEST);
    glEnable(GL_BLEND);
    glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);

    const float aspect = static_cast<float>(width) / static_cast<float>(height);
    const viewport::CameraPose pose = getCameraPose();
    const glm::mat4 vp = viewport::viewProjection(pose, aspect);
    const float tanHalfFov = std::tan(glm::radians(pose.fovDeg * 0.5f));

    shader->use();

    if (roomVao != 0 && roomVertexCount > 0)
    {
        const glm::mat4 identity(1.0f);
        glUniformMatrix4fv(uMvpLoc, 1, GL_FALSE, glm::value_ptr(vp));
        glUniformMatrix4fv(uModelLoc, 1, GL_FALSE, glm::value_ptr(identity));
        glUniform1i(uRayModeLoc, 0);

        // Solid shaded room interior
        glBindVertexArray(roomVao);
        glUniform3f(uColorLoc, 1.0f, 1.0f, 1.0f);
        glUniform1f(uAlphaLoc, 0.65f);
        glUniform1i(uUseLightingLoc, 1);
        glUniform1i(uUseMaterialTextureLoc, 1);
        glPolygonMode(GL_FRONT_AND_BACK, GL_FILL);
        glDrawArrays(GL_TRIANGLES, 0, roomVertexCount);

        // Subtle wireframe overlay for spatial depth
        const glm::vec3 wire = palette::rgb(palette::argb::roomWireframe);
        glUniform1f(uAlphaLoc, 0.45f);
        glUniform1i(uUseLightingLoc, 0);
        glUniform1i(uUseMaterialTextureLoc, 0);
        glPolygonMode(GL_FRONT_AND_BACK, GL_LINE);
        glDrawArrays(GL_TRIANGLES, 0, roomVertexCount);
        glPolygonMode(GL_FRONT_AND_BACK, GL_FILL);
        glBindVertexArray(0);
    }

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
            const glm::mat4 identity(1.0f);
            glUniformMatrix4fv(uMvpLoc, 1, GL_FALSE, glm::value_ptr(vp));
            glUniformMatrix4fv(uModelLoc, 1, GL_FALSE, glm::value_ptr(identity));
            glUniform1i(uUseLightingLoc, 0);
            glUniform1i(uUseMaterialTextureLoc, 0);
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
    if (markerVao != 0 && markerVertexCount > 0)
    {
        glUniform1i(uRayModeLoc, 0);
        glUniform1i(uUseLightingLoc, 1);
        glUniform1i(uUseMaterialTextureLoc, 0);
        glUniform1f(uAlphaLoc, 1.0f);

        const auto drawObject = [&](const glm::vec3& position,
                                    float yaw,
                                    float pitch,
                                    const glm::vec3& markerColor,
                                    const glm::vec3& directionColor,
                                    float markerScale)
        {
            const glm::mat4 translation = glm::translate(glm::mat4(1.0f), position);
            const glm::mat4 rotation =
                glm::rotate(glm::mat4(1.0f), glm::radians(-yaw), glm::vec3(0.0f, 1.0f, 0.0f)) *
                glm::rotate(glm::mat4(1.0f), glm::radians(pitch), glm::vec3(1.0f, 0.0f, 0.0f));
            const glm::mat4 arrowModel = translation * rotation;
            const glm::mat4 markerModel = arrowModel *
                glm::scale(glm::mat4(1.0f), glm::vec3(markerScale));

            glBindVertexArray(markerVao);
            const glm::mat4 markerMvp = vp * markerModel;
            glUniformMatrix4fv(uMvpLoc, 1, GL_FALSE, glm::value_ptr(markerMvp));
            glUniformMatrix4fv(uModelLoc, 1, GL_FALSE, glm::value_ptr(markerModel));
            glUniform3f(uColorLoc, markerColor.r, markerColor.g, markerColor.b);
            glDrawArrays(GL_TRIANGLES, 0, markerVertexCount);

            if (directionVao != 0 && directionVertexCount > 0)
            {
                glBindVertexArray(directionVao);
                const glm::mat4 arrowMvp = vp * arrowModel;
                glUniformMatrix4fv(uMvpLoc, 1, GL_FALSE, glm::value_ptr(arrowMvp));
                glUniformMatrix4fv(uModelLoc, 1, GL_FALSE, glm::value_ptr(arrowModel));
                glUniform3f(uColorLoc, directionColor.r, directionColor.g, directionColor.b);
                glDrawArrays(GL_TRIANGLES, 0, directionVertexCount);
            }
        };

        // Sources and receivers exactly as the engine gets them (P3-12): the layout of the
        // processor; inactive source slots are not drawn.
        if (const auto layout = currentEmitters())
        {
            // Marker and direction colours of the source groups: main input, sidechains 1..3.
            static constexpr uint32_t kGroupMarker[kMaxSourceGroups][2] {
                { palette::argb::source, palette::argb::sourceAlt },
                { palette::argb::accentSky, palette::argb::accentSky },
                { palette::argb::accentViolet, palette::argb::accentViolet },
                { palette::argb::error, palette::argb::error } };
            static constexpr uint32_t kGroupDirection[kMaxSourceGroups] {
                palette::argb::sourceDirection, palette::argb::receiverDirectionAlt,
                palette::argb::receiverDirectionAlt, palette::argb::sourceDirection };

            const auto drawEmitter = [&](const Emitter& emitter, const glm::vec3& markerColor,
                                         const glm::vec3& directionColor, float markerScale)
            {
                const glm::vec3 d = emitter.direction;
                const float length = glm::length(d);
                const float yaw = glm::degrees(std::atan2(d.x, -d.z));
                const float pitch = length > 0.0f
                                        ? glm::degrees(std::asin(std::clamp(d.y / length, -1.0f, 1.0f)))
                                        : 0.0f;
                drawObject(emitter.position, yaw, pitch, markerColor, directionColor, markerScale);
            };

            const auto slotActive = [&](size_t i)
            { return layout->slots.empty() || (i < layout->slots.size() && layout->slots[i].active); };
            const auto slotGroup = [&](size_t i) -> int
            {
                return layout->slots.empty() ? 0
                                             : std::min<int>(layout->slots[i].group, kMaxSourceGroups - 1);
            };

            for (size_t i = 0; i < layout->sources.size(); ++i)
            {
                if (!slotActive(i))
                    continue;
                const int group = slotGroup(i);
                int sameGroup = 0;
                for (size_t j = 0; j < layout->sources.size(); ++j)
                    sameGroup += slotActive(j) && slotGroup(j) == group ? 1 : 0;
                const auto marker = palette::rgb(kGroupMarker[group][i % 2]);
                const auto direction = palette::rgb(i % 2 == 0 || group > 0 ? kGroupDirection[group]
                                                                            : palette::argb::source);
                drawEmitter(layout->sources[i], marker, direction, sameGroup == 1 ? 1.0f : 0.55f);
            }

            for (size_t i = 0; i < layout->receivers.size(); ++i)
            {
                const bool first = i == 0;
                drawEmitter(layout->receivers[i],
                            palette::rgb(first ? palette::argb::receiver : palette::argb::receiverAlt),
                            palette::rgb(first ? palette::argb::receiverDirection
                                               : palette::argb::receiverDirectionAlt),
                            layout->receivers.size() == 1 ? 1.0f : 0.55f);
            }
        }

        glBindVertexArray(0);
    }
}
} // namespace nowave
