#pragma once
#include "EditorContext.h"
#include "EditorPrefs.h"
#include "EditorViews.h"
#include "PlayMode.h"
#include "CodeTools.h"
#include "OfferBar.h"
#include "PlayBackup.h"
#include "ProjectPrograms.h"
#include "PhysicsLayersWindow.h"
#include "SoundVolumes.h"
#include "game/GameLoop.h"
#include "BuildGameWindow.h"
#include "CollisionCosts.h"
#include "UndoHistory.h"
#include "AssetsPanel.h"
#include "assets/model/ModelLoader.h"
#include <optional>
#include <filesystem>
#include <set>
#include "AnimationStatesPanel.h"
#include "TimelinePanel.h"
#include "MaterialGraphPanel.h"
#include "ConsolePanel.h"
#include "HierarchyPanel.h"
#include "SceneFileController.h"
#include "SceneBrowser.h"
#include "InspectorPanel.h"
#include "EnvironmentPanel.h"
#include "RendererPanel.h"
#include "StatisticsPanel.h"
#include "modes/EditorModes.h"
#include "renderer/Environment/SceneEnvironmentSync.h"
#include "SecondViewPanel.h"
#include "TitleBar.h"
#include "ViewportPanel.h"
#include "events/Event.h"

namespace DXEngine
{
    class ImGuiLayer;
    class PrefabLibrary;
    class MaterialLibrary;
    // ==================================================================
    // Editor: the main menu, the toolbar, the status bar, the dock space and the panels (Hierarchy, Inspector, Viewport,
    // Renderer), driven by one call.
    //
    //     Editor editor;                                   // a member of the game's layer
    //     editor.SetHost({ &renderer, &window, &sound, &ui });
    //     editor.SetScene(&scene);                         // the host owns both; the editor edits them
    //     editor.SetCamera(editorCamera);                  // the view it moves (fly, orbit, pan, frame); the host calls UpdateCamera
    //     ...
    //     void MyLayer::OnUIRender() { editor.OnImGui(); }
    //     void MyLayer::OnEvent(Event& e) { if (!editor.OnEvent(e)) camera->OnEvent(e); }
    //     void MyLayer::OnUpdate(dt) {
    //         if (editor.AcceptsGameInput()) PolledShortcuts(dt);   // keys that would also type into a text field
    //         ...
    //     }
    //
    // While the editor is showing, the scene is drawn into a texture shown in the Viewport panel (Renderer::SetSceneTargetSize)
    // and the camera's aspect ratio follows that panel. Play puts the scene into the window and starts the game (the
    // GameRuntime the host gave: SetGame); Stop ends the game and puts the scene back exactly as it was when Play was pressed
    // (PlayMode: a snapshot in memory). The host calls Update(dt) once per frame, first of all, so the game
    // runs on the live scene while playing.
    // ==================================================================
    class Editor
    {
    public:
        Editor();                                   // installs the ImGuizmo gizmo (SetGizmo replaces it)
        ~Editor();
        Editor(const Editor&) = delete;
        Editor& operator=(const Editor&) = delete;

        // The program the editor runs in, which owns all of these and outlives it. Before anything else: a scene needs the renderer's device.
        struct Host
        {
            Renderer*    renderer = nullptr;
            Window*      window = nullptr;
            SoundEngine* sound = nullptr;
            ImGuiLayer*  ui = nullptr;
        };
        void SetHost(const Host& host);

        void SetScene(Scene* scene) { m_Ctx.scene = scene; }
        void SetCamera(std::shared_ptr<EditorCamera> camera);
        void SetGizmo(std::unique_ptr<IGizmo> gizmo);          // default: ImGuizmo (see GizmoTypes.h); null = no gizmo

        // The starting scene: the file last opened or saved (editor_prefs.ini remembers it), else the project's start scene. True when it was
        // opened; false when there is none, it is gone or it could not be read (the Assets log says which): the caller then builds its own scene. Call it once,
        // after SetScene, before the first frame.
        bool OpenLastScene();

        // Undo / redo: the scene's states, one per finished edit (UndoHistory). The editor notices edits itself (an ImGui widget changed a value,
        // the gizmo moved something, a panel called EditorContext::MarkEdited) and records a step when the gesture is over, so a drag is one step.
        // A request is carried out at the start of the next UI frame, never in the middle of one (it replaces the scene's contents).
        void RequestUndo() { m_UndoRequested = true; }
        void RequestRedo() { m_RedoRequested = true; }
        bool CanUndo() const { return m_History.CanUndo(); }
        bool CanRedo() const { return m_History.CanRedo(); }

