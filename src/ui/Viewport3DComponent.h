#pragma once

#include "parameters/ParameterLayout.h"
#include "ui/LevelLegendComponent.h"
#include "ui/SoundView.h"
#include "ui/TextureLibrary.h"
#include "viewport/ViewportTypes.h"

#include <nowave/scene/RoomMesh.h>
#include <nowave/sim/EmitterLayout.h>
#include <nowave/sim/RaySegment.h>

#include <atomic>
#include <array>
#include <functional>
#include <glm/vec3.hpp>
#include <juce_gui_basics/juce_gui_basics.h>
#include <juce_opengl/juce_opengl.h>
#include <memory>
#include <mutex>
#include <vector>

namespace nowave
{
class Viewport3DComponent final : public juce::Component,
                                  public juce::OpenGLRenderer,
                                  private juce::Timer
{
public:
    using RayPathProvider =
        std::function<std::shared_ptr<const std::vector<RaySegment>>()>;

    /** The sources and receivers to draw (NoWaveAudioProcessor::emitterSnapshot); message thread. */
    using EmitterProvider = std::function<EmitterLayout()>;

    Viewport3DComponent(const ParameterPointers& paramPointers,
                        RayPathProvider rayPathProvider,
                        EmitterProvider emitterProvider,
                        std::function<void()> onChangeRoomRequested);
    ~Viewport3DComponent() override;

    /** Message thread. The room to draw; a valid mesh also moves the camera to its centre. */
    void setRoomMesh(std::shared_ptr<const RoomMesh> mesh);

    /**
     * Message thread. Camera of the next frames (fovDeg is clamped to 1..170). It stays until the
     * user moves the camera or the next setRoomMesh() centres it again.
     */
    void setCameraPose(const viewport::CameraPose& pose);
    /** Any thread: the current camera (the user's navigation included). */
    viewport::CameraPose getCameraPose() const noexcept;

    using CaptureCallback = std::function<void(juce::Image)>;
    static constexpr int kMaxCaptureSize = 8192;

    /**
     * Message thread. In the next rendered frame, draws the 3D scene with the current camera into an
     * offscreen framebuffer of width x height pixels (own colour and depth buffer, independent of the
     * on-screen size and display scale) and hands the opaque RGB image to `callback`, always
     * asynchronously on the message thread. The child components (labels, buttons) are not in it.
     * An invalid image means failure: size outside 1..kMaxCaptureSize, no framebuffer, or no
     * usable shader. Requests wait for the first rendered frame: while the GL context renders nothing (no
     * peer, component hidden) the callback is not called, and requests still pending when the
     * viewport is destroyed are dropped without a call; a request rendered just before can still be
     * delivered afterwards, so the callback must not rely on the viewport. Several requests are
     * served in one frame.
     */
    void requestCapture(int width, int height, CaptureCallback callback);

    /** How the room surfaces are drawn (the result of compiling and linking the room shaders). */
    enum class RoomShading
    {
        None,     // no GL context yet, or no room shader could be built (the room is not drawn)
        Textured, // colour maps of the texture array (phase-4 plan 3.4)
        Flat      // fallback shader: flat colours per viewport style (invariant 7)
    };
    /** Any thread: the room shading of the current GL context. */
    RoomShading getRoomShading() const noexcept;

    /** Texture work of the last room upload (render thread writes, any thread reads). */
    struct TextureStats
    {
        int layers = 0;                  // layers of the texture array
        int failed = 0;                  // colour maps drawn flat (not embedded, broken, GL error)
        double decodeMilliseconds = 0.0; // JPEG decoding of the last change of the layer list
        double uploadMilliseconds = 0.0; // GL upload and mipmaps of that change
    };
    TextureStats getTextureStats() const;

    /**
     * Test hook ([.gl] tests): the textured room shader is compiled with an error, so the next GL
     * context takes the error path (log line, fallback shader, flat colours). Call it before the
     * context is created (before the component is shown); it stays for later contexts.
     */
    void setRoomShaderFailureForTesting(bool fail) noexcept;

    void paint(juce::Graphics& g) override;
    void resized() override;

    void mouseDown(const juce::MouseEvent& event) override;
    void mouseUp(const juce::MouseEvent& event) override;
    void mouseDrag(const juce::MouseEvent& event) override;
    void timerCallback() override;

    void newOpenGLContextCreated() override;
    void renderOpenGL() override;
    void openGLContextClosing() override;

private:
    /** Render thread: the scene into the bound framebuffer (viewport width x height pixels). */
    void drawScene(int width, int height);
    /** Render thread: serves the capture requests (all of them invalid if `canDraw` is false). */
    void renderPendingCaptures(bool canDraw);
    juce::Image renderCapture(int width, int height);
    /** Render thread: compiles and links the room shaders (textured, else flat; checked). */
    void createRoomShader();
    void uploadPendingMeshIfNeeded();
    void uploadRayPathsIfNeeded();
    /** Polls the emitter provider on the message thread; the render thread reads the copy. */
    void refreshEmitters();
    std::shared_ptr<const EmitterLayout> currentEmitters() const;
    void createMarkerGeometry();
    void createDirectionGeometry();
    void createRayGeometry();
    void destroyBuffers();

    const ParameterPointers& params;
    RayPathProvider rayPathProvider;
    EmitterProvider emitterProvider;

    struct EmitterPoller final : private juce::Timer
    {
        explicit EmitterPoller(Viewport3DComponent& o) : owner(o) { startTimerHz(20); }
        ~EmitterPoller() override { stopTimer(); }
        void timerCallback() override { owner.refreshEmitters(); }
        Viewport3DComponent& owner;
    };
    mutable std::mutex emitterMutex;
    std::shared_ptr<const EmitterLayout> emitters;
    std::unique_ptr<EmitterPoller> emitterPoller;

    juce::OpenGLContext openGLContext;
    std::unique_ptr<juce::OpenGLShaderProgram> shader;     // markers, rays, cloud, room wireframe
    std::unique_ptr<juce::OpenGLShaderProgram> roomShader; // room surfaces (viewport::DrawVertex)
    std::atomic<RoomShading> roomShading { RoomShading::None };
    std::atomic<bool> failRoomShaderForTesting { false };
    TextureLibrary textureLibrary;
    mutable std::mutex textureStatsMutex;
    TextureStats textureStats;

    struct CaptureRequest
    {
        int width;
        int height;
        CaptureCallback callback;
    };
    std::mutex captureMutex;
    std::vector<CaptureRequest> captureRequests;

    GLint uMvpLoc { -1 };
    GLint uModelLoc { -1 };
    GLint uColorLoc { -1 };
    GLint uAlphaLoc { -1 };
    GLint uUseLightingLoc { -1 };
    GLint uRayModeLoc { -1 };
    GLint uPointScaleLoc { -1 };
    GLint roomMvpLoc { -1 };
    GLint roomModelLoc { -1 };
    GLint roomAlphaLoc { -1 };
    GLint roomTexturesLoc { -1 };

    GLuint roomVao { 0 };
    GLuint roomVbo { 0 };
    GLsizei roomVertexCount { 0 };

    GLuint markerVao { 0 };
    GLuint markerVbo { 0 };
    GLsizei markerVertexCount { 0 };
    GLuint directionVao { 0 };
    GLuint directionVbo { 0 };
    GLsizei directionVertexCount { 0 };
    GLuint rayPathVao { 0 };
    GLuint rayPathVbo { 0 };
    GLsizei rayPathVertexCount { 0 };
    std::array<GLint, 3> rayPathFirst {};
    std::array<GLsizei, 3> rayPathCounts {};
    std::shared_ptr<const std::vector<RaySegment>> rayPathSnapshot;
    GLint cloudPointFirst { 0 };
    GLsizei cloudPointCount { 0 };
    GLint arrowFirst { 0 };
    GLsizei arrowCount { 0 };
    GLint heatPointFirst { 0 };
    GLsizei heatPointCount { 0 };
    float cloudCellSize { 0.25f };
    glm::vec3 roomBoundsMin { -5.0f };
    glm::vec3 roomBoundsMax { 5.0f };
    bool uploadedCloud { false };
    bool uploadedRays { false };
    SoundViewBand uploadedBand { SoundViewBand::Broadband };
    ArrivalFilter uploadedArrival { ArrivalFilter::All };
    std::vector<glm::vec3> uploadedReceivers;

    std::mutex meshMutex;
    std::shared_ptr<const RoomMesh> pendingMesh;
    bool meshDirty { false };

    std::atomic<float> cameraX { 0.0f };
    std::atomic<float> cameraY { 1.5f };
    std::atomic<float> cameraZ { 0.0f };
    std::atomic<float> yawDeg { 0.0f };
    std::atomic<float> pitchDeg { 0.0f };
    std::atomic<float> fovDeg { viewport::CameraPose {}.fovDeg };
    juce::Point<int> lastDragPos;
    bool cameraNavigationHeld { false };

    juce::Label roomNameLabel;
    juce::Label cameraHintLabel;
    LevelLegendComponent levelLegend;
    juce::TextButton changeRoomButton { "Change Room" };

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(Viewport3DComponent)
};
} // namespace nowave
