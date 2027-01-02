#pragma once
#include "renderer/Core/RenderTypes.h"
#include "ViewportIcons.h"
#include "EditorSelection.h"
#include "ColliderHandles.h"
#include "ScreenRects.h"
#include "game/SoundHost.h"
#include "physics/PhysicsLayers.h"
#include "MeasureTool.h"
#include "KeyframePreview.h"
#include "PrefabTools.h"
#include "AssetFileTools.h"
#include "SceneAssets.h"
#include "ScatterHand.h"
#include "GizmoTypes.h"
#include "camera/Camera.h"
#include "EditorCamera.h"
#include "ViewportNavigation.h"
#include "CameraPilot.h"
#include "scene/Scene.h"
#include "scene/material/MaterialLibrary.h"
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
    class IAssetBridge;
    class EditorModes;
    class Renderer;
    class Window;

    // ==================================================================
    // EditorContext: what the panels share. One instance, owned by Editor; panels get it by reference every frame.
    // It holds no GPU resources: the scene and the camera belong to the host (the game), the editor only edits them.
    // ==================================================================
    struct EditorContext
    {
        // The program around the editor (Editor::SetHost). Null in a test that has none: what needs one is then not done.
        Renderer* renderer = nullptr;
        Window*   window = nullptr;

        Scene* scene = nullptr;
        std::shared_ptr<EditorCamera> camera;    // the editor's view (fly, orbit, pan, frame, axis views)
        ViewportNavigation navigation;           // the camera drag going on (the host captures the cursor for it)
        bool openViewportMenu = false;           // a right click on the viewport: its context menu opens next frame
        DirectX::XMFLOAT2 viewportMenuAt{ -1.0f, -1.0f };   // where (window pixels; negative: wherever ImGui last saw the mouse)
        CameraPilot pilot;                       // the viewport looking through an entity that moves with the view (Pilot / Eject)

        // the models imported in this session (the Assets panel fills it; Add component > Mesh renderer reads it)
        ModelLibrary models;

        EditorSelection selection;
        GizmoSettings   gizmoSettings;
        ScatterHand     hand;                // the one scattered thing that is chosen (a stone of a Scatter), when one is
        KeyframePreview timeline;            // the scene at another moment of an animation, while the Timeline is open
        PrefabTools     prefabs;             // making, placing and updating prefabs (asked for by the panels, done by the editor)
        MeasureTool     measure;             // the measuring tool (toolbar ruler, M): while on, it takes the left button in the viewport
        bool            metreGrid = false;   // the metre grid over the viewport (toolbar grid button, G)
        bool            showBounds = false;  // the selection's bounding boxes as well as its outline (Show menu)
        OutlineSettings outline;             // how the selection's outline looks (SelectionOutlinePass; colours, width)
        ViewportIconSettings icons;          // the icons of lights, cameras and emitters in the viewport (Show menu)
        bool            cameraPreview = true;    // a selected camera's view, inset in the viewport's corner (Show menu)
        bool            showCollision = false;   // what is solid, as lines (View > Collision; CollisionView)
        ColliderHandles colliderHandles;     // a Collider's size dragged in the viewport ("Edit shape" in its Inspector)
        ScreenRects     screenRects;         // what the game shows over its picture, in the viewport: seen, moved, sized
        SoundHost       sounds;              // what is heard: the game while it plays, else a file somebody listens to
        bool            soundMuted = false;  // the editor makes no sound (the loudspeaker in the toolbar), and how loud it is; not the game's own volumes
        float           soundVolume = 1.0f;
        bool            showSoundVolumes = false;       // the window with those (SoundVolumes)
        PhysicsLayers   layers;                  // the project's physics layers, as they are now (PhysicsLayersWindow)
        bool            showPhysicsLayers = false;      // the window where they are changed
        bool            solidWhenPlaced = false; // what is put into the scene gets a Collider (Tools > Colliders; ColliderTools)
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
        // Which state the scene is in (UndoHistory::State; the editor keeps it up to date): "has anything been done since?" An edit that was
        // undone again has not.
        uint64_t sceneState = 0;
        // Counts up when undo or redo has put a state back. An entity that changed in it may have the handle it had: whoever worked something out
        // from its values (an open text field, which of its points is chosen) begins again.
        uint64_t putBack = 0;
        // Something was undone and can still be redone: a new step would end that.
        bool canRedo = false;
        // Something is being dragged, typed or chosen right now: what arrives from the background waits before it changes the scene.
        bool handsFull = false;

        // Something to say in the status bar, from a tool that is not the editor itself: shown for a few seconds, then empty again.
        std::string notice;

        // Builds the ground and the mesh of a terrain the way a scene load does (the editor sets it: it goes through the same
        // asset bridge, so a heightmap path means the same thing here and in a saved scene). Empty until the editor is running.
        std::function<TerrainBuild(const TerrainSettings&)> buildTerrain;
        // A model file (as the project stores paths) as an asset, imported when it is not yet; for scattering your own.
        std::function<std::shared_ptr<ModelAsset>(const std::string&)> loadModel;
        // The same without waiting for it: 'then' is called once the model is there (in a later frame, between two edits: what it changes
        // is an undo step of its own). With null: it could not be read ('failed'), or is not wanted any more (undone, another scene). So
        // 'then' must not hold on to anything that may be gone by then: entities by their Uuid. Empty until the editor is running.
        using ModelReady = std::function<void(EditorContext&, const std::shared_ptr<ModelAsset>& asset, bool failed)>;
        // 'wanted' (may be empty: always): asked now and then; once it says no, the request is dropped and 'then' is never called.
        std::function<void(const std::string& path, ModelReady then, std::function<bool()> wanted)> whenLoaded;
        // The bridge scene files use (names and finds assets), for a tool that writes an asset file of its own (a rock file, a Scatter preset). Empty until
        // the editor is running.
        std::function<std::unique_ptr<IAssetBridge>()> makeBridge;

        // Which files the scene uses, and which are missing (the Content Browser shows them; anything may ask).
        SceneAssets sceneAssets;
        // Renaming, moving and deleting files and folders of the project (asked for by the panels, done by the editor between two frames).
        AssetFileTools files;
        // The scene as text, as of sceneState (the undo history's); null: there is none, the scene has to be written for it.
        std::function<const std::string*()> sceneText;

        // The editor's modes (Select, Landscape, Water): what the viewport's left button and keys do, and the Tools window's contents.
        // Made the first time it is asked for. (A shared_ptr so that this header needs only the name.)
        EditorModes& Modes();
        std::shared_ptr<EditorModes> modes;

        // The folder asset paths are stored relative to (the editor's project root); the heightmap picker needs it.
        std::string projectRoot;

        // Something selected an entity from outside the hierarchy (a click in the viewport): the hierarchy opens the
        // chain above it and scrolls to it, then clears this.
        bool revealSelection = false;
        bool frameSelection = false;             // the viewport's camera goes to what is selected (as F does), once

        // Models and prefabs were dropped onto the viewport from the Content Browser (their paths). The browser imports the models and adds all of
        // it to the scene on its next Update, then clears this.
        std::vector<std::string> droppedAssets;

        // The material file a value of which is being dragged (MaterialEditor begins it, the host ends it with the gesture).
        MaterialGesture materialGesture;

        // A tool wrote a new file into the assets folder: the Content Browser looks again, then this is cleared.
        bool filesAdded = false;

        // written by the viewport panel every frame, read by the host and the other panels
        bool viewportHovered = false;
        bool viewportFocused = false;
        bool flying = false;                 // the camera owns the mouse (a camera drag: right / middle button, Alt + left; cursor captured)
    };

    // The "create" items (empty entity, lights) as menu entries; the new entity goes under 'parent' (invalid = a root) and
    // becomes the selection. Shared by the main menu, the hierarchy's "+" button and its context menu.
    void DrawCreateMenu(EditorContext& ctx, Entity parent);
}