        // The game that runs between Play and Stop. The host owns it and registers its systems; null = playing without gameplay
        // (animations run, the camera flies).
        void SetGame(GameRuntime* game) { m_Game = game; }
        // Why the game's own code is not in it (GameSystems::RegisterWithGame); "" = it is, or there is none. The editor says so now and at every Play: what a
        // scene does without it is not what the game does.
        // The project's physics layers, for the game when it starts (GameSystems::RegisterWithGame).
        const PhysicsLayers& Layers() { return m_Layers.Of(ProjectRoot()); }
        void SetGameCodeError(const std::string& why);
        // Says so when the project has code that this editor does not have, or not as it is now (ProjectPrograms::Look). Once at the start; Play asks again.
        // Not 'aloud': only the sign beside the project's name.
        void CheckProjectCode(bool aloud = true);
        // Offers what was not saved when an editor ended in the middle of Play (PlayBackup). As the editor starts, with a scene open.
        void OfferUnsaved() { m_Backup.Look(); }
        // The game asked for another scene, as if through a Scene door. Only while playing.
        void GoTo(const SceneChanger::Request& to) { if (IsPlaying()) m_Loop.GoTo(to); }

        // Play: the scene is saved in memory, fills the window and the game starts. False (nothing changes, the status bar says
        // why) when the scene cannot be restored afterwards (an attachment without a name a file could use) or the game cannot
        // start. Safe from a UI frame: it only reads the scene (the game's OnStart may change it).
        bool Play();
        // Stop: the game stops, the scene is put back as it was and the editor shows again; the selection, the expanded rows and the
        // editor camera are where they were. It replaces the scene's contents (every entity handle dies): call it from the host's
        // OnUpdate (F1), not in the middle of a UI frame.
        void Stop();
        bool IsPlaying() const { return !m_Enabled; }
        // On the way through a Scene door: the game gets no keys until the other scene is seen.
        bool IsChangingScene() const { return m_Loop.Doors().IsUnderWay(); }
        // The player's keys and mouse in this frame: what the game's systems are given (GameLoop::Input).
        const PlayerInput& GameKeys() const { return m_Loop.Input(); }
        bool GameWantsPointer() const { return IsPlaying() && m_Loop.Screen().WantsPointer(); }
        void ForgetGameMouse() { m_Loop.Screen().ForgetMouse(); }
        // What follows from the scene as it is now: animations, places, the world, particles, the sky (GameLoop::Advance). Once a frame, after Update and
        // UpdateCamera, also while editing: an effect is judged by looking at it.
        void Advance();
        // What is heard and what is over the picture: the game's while playing (GameLoop::Show), else the file somebody listens to and the scene's texts and
        // pictures as they are laid out (Show > Screen). Once a frame, with the camera the picture is of, before the scene is drawn.
        void Show(const std::shared_ptr<Camera>& camera);
        // The camera to draw the scene with this frame: while playing from the scene camera (Tools > Play from), the scene's primary
        // camera; otherwise the editor's. Call it after the game and the transforms have been updated. 'step': how far the way from one camera to
        // the next goes on, seconds of the game's time (Clock().Step(), once a frame).
        std::shared_ptr<Camera> ViewCamera(float step = 0.0f);
        // Playing, and looking through a camera of the scene (not the editor's): the game owns the mouse and keys.
        bool PlaysThroughSceneCamera() { return IsPlaying() && m_Play.ViewEntity(m_Ctx).IsValid(); }

        // File > Build Game: opens the window with the game's settings and the build (BuildGameWindow).
        void BuildGame();
        // Closing the editor (Escape, the window's X, File > Exit): stops Play, asks about unsaved changes, then closes the window.
        // MayClose: the close that follows may go ahead.
        void RequestQuit();
        bool MayClose() const { return m_QuitApproved; }

        // File > New Project / Open Project / Recent Projects: asks about unsaved changes like Exit, then starts an editor on that
        // project and closes this one (ProjectStartup::Relaunch). A folder that is not a project is refused with a notice.
        void SwitchProject(const std::filesystem::path& project);
        void Restart();                                   // the same project and scene in a new editor (which has the code that was built meanwhile)
        void NewProject();
        void OpenProject();

        // Once per frame from the host's OnUpdate, before everything else, playing or not: the clock goes on, and while playing the game runs (then come
        // Advance, ViewCamera, Show and drawing). A game that fails ends the play session (Stop) and the status bar says what happened.
        void Update(float realSeconds);
        // This frame's times (GameLoop::Clock).
        const GameClock& Clock() const { return m_Loop.Clock(); }

        // Build all the windows for this frame. Call from a Layer's OnUIRender.
        void OnImGui();

        // The mouse movement of a camera drag, and the wheel while flying (the fly speed). Returns true when it took the event.
        bool OnEvent(Event& e);

