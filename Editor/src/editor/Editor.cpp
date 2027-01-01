#include "dxpch.h"
#include "editor/ColliderTools.h"
#include "editor/CollisionView.h"
#include "core/CpuProfiler.h"
#include "core/Log.h"
#include "Editor.h"
#include "scene/WorldSystems.h"
#include "assets/model/ModelLoaderAdapter.h"
#include "EditorChrome.h"
#include "AssetPicker.h"
#include "ImGuiLayer.h"
#include "EditorIcons.h"
#include "EditorTheme.h"
#include "ImGuizmoGizmo.h"
#include "SceneEditing.h"
#include "OpenNames.h"
#include "PlatformDialogs.h"
#include "project/EngineAssetBridge.h"
#include "assets/AssetNames.h"
#include "assets/FileOps.h"
#include "scene/material/MaterialLibrary.h"
#include "scene/SceneMaterials.h"
#include "scene/prefab/PrefabLibrary.h"
#include "assets/EngineRoot.h"
#include "project/Project.h"
#include "scene/rock/RockComponent.h"
#include "resources/texture/ImageLoader.h"
#include "resources/texture/TextureStreaming.h"
#include "ProjectPrograms.h"
#include "ProjectStartup.h"
#include "game/GameBuild.h"
#include "scene/SceneCamera.h"
#include <algorithm>
#include <cstring>
#include <filesystem>
#include "app/Application.h"
#include "events/MouseEvent.h"
#include "camera/Camera.h"
#include "input/Input.h"
#include <chrono>
#include "scene/LinkedCopies.h"
#include "scene/keyframes/Keyframes.h"
#include "LoadingBar.h"
#include "core/LoadProgress.h"
#include "renderer/Renderer.h"
#include "renderer/ShaderCache.h"

#include "imgui.h"
#include "ui/Font.h"
#include "ui/ScreenDrawList.h"
#include "imgui_internal.h"      // DockBuilder: the default layout

namespace DXEngine
{
    Editor::Editor()
    {
        m_Ctx.gizmo = std::make_unique<ImGuizmoGizmo>();
        m_Prefs = LoadEditorPrefs();
        m_Views = EditorViews::Load();
        m_Play.SetView(m_Prefs.playFromEditorView ? PlayMode::View::EditorView : PlayMode::View::SceneCamera);
        TerrainBrush& brush = m_Ctx.Modes().Brush();                   // the Landscape brush, as it was left
        brush.radius = m_Prefs.brushSize;
        brush.strength = m_Prefs.brushStrength;
        brush.hardness = m_Prefs.brushFalloff;
        brush.Clamp();
        m_Ctx.showBounds = m_Prefs.showBounds;                         // the viewport's Show menu, as it was left
        m_Ctx.showCollision = m_Prefs.showCollision;
        m_Ctx.solidWhenPlaced = m_Prefs.solidWhenPlaced;
        m_Ctx.outline.width = m_Prefs.outlineWidth;
        m_Ctx.icons.lights = (m_Prefs.showIcons & 1) != 0;
        m_Ctx.icons.cameras = (m_Prefs.showIcons & 2) != 0;
        m_Ctx.icons.particles = (m_Prefs.showIcons & 4) != 0;
        m_Ctx.icons.triggers = m_Prefs.triggerIcons;
        m_Ctx.cameraPreview = m_Prefs.cameraPreview;
        m_Ctx.screenRects.visible = m_Prefs.showScreen;
        m_Ctx.icons.sounds = m_Prefs.soundIcons;
        m_Ctx.icons.paths = m_Prefs.pathIcons;
        m_Ctx.soundMuted = m_Prefs.soundMuted;
        m_Ctx.soundVolume = m_Prefs.soundVolume;
        // imports read the file with the engine's loader, on the device the editor holds when the first one runs
        m_Assets.Importer().SetLoadFunction(MakeModelLoaderFunction([this] { return Device(); }, m_Loaded));

        // Scene files: the real dialogs, the engine's asset bridge (names are relative to the working directory, where the editor
        // finds its assets), and the Assets panel's log for what saving and loading have to say.
        SceneFileController::Hooks hooks;
        // Scenes are assets of the project: Save As asks for a name and a folder inside it (SceneBrowser), not the system dialog.
        hooks.pickOpenPath = [] { return PlatformDialogs::OpenSceneFile(); };
        hooks.askSavePath = [this](const std::string& suggested, std::function<void(const std::string&)> done)
        {
            m_SceneBrowser.AskSave(suggested, std::move(done));
        };
        hooks.makeBridge = [this] { return MakeBridge(); };
        hooks.taker = m_History.Taker();
        hooks.log = [this](const std::string& line, bool warning) { LogLine("scene: " + line, warning); };
        hooks.pathChanged = [this](const std::string& path)
        {
            if (m_Backup.HasOpened() && !m_SceneFile->IsModified(m_Ctx)) m_Backup.Settle();       // it is saved, or another scene was opened instead
            SwitchView(path);
            RememberScene(path);
            m_SceneBrowser.Refresh();
            if (const size_t waiting = m_Assets.WaitingForScene())       // (a scene that was just opened has none: SceneReplaced)
                Notify("Not in the saved scene yet: " + std::to_string(waiting) + (waiting == 1 ? " model that is" : " models that are") + " still loading");
        };
        hooks.sceneReplaced = [this] { m_HistoryStarted = false; m_SceneJustReplaced = true; m_Ctx.pilot.End(m_Ctx); m_Assets.SceneReplaced(m_Ctx); m_Ctx.sceneAssets.SceneReplaced(); if (Renderer::HasInstance()) Renderer::Get().CutViews(); };
        hooks.newScene = [this](Scene& scene) { SceneEditing::CreateDefaultScene(scene, Device()); };
        hooks.quit = [this]
        {
            if (!m_PendingProject.empty())            // switching project: the new editor starts first, then this one closes
            {
                std::string error;
                const LoadProgress::Scope loading("opening the project '" + m_PendingProject.filename().string() + "'");
                if (!ProjectStartup::Relaunch(m_PendingProject, &error))
                {
                    LogLine("project: " + error, true);
                    Notify("The project could not be opened: " + error);
                    m_PendingProject.clear();
                    return;
                }
            }
            m_Backup.Settle();                        // saved or not wanted: that was asked
            m_QuitApproved = true;
            Application::Get().GetWindow().RequestClose();
        };
        m_SceneFile = std::make_unique<SceneFileController>(std::move(hooks));
        PlayBackup::Hooks backup;
        backup.open = [this](const PlayBackup::Left& left, std::function<void()> opened)
        {
            if (IsPlaying()) Stop();
            m_SceneFile->OpenCopy(m_Ctx, left.folder, left.scene.empty() ? std::string() : AssetNames::FromStoredPath(left.scene, ProjectRoot()), std::move(opened));
        };
        backup.fileOf = [this](const std::string& scene) { return AssetNames::FromStoredPath(scene, ProjectRoot()); };
        backup.log = [this](const std::string& line, bool warning) { LogLine("play: " + line, warning); };
        m_Backup.SetHooks(std::move(backup));
        m_Assets.OpenMemory(BrowserMemory::kFile);                     // favourites, recent files, how it was left
        AssetPicker::SetSource(&m_Assets);                             // every asset field lists what the Content Browser has

        SceneBrowser::Hooks scenes;
        scenes.currentPath = [this] { return m_SceneFile->Path(); };
        scenes.currentModified = [this] { return m_SceneFile->IsModified(m_Ctx, m_History.Version(), m_History.StateNow()); };
        scenes.open = [this](const std::string& path) { m_SceneFile->OpenPath(m_Ctx, path); };
        scenes.newScene = [this] { m_SceneFile->New(m_Ctx); };
        scenes.save = [this] { m_SceneFile->Save(m_Ctx); };
        scenes.saveAs = [this] { m_SceneFile->SaveAs(m_Ctx); };
        scenes.rename = [this](const std::string& path) { m_Ctx.files.AskRename(m_Ctx, { path, false }); };
        scenes.remove = [this](const std::string& path) { m_Ctx.files.AskDelete(m_Ctx, { path, false }); };
        m_Ctx.files.SetOpenScene([this] { return m_SceneFile->Path(); });
        scenes.reveal = [this](const std::string& path) { m_Assets.Reveal(path); };
        scenes.browseOpen = [] { return PlatformDialogs::OpenSceneFile(); };
        scenes.browseSave = [](const std::string& suggested) { return PlatformDialogs::SaveSceneFile(suggested); };
        scenes.showInExplorer = [](const std::string& path) { PlatformDialogs::RevealInFileBrowser(path); };
        scenes.log = [this](const std::string& line, bool warning) { LogLine(line, warning); };
        m_SceneBrowser.SetHooks(std::move(scenes));
        m_SceneBrowser.SetRoot(ProjectRoot());
        ConnectBuildGame();
        ConnectCodeTools();
        // a scene double-clicked in the Content Browser opens the way File > Open does (asking about unsaved changes first)
        m_Assets.SetSceneOpener([this](EditorContext& ctx, const std::string& path) { m_SceneFile->OpenPath(ctx, path); });
    }

    std::shared_ptr<RHI::IGraphicsDevice> Editor::Device() const
    {
        return m_Ctx.device ? m_Ctx.device : Renderer::PrimaryDevice();
    }

    std::unique_ptr<IAssetBridge> Editor::MakeBridge()
    {
        auto bridge = std::make_unique<EngineAssetBridge>(Device(), m_Ctx.models, m_Assets.Importer(), m_Assets.MutableLog(), ProjectRoot());
        if (!m_Prefabs) m_Prefabs = std::make_shared<PrefabLibrary>();
        bridge->SharePrefabs(m_Prefabs);
        if (!m_Materials) m_Materials = std::make_shared<MaterialLibrary>();
        bridge->ShareMaterials(m_Materials);
        m_Materials->SetOpenScene(m_Ctx.scene);
        return bridge;
    }

    std::string Editor::ProjectRoot() const
    {
        return std::filesystem::current_path().generic_string();
    }

    void Editor::SetPlayView(bool editorView)
    {
        m_Play.SetView(editorView ? PlayMode::View::EditorView : PlayMode::View::SceneCamera);
        if (m_Prefs.playFromEditorView == editorView) return;
        m_Prefs.playFromEditorView = editorView;
        SaveEditorPrefs(m_Prefs);
    }

    std::shared_ptr<Camera> Editor::ViewCamera(float step)
    {
        if (!IsPlaying()) return m_Ctx.camera ? m_Ctx.camera->GetCamera() : nullptr;
        float aspect = 0.0f;
        if (Application::HasInstance())
        {
            const Window& w = Application::Get().GetWindow();
            if (w.GetWidth() > 0 && w.GetHeight() > 0) aspect = static_cast<float>(w.GetWidth()) / static_cast<float>(w.GetHeight());
        }
        return m_Play.ViewCamera(m_Ctx, aspect, step);
    }

    void Editor::BuildGame()
    {
        if (!m_BuildGame.IsOpen()) m_BuildGame.SetProject(ProjectRoot(), m_BuildGame.Folder().empty() ? m_Prefs.buildFolder : m_BuildGame.Folder());
        m_BuildGame.Show();
    }

    void Editor::ConnectBuildGame()
    {
        BuildGameWindow::Hooks hooks;
        hooks.openScene = [this] { return m_SceneFile->Path().empty() ? std::string() : AssetNames::ToStoredPath(m_SceneFile->Path(), ProjectRoot()); };
        hooks.save = [this]
        {
            if (IsPlaying()) Stop();
            if (!m_SceneFile->Path().empty() && !m_SceneFile->IsModified(m_Ctx)) return true;
            return m_SceneFile->Save(m_Ctx) && !m_SceneFile->Path().empty();
        };
        hooks.fill = [this](GameBuild::Options& options)
        {
            options.engineRoot = EngineRoot::Get();          // the shaders and the engine's content come from there, not from the project
            options.executable = ProjectPrograms::GameFor(ProjectRoot(), ProjectPrograms::Known(), ProjectPrograms::ThisEditor()).program;
            options.antiAliasing = Renderer::Get().GetEnvironment().antiAliasing;
            options.waterMirrorSteps = Renderer::Get().GetEnvironment().shading.waterMirrorSteps;
        };
        hooks.refuse = [this] { return ProjectPrograms::GameFor(ProjectRoot(), ProjectPrograms::Known(), ProjectPrograms::ThisEditor()).why; };
        hooks.pickFolder = [] { return PlatformDialogs::PickFolder("Build the game into this folder"); };
        hooks.showInExplorer = [](const std::string& path) { PlatformDialogs::RevealInFileBrowser(path); };
        hooks.start = [this](const std::string& path) { if (!PlatformDialogs::StartProgram(path)) Notify("The game could not be started"); };
        hooks.built = [this](const std::string& folder) { m_Prefs.buildFolder = folder; SaveEditorPrefs(m_Prefs); };
        hooks.log = [this](const std::string& line, bool warning) { LogLine(line, warning); };
        hooks.notify = [this](const std::string& text) { Notify(text); };
        m_BuildGame.SetHooks(std::move(hooks));
    }

