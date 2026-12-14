#pragma once
#include "EditorSelection.h"
#include "GizmoTypes.h"
#include "camera/Camera.h"
#include "camera/CameraController.h"
#include "scene/Scene.h"
#include "ViewportMath.h"
#include "assets/model/ModelLibrary.h"
#include "scene/terrain/TerrainSettings.h"
#include "scene/terrain/TerrainSculpt.h"
#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace DXEngine
{
    namespace RHI { class IGraphicsDevice; }

    // ==================================================================
    // EditorContext: what the panels share. One instance, owned by Editor; panels get it by reference every frame.
    // It holds no GPU resources: the scene and the camera belong to the host (the game), the editor only edits them.
    // ==================================================================
    struct EditorContext
    {
        Scene* scene = nullptr;
        std::shared_ptr<CameraController> camera;

        // the models imported in this session (the Assets panel fills it; Add component > Mesh renderer reads it)
        ModelLibrary models;

        EditorSelection selection;
        GizmoSettings   gizmoSettings;
        std::unique_ptr<IGizmo> gizmo = std::make_unique<NullGizmo>();

        // for creating GPU meshes (the Create menu). Set by the editor every frame; null in tests.
        std::shared_ptr<RHI::IGraphicsDevice> device;

        // Where a new entity appears: ahead of the camera, so it is on screen (the origin without a camera).
        DirectX::XMFLOAT3 SpawnPoint() const
        {
            if (!camera) return { 0.0f, 0.0f, 0.0f };
            Camera& c = *camera->GetCamera();
            return ViewportMath::PointInFront(c.GetPositionFloat3(), c.GetForwardVector(), 8.0f);
        }

        // The scene was changed by something a property edit does not report: a created, deleted or duplicated entity, a component added or
        // removed, a reparent, the gizmo. The editor records an undo step once the gesture is over (nothing active, no button down).
        // (Edits made through ImGui widgets are noticed by the editor itself; call this for everything else.)
        bool editsPending = false;

        // How many shaders do not compile right now (the editor refreshes it every frame from the shader cache). The status bar shows it
        // in red; the Renderer panel lists them with the compiler's messages.
        size_t shaderErrors = 0;
        void MarkEdited() { editsPending = true; }

        // Builds the ground and the mesh of a terrain the way a scene load does (the editor sets it: it goes through the same
        // asset bridge, so a heightmap path means the same thing here and in a saved scene). Empty until the editor is running.
        std::function<TerrainBuild(const TerrainSettings&)> buildTerrain;
        // A model file (as the project stores paths) as an asset, imported when it is not yet; for scattering your own.
        std::function<std::shared_ptr<ModelAsset>(const std::string&)> loadModel;

        // The terrain sculpt tools: while 'active' a left drag over the selected terrain in the viewport sculpts it (instead of selecting)
        // and the viewport draws the brush on the ground. The Terrain Tools panel edits it, the viewport reads it.
        struct TerrainToolState
        {
            bool active = false;
            TerrainTool tool = TerrainTool::Raise;
            TerrainBrush brush;
            // The fifth tool: the brush lays down a texture layer ('layer') instead of changing the heights. (Not a TerrainTool: it edits the
            // splatmap, not the heightfield.) 'layers' is how many layers the window shows: at least those that have a texture, more after "Add layer".
            bool painting = false;
            uint32_t layer = 0;
            uint32_t layers = 1;
            // The sixth tool: the brush scatters rocks or plants ('foliage' says which), or takes them away with 'erase' (or Shift).
            // Never on together with 'painting'.
            bool scattering = false;
            // The hole brush (cuts cells out of the ground, 'erase' or Shift fills them). Never on together with the other two.
            bool cutting = false;
            FoliageKind foliage = FoliageKind::Grass;
            bool erase = false;
            bool stroking = false;          // the left button is down on the ground with a brush (written by the viewport)
        } terrainTools;

        // What the mouse does to water in the viewport (WaterViewportTool). A tool of its own: no terrain has to be selected.
        struct WaterToolState
        {
            enum class Mode : uint8_t { None, EditRiver, PlaceLake };
            Mode mode = Mode::None;
            int point = -1;                 // the chosen point of the selected river's course
            bool dragging = false;
            float lakeDepth = 3.0f;         // metres of water over the clicked place
        } waterTools;

        // The folder asset paths are stored relative to (the editor's project root); the heightmap picker needs it.
        std::string projectRoot;

        // Something selected an entity from outside the hierarchy (a click in the viewport): the hierarchy opens the
        // chain above it and scrolls to it, then clears this.
        bool revealSelection = false;

        // A model was dropped onto the viewport from the Content Browser (its path). The browser imports it and adds it to the scene
        // on its next Update, then clears this.
        std::string droppedModelPath;

        // written by the viewport panel every frame, read by the host and the other panels
        bool viewportHovered = false;
        bool viewportFocused = false;
        bool flying = false;                 // the camera owns the mouse (middle button held, cursor captured)
    };

    // The "create" items (empty entity, lights) as menu entries; the new entity goes under 'parent' (invalid = a root) and
    // becomes the selection. Shared by the main menu, the hierarchy's "+" button and its context menu.
    void DrawCreateMenu(EditorContext& ctx, Entity parent);
}