        // The host (EditorApp) asks whether a press of button (a VK_ code) starts a camera drag: right = fly (a short click: the
        // viewport's menu), Alt+right = dolly, middle = pan, Alt+left = orbit (ViewportNavigation). True: the host captures the cursor
        // until the button is released, then calls EndCameraDrag. The movement arrives through OnEvent.
        bool BeginCameraDrag(int button, bool alt);
        void EndCameraDrag();
        // Once per frame from the host's OnUpdate: the drag's movement and the fly keys -> the camera; a glide (F) goes on.
        void UpdateCamera(float deltaSeconds);

        // The camera owns the mouse (a camera drag is on).
        bool IsFlying() const;
        // The cursor is over the scene picture / the viewport panel has focus.
        bool IsViewportHovered() const { return m_Ctx.viewportHovered; }
        bool IsViewportFocused() const { return m_Ctx.viewportFocused; }
        // Keyboard shortcuts polled by the game should run only when this is true: the editor is off (play mode), or the
        // viewport has focus and no text field is being edited.
        bool AcceptsGameInput() const;

        EditorSelection& Selection() { return m_Ctx.selection; }
        EditorContext&   Context()   { return m_Ctx; }

    private:
        void SelectAll();
        void WatchShaders();                              // hot reload on, compile errors into the log (once, when the renderer is there)
        void StartHistory();                              // the scene as it is now is the first step
        void CommitEdits();                               // records the pending edits as one step
        void SaveMaterialFiles();
        void TrackEdits();                                // end of every UI frame: notices edits, commits them once the gesture is over
        void ApplyHistory(bool undo);
        void ApplyHistoryRequests();
        std::vector<Entity> HeldEntities();
        void HoldAgain(const std::vector<Entity>& now);
        void ReportHistoryRefusal(const UndoHistory::Outcome& outcome);
        void SetUiEnabled(bool enabled);                // the editor's panels or the full-window scene (Play and Stop use it)
        // The device assets are created on. m_Ctx.device is only set once the first frame is drawn, but a scene file is opened
        // before that (OpenLastScene): falls back to the renderer's own device so that a model is imported then too.
        std::shared_ptr<RHI::IGraphicsDevice> Device() const;
        void BringInModels();
        bool InAGesture() const;
        void ApplyPrefabRequests();                     // what the panels asked of PrefabTools: before anything is drawn, as undo
        void ApplyAssetRequests();                      // ... and of SceneAssets
        void ApplyFileRequests();                       // ... and of AssetFileTools
        void FollowMovedFiles();                        // files that were moved without the editor
        // Tells everything that is open that files have other names. 'written': the documents that say so on the disk (null: whoever reads them is told).
        bool TellNames(RenamedFiles& renamed, const std::vector<std::string>* written, std::vector<std::string>& warnings);
        std::set<std::pair<std::string, std::string>> m_NotFollowed;      // (said once)
        bool m_WasInFront = true;
        void ReadFilesAgain();                          // what is kept by the name of its file, and is quickly made
        std::unique_ptr<IAssetBridge> MakeBridge();      // names and finds assets, as scene files do
        std::string ProjectRoot() const;                  // what stored asset and scene paths are relative to (the working directory: Main.h entered the root)
        void SetPlayView(bool editorView);                // Tools > Play from (remembered)
        void RememberScene(const std::string& path);      // the scene file changed: it is the starting scene next time
        // The scene file changed (opened, saved to a new path, New): the camera is kept for the scene it was in, and an opened scene
        // looks from where it was left. Also on exit.
        void SwitchView(const std::string& path);
        void KeepView();
        void LogLine(const std::string& line, bool warning);
        void Notify(const std::string& text);            // a message in the status bar for a few seconds
        void ApplyCameraMode();                          // the camera's aspect: the viewport's, or the window's while playing full-window
        static double Seconds();
        void SetUiScale(float scale);
        void KeepRendererPrefs();                        // what the Renderer panel changes directly: the saved choice goes in once, then changes are saved
        void KeepViewPrefs();                            // what the other panels change: saved
        void ConnectAssets();                            // once there is a device: how panels read and load the project's files
        void TakeShortcuts();                            // Ctrl + a key
        void DrawMainMenu();                              // in the title bar
        void DrawPlayTitleBar();                          // while playing: only with the mouse at the top of the window
        void DrawDockspace();
        void ConnectBuildGame();
        void ConnectCodeTools();
        GameLoop::Host GameHost();                        // what the game runs in: this window, the editor's assets and log
        void DrawPlayHint();
        void ToggleStressTest();