    void Editor::ConnectCodeTools()
    {
        CodeTools::Hooks hooks;
        hooks.project = [this] { return ProjectRoot(); };
        hooks.programs = [] { return ProjectPrograms::Known(); };
        hooks.look = [this] { CheckProjectCode(false); return m_Code; };
        hooks.restart = [this] { Restart(); };
        hooks.showConsole = [this] { m_ShowConsole = true; m_FocusConsole = true; };
        hooks.notify = [this](const std::string& text) { Notify(text); };
        hooks.openFolder = [](const std::string& folder) { PlatformDialogs::RevealInFileBrowser(folder); };
        hooks.debugged = [] { return IsDebuggerPresent() != FALSE; };
        m_CodeTools.SetHooks(std::move(hooks));
        m_Console.SetOpener(std::filesystem::current_path(), [this](const FileLink& link)
        {
            link.Open(m_CodeTools.Studio());
            Notify("Opening " + link.shown + ", line " + std::to_string(link.line));
        });
    }

    void Editor::RememberScene(const std::string& path)
    {
        const std::string stored = path.empty() ? std::string() : AssetNames::ToStoredPath(path, ProjectRoot());
        m_Assets.NoteUsed(path);
        if (stored == m_Prefs.lastScene) return;
        m_Prefs.lastScene = stored;
        SaveEditorPrefs(m_Prefs);
    }

    void Editor::KeepView()
    {
        if (m_ViewScene.empty() || !m_Ctx.camera || !m_Ctx.camera->GetCamera()) return;
        Camera& camera = *m_Ctx.camera->GetCamera();                  // (its getters are not const)
        if (!m_Enabled) return;                                        // in play mode the camera is the game's: PlayMode puts the editor's back on Stop
        m_Views.Set(m_ViewScene, EditorView{ camera.GetPositionFloat3(), camera.GetRotationFloat3(), m_Ctx.camera->GetMoveSpeed() });
        m_Views.Save();
    }

    void Editor::SwitchView(const std::string& path)
    {
        const std::string scene = path.empty() ? std::string() : AssetNames::ToStoredPath(path, ProjectRoot());
        const bool replaced = m_SceneJustReplaced;
        m_SceneJustReplaced = false;
        KeepView();                                                    // the scene the camera was in (also a plain save)
        m_ViewScene = scene;
        if (!replaced) { KeepView(); return; }                         // Save As: the same view, now for the new file too
        const EditorView* view = m_Views.Find(scene);
        if (!view || !m_Ctx.camera || !m_Ctx.camera->GetCamera()) return;
        m_Ctx.camera->SetPose(view->position, view->rotation);
        m_Ctx.camera->SetMoveSpeed(view->flySpeed);
    }

    bool Editor::OpenLastScene()
    {
        if (!m_Ctx.scene) return false;
        const std::string scene = ProjectStartup::StartingScene(ProjectRoot(), m_Prefs.lastScene);
        if (!m_Prefs.lastScene.empty() && scene != m_Prefs.lastScene)
            LogLine("start-up: the last scene '" + m_Prefs.lastScene + "' is gone, starting with " + (scene.empty() ? std::string("the default scene") : "'" + scene + "'"), true);
        if (scene.empty()) return false;
        return m_SceneFile->OpenFile(m_Ctx, AssetNames::FromStoredPath(scene, ProjectRoot()));          // (a file that cannot be read says so in the log and leaves the scene alone)
    }

    // "scene: Loaded ..." goes to the Assets panel's status line and to the Log under "Scene" (the prefix names the category)
    void Editor::LogLine(const std::string& line, bool warning)
    {
        static const std::pair<const char*, const char*> kCategories[] = {
            { "scene: ", "Scene" }, { "build: ", "Build" }, { "start-up: ", "Editor" }, { "project: ", "Project" }, { "code: ", "Code" }, { "undo: ", "Undo" }, { "redo: ", "Undo" }, { "play: ", "Play" } };
        const char* category = "Editor";
        std::string text = line;
        for (const auto& [prefix, name] : kCategories)
            if (line.rfind(prefix, 0) == 0) { category = name; text = line.substr(std::strlen(prefix)); break; }
        m_Assets.MutableLog().Add(warning ? Assets::LogSeverity::Warning : Assets::LogSeverity::Info, std::move(text), category);
    }

    void Editor::Notify(const std::string& text)
    {
        m_Notice = text;
        m_NoticeSeconds = 8.0f;
    }

    Editor::~Editor()
    {
        m_Assets.Importer().LoadInBackground({});                      // first: what is being read uses the device, and says things to this editor
        if (AssetPicker::Source() == &m_Assets) AssetPicker::SetSource(nullptr);
        KeepView();                                                    // the camera of the scene that is open, for next time
        if (m_ShaderWatchStarted)
            if (auto shaders = Renderer::Get().GetShaderCache()) shaders->SetErrorHandler(nullptr);     // the handler points at this editor
    }

    void Editor::WatchShaders()
    {
        auto shaders = Renderer::Get().GetShaderCache();
        if (!shaders) return;                                          // no renderer yet: try again next frame

        if (!m_ShaderWatchStarted)
        {
            m_ShaderWatchStarted = true;
            shaders->EnableHotReload(true);                            // a saved shader (or a file it #includes) is rebuilt within half a second
            // Called when a shader fails to compile (possibly in the middle of drawing): the status bar says so (the cache has already put the
            // error in the Log, so the Console lists it). The old program
            // keeps drawing after a failed reload, so nothing disappears; the error stays listed in the Renderer panel until it compiles.
            shaders->SetErrorHandler([this](const ShaderCompileError& error)
            {
                const size_t firstLine = error.message.find('\n');
                Notify("Shader error in " + error.file + ": " + error.message.substr(0, firstLine) + "  (see the Statistics window)");
            });
        }
        m_Ctx.shaderErrors = shaders->ErrorCount();
    }

    void Editor::SetCamera(std::shared_ptr<EditorCamera> camera)
    {
        m_Ctx.navigation.Cancel();
        m_Ctx.camera = std::move(camera);
        if (m_Ctx.camera) m_Ctx.camera->SetMoveSpeed(m_Prefs.flySpeed);
        ApplyCameraMode();
    }

    void Editor::SetGizmo(std::unique_ptr<IGizmo> gizmo)
    {
        m_Ctx.gizmo = gizmo ? std::move(gizmo) : std::make_unique<NullGizmo>();
    }

    // ---------------------------------------------------------------- undo / redo
    void Editor::ReportHistoryRefusal(const UndoHistory::Outcome& outcome)
    {
        if (m_HistoryRefused) return;                       // said once
        m_HistoryRefused = true;
        const std::string why = outcome.warnings.empty() ? outcome.error : outcome.warnings.front();
        for (const std::string& w : outcome.warnings) LogLine("undo: " + w, true);
        LogLine("undo: " + outcome.error, true);
        Notify("Undo is off: " + why);
    }

    void Editor::StartHistory()
    {
        m_HistoryStarted = true;
        if (!m_Ctx.scene) return;
        m_Ctx.editsPending = false;
        m_Ctx.timeline.Rest(m_Ctx);
        if (WorldSystems::Settle(*m_Ctx.scene, m_Ctx.device, true)) Notify("A river's bed was put right in a terrain that is back");      // (the scene is then changed)
        const UndoHistory::Outcome r = m_History.Reset(*m_Ctx.scene, *MakeBridge());
        if (r.ok) m_HistoryRefused = false;
        else      ReportHistoryRefusal(r);
    }

    void Editor::CommitEdits()
    {
        if (!m_Ctx.scene || !m_Ctx.editsPending) return;
        m_Ctx.editsPending = false;
        m_Ctx.timeline.BeginStep(m_Ctx);                    // (what the Timeline shows is not what the scene is; shown again by TrackEdits)
        // what was edited is what is selected: its linked copies take the change (one object in several places), in the same step
        LinkedCopies::SyncFrom(*m_Ctx.scene, m_Ctx.selection.All());
        Keyframes::FollowEdits(*m_Ctx.scene);               // (the same keys, where each of the copies stands)
        WorldSystems::Settle(*m_Ctx.scene, m_Ctx.device);         // rivers whose course changed dig again: part of this step
        if (!m_History.IsActive()) { StartHistory(); SaveMaterialFiles(); return; }      // refused earlier: the scene may be writable now

        const UndoHistory::Outcome r = m_History.Record(*m_Ctx.scene, *MakeBridge());
        if (!r.ok) ReportHistoryRefusal(r);
        SaveMaterialFiles();
    }

    // The material files say what is seen: they are written with every step, and with one that is undone.
    void Editor::SaveMaterialFiles()
    {
        if (!m_Ctx.scene || IsPlaying()) return;
        std::vector<std::string> problems;
        std::vector<std::string> written = MakeBridge()->Materials().WriteChanged(*m_Ctx.scene, *MakeBridge(), problems);
        if (const std::vector<std::string> graphs = MakeBridge()->Materials().Graphs().WriteChanged(*MakeBridge(), problems); !graphs.empty())
            SceneMaterials::ForEach(*m_Ctx.scene, [&](Entity, const std::shared_ptr<Material>& material)
            {   // (the file of such a material is the same as before, but it looks different)
                if (material && !material->GetFile().empty() && std::ranges::find(graphs, material->GetGraphFile()) != graphs.end()) written.push_back(material->GetFile());
            });
        for (const std::string& p : problems) LogLine("materials: " + p, true);
        if (!problems.empty()) Notify(problems.front());
        if (!written.empty()) m_Assets.MaterialsChanged(written, ProjectRoot());
    }

    void Editor::TrackEdits()
    {
        ImGuiContext& g = *ImGui::GetCurrentContext();
        if (g.ActiveIdHasBeenEditedThisFrame) m_Ctx.editsPending = true;       // any widget that changed a value this frame

        if (!InAGesture()) { CommitEdits(); m_Ctx.materialGesture.End(); m_Ctx.timeline.Show(m_Ctx); }
        // The shader of a material graph is ready, which was not when the probes looked: they look again.
        if (const auto shaders = Renderer::HasInstance() ? Renderer::Get().GetShaderCache() : nullptr; shaders && shaders->GraphGeneration() != m_GraphsSeen)
        {
            m_GraphsSeen = shaders->GraphGeneration();
            Renderer::Get().RequestReflectionProbes();
        }
        // A step was made, undone or done again: what the Reflection probes saw may have changed. (They wait until no more steps come.)
        if (m_History.Version() != m_ProbesSaw)
        {
            m_ProbesSaw = m_History.Version();
            if (Renderer::HasInstance()) Renderer::Get().RequestReflectionProbes();
        }
    }

    // A step is one finished gesture: nothing is being dragged or typed, no button is down, the gizmo is not in use.
    bool Editor::InAGesture() const
    {
        bool buttonDown = false;
        for (int b = 0; b < ImGuiMouseButton_COUNT; ++b) buttonDown = buttonDown || ImGui::IsMouseDown(b);
        // (a camera drag holds the buttons outside ImGui: piloting moves an entity all through it, and that is one step too)
        const bool cameraBusy = m_Ctx.navigation.Active() || (m_Ctx.camera && m_Ctx.camera->IsGliding());
        const bool gizmoBusy = m_Ctx.gizmo && m_Ctx.gizmo->IsUsing();
        return ImGui::GetCurrentContext()->ActiveId != 0 || buttonDown || gizmoBusy || cameraBusy;
    }

