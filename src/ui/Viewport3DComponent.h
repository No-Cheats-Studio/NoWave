#pragma once

#include "PluginProcessor.h"
#include "parameters/ParameterLayout.h"
#include "ui/LevelLegendComponent.h"
#include "ui/SoundView.h"
#include "ui/TextureLibrary.h"
#include "ui/ViewportToolbar.h"
#include "viewport/Picking.h"
#include "viewport/ViewportTypes.h"

#include <nowave/generator/SceneBuilder.h>
#include <nowave/generator/SceneDocument.h>
#include <nowave/scene/RoomMesh.h>
#include <nowave/sim/EmitterLayout.h>
#include <nowave/sim/RaySegment.h>

#include <atomic>
#include <array>
#include <cstdint>
#include <functional>
#include <glm/mat4x4.hpp>
#include <glm/vec2.hpp>
#include <glm/vec3.hpp>
#include <juce_gui_basics/juce_gui_basics.h>
#include <juce_opengl/juce_opengl.h>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

namespace nowave
{
/**
 * The 3D view of the editor (phase-4 plan 3.1-3.4): the room with its colour maps, the furniture and
 * source/receiver models, ray paths and the sound cloud; camera navigation and the furniture edit
 * mode (P4-07).
 *
 * Data flow (P4-07): a 20 Hz poller on the message thread reads the RoomViewProvider and the
 * SetupProvider. A RoomView with another generation than the one shown is taken over (room
 * triangles without the pieces that have a model, the furniture models, the furniture switch, the
 * hints through onRoomViewChanged), so a room the processor changes alone (a state of the host,
 * plan 2.2) reaches the view within 50 ms plus one frame. A changed setup rebuilds the source and
 * receiver models. The render thread only uploads and draws copies.
 *
 * Drawing: the room is opaque. Seen from outside, the walls whose front side faces away from the
 * room's inside are culled (doll's house view; the facing comes from viewport::roomFacing, a room
 * without a clear facing is drawn without culling); seen from inside every wall shows. The room
 * wireframe lies on the surfaces (polygon offset, GL_LEQUAL). Glass (alpha < 1) is drawn after
 * everything opaque without writing depth. Furniture: one vertex buffer per model, drawn once per
 * piece with its matrix. Sources and receivers: viewport::emitterDrawData (only stands and legs follow
 * the height of the point), plus a thin line along the emitter direction.
 *
 * Adding (P5-11, toolbar "Add..." and its FurniturePicker, or addFurniture): the new piece stands
 * where the ray through the middle of the view meets the floor of the room box (the room centre if
 * that ray does not go down to the floor), turned 0 degrees, its footprint (the item's model size,
 * the stand-in of buildScene) clamped into the room box like R does (viewport::clampIntoRoom; only
 * the box: an L-shaped floor plan or other furniture are not avoided, buildScene warns about a piece
 * outside the room). RoomEdit::Add goes to onRoomEdit; then edit mode is on with the new piece
 * selected (R, Del and dragging act on it at once). The new id is the piece of that item that was
 * not in the room before (onRoomEdit does not return it).
 *
 * Edit mode (toolbar "Edit", only rooms with RoomView::editable): a click on a piece selects it
 * (outlined), dragging moves a local preview along the floor (viewport::dragOnFloor, clamped into
 * the room box), releasing hands RoomEdit::Move to onRoomEdit; R turns the selection by 15
 * degrees (viewport::clampIntoRoom keeps the turned footprint in the room box), Del or Backspace
 * removes it, Esc deselects. A click on empty space deselects and
 * navigates the camera as outside edit mode. The toolbar's furniture switch and Reset hand
 * SetFurnishing and Reset to onRoomEdit. A failed edit drops the preview (the editor shows the
 * message).
 *
 * Threads: everything public is message thread only, except getCameraPose, getRoomShading and
 * getTextureStats (any thread). The OpenGLRenderer overrides run on the GL thread.
 */
class Viewport3DComponent final : public juce::Component,
                                  public juce::OpenGLRenderer,
                                  private juce::Timer
{
public:
    using RayPathProvider =
        std::function<std::shared_ptr<const std::vector<RaySegment>>()>;
    /** The room as the processor holds it (NoWaveAudioProcessor::getRoomView). */
    using RoomViewProvider = std::function<RoomView()>;
    /** The sources and receivers (NoWaveAudioProcessor::currentSetup as a MultiSourceSetup). */
    using SetupProvider = std::function<MultiSourceSetup()>;

    Viewport3DComponent(const ParameterPointers& paramPointers,
                        RayPathProvider rayPathProvider,
                        RoomViewProvider roomViewProvider,
                        SetupProvider setupProvider,
                        std::function<void()> onChangeRoomRequested);
    ~Viewport3DComponent() override;

    /** Applies a furniture edit (the editor: NoWaveAudioProcessor::editRoom). Without it, edits are dropped. */
    std::function<juce::Result(const RoomEdit&)> onRoomEdit;
    /** Called after a RoomView with a new generation was taken over (the editor's hint line). */
    std::function<void(const RoomView&)> onRoomViewChanged;

    /**
     * Polls both providers now, as the 20 Hz poller does: takes over a RoomView of another generation
     * and rebuilds the emitter models after a change of the setup or of the floor height.
     */
    void refresh();

    /**
     * A room mesh without furniture that does not come from the RoomViewProvider (tests): drawn
     * whole, not editable; a valid mesh moves the camera to its centre. The next RoomView with a new
     * generation replaces it.
     */
    void setRoomMesh(std::shared_ptr<const RoomMesh> mesh);

    /** Generation and triangle count of the room the view took over last (0, 0 before the first). */
    std::uint64_t getShownRoomGeneration() const noexcept { return shownGeneration; }
    std::size_t getShownTriangleCount() const noexcept;

    /** Edit mode (the toolbar's "Edit" does the same); only possible in an editable, furnished room. */
    void setEditMode(bool editing);
    bool isEditMode() const noexcept { return toolbar.isEditMode(); }
    /**
     * Adds a piece of the catalogue item `item` (furnitureItemKeys()) as "Add..." does (see the class
     * comment). Returns the result of onRoomEdit; fails without an edit (the reason as text, the
     * toolbar's tooltip) in a room whose furniture cannot be changed or with the furniture off.
     */
    juce::Result addFurniture(const std::string& item);
    /** Id of the selected piece of furniture, empty if none. */
    std::string getSelectedFurniture() const { return selectedId; }
    ViewportToolbar& getToolbar() noexcept { return toolbar; }

    /**
     * Message thread. Camera of the next frames (fovDeg is clamped to 1..170). It stays until the
     * user moves the camera or another room (other bounds) centres it again.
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
    bool keyPressed(const juce::KeyPress& key) override;
    void timerCallback() override;

    void newOpenGLContextCreated() override;
    void renderOpenGL() override;
    void openGLContextClosing() override;

private:
    /** Furniture models to draw (message thread builds, render thread reads a snapshot). */
    struct FurnitureScene
    {
        struct Piece
        {
            std::string model; // ModelCatalog key
            glm::mat4 transform { 1.0f };
        };
        std::vector<Piece> pieces;
        std::optional<glm::mat4> selection; // hull of the selected piece (outline)
    };
    /** Source and receiver models plus direction lines (message thread builds). */
    struct EmitterScene
    {
        std::vector<viewport::DrawVertex> models; // world space, group colours applied
        std::vector<viewport::EmitterHull> hulls; // one per model: its vertex range, point and box (P5-12)
        struct Line
        {
            glm::vec3 from, to, colour;
        };
        std::vector<Line> lines;
        std::shared_ptr<const EmitterLayout> layout; // receivers of the sound cloud
    };
    /** A model in GPU memory (render thread). */
    struct ModelBuffer
    {
        GLuint vao = 0;
        GLuint vbo = 0;
        GLsizei count = 0;
    };

    /** Render thread: the scene into the bound framebuffer (viewport width x height pixels). */
    void drawScene(int width, int height);
    /** Render thread: serves the capture requests (all of them invalid if `canDraw` is false). */
    void renderPendingCaptures(bool canDraw);
    juce::Image renderCapture(int width, int height);
    /** Render thread: compiles and links the room shaders (textured, else flat; checked). */
    void createRoomShader();
    void uploadPendingMeshIfNeeded();
    void uploadEmittersIfNeeded();
    void uploadRayPathsIfNeeded();
    const ModelBuffer* modelBuffer(const std::string& key);
    void createRayGeometry();
    void createOutlineGeometry();
    void destroyBuffers();

    // Message thread.
    void takeOverRoomView(RoomView view);
    void showMesh(std::shared_ptr<const RoomMesh> mesh,
                  std::shared_ptr<const std::vector<FurnitureInstance>> furniture, bool centreCamera);
    void rebuildFurnitureScene();
    void rebuildEmitters(const MultiSourceSetup& setup);
    std::shared_ptr<const EmitterScene> currentEmitters() const;
    std::shared_ptr<const FurnitureScene> currentFurniture() const;
    viewport::Ray rayAt(juce::Point<float> position) const;
    const FurnitureInstance* selectedPiece() const;
    juce::Result submitEdit(const RoomEdit& edit);
    void clearSelection();
    void updateHint();

    const ParameterPointers& params;
    RayPathProvider rayPathProvider;
    RoomViewProvider roomViewProvider;
    SetupProvider setupProvider;

    struct Poller final : private juce::Timer
    {
        explicit Poller(Viewport3DComponent& o) : owner(o) { startTimerHz(20); }
        ~Poller() override { stopTimer(); }
        void timerCallback() override { owner.refresh(); }
        Viewport3DComponent& owner;
    };
    std::unique_ptr<Poller> poller;

    // Message thread: what the view shows.
    bool hasShownView = false;
    std::uint64_t shownGeneration = 0;
    std::shared_ptr<const RoomMesh> shownMesh;
    std::shared_ptr<const std::vector<FurnitureInstance>> shownFurniture;
    std::vector<float> shownSetupKey;
    float shownFloorY = 0.0f;
    MultiSourceSetup lastSetup;
    bool haveSetup = false;
    std::string selectedId;
    bool draggingPiece = false;
    bool previewActive = false;
    FurnitureTransform previewTransform;
    glm::vec2 grabOffset { 0.0f };

    mutable std::mutex sceneMutex; // furniture and emitter snapshots
    std::shared_ptr<const FurnitureScene> furnitureScene;
    std::shared_ptr<const EmitterScene> emitterScene;
    bool emittersDirty = false;

    juce::OpenGLContext openGLContext;
    std::unique_ptr<juce::OpenGLShaderProgram> shader;     // rays, cloud, wireframe, lines, outline
    std::unique_ptr<juce::OpenGLShaderProgram> roomShader; // room surfaces and models (viewport::DrawVertex)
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
    GLint uFaceCullLoc { -1 };
    GLint uEyeLoc { -1 };
    GLint roomMvpLoc { -1 };
    GLint roomModelLoc { -1 };
    GLint roomNormalLoc { -1 };
    GLint roomAlphaLoc { -1 };
    GLint roomTexturesLoc { -1 };

    // Render thread.
    GLuint roomVao { 0 };
    GLuint roomVbo { 0 };
    GLsizei roomVertexCount { 0 };
    GLsizei roomOpaqueCount { 0 }; // [0, opaque) opaque, [opaque, count) translucent (glass)
    int roomCulling { 0 };         // 0 none, 1 cull back faces (CCW front), 2 cull back faces (CW front)
    std::map<std::string, ModelBuffer> modelBuffers;
    GLuint emitterVao { 0 };
    GLuint emitterVbo { 0 };
    GLsizei emitterVertexCount { 0 };
    std::vector<viewport::EmitterHull> emitterHulls; // of the uploaded emitter models (P5-12: minimum size)
    float renderScale { 1.0f };                      // device pixels per logical pixel of the frame being drawn
    GLuint lineVao { 0 };
    GLuint lineVbo { 0 };
    std::vector<glm::vec3> lineColours;
    GLuint wireVao { 0 }; // polygon edges of the room (viewport::buildRoomWireframe), GLVertex layout
    GLuint wireVbo { 0 };
    GLsizei wireVertexCount { 0 };
    GLuint outlineVao { 0 };
    GLuint outlineVbo { 0 };
    GLsizei outlineVertexCount { 0 };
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
    std::shared_ptr<const std::vector<FurnitureInstance>> pendingFurniture;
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
    ViewportToolbar toolbar;
    juce::TextButton changeRoomButton { "Change Room" };

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(Viewport3DComponent)
};
} // namespace nowave