        EditorContext m_Ctx;
        ImGuiLayer*   m_Ui = nullptr;                       // the host's
        TitleBar      m_TitleBar;
        HierarchyPanel m_Hierarchy;
        InspectorPanel m_Inspector;
        ViewportPanel  m_Viewport;
        SecondViewPanel m_SecondView;
        std::shared_ptr<ModelLoader::Shared> m_Loaded = ModelLoader::MakeShared();     // what the model loaders of all threads have in common
        AssetsPanel    m_Assets;
        ConsolePanel   m_Console;
        TimelinePanel m_Timeline;                           // keyframes of whatever is selected (View > Timeline)
        AnimationStatesPanel m_Animation;                   // the graph that chooses a character's animation (View > Animation)
        std::unique_ptr<SceneFileController> m_SceneFile;   // New / Open / Save / Save As (built in the constructor: its hooks need the panels)
        SceneBrowser   m_SceneBrowser;                      // the project's scenes: the Scenes window, the Save Scene and Open Scene dialogs
        std::shared_ptr<MaterialLibrary> m_Materials;            // the material files in use, in the same way
        std::shared_ptr<PrefabLibrary> m_Prefabs;                // the prefab files read so far: one for every bridge MakeBridge makes
        UndoHistory    m_History;
        bool           m_ShaderWatchStarted = false;
        uint64_t       m_ProbesSaw = 0;              // the history's version when the Reflection probes were last asked to look again
        bool           m_HistoryStarted = false;     // false = the next UI frame starts a new history (first frame, after New / Open)
        bool           m_HistoryRefused = false;     // the scene cannot be written back completely: said once, until it can be
        bool           m_UndoRequested = false;
        bool           m_RedoRequested = false;
        PlayMode       m_Play;
        GameLoop       m_Loop;                      // a frame of the scene, the same as Game.exe's: played, or only looked at
        PhysicsLayersWindow m_Layers;               // who meets whom in the game
        SoundVolumes   m_Volumes;                   // how loud the game's groups are
        BuildGameWindow m_BuildGame;
        CollisionCostWindow m_CollisionCosts;
        bool m_ShowCollisionCosts = false;
        GameRuntime*   m_Game = nullptr;            // the host's, may be null
        std::string    m_GameCodeError;             // why the game's own code is not in it
        ProjectPrograms::State m_Code;              // the project's code in this editor, at the last look
        OfferBar       m_Offers;                    // what the editor offers to do: a restart with new code
        CodeTools      m_CodeTools{ m_Offers };     // Tools > Code
        PlayBackup     m_Backup{ m_Offers };        // what is not saved, while the game runs
        EditorPrefs    m_Prefs;
        EditorViews    m_Views;
        std::string    m_ViewScene;                        // the scene (stored path) the camera is in; "" = none saved yet
        bool           m_SceneJustReplaced = false;        // New / Open replaced the scene: its path change restores a view
        bool           m_QuitApproved = false;             // RequestQuit was answered: the next close of the window goes ahead
        std::filesystem::path m_PendingProject;            // SwitchProject: opened in a new editor once the quit is approved
        Entity         m_StressTest;                // the parent of the stress lights while they exist

        bool  m_Enabled = true;
        bool  m_ThemeApplied = false;
        bool  m_VSyncApplied = false;     // the saved V-Sync choice reaches the renderer once; after that the renderer leads
        bool  m_ShowHierarchy = true;
        bool  m_ShowInspector = true;
        bool  m_ShowViewport  = true;
        bool  m_ShowSecondView = false;      // View > View 2: the scene through a second camera
        bool  m_ShowRenderer  = true;
        bool  m_ShowEnvironment = true;
        bool  m_ShowTools = true;
        bool  m_ShowStatistics = true;
        int   m_FocusInspector = 0;          // frames until the Inspector is brought to the front of a new layout
        EnvironmentSync m_EnvironmentSync;
        bool  m_ShowAssets    = true;
        bool  m_ShowScenes    = true;       // View > Scenes
        bool  m_ShowConsole   = true;       // the engine's Log, filtered (View > Console)
        bool  m_FocusConsole  = false;      // the next frame brings it to the front
        MaterialGraphPanel m_MaterialGraph;                // the effect of a material (View > Material graph)
        bool  m_ShowMaterialGraph = false;  // View > Material graph, or "Open the graph" in the Inspector
        uint64_t m_GraphsSeen = 0;          // the shader cache's GraphGeneration() that the probes and the small pictures know
        bool  m_ShowAnimation = false;      // View > Animation, or "Open the graph" in the Inspector
        bool  m_ShowTimeline = false;       // View > Timeline, or "Open the Timeline" in the Inspector
        bool  m_ShowShortcuts = false;
        bool  m_ResetLayout   = false;
        bool  m_PlayBar = false;                    // the title bar is there while playing
        float m_PlayHint = 0.0f;                    // seconds left of the "F1 to stop" hint after entering play mode
        std::string m_Notice;                       // a message for the status bar (a refused Play, a restore with warnings) ...
        double m_FrameStart = 0.0;                  // for the slower pace while code is built
        float m_NoticeSeconds = 0.0f;               // ... and how long it still shows
    };
}