    // The models that were read in the background come into the library and the scene HERE, between two frames' edits and nowhere else.
    void Editor::BringInModels()
    {
        // Looking around is no reason to wait (somebody who flies on while a model loads would never see it), changing something is.
        const bool looking = (m_Ctx.navigation.Active() || (m_Ctx.camera && m_Ctx.camera->IsGliding())) && !m_Ctx.pilot.Active();
        const bool editing = InAGesture() && !(looking && ImGui::GetCurrentContext()->ActiveId == 0 && !(m_Ctx.gizmo && m_Ctx.gizmo->IsUsing()));
        if (!editing) CommitEdits();                        // what was done before is a step of its own (and its linked copies follow it)
        m_Ctx.handsFull = editing || ImGui::IsPopupOpen("", ImGuiPopupFlags_AnyPopupId | ImGuiPopupFlags_AnyPopupLevel);
        m_Ctx.sceneState = m_History.State();
        m_Ctx.canRedo = m_History.CanRedo();
        m_Assets.Update(m_Ctx);
        if (!editing) CommitEdits();
        // Back from another program, the Explorer for one: the files may lie elsewhere now.
        DWORD process = 0;
        GetWindowThreadProcessId(GetForegroundWindow(), &process);
        if (const bool inFront = process == GetCurrentProcessId(); inFront != std::exchange(m_WasInFront, inFront) && inFront) m_Ctx.sceneAssets.LookSoon();
        m_Ctx.sceneAssets.Update(m_Ctx, m_Assets.ShowsUsed());
        if (m_Ctx.sceneAssets.TakeNewFiles() || std::exchange(m_Ctx.filesAdded, false)) m_Assets.Rescan();                 // they show in the Content Browser
    }

    void Editor::ApplyHistory(bool undo)
    {
        if (!m_Ctx.scene) return;
        CommitEdits();                                      // an edit that is still pending belongs in the history before we step back
        m_Ctx.timeline.Rest(m_Ctx);
        if (!m_History.IsActive()) { Notify("Undo is off for this scene"); return; }
        if (undo ? !m_History.CanUndo() : !m_History.CanRedo()) return;

        std::vector<Entity> keep;                           // what the editor holds by handle: the stress-test parent, then the expanded rows
        keep.push_back(m_StressTest);
        for (Entity e : m_Hierarchy.Model().ExpandedEntities(*m_Ctx.scene)) keep.push_back(e);

        const UndoHistory::Outcome r = undo ? m_History.Undo(m_Ctx, *MakeBridge(), keep) : m_History.Redo(m_Ctx, *MakeBridge(), keep);
        for (const std::string& w : r.warnings) LogLine(std::string(undo ? "undo: " : "redo: ") + w, true);
        if (r.whole) Log::Trace("Editor", "the whole scene was made anew to " + std::string(undo ? "undo" : "redo") + " this: " + r.why);      // (right, but slow)
        if (!r.kept.empty())
        {
            m_StressTest = r.kept.front();
            for (size_t i = 1; i < r.kept.size(); ++i) m_Hierarchy.Model().SetExpanded(r.kept[i], true);
        }
        if (!r.ok) Notify(std::string(undo ? "Undo" : "Redo") + " failed: " + r.error);
        m_Ctx.editsPending = false;
        SaveMaterialFiles();
    }

    void Editor::ApplyPrefabRequests()
    {
        if (!m_Ctx.scene || !m_Ctx.prefabs.IsPending()) return;
        if (IsPlaying())                                    // the game holds the entities these would make anew, and Stop would take it all back
        {
            m_Ctx.prefabs.Drop();
            Notify("Stop the game first: prefabs are changed while editing");
            return;
        }
        CommitEdits();                                      // an edit still pending is a step of its own
        m_Ctx.timeline.Rest(m_Ctx);
        std::vector<Entity> keep;                           // (as ApplyHistory)
        keep.push_back(m_StressTest);
        for (Entity e : m_Hierarchy.Model().ExpandedEntities(*m_Ctx.scene)) keep.push_back(e);
        const PrefabTools::Outcome r = m_Ctx.prefabs.Apply(m_Ctx, keep);
        m_StressTest = r.kept.front();
        for (size_t i = 1; i < r.kept.size(); ++i) m_Hierarchy.Model().SetExpanded(r.kept[i], true);
        for (const std::string& w : r.warnings) LogLine("prefab: " + w, true);
        if (!r.message.empty()) { LogLine("prefab: " + r.message, !r.ok); Notify(r.message); }
        CommitEdits();
        if (r.newFile) m_Assets.Rescan();                   // it shows in the Content Browser
    }

    // As ApplyPrefabRequests: files that were found again ("Find file..."), or copied into the project.
    void Editor::ApplyAssetRequests()
    {
        if (!m_Ctx.scene || (!m_Ctx.sceneAssets.IsPending() && !m_Ctx.sceneAssets.HasCopies())) return;
        if (IsPlaying())
        {
            if (!m_Ctx.sceneAssets.IsPending()) return;     // (copies wait for the end of the game)
            m_Ctx.sceneAssets.Drop();
            Notify("Stop the game first: files are replaced while editing");
            return;
        }
        // Copies are ready whenever they are: not in the middle of a brush stroke, a drag or a name being typed (all of the scene is made anew), and
        // not when that would take away what can be redone.
        if (!m_Ctx.sceneAssets.IsPending() && (InAGesture() || ImGui::IsPopupOpen("", ImGuiPopupFlags_AnyPopupId | ImGuiPopupFlags_AnyPopupLevel) || m_Ctx.sceneAssets.CopiesWait(m_Ctx, m_History.CanRedo()))) return;
        CommitEdits();
        m_Ctx.timeline.Rest(m_Ctx);
        std::vector<Entity> keep;
        keep.push_back(m_StressTest);
        for (Entity e : m_Hierarchy.Model().ExpandedEntities(*m_Ctx.scene)) keep.push_back(e);
        const SceneAssets::Outcome r = m_Ctx.sceneAssets.Apply(m_Ctx, keep);
        m_StressTest = r.kept.front();
        for (size_t i = 1; i < r.kept.size(); ++i) m_Hierarchy.Model().SetExpanded(r.kept[i], true);
        for (const std::string& w : r.warnings) LogLine("files: " + w, true);
        if (!r.message.empty()) { LogLine("files: " + r.message, !r.ok); Notify(r.message); }
        CommitEdits();
    }

    // Files and folders of the project get other names, go to the Recycle Bin, or are made (AssetFileTools). Everything that is open is told (OpenNames).
    void Editor::ApplyFileRequests()
    {
        AssetFileTools& files = m_Ctx.files;
        if (!files.IsPending()) return;
        if (IsPlaying())
        {
            files.Drop();
            Notify("Stop the game first: files are changed while editing");
            return;
        }
        // Not under the hands of the user, nor of a thread that reads or copies one of them.
        if (InAGesture() || ImGui::IsPopupOpen("", ImGuiPopupFlags_AnyPopupId | ImGuiPopupFlags_AnyPopupLevel) || m_Assets.IsReading() || m_Ctx.sceneAssets.CopyingCount() > 0)
        {
            if (files.Wait() && m_Assets.IsReading()) Notify("It is done as soon as the files being read are loaded");
            return;
        }
        m_Ctx.sounds.Reset();                             // (a long sound that is listened to holds on to its file)
        if (!m_Ctx.sounds.IsSilent()) return;             // in a moment
        if (files.HasWaited()) { files.LookAgain(m_Ctx); return; }
        CommitEdits();
        m_Ctx.timeline.Rest(m_Ctx);
        if (files.IsMove() && m_Ctx.scene && !m_History.IsActive())        // (it cannot be written down whole, so nobody can say which names stand in it)
        {
            files.Drop();
            Notify("Nothing was changed: undo is off for the open scene. Open another one first");
            return;
        }
        AssetFileTools::Outcome r = files.Apply(m_Ctx);
        if (!r.renamed.Empty()) TellNames(r.renamed, &r.written, r.warnings);
        if (!r.deleted.empty())
        {
            std::vector<std::string> paths;
            for (const std::string& file : r.deleted) paths.push_back(AssetNames::FromStoredPath(file, ProjectRoot()));
            for (const std::string& path : paths) m_Ctx.models.Remove(path);        // (what is in the scene stays, under its name)
            ModelLoader::Deleted(*m_Loaded, paths);
            if (m_Prefabs) for (const std::string& file : r.deleted) m_Prefabs->Deleted(file);
            m_Ctx.sceneAssets.LookAgain();
        }
        for (const std::string& w : r.warnings) LogLine("files: " + w, true);
        if (!r.message.empty()) { LogLine("files: " + r.message, !r.ok); Notify(r.message); }
        if (!r.renamed.Empty() || !r.deleted.empty()) ReadFilesAgain();
        m_Assets.FilesChanged(m_Ctx, r);
        m_SceneBrowser.Refresh();
        m_Ctx.sceneState = m_History.State();
        CommitEdits();
    }

    bool Editor::TellNames(RenamedFiles& renamed, const std::vector<std::string>* written, std::vector<std::string>& warnings)
    {
        std::vector<Entity> keep;                           // (as ApplyHistory)
        keep.push_back(m_StressTest);
        if (m_Ctx.scene) for (Entity e : m_Hierarchy.Model().ExpandedEntities(*m_Ctx.scene)) keep.push_back(e);
        m_Views.Renamed(renamed);
        m_ViewScene = renamed.Now(m_ViewScene);
        m_Views.Save();
        const OpenNames open{ m_Ctx, m_History, m_SceneFile.get(), m_Loaded.get(), written };
        const UndoHistory::Outcome told = open.Tell(renamed, keep);
        if (!told.kept.empty())
        {
            m_StressTest = told.kept.front();
            for (size_t i = 1; i < told.kept.size(); ++i) m_Hierarchy.Model().SetExpanded(told.kept[i], true);
        }
        for (const std::string& w : told.warnings) warnings.push_back(w);
        if (!told.ok) warnings.push_back("the open scene could not take the new names: " + told.error);
        if (const std::string last = renamed.Now(m_Prefs.lastScene); last != m_Prefs.lastScene) { m_Prefs.lastScene = last; SaveEditorPrefs(m_Prefs); }
        return told.ok;
    }

    void Editor::ReadFilesAgain()
    {
        Fonts::Forget();
        if (SoundEngine::Exists()) SoundEngine::Get().Library().Refresh();
        if (Renderer::HasInstance()) Renderer::Get().ForgetSprites();
    }

    // Files the open scene uses were moved in the Explorer, or by another program, and are found by their ids (SceneAssets, AssetIds). The scene goes on with
    // their new names, as after a move in the Content Browser; there is nothing to ask, and no undo step.
    void Editor::FollowMovedFiles()
    {
        if (!m_Ctx.sceneAssets.HasMoved() || !m_Ctx.scene || !m_History.IsActive() || IsPlaying()) return;
        if (m_Ctx.files.IsPending() || InAGesture() || ImGui::IsPopupOpen("", ImGuiPopupFlags_AnyPopupId | ImGuiPopupFlags_AnyPopupLevel) || m_Assets.IsReading() || m_Ctx.sceneAssets.CopyingCount() > 0) return;
        CommitEdits();
        m_Ctx.timeline.Rest(m_Ctx);
        std::vector<std::pair<std::string, std::string>> moved = m_Ctx.sceneAssets.TakeMoved();
        const auto isThere = [&](const std::string& file) { std::error_code ec; return std::filesystem::exists(FileOps::ToPath(AssetNames::FromStoredPath(file, ProjectRoot())), ec); };
        std::erase_if(moved, [&](const auto& m) { return m_NotFollowed.count(m) || isThere(m.first) || !isThere(m.second); });
        if (moved.empty()) return;
        RenamedFiles renamed(ProjectRoot());
        for (const auto& [was, now] : moved) renamed.Add(was, now);
        std::vector<std::string> warnings;
        if (!TellNames(renamed, nullptr, warnings)) m_NotFollowed.insert(moved.begin(), moved.end());
        ReadFilesAgain();
        for (const std::string& w : warnings) LogLine("files: " + w, true);
        for (const auto& [was, now] : moved) LogLine("files: '" + was + "' is '" + now + "' now", false);
        Notify(moved.size() == 1 ? "Found again: " + moved.front().second + " (it was moved)" : std::to_string(moved.size()) + " files were moved, and are found again");
        m_Assets.Rescan();
        m_SceneBrowser.Refresh();
        m_Ctx.sceneState = m_History.State();
        CommitEdits();
    }

    void Editor::SelectAll()
    {
        if (!m_Ctx.scene) return;
        m_Ctx.selection.SetMany(SceneEditing::AllEntities(*m_Ctx.scene));
    }

    void Editor::ApplyHistoryRequests()
    {
        const bool undo = m_UndoRequested, redo = m_RedoRequested;
        m_UndoRequested = m_RedoRequested = false;
        if (undo)
        {
            // a model that was asked for last and is still loading: not wanted any more. Nothing else is undone
            m_Ctx.sceneState = m_History.State();
            const std::string cancelled = m_Assets.CancelNewest(m_Ctx);
            if (!cancelled.empty()) { Notify("Undone: " + cancelled + " will not be added"); return; }
        }
        if (undo || redo) { m_Assets.HoldPlacements(); m_Ctx.sceneAssets.HoldCopies(); }
        if (undo) ApplyHistory(true);
        else if (redo) ApplyHistory(false);
    }

    // ---------------------------------------------------------------- play mode
    void Editor::SetGameCodeError(const std::string& why)
    {
        m_GameCodeError = why;
        if (why.empty()) return;
        Log::Error("Game", "the game's own code is not in use, it failed as the editor started: " + why + ". Its components are kept in the scenes as they are.");
        Notify("The game's own code failed: " + why);
    }

    void Editor::CheckProjectCode(bool aloud)
    {
        const std::string before = std::exchange(m_Code, ProjectPrograms::Look(ProjectRoot(), ProjectPrograms::Known(), ProjectPrograms::ThisEditor())).what;
        if (!aloud || m_Code.what.empty() || m_Code.what == before) return;
        LogLine("code: " + m_Code.what + ". " + m_Code.todo, true);
        if (m_GameCodeError.empty()) Notify(m_Code.what + " (see the Console)");      // (code that failed has said something worse)
    }

    bool Editor::Play()
    {
        if (IsPlaying()) return false;
        if (!m_Ctx.scene) { Notify("Nothing to play: there is no scene"); return false; }
        m_Ctx.pilot.End(m_Ctx);                             // (the game has the scene now; the view goes back to the editor's)
        CommitEdits();                                      // the history is up to date: Stop puts back what the last step is
        m_Ctx.timeline.Rest(m_Ctx);                         // (the game starts from time 0)
        m_Ctx.device = Renderer::Get().GetDevice();

        // What the editor holds by entity handle and wants back after the scene is restored: the stress-test parent, then every
        // expanded row (the selection is PlayMode's own).
        std::vector<Entity> keep;
        keep.push_back(m_StressTest);
        for (Entity e : m_Hierarchy.Model().ExpandedEntities(*m_Ctx.scene)) keep.push_back(e);

        // The game's own code runs in this program: a bad pointer in it ends the editor. What is not saved goes to the disk first.
        if (m_SceneFile->IsModified(m_Ctx, m_History.Version(), m_History.StateNow()))
        {
            const std::string scene = m_SceneFile->Path().empty() ? std::string() : AssetNames::ToStoredPath(m_SceneFile->Path(), ProjectRoot());
            std::string why;
            if (!m_Backup.Begin(scene, [this](const std::string& folder, std::string& error) { return m_SceneFile->SaveCopy(m_Ctx, folder, error); }, why))
                LogLine("play: no copy could be made of what is not saved, a crash of the game would lose it: " + why, true);
        }

        const PlayMode::Outcome r = m_Play.Start(m_Ctx, m_Game, MakeBridge(), keep);
        for (const std::string& w : r.warnings) LogLine("play: " + w, true);
        if (!r.ok)
        {
            m_Backup.End();
            LogLine("play: " + r.error, true);
            std::string text = "Cannot play: " + (r.warnings.empty() ? r.error : r.warnings.front());
            if (r.warnings.size() > 1) text += "  (+" + std::to_string(r.warnings.size() - 1) + " more in the Content Browser's log)";
            Notify(text);
            return false;
        }

        m_Loop.Reset();
        m_Ctx.sounds.Reset();
        ScreenDrawing::Prepare(*m_Ctx.scene);
        m_Notice.clear();
        m_NoticeSeconds = 0.0f;
        SetUiEnabled(false);
        // the viewport sets these every editor frame and is not drawn while playing: the game shows everything, outlined nothing
        Renderer::Get().GetMainView().SetHighlights({});
        Renderer::Get().GetMainView().SetHidden({});
        CheckProjectCode();                                 // (it may have been changed or built since)
        if (!m_GameCodeError.empty()) LogLine("play: without the game's own code, which failed: " + m_GameCodeError, true);
        return true;
    }

    void Editor::RequestQuit()
    {
        m_PendingProject.clear();                 // a plain quit: no project to open after it
        if (IsPlaying()) Stop();                  // the question is about the edited scene, not the one being played
        m_SceneFile->Quit(m_Ctx);                 // asks first when there is something unsaved; hooks.quit closes the window
    }

    // ---------------------------------------------------------------- projects
    void Editor::SwitchProject(const std::filesystem::path& project)
    {
        const Project::Opened opened = Project::Open(project);
        if (!opened.ok) { LogLine("project: " + opened.error, true); Notify(opened.error); return; }
        if (IsPlaying()) Stop();
        m_PendingProject = opened.folder;
        m_SceneFile->Quit(m_Ctx);                 // asks about unsaved changes; when the answer lets the editor close, hooks.quit starts the new one
    }

    void Editor::Restart()
    {
        if (IsPlaying()) Stop();
        m_PendingProject = std::filesystem::current_path();
        m_SceneFile->Quit(m_Ctx);                 // (as SwitchProject; the scene that is open is the one it starts with: EditorPrefs::lastScene)
    }

    void Editor::NewProject()
    {
        const std::string folder = PlatformDialogs::PickFolder("A folder for the new project (it may be empty or hold assets already)");
        if (folder.empty()) return;
        const Project::Opened made = Project::Create(std::filesystem::u8path(folder));
        if (!made.ok) { LogLine("project: " + made.error, true); Notify("New Project: " + made.error); return; }
        LogLine("project: made '" + made.folder.generic_string() + "'", false);
        SwitchProject(made.folder);
    }

    void Editor::OpenProject()
    {
        const std::string folder = PlatformDialogs::PickFolder("The project's folder (the one with the .dxproject file)");
        if (!folder.empty()) SwitchProject(std::filesystem::u8path(folder));
    }

    void Editor::Stop()
    {
        if (!IsPlaying()) return;
        const bool elsewhere = !m_Loop.Doors().Current().empty();        // it went through a Scene door: the last picture is of another place
        m_Loop.Reset();
        m_Ctx.sounds.Reset();
        m_Loop.ShowCover(GameHost());
        const PlayMode::Outcome r = m_Play.Stop(m_Ctx, m_Game, MakeBridge());
        if (elsewhere && Renderer::HasInstance()) Renderer::Get().CutViews();
        for (const std::string& w : r.warnings) LogLine("play: " + w, true);

        // the scene has new entities (or, when it could not be restored, still the old ones): the handles the editor kept come back
        // through 'kept', in the order they were handed over
        if (!r.kept.empty())
        {
            m_StressTest = r.kept.front();
            for (size_t i = 1; i < r.kept.size(); ++i) m_Hierarchy.Model().SetExpanded(r.kept[i], true);
        }

        if (!r.ok)
        {
            LogLine("play: the scene could not be put back: " + r.error, true);
            Notify("The scene could not be put back (" + r.error + "): it keeps what the game made of it");
            m_Backup.OfferOwn();
        }
        else if (!r.warnings.empty())
            Notify("Scene put back with " + std::to_string(r.warnings.size()) + (r.warnings.size() == 1 ? " warning" : " warnings") + " (see the import log in the Content Browser)");
        if (r.ok) m_Backup.End();
        if (Renderer::HasInstance()) Renderer::Get().RequestReflectionProbes();      // they may have been taken while it was played: doors open, crates fallen

        SetUiEnabled(true);
    }

    void Editor::Update(float realSeconds)
    {
        m_Loop.BeginFrame(realSeconds);
        if (!IsPlaying() || !m_Game || !m_Ctx.scene) return;
        const GameLoop::Outcome outcome = m_Loop.Play(*m_Ctx.scene, *m_Game, GameHost());
        if (outcome == GameLoop::Outcome::GoesOn) return;
        if (outcome == GameLoop::Outcome::Quit)
        {
            Stop();
            Notify("The game was ended by its Quit button");
            return;
        }

        // a system threw: the game has stopped itself. End the session, so the scene is back and the error is not lost.
        const std::string why = m_Game->LastError();
        LogLine("play: the game stopped: " + why, true);
        Stop();
        Notify("Play stopped: " + why);
    }

    void Editor::Advance()
    {
        if (!m_Ctx.scene) return;
        m_Loop.World().SetShapingGround(m_Ctx.Modes().ShapingGround());         // (rocks, plants and water wait while a brush reshapes the ground)
        m_Loop.Advance(*m_Ctx.scene, GameHost());
    }

    void Editor::Show(const std::shared_ptr<Camera>& camera)
    {
        if (SoundEngine::Exists()) SoundEngine::Get().Mixer().SetVolume(m_Ctx.soundMuted ? 0.0f : m_Ctx.soundVolume);
        if (IsPlaying() && m_Ctx.scene && camera)
        {
            m_Ctx.sounds.mix = m_Volumes.Of(ProjectRoot());
            m_Loop.Show(*m_Ctx.scene, GameHost(), *camera);
            return;
        }
        m_Ctx.sounds.Idle(m_Loop.Clock().Real());
        if (m_Ctx.scene && Renderer::HasInstance()) m_Ctx.screenRects.Show(m_Ctx, Renderer::Get().GetMainView(), m_Viewport.TargetSize());
    }

    GameLoop::Host Editor::GameHost()
    {
        GameLoop::Host host;
        if (Application::HasInstance()) host.window = &Application::Get().GetWindow();
        if (Renderer::HasInstance()) host.renderer = &Renderer::Get();
        host.sounds = &m_Ctx.sounds;
        host.sky = &m_EnvironmentSync;
        host.bridge = [this] { return MakeBridge(); };
        host.log = [this](const std::string& line, bool warning) { LogLine("play: " + line, warning); };
        // back in the scene that is being edited: as it was when Play was pressed, saved or not
        host.text = [this](const std::string& scene, std::string& text, bool& snapshot)
        {
            if (m_SceneFile->Path().empty() || !ProjectScenes::SamePath(AssetNames::FromStoredPath(scene, ProjectRoot()), m_SceneFile->Path())) return false;
            text = m_Play.EditedScene();
            snapshot = true;
            return !text.empty();
        };
        host.changed = [this] { m_Play.SceneChanged(m_Ctx); };
        host.loadingPicture = [this]() -> std::shared_ptr<RHI::ITexture>        // the built game's (Build Game)
        {
            const Project::Opened project = Project::Open(ProjectRoot());
            if (!project.ok || project.info.game.loadingPicture.empty()) return nullptr;
            return ImageLoader::LoadTexture2D(*Renderer::Get().GetDevice(), AssetNames::FromStoredPath(project.info.game.loadingPicture, ProjectRoot()), TextureColorSpace::Linear);
        };
        return host;
    }

    void Editor::SetUiEnabled(bool enabled)
    {
        if (m_Enabled == enabled) return;
        m_Enabled = enabled;
        m_Ctx.viewportHovered = m_Ctx.viewportFocused = false;
        if (!m_Enabled)
        {
            Renderer::Get().SetSceneTargetSize(0, 0);                       // back into the window
            ImGuiLayer::Get().SetBlockMouseEvents(true);
            m_PlayHint = 4.0f;
        }
        ApplyCameraMode();
    }

    // Editor on: the camera's aspect is the panel's. Off: it is the window's again.
    void Editor::ApplyCameraMode()
    {
        if (!m_Ctx.camera) return;
        float aspect = 0.0f;
        if (m_Enabled)
        {
            const ViewportMath::Size size = m_Viewport.TargetSize();
            if (size.width > 0 && size.height > 0) aspect = ViewportMath::AspectRatio(size.width, size.height);
        }
        else if (Application::HasInstance())
        {
            const Window& w = Application::Get().GetWindow();
            if (w.GetWidth() > 0 && w.GetHeight() > 0) aspect = static_cast<float>(w.GetWidth()) / static_cast<float>(w.GetHeight());
        }
        if (aspect > 0.0f) m_Ctx.camera->GetCamera()->SetAspectRatio(aspect);
    }

    // ---- the editor camera ------------------------------------------------------------------------------------------------------

    bool Editor::BeginCameraDrag(int button, bool alt)
    {
        if (!m_Ctx.camera) return false;
        if (IsPlaying() && m_Play.ViewEntity(m_Ctx).IsValid()) return false;        // the game's camera is shown: the mouse is the game's
        const ViewportNavigation::Drag drag = ViewportNavigation::DragFor(button, alt);
        if (drag == ViewportNavigation::Drag::None) return false;
        if (!m_Enabled && drag != ViewportNavigation::Drag::Fly) return false;      // the full-window scene (playing): fly only
        if (m_Enabled && !m_Ctx.viewportHovered) return false;
        if (drag == ViewportNavigation::Drag::Orbit) m_Ctx.camera->SetPivot(m_Viewport.OrbitPivot(m_Ctx));
        m_Ctx.navigation.Begin(drag, Seconds());
        return true;
    }

    void Editor::EndCameraDrag()
    {
        // While the camera held the mouse the pointer was parked in the window's centre, and that is the last place ImGui saw it:
        // the window has just put it back where the button went down. Tell ImGui at once, or the menu (and the hover) would open
        // at the centre until the mouse moves.
        float x = 0.0f, y = 0.0f;
        bool known = false;
        if (Application::HasInstance())
        {
            POINT p{};
            if (GetCursorPos(&p) && ScreenToClient(Application::Get().GetWindow().GetHwnd(), &p))
            {
                x = static_cast<float>(p.x);
                y = static_cast<float>(p.y);
                known = true;
                if (ImGui::GetCurrentContext()) ImGui::GetIO().AddMousePosEvent(x, y);
            }
        }
        if (m_Ctx.navigation.End(Seconds()) && m_Enabled)                              // a right click: the viewport's menu, where it was clicked
        {
            m_Ctx.openViewportMenu = true;
            m_Ctx.viewportMenuAt = known ? DirectX::XMFLOAT2(x, y) : DirectX::XMFLOAT2(-1.0f, -1.0f);
        }
    }

    double Editor::Seconds()
    {
        using namespace std::chrono;
        return duration<double>(steady_clock::now().time_since_epoch()).count();
    }

    void Editor::UpdateCamera(float dt)
    {
        if (!m_Ctx.camera) return;
        ApplyCameraMode();                                              // the picture's shape (the panel's, or the window's while playing)
        // the window let the cursor go some other way (another window took the focus): the drag is over, no menu
        if (m_Ctx.navigation.Active() && Application::HasInstance() && !Application::Get().GetWindow().IsCursorCaptured())
            m_Ctx.navigation.Cancel();

        EditorCamera::FlyKeys keys;
        if (m_Ctx.navigation.Current() == ViewportNavigation::Drag::Fly && Input::HasInstance())
        {
            const auto down = [](int key) { return Input::IsKeyPressed(key) ? 1.0f : 0.0f; };
            keys.forward = down('W') - down('S');
            keys.right = down('D') - down('A');
            keys.up = down('E') - down('Q');                            // Q down, E up (as Unreal and Unity)
            keys.fast = Input::IsKeyPressed(VK_SHIFT);
        }
        float height = m_Viewport.ImageRect().height;
        if ((!m_Enabled || height < 1.0f) && Application::HasInstance()) height = static_cast<float>(Application::Get().GetWindow().GetHeight());
        m_Ctx.navigation.Apply(*m_Ctx.camera, keys, dt, height);
        m_Ctx.camera->Update(dt);                                       // a glide (F) in progress
        if (!IsPlaying()) m_Ctx.pilot.Update(m_Ctx);                   // piloting: the entity goes where the view went
    }

    bool Editor::IsFlying() const
    {
        return m_Ctx.navigation.Active();
    }

    bool Editor::AcceptsGameInput() const
    {
        if (!m_Enabled) return true;
        return m_Ctx.viewportFocused && !ImGuiLayer::Get().WantsTextInput();
    }

    bool Editor::OnEvent(Event& e)
    {
        if (e.GetEventType() == EventType::FilesDropped)                // from the Explorer: over the viewport they also come into the scene
        {
            const FilesDroppedEvent& drop = static_cast<const FilesDroppedEvent&>(e);
            const auto over = m_Viewport.ImageRect();
            const float x = static_cast<float>(drop.GetX()), y = static_cast<float>(drop.GetY());
            if (IsPlaying()) m_Ctx.notice = "Stop the game first: files are imported while editing";
            else m_Assets.ImportFiles(drop.GetPaths(), x >= over.x && y >= over.y && x < over.x + over.width && y < over.y + over.height);
            return true;
        }
        if (IsPlaying()) m_Loop.OnEvent(e);                             // the game's keys and mouse, its menus and buttons (it only reads)
        if (!m_Ctx.camera || !m_Ctx.navigation.Active()) return false;
        if (e.GetEventType() == EventType::MouseMoved)
        {
            // the cursor is captured: the window sends how far the mouse moved (several times a frame, or not at all)
            auto& moved = static_cast<MouseMovedEvent&>(e);
            if (!moved.GetIsCaptured()) return false;
            m_Ctx.navigation.AddMouse(static_cast<float>(moved.GetX()), static_cast<float>(moved.GetY()));
            return false;                                               // (the game's input may read it too: playing from the editor's view)
        }
        if (e.GetEventType() != EventType::MouseScrolled || m_Ctx.navigation.Current() != ViewportNavigation::Drag::Fly) return false;

        const auto& scroll = static_cast<MouseScrolledEvent&>(e);
        const float speed = ViewportMath::AdjustFlySpeed(m_Ctx.camera->GetMoveSpeed(), scroll.GetYOffset());
        m_Ctx.camera->SetMoveSpeed(speed);
        m_Prefs.flySpeed = speed;
        SaveEditorPrefs(m_Prefs);
        e.Handled = true;
        return true;
    }

    void Editor::SetUiScale(float scale)
    {
        m_Prefs.uiScale = scale;
        EditorTheme::Apply(scale);
        SaveEditorPrefs(m_Prefs);
    }

    void Editor::ToggleStressTest()
    {
        if (!m_Ctx.scene) return;
        if (m_StressTest.IsValid())
        {
            m_Ctx.scene->DestroyEntity(m_StressTest);       // the lights go with their parent
            m_StressTest = Entity();
        }
        else
            m_StressTest = SceneEditing::AddStressLights(*m_Ctx.scene, 1000);
        m_Ctx.MarkEdited();
    }

    void Editor::OnImGui()
    {
        ImGuiLayer& ui = ImGuiLayer::Get();
        if (!ui.IsActive()) return;                     // no UI backend (not D3D11): the scene simply stays in the window

        if (!m_ThemeApplied)
        {
            m_ThemeApplied = true;
            EditorTheme::Apply(m_Prefs.uiScale);
        }

        { DX_CPU_SCOPE("Shader watch"); WatchShaders(); }
        m_BuildGame.Update();
        m_CodeTools.Update();
        m_Backup.Update(Seconds());
        if (m_CodeTools.IsBuilding() && !IsPlaying())
        {
            // Hundreds of pictures a second take from the compiler what it needs: a build beside them took twice as long
            constexpr double kFrame = 1.0 / 30.0;
            if (const double left = kFrame - (Seconds() - m_FrameStart); left > 0.0 && left <= kFrame) Sleep(static_cast<DWORD>(left * 1000.0));
        }
        m_FrameStart = Seconds();
        LoadingBar::Draw();                             // work under way in the background (also while playing)
        {
            // what is solid, over the next picture: also while playing (a selection only counts in the editor)
            DX_CPU_SCOPE("Collision shapes");
            const bool wanted = m_Ctx.scene && (m_Ctx.showCollision || (m_Enabled && m_Ctx.selection.Has()));
            const std::shared_ptr<Camera> eye = wanted ? ViewCamera() : nullptr;
            const DirectX::XMFLOAT3 at = eye ? eye->GetPositionFloat3() : DirectX::XMFLOAT3{};
            Renderer::Get().GetMainView().SetLines(wanted ? CollisionView::Collect(*m_Ctx.scene, m_Ctx.selection, m_Ctx.showCollision, IsPlaying(), eye ? &at : nullptr) : std::vector<DrawnLines>{});
        }

        // V-Sync, anti-aliasing and what water mirrors are renderer settings the panel changes directly: the saved choice is applied once, then the renderer
        // leads and a change is saved (also while playing, where the panel is hidden but a key may change it)
        if (!m_VSyncApplied)
        {
            m_VSyncApplied = true;
            Renderer::Get().SetVSync(m_Prefs.vsync);
            RenderEnvironment environment = Renderer::Get().GetEnvironment();
            environment.antiAliasing = m_Prefs.antiAliasing;
            environment.shading.waterMirrorSteps = m_Prefs.waterMirrorSteps;
            Renderer::Get().SetEnvironment(environment);
        }
        else if (Renderer::Get().IsVSyncEnabled() != m_Prefs.vsync)
        {
            m_Prefs.vsync = Renderer::Get().IsVSyncEnabled();
            SaveEditorPrefs(m_Prefs);
        }
        else if (const AntiAliasingSettings now = Renderer::Get().GetEnvironment().antiAliasing; now != m_Prefs.antiAliasing && !ImGui::IsAnyItemActive())
        {
            m_Prefs.antiAliasing = now;                      // (not at every step of a slider that is being dragged)
            SaveEditorPrefs(m_Prefs);
        }
        else if (const int steps = Renderer::Get().GetEnvironment().shading.waterMirrorSteps; steps != m_Prefs.waterMirrorSteps)
        {
            m_Prefs.waterMirrorSteps = steps;
            SaveEditorPrefs(m_Prefs);
        }

        if (!m_Enabled)
        {
            DrawPlayHint();
            return;
        }

        m_Ctx.flying = IsFlying();
        m_Ctx.device = Renderer::Get().GetDevice();
        if (!m_Ctx.buildTerrain)
        {
            // terrain is built through the same bridge a scene load uses, so a heightmap path means the same thing in both
            m_Ctx.projectRoot = ProjectRoot();
            m_Ctx.buildTerrain = [this](const TerrainSettings& settings) { return MakeBridge()->BuildTerrain(settings); };
            m_Ctx.loadModel = [this](const std::string& path) { return MakeBridge()->ResolveModel(path); };
            m_Ctx.whenLoaded = [this](const std::string& path, EditorContext::ModelReady then, std::function<bool()> wanted) { m_Assets.WhenLoaded(AssetNames::FromStoredPath(path, ProjectRoot()), std::move(then), std::move(wanted)); };
            m_Ctx.makeBridge = [this] { return MakeBridge(); };
            m_Ctx.sceneText = [this] { return m_History.Text(); };
            // Two readers: a model that is ready on the disk does not wait behind one that is imported for the first time. All loaders share what
            // they have loaded (m_Loaded). The device is handed over now: the threads must not ask this editor for it.
            const auto reader = [device = m_Ctx.device, loaded = m_Loaded] { return MakeModelLoaderFunction([device] { return device; }, loaded); };
            m_Assets.Importer().LoadInBackground({ reader(), reader() });
        }

        if (!m_HistoryStarted) { DX_CPU_SCOPE("Start history"); StartHistory(); }              // first frame, or the scene was replaced by New / Open
        { DX_CPU_SCOPE("Undo requests"); ApplyHistoryRequests(); }                             // before anything is drawn: undo replaces the scene's contents
        { DX_CPU_SCOPE("Prefab requests"); ApplyPrefabRequests(); }
        { DX_CPU_SCOPE("Files found again"); ApplyAssetRequests(); }
        { DX_CPU_SCOPE("Files moved or deleted"); ApplyFileRequests(); FollowMovedFiles(); }
        { DX_CPU_SCOPE("Models that arrived"); BringInModels(); }                              // also while the Content Browser is hidden

        { DX_CPU_SCOPE("Timeline (what is seen)"); m_Ctx.timeline.Update(m_Ctx, m_ShowTimeline && m_Timeline.IsSeen(), ImGui::GetIO().DeltaTime); }

        // The order matters: the bars first (each one shrinks the area left), then the dock space inside what is left.
        { DX_CPU_SCOPE("Main menu"); DrawMainMenu(); }
        bool playPressed = false;
        { DX_CPU_SCOPE("Toolbar"); playPressed = EditorChrome::DrawToolbar(m_Ctx).playPressed; }
        if (playPressed && Play())
        {
            DrawPlayHint();                              // the scene fills the window from here: no panels this frame
            return;
        }

        if (!m_Ctx.notice.empty()) { Notify(m_Ctx.notice); m_Ctx.notice.clear(); }
        if (m_NoticeSeconds > 0.0f) m_NoticeSeconds -= std::min(ImGui::GetIO().DeltaTime, 0.1f);      // (a frame that loads for seconds does not use it up unseen)
        const char* hint = m_NoticeSeconds > 0.0f ? m_Notice.c_str()
                         : m_Ctx.flying          ? "W A S D  move      Q E  down / up      Shift  faster      wheel  speed"
                         : m_Ctx.viewportHovered ? "Right drag + W A S D  fly      Alt + drag  orbit      Middle  pan      Wheel  zoom      F  frame"
                                                 : "";
        { DX_CPU_SCOPE("Status bar"); EditorChrome::DrawStatusBar(m_Ctx, hint); }
        { DX_CPU_SCOPE("Dock space"); DrawDockspace(); }
        m_Offers.Draw();

        // file shortcuts work anywhere in the editor except while a text field is being edited
        {
            const ImGuiIO& io = ImGui::GetIO();
            if (io.KeyCtrl && !ui.WantsTextInput())
            {
                if (ImGui::IsKeyPressed(ImGuiKey_S, false)) { if (io.KeyShift) m_SceneFile->SaveAs(m_Ctx); else m_SceneFile->Save(m_Ctx); }
                else if (ImGui::IsKeyPressed(ImGuiKey_O, false)) m_SceneBrowser.ShowOpenDialog();
                else if (ImGui::IsKeyPressed(ImGuiKey_N, false)) m_SceneFile->New(m_Ctx);
                else if (ImGui::IsKeyPressed(ImGuiKey_B, false)) m_CodeTools.Build();
                else if (ImGui::IsKeyPressed(ImGuiKey_Z, false)) { if (io.KeyShift) RequestRedo(); else RequestUndo(); }
                else if (ImGui::IsKeyPressed(ImGuiKey_Y, false)) RequestRedo();
                else if (ImGui::IsKeyPressed(ImGuiKey_A, false)) { if (!m_Assets.HasKeyboard() && !m_Timeline.HasKeyboard()) SelectAll(); }      // (the Content Browser: its tiles; the Timeline: its keys)
                else if (io.KeyShift && ImGui::IsKeyPressed(ImGuiKey_F, false) && !IsPlaying()) ViewAlignment::AlignSelectionToView(m_Ctx);
                else if (io.KeyShift && ImGui::IsKeyPressed(ImGuiKey_P, false) && !IsPlaying()) ViewAlignment::TogglePilot(m_Ctx);
            }
        }
        { DX_CPU_SCOPE("Scene file"); m_SceneFile->OnImGui(m_Ctx); }                       // the "unsaved changes" question, while one is pending
        m_BuildGame.OnImGui();
        m_Layers.OnImGui(ProjectRoot(), m_Ctx.scene, IsPlaying(), m_Ctx.showPhysicsLayers, [this](const std::string& line) { LogLine(line, true); });
        m_Ctx.layers = Layers();
        m_Volumes.OnImGui(ProjectRoot(), m_Ctx.showSoundVolumes, [this](const std::string& line) { LogLine(line, true); });
        { DX_CPU_SCOPE("Collision costs"); m_CollisionCosts.OnImGui(m_Ctx, m_ShowCollisionCosts); }
        { DX_CPU_SCOPE("Scene dialogs"); m_SceneBrowser.DrawDialogs(); }                      // Save Scene / Open Scene / Rename / Delete, while one is open

        m_Ctx.prefabs.DrawDialog(m_Ctx);
        m_Ctx.files.DrawDialog(m_Ctx);
        { DX_CPU_SCOPE("Hierarchy"); m_Hierarchy.OnImGui(m_Ctx, &m_ShowHierarchy); }
        { DX_CPU_SCOPE("Inspector"); m_Inspector.OnImGui(m_Ctx, &m_ShowInspector); }
        { DX_CPU_SCOPE("Viewport (gizmos, picking, camera preview)"); m_Viewport.OnImGui(m_Ctx, &m_ShowViewport); }
        { DX_CPU_SCOPE("Second view"); m_SecondView.OnImGui(m_Ctx, &m_ShowSecondView); }
        { DX_CPU_SCOPE("Environment"); if (RendererPanel::DrawEnvironment(m_Ctx.scene, &m_EnvironmentSync, &m_ShowEnvironment)) m_Ctx.MarkEdited(); }
        { DX_CPU_SCOPE("Tools (active mode)"); m_Ctx.Modes().DrawWindow(m_Ctx, &m_ShowTools); }                 // the active mode's tools (they mark their edits themselves)
        { DX_CPU_SCOPE("Renderer panel"); RendererPanel::OnImGui(&m_ShowRenderer, m_Ctx.camera.get()); }
        { DX_CPU_SCOPE("Statistics"); RendererPanel::Statistics(&m_ShowStatistics); }
        if (m_Ctx.camera && m_Ctx.camera->GetMoveSpeed() != m_Prefs.flySpeed && !ImGui::IsAnyItemActive())
        {
            m_Prefs.flySpeed = m_Ctx.camera->GetMoveSpeed();       // set from the panel: remembered like the wheel's
            SaveEditorPrefs(m_Prefs);
        }
        const TerrainBrush& brush = m_Ctx.Modes().Brush();
        if ((brush.radius != m_Prefs.brushSize || brush.strength != m_Prefs.brushStrength || brush.hardness != m_Prefs.brushFalloff)
            && !ImGui::IsAnyItemActive() && !ImGui::IsMouseDown(ImGuiMouseButton_Left))
        {
            m_Prefs.brushSize = brush.radius;                       // remembered once a drag of the sliders has ended
            m_Prefs.brushStrength = brush.strength;
            m_Prefs.brushFalloff = brush.hardness;
            SaveEditorPrefs(m_Prefs);
        }
        const int icons = (m_Ctx.icons.lights ? 1 : 0) | (m_Ctx.icons.cameras ? 2 : 0) | (m_Ctx.icons.particles ? 4 : 0);
        if ((m_Ctx.showBounds != m_Prefs.showBounds || m_Ctx.outline.width != m_Prefs.outlineWidth || icons != m_Prefs.showIcons
             || m_Ctx.showCollision != m_Prefs.showCollision || m_Ctx.solidWhenPlaced != m_Prefs.solidWhenPlaced
             || m_Ctx.icons.triggers != m_Prefs.triggerIcons || m_Ctx.cameraPreview != m_Prefs.cameraPreview || m_Ctx.screenRects.visible != m_Prefs.showScreen
             || m_Ctx.icons.sounds != m_Prefs.soundIcons || m_Ctx.icons.paths != m_Prefs.pathIcons || m_Ctx.soundMuted != m_Prefs.soundMuted || m_Ctx.soundVolume != m_Prefs.soundVolume) && !ImGui::IsAnyItemActive())
        {
            m_Prefs.showIcons = icons;
            m_Prefs.triggerIcons = m_Ctx.icons.triggers;
            m_Prefs.cameraPreview = m_Ctx.cameraPreview;
            m_Prefs.showScreen = m_Ctx.screenRects.visible;
            m_Prefs.soundIcons = m_Ctx.icons.sounds;
            m_Prefs.pathIcons = m_Ctx.icons.paths;
            m_Prefs.soundMuted = m_Ctx.soundMuted;
            m_Prefs.soundVolume = m_Ctx.soundVolume;
            m_Prefs.showCollision = m_Ctx.showCollision;
            m_Prefs.solidWhenPlaced = m_Ctx.solidWhenPlaced;
            m_Prefs.showBounds = m_Ctx.showBounds;                 // the viewport's Show menu, remembered once a drag has ended
            m_Prefs.outlineWidth = m_Ctx.outline.width;
            SaveEditorPrefs(m_Prefs);
        }
        {
            DX_CPU_SCOPE("Content Browser");
            if (m_Assets.TakeShowRequest()) m_ShowAssets = true;  // an asset field's "show in the Content Browser"
            m_Assets.OnImGui(m_Ctx, &m_ShowAssets);
        }
        if (m_ShowScenes)
        {
            // a layout saved before the Scenes window existed: it joins the Hierarchy's tabs rather than floating
            if (const ImGuiWindow* hierarchy = ImGui::FindWindowByName("Hierarchy"); hierarchy && hierarchy->DockId != 0)
                ImGui::SetNextWindowDockID(hierarchy->DockId, ImGuiCond_FirstUseEver);
            DX_CPU_SCOPE("Scenes");
            m_SceneBrowser.OnImGui(&m_ShowScenes);
        }
        { DX_CPU_SCOPE("Console"); m_Console.Update(); }                                        // the Log since last frame, also while the window is closed
        if (ImGuiWindow* assets = ImGui::FindWindowByName(AssetsPanel::kWindowTitle); assets && assets->DockId)
            ImGui::SetNextWindowDockID(assets->DockId, ImGuiCond_FirstUseEver);   // a layout saved before the Console existed: a tab beside the browser
        if (std::exchange(m_FocusConsole, false))
        {
            const ImGuiWindow* window = ImGui::FindWindowByName(ConsolePanel::kWindowTitle);
            if (window && window->DockNode && window->DockNode->TabBar) window->DockNode->TabBar->NextSelectedTabId = window->TabId;
            else ImGui::SetNextWindowFocus();
        }
        { DX_CPU_SCOPE("Console"); m_Console.OnImGui(&m_ShowConsole); }
        {
            DX_CPU_SCOPE("Animation");
            // under the viewport, where the character is seen while its states are tried; asked for by a button it comes to the front
            const ImGuiWindow* window = ImGui::FindWindowByName(AnimationStatesPanel::kWindowTitle);
            if (AnimationStatesPanel::TakeShowRequest())
            {
                m_ShowAnimation = true;
                if (window && window->DockNode && window->DockNode->TabBar) window->DockNode->TabBar->NextSelectedTabId = window->TabId;
                else ImGui::SetNextWindowFocus();
            }
            if (ImGuiWindow* assets = ImGui::FindWindowByName(AssetsPanel::kWindowTitle); assets && assets->DockId)
                ImGui::SetNextWindowDockID(assets->DockId, ImGuiCond_FirstUseEver);
            else
                ImGui::SetNextWindowSize(ImVec2(900.0f * EditorTheme::Scale(), 420.0f * EditorTheme::Scale()), ImGuiCond_FirstUseEver);
            m_Animation.OnImGui(m_Ctx, &m_ShowAnimation);
        }
        {
            DX_CPU_SCOPE("Timeline");
            const ImGuiWindow* window = ImGui::FindWindowByName(TimelinePanel::kWindowTitle);
            if (TimelinePanel::TakeShowRequest())
            {
                m_ShowTimeline = true;
                if (window && window->DockNode && window->DockNode->TabBar) window->DockNode->TabBar->NextSelectedTabId = window->TabId;
                else ImGui::SetNextWindowFocus();
            }
            if (ImGuiWindow* assets = ImGui::FindWindowByName(AssetsPanel::kWindowTitle); assets && assets->DockId)
                ImGui::SetNextWindowDockID(assets->DockId, ImGuiCond_FirstUseEver);
            else
                ImGui::SetNextWindowSize(ImVec2(1000.0f * EditorTheme::Scale(), 320.0f * EditorTheme::Scale()), ImGuiCond_FirstUseEver);
            m_Timeline.OnImGui(m_Ctx, &m_ShowTimeline);
        }
        {
            DX_CPU_SCOPE("Material graph");
            const ImGuiWindow* window = ImGui::FindWindowByName(MaterialGraphPanel::kWindowTitle);
            if (MaterialGraphPanel::ShowRequested())
            {
                m_ShowMaterialGraph = true;
                if (window && window->DockNode && window->DockNode->TabBar) window->DockNode->TabBar->NextSelectedTabId = window->TabId;
                else ImGui::SetNextWindowFocus();
            }
            if (ImGuiWindow* assets = ImGui::FindWindowByName(AssetsPanel::kWindowTitle); assets && assets->DockId)
                ImGui::SetNextWindowDockID(assets->DockId, ImGuiCond_FirstUseEver);
            else
                ImGui::SetNextWindowSize(ImVec2(1000.0f * EditorTheme::Scale(), 480.0f * EditorTheme::Scale()), ImGuiCond_FirstUseEver);
            m_MaterialGraph.OnImGui(m_Ctx, &m_ShowMaterialGraph);
        }
        DrawShortcutsWindow();

        // Over the scene picture the mouse belongs to the scene (picking, cursor capture); everywhere else to the panels.
        ui.SetBlockMouseEvents(!m_Ctx.viewportHovered);

        if (m_FocusInspector > 0 && --m_FocusInspector == 0) { ImGui::SetWindowFocus(AssetsPanel::kWindowTitle); ImGui::SetWindowFocus("Inspector"); }

        { DX_CPU_SCOPE("Undo tracking"); TrackEdits(); }                                      // last: every panel has had its say about this frame's edits
    }

    void Editor::DrawPlayHint()
    {
        if (m_PlayHint <= 0.0f) return;
        m_PlayHint -= ImGui::GetIO().DeltaTime;

        std::string text = "Playing   -   F1 stops and puts the scene back      click: look with the mouse   Esc: let it go";
        if (const size_t waiting = m_Assets.WaitingForScene())
            text += "\n" + std::to_string(waiting) + (waiting == 1 ? " model is" : " models are") + " still loading: added when you stop";
        if (!m_GameCodeError.empty()) text += "\nWithout the game's own code: it failed as the editor started (see the Console)";
        else if (!m_Code.what.empty()) text += "\n" + m_Code.what;
        const ImVec2 size = ImGui::CalcTextSize(text.c_str());
        const float pad = 10.0f * EditorTheme::Scale();
        const ImVec2 display = ImGui::GetIO().DisplaySize;
        const ImVec2 min((display.x - size.x) * 0.5f - pad, 16.0f);
        const ImVec2 max(min.x + size.x + pad * 2.0f, min.y + size.y + pad);
        const float fade = std::min(1.0f, m_PlayHint);                    // fades out over the last second
        ImDrawList* dl = ImGui::GetForegroundDrawList();
        dl->AddRectFilled(min, max, IM_COL32(12, 14, 20, static_cast<int>(210 * fade)), 6.0f);
        dl->AddText(ImVec2(min.x + pad, min.y + pad * 0.5f), IM_COL32(235, 237, 242, static_cast<int>(255 * fade)), text.c_str());
    }

    void Editor::DrawMainMenu()
    {
        if (!ImGui::BeginMainMenuBar()) return;
        const bool hasSelection = m_Ctx.selection.Has();
        Scene* scene = m_Ctx.scene;

        if (ImGui::BeginMenu("File"))
        {
            if (ImGui::MenuItem("New Project..."))
                NewProject();
            if (ImGui::MenuItem("Open Project..."))
                OpenProject();
            if (ImGui::BeginMenu("Recent Projects"))
            {
                const std::vector<std::filesystem::path> recent = ProjectStartup::LoadRecent(ProjectStartup::RecentFile());
                bool any = false;
                for (const std::filesystem::path& folder : recent)
                {
                    if (folder == ProjectStartup::Current()) continue;     // the one that is open
                    any = true;
                    const std::string label = folder.filename().string() + "   " + folder.parent_path().generic_string();
                    if (ImGui::MenuItem(label.c_str())) SwitchProject(folder);
                }
                if (!any) ImGui::MenuItem("(none yet)", nullptr, false, false);
                ImGui::EndMenu();
            }
            ImGui::Separator();
            if (ImGui::MenuItem("New Scene", "Ctrl+N", false, scene != nullptr))
                m_SceneFile->New(m_Ctx);
            if (ImGui::MenuItem("Open Scene...", "Ctrl+O", false, scene != nullptr))
                m_SceneBrowser.ShowOpenDialog();
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("The project's scenes; \"Elsewhere...\" in the dialog opens a file outside it");
            ImGui::Separator();
            if (ImGui::MenuItem("Save", "Ctrl+S", false, scene != nullptr))
                m_SceneFile->Save(m_Ctx);
            if (ImGui::MenuItem("Save As...", "Ctrl+Shift+S", false, scene != nullptr))
                m_SceneFile->SaveAs(m_Ctx);
            ImGui::Separator();
            if (ImGui::MenuItem("Import Model..."))
                m_Assets.PickAndImport();
            ImGui::Separator();
            if (ImGui::MenuItem("Build Game...", nullptr, false, scene != nullptr))
                BuildGame();
            if (ImGui::IsItemHovered())
                ImGui::SetTooltip("A folder that runs without the editor: the game, its scenes and every file they use");
            ImGui::Separator();
            if (ImGui::MenuItem("Exit", "Esc"))
                RequestQuit();
            ImGui::EndMenu();
        }
        if (ImGui::BeginMenu("Edit"))
        {
            if (ImGui::MenuItem("Undo", "Ctrl+Z", false, m_History.CanUndo() || m_Assets.WaitingForScene() > 0)) RequestUndo();
            if (ImGui::MenuItem("Redo", "Ctrl+Y", false, m_History.CanRedo())) RequestRedo();
            ImGui::Separator();
            if (ImGui::MenuItem("Rename", "F2", false, hasSelection))
                m_Hierarchy.BeginRename(m_Ctx.selection.Get());
            if (ImGui::MenuItem("Duplicate", "Ctrl+D", false, hasSelection && scene && SceneEditing::CanDuplicateAny(*scene, m_Ctx.selection.All())))
            {
                if (!m_Ctx.hand.Duplicate(m_Ctx))            // (the scattered thing that is chosen, when one is)
                {
                    const std::vector<Entity> copies = SceneEditing::DuplicateEntities(*scene, m_Ctx.selection.All());
                    if (!copies.empty()) { m_Ctx.selection.SetMany(copies); m_Ctx.revealSelection = true; }
                }
                m_Ctx.MarkEdited();
            }
            if (ImGui::MenuItem("Duplicate linked", "Shift+D", false, hasSelection && scene && SceneEditing::CanDuplicateLinkedAny(*scene, m_Ctx.selection.All())))
            {
                m_Ctx.MarkEdited();
                const std::vector<Entity> copies = SceneEditing::DuplicateLinkedEntities(*scene, m_Ctx.selection.All());
                if (!copies.empty()) { m_Ctx.selection.SetMany(copies); m_Ctx.revealSelection = true; }
            }
            if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
                ImGui::SetTooltip("A linked copy: the same object in another place. Change the mesh, the materials or the rock of\n"
                                  "one and every linked copy changes too; where each one is stays its own.\n"
                                  "A terrain, water and the sky cannot be linked.");
            const bool linked = hasSelection && scene && SceneEditing::AnyLinked(*scene, m_Ctx.selection.All());
            if (ImGui::MenuItem("Select linked", nullptr, false, linked))
                m_Ctx.selection.SetMany(SceneEditing::LinkedEntities(*scene, m_Ctx.selection.All()));
            if (ImGui::MenuItem("Unlink", nullptr, false, linked))
            {
                SceneEditing::UnlinkEntities(*scene, m_Ctx.selection.All());
                m_Ctx.MarkEdited();
            }
            if (hasSelection && scene) m_Ctx.prefabs.DrawMenuItems(m_Ctx, m_Ctx.selection.All());
            if (ImGui::MenuItem("Delete", "Del", false, hasSelection && scene))
            {
                if (!m_Ctx.hand.Delete(m_Ctx)) SceneEditing::DestroyEntities(*scene, m_Ctx.selection.All(), m_Ctx.device);
                m_Ctx.MarkEdited();
            }
            if (ImGui::MenuItem("Drop to ground", "End", false, hasSelection && scene))
                ViewportPanel::DropToGround(m_Ctx);
            if (ImGui::IsItemHovered())
                ImGui::SetTooltip("What is selected falls straight down onto what is under it: the ground, a rock, another object.\n"
                                  "The lowest falls first, so a pile settles. With Align (toolbar) it is also turned to the slope.");
            if (ImGui::MenuItem("Drop to rest", "Shift+End", false, hasSelection && scene))
                ViewportPanel::DropSelectionToRest(m_Ctx);
            if (ImGui::IsItemHovered())
                ImGui::SetTooltip("What is selected falls, tumbles and slides as real things do, and stays where it comes to rest:\n"
                                  "a pile of stones, a barrel that fell over. Nothing needs a Collider for it, and none is added.");
            ImGui::Separator();
            if (ImGui::MenuItem("Frame selected", "F", false, hasSelection))
                m_Viewport.FrameSelection(m_Ctx);
            ViewAlignment::DrawMenuItems(m_Ctx);
            if (ImGui::MenuItem("Select all", "Ctrl+A", false, scene && scene->EntityCount() > 0))
                SelectAll();
            if (ImGui::MenuItem("Select nothing", nullptr, false, hasSelection))
                m_Ctx.selection.Clear();
            ImGui::EndMenu();
        }
        if (ImGui::BeginMenu("Create"))
        {
            DrawCreateMenu(m_Ctx, Entity());
            ImGui::EndMenu();
        }
        if (ImGui::BeginMenu("View"))
        {
            ImGui::MenuItem("Hierarchy", nullptr, &m_ShowHierarchy);
            ImGui::MenuItem("Inspector", nullptr, &m_ShowInspector);
            ImGui::MenuItem("Viewport",  nullptr, &m_ShowViewport);
            ImGui::MenuItem("View 2",    nullptr, &m_ShowSecondView);
            ImGui::MenuItem("Environment", nullptr, &m_ShowEnvironment);
            ImGui::MenuItem(EditorModes::kWindowTitle, nullptr, &m_ShowTools);
            ImGui::MenuItem("Renderer",  nullptr, &m_ShowRenderer);
            ImGui::MenuItem("Statistics", nullptr, &m_ShowStatistics);
            ImGui::MenuItem(AssetsPanel::kWindowTitle, nullptr, &m_ShowAssets);
            ImGui::MenuItem(SceneBrowser::kWindowTitle, nullptr, &m_ShowScenes);
            ImGui::MenuItem(ConsolePanel::kWindowTitle, nullptr, &m_ShowConsole);
            ImGui::MenuItem(AnimationStatesPanel::kWindowTitle, nullptr, &m_ShowAnimation);
            ImGui::MenuItem(TimelinePanel::kWindowTitle, nullptr, &m_ShowTimeline);
            ImGui::MenuItem(MaterialGraphPanel::kWindowTitle, nullptr, &m_ShowMaterialGraph);
            ImGui::Separator();
            ImGui::MenuItem("Collision", nullptr, &m_Ctx.showCollision);
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("What is solid while the game runs, as lines (also during Play). Green: stands still, red: that too, and heavy, blue: moves");
            ImGui::MenuItem(SoundVolumes::kWindowTitle, nullptr, &m_Ctx.showSoundVolumes);
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("How loud the game's music, effects ... are to each other");
            ImGui::MenuItem(PhysicsLayersWindow::kWindowTitle, nullptr, &m_Ctx.showPhysicsLayers);
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("Who meets whom: a wall that only stops the player, stones the camera ignores");
            ImGui::MenuItem("Collision costs", nullptr, &m_ShowCollisionCosts);
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("What each solid model costs, the heaviest first, and a button to make it quicker");
            if (ImGui::BeginMenu("UI scale"))
            {
                for (float s : EditorTheme::kScales)
                {
                    char label[16];
                    snprintf(label, sizeof(label), "%.0f%%", s * 100.0f);
                    if (ImGui::MenuItem(label, nullptr, std::fabs(EditorTheme::Scale() - s) < 0.01f))
                        SetUiScale(s);
                }
                ImGui::EndMenu();
            }
            if (ImGui::MenuItem("Reset layout"))
                m_ResetLayout = true;
            ImGui::EndMenu();
        }
        if (ImGui::BeginMenu("Tools"))
        {
            if (ImGui::MenuItem("Play", "F1"))
                Play();
            if (ImGui::BeginMenu("Play from"))
            {
                const bool editorView = m_Play.GetView() == PlayMode::View::EditorView;
                const bool hasCamera = scene && CameraDirector::Pick(*scene).IsValid();
                if (ImGui::MenuItem("Scene camera", nullptr, !editorView)) SetPlayView(false);
                if (ImGui::IsItemHovered())
                    ImGui::SetTooltip(hasCamera ? "Play looks through the scene's cameras (the highest priority; primary counts 1000)"
                                                : "Play looks through the scene's cameras (this scene has none: the editor's view is used)");
                if (ImGui::MenuItem("Editor view", nullptr, editorView)) SetPlayView(true);
                ImGui::EndMenu();
            }
            ImGui::Separator();
            if (ImGui::BeginMenu("Colliders", scene != nullptr))
            {
                if (const std::string done = ColliderTools::DrawMenu(m_Ctx); !done.empty()) Notify(done);
                ImGui::EndMenu();
            }
            if (ImGui::BeginMenu("Code"))
            {
                if (ImGui::IsWindowAppearing()) CheckProjectCode(false);           // (it may have been changed since)
                m_CodeTools.DrawMenu(m_Code);
                ImGui::EndMenu();
            }
            if (ImGui::MenuItem("Stress test: 1000 point lights", nullptr, m_StressTest.IsValid(), scene != nullptr))
                ToggleStressTest();
            ImGui::EndMenu();
        }
        if (ImGui::BeginMenu("Help"))
        {
            ImGui::MenuItem("Keyboard shortcuts", nullptr, &m_ShowShortcuts);
            ImGui::EndMenu();
        }
        // the project and the scene's file, at the right end of the bar
        {
            const std::string sceneName = m_SceneFile->Path().empty() ? std::string("unsaved scene") : std::filesystem::path(m_SceneFile->Path()).filename().string();
            const std::string label = ProjectStartup::Current().empty() ? sceneName : ProjectStartup::Current().filename().string() + "  /  " + sceneName;
            const float menus = ImGui::GetCursorPosX(), gap = 16.0f * EditorTheme::Scale();
            const float width = ImGui::CalcTextSize(label.c_str()).x;
            const float x = ImGui::GetWindowWidth() - width - gap;
            const float sign = m_Code.sign.empty() ? 0.0f : ImGui::CalcTextSize(m_Code.sign.c_str()).x + gap;
            if (sign > 0.0f && x - sign > menus)
            {
                ImGui::SameLine(x - sign);
                ImGui::TextColored(ImVec4(1.0f, 0.55f, 0.35f, 1.0f), "%s", m_Code.sign.c_str());
                if (ImGui::BeginItemTooltip())
                {
                    ImGui::PushTextWrapPos(ImGui::GetFontSize() * 32.0f);
                    ImGui::TextUnformatted((m_Code.what + ".\n" + m_Code.todo).c_str());
                    ImGui::PopTextWrapPos();
                    ImGui::EndTooltip();
                }
            }
            if (x > menus)
            {
                ImGui::SameLine(x);
                ImGui::TextDisabled("%s", label.c_str());
            }
        }
        ImGui::EndMainMenuBar();
    }

    void Editor::DrawShortcutsWindow()
    {
        if (!m_ShowShortcuts) return;
        ImGui::SetNextWindowSize(ImVec2(560.0f * EditorTheme::Scale(), 0.0f), ImGuiCond_Appearing);
        if (ImGui::Begin("Keyboard shortcuts", &m_ShowShortcuts, ImGuiWindowFlags_NoDocking | ImGuiWindowFlags_AlwaysAutoResize))
        {
            static const struct { const char* keys; const char* what; } kRows[] = {
                { "Right drag + W A S D", "Fly the camera;  Q: down,  E: up,  Shift: faster" },
                { "Mouse wheel while flying", "Change the fly speed" },
                { "Right click (viewport)", "The viewport menu: create, frame, views" },
                { "Alt + left drag", "Orbit around the selection (or what is under the cursor)" },
                { "Middle drag", "Pan: the picture follows the mouse" },
                { "Alt + right drag", "Dolly toward the pivot" },
                { "Mouse wheel", "Zoom toward what is under the cursor" },
                { "F", "Glide to the selection" },
                { "Numpad 1  3  7  (Ctrl: the other side)", "Front / right / top view (orthographic);  Numpad 5: orthographic on / off" },
                { "Ctrl + Shift + F", "Align the selection to the view (it goes where the view is, looking where it looks)" },
                { "Ctrl + Shift + P", "Pilot the selection (moving the view moves it); again: Eject" },
                { "Left click", "Select the object under the cursor" },
                { "Left click on a scattered thing", "Choose that one: gizmo, Delete, Ctrl+D and End are about it;  Esc lets go" },
                { "End   (Shift: Drop to rest)", "The selection falls straight down onto what is under it;  Shift: it tumbles until it lies still" },
                { "Ctrl / Shift + click", "Add to the selection (Ctrl: take out); in the hierarchy Shift selects a range" },
                { "Left drag (viewport)", "Select everything inside the box" },
                { "Ctrl + A", "Select all (Content Browser: every tile shown; there too: Ctrl or Shift + click, or draw a box)" },
                { "Q  W  E  R", "Select / move / rotate / scale tool (and back to Select mode)" },
                { "Shift + 1  2  3  4  5  6", "Select / Landscape / Scatter / Water / Rock / Path mode (or the mode bar over the viewport)" },
                { "T", "Landscape mode on / off (a terrain is selected)" },
                { "1 .. 7  (Landscape, Sculpt)", "Raise, Lower, Smooth, Flatten, Roughen, Erode, Hole;  Shift: the other way" },
                { "1 .. 8  (Landscape, Paint)", "The texture layer the brush paints" },
                { "1 .. 7  (Scatter)", "Paint, Erase, Reset, Place one, Select, Reapply, Replace;  Shift: the other way;  Ctrl + click: cover that object too" },
                { "[ ]  or  Ctrl + wheel", "Brush smaller / bigger;  in Water mode: lake depth, river width;  in Path mode: width" },
                { "Drag a point  (Path)", "Moves it along the ground;  Ctrl: up and down;  Shift: level;  C: a corner;  O: a ring;  Del: removes it;  Enter: done" },
                { "Enter  (Water)", "Done with a river's course;  Del removes its chosen point" },
                { "F", "Frame the selection" },
                { "F2", "Rename (Hierarchy; Content Browser: the file or folder)" },
                { "Ctrl + Z  /  Ctrl + Y", "Undo / redo (Ctrl + Shift + Z also redoes)" },
                { "Ctrl + D", "Duplicate" },
                { "Delete", "Delete (Content Browser: the files or folders, into the Recycle Bin)" },
                { "Ctrl + B", "Build the project's own C++ (Tools > Code)" },
                { "F1", "Play / Stop (Stop puts the scene back as it was)" },
                { "Esc", "Back to Select mode;  in Select mode: quit (not while typing in a field)" },
            };
            if (ImGui::BeginTable("##shortcuts", 2, ImGuiTableFlags_RowBg | ImGuiTableFlags_PadOuterX))
            {
                ImGui::TableSetupColumn("keys", ImGuiTableColumnFlags_WidthFixed, 210.0f * EditorTheme::Scale());
                ImGui::TableSetupColumn("what", ImGuiTableColumnFlags_WidthStretch);
                for (const auto& r : kRows)
                {
                    ImGui::TableNextRow();
                    ImGui::TableSetColumnIndex(0);
                    ImGui::TextColored(EditorTheme::Colors().accent, "%s", r.keys);
                    ImGui::TableSetColumnIndex(1);
                    ImGui::TextUnformatted(r.what);
                }
                ImGui::EndTable();
            }
        }
        ImGui::End();
    }

    void Editor::DrawDockspace()
    {
        const ImGuiViewport* viewport = ImGui::GetMainViewport();
        ImGui::SetNextWindowPos(viewport->WorkPos);
        ImGui::SetNextWindowSize(viewport->WorkSize);
        ImGui::SetNextWindowViewport(viewport->ID);

        const ImGuiWindowFlags host = ImGuiWindowFlags_NoDocking | ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoCollapse |
                                      ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoBringToFrontOnFocus |
                                      ImGuiWindowFlags_NoNavFocus | ImGuiWindowFlags_NoBackground;
        ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 0.0f);
        ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0.0f);
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0.0f, 0.0f));
        ImGui::Begin("##EditorDockHost", nullptr, host);
        ImGui::PopStyleVar(3);

        const ImGuiID dockId = ImGui::GetID("EditorDockSpace");

        // First run (no layout saved yet) or "Reset layout": hierarchy on the left, the viewport in the middle, the inspector,
        // environment and renderer as tabs of one full-height column on the right, the Content Browser under the left and middle.
        if (ImGui::DockBuilderGetNode(dockId) == nullptr || m_ResetLayout)
        {
            m_ResetLayout = false;
            ImGui::DockBuilderRemoveNode(dockId);
            ImGui::DockBuilderAddNode(dockId, ImGuiDockNodeFlags_DockSpace);
            ImGui::DockBuilderSetNodeSize(dockId, viewport->WorkSize);

            // side columns have a comfortable pixel width, limited to a share of a small window
            const float scale = EditorTheme::Scale();
            const float total = (std::max)(viewport->WorkSize.x, 1.0f);
            const float rightShare = std::clamp(360.0f * scale / total, 0.20f, 0.34f);
            const float leftShare  = std::clamp(250.0f * scale / total, 0.14f, 0.24f);

            ImGuiID left = 0, right = 0, rest = 0, middle = 0, center = 0, bottom = 0, top = 0;
            right  = ImGui::DockBuilderSplitNode(dockId, ImGuiDir_Right, rightShare, nullptr, &rest);
            bottom = ImGui::DockBuilderSplitNode(rest, ImGuiDir_Down, 0.30f, nullptr, &top);
            left   = ImGui::DockBuilderSplitNode(top, ImGuiDir_Left, leftShare / (1.0f - rightShare), nullptr, &middle);
            center = middle;
            ImGuiID leftTop = 0;
            const ImGuiID leftBottom = ImGui::DockBuilderSplitNode(left, ImGuiDir_Down, 0.30f, nullptr, &leftTop);    // the scenes under the hierarchy

            ImGui::DockBuilderDockWindow("Hierarchy", leftTop);
            ImGui::DockBuilderDockWindow(SceneBrowser::kWindowTitle, leftBottom);
            ImGui::DockBuilderDockWindow(AssetsPanel::kWindowTitle, bottom);
            ImGui::DockBuilderDockWindow(ConsolePanel::kWindowTitle, bottom);
            ImGui::DockBuilderDockWindow(AnimationStatesPanel::kWindowTitle, bottom);
            ImGui::DockBuilderDockWindow(TimelinePanel::kWindowTitle, bottom);
            ImGui::DockBuilderDockWindow(MaterialGraphPanel::kWindowTitle, bottom);
            ImGui::DockBuilderDockWindow("Viewport", center);
            ImGui::DockBuilderDockWindow("Inspector", right);
            ImGui::DockBuilderDockWindow("Environment", right);
            ImGui::DockBuilderDockWindow(EditorModes::kWindowTitle, right);
            ImGui::DockBuilderDockWindow("Renderer", right);
            ImGui::DockBuilderDockWindow("Statistics", bottom);
            ImGui::DockBuilderFinish(dockId);
            m_FocusInspector = 2;                   // once the windows exist: the Inspector is the tab in front
        }

        ImGui::DockSpace(dockId, ImVec2(0.0f, 0.0f), ImGuiDockNodeFlags_None);
        ImGui::End();
    }
}
