#include "dxpch.h"
#include "core/Log.h"
#include "Editor.h"
#include "assets/model/ModelLoaderAdapter.h"
#include "AssetPicker.h"
#include "ImGuiLayer.h"
#include "EditorTheme.h"
#include "ImGuizmoGizmo.h"
#include "SceneEditing.h"
#include "PlatformDialogs.h"
#include "project/EngineAssetBridge.h"
#include "assets/AssetNames.h"
#include "scene/material/MaterialLibrary.h"
#include "scene/prefab/PrefabLibrary.h"
#include "assets/EngineRoot.h"
#include "project/Project.h"
#include "resources/texture/ImageLoader.h"
#include "ProjectPrograms.h"
#include "ProjectStartup.h"
#include "game/GameBuild.h"
#include "scene/SceneCamera.h"
#include <algorithm>
#include <cstring>
#include <filesystem>
#include "platform/windows/Window.h"
#include "events/MouseEvent.h"
#include "camera/Camera.h"
#include "ui/ScreenDrawList.h"
#include "events/ApplicationEvent.h"
#include "input/Input.h"
#include <chrono>
#include "core/LoadProgress.h"
#include "renderer/Renderer.h"
#include "renderer/ShaderCache.h"

#include "imgui.h"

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
        m_Assets.Imports().Importer().SetLoadFunction(MakeModelLoaderFunction([this] { return Device(); }, m_Loaded));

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
            if (const size_t waiting = m_Assets.Imports().WaitingForScene())       // (a scene that was just opened has none: SceneReplaced)
                Notify("Not in the saved scene yet: " + std::to_string(waiting) + (waiting == 1 ? " model that is" : " models that are") + " still loading");
        };
        hooks.sceneReplaced = [this] { m_HistoryStarted = false; m_SceneJustReplaced = true; m_Ctx.pilot.End(m_Ctx); m_Assets.Imports().SceneReplaced(m_Ctx); m_Ctx.sceneAssets.SceneReplaced(); if (m_Ctx.renderer) m_Ctx.renderer->CutViews(); };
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
            m_Ctx.window->RequestClose();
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

    void Editor::SetHost(const Host& host)
    {
        m_Ctx.renderer = host.renderer;
        m_Ctx.window = host.window;
        m_Ctx.sounds.UseEngine(host.sound);
        m_Ui = host.ui;
    }

    std::shared_ptr<RHI::IGraphicsDevice> Editor::Device() const
    {
        return m_Ctx.device ? m_Ctx.device : m_Ctx.renderer ? m_Ctx.renderer->GetDevice() : nullptr;
    }

    std::unique_ptr<IAssetBridge> Editor::MakeBridge()
    {
        auto bridge = std::make_unique<EngineAssetBridge>(Device(), m_Ctx.models, m_Assets.Imports().Importer(), m_Assets.MutableLog(), ProjectRoot());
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
        if (m_Ctx.window)
        {
            const Window& w = *m_Ctx.window;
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
            options.antiAliasing = m_Ctx.renderer->GetEnvironment().antiAliasing;
            options.waterMirrorSteps = m_Ctx.renderer->GetEnvironment().shading.waterMirrorSteps;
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
        m_Assets.Imports().Importer().LoadInBackground({});                      // first: what is being read uses the device, and says things to this editor
        if (AssetPicker::Source() == &m_Assets) AssetPicker::SetSource(nullptr);
        KeepView();                                                    // the camera of the scene that is open, for next time
        if (m_ShaderWatchStarted)
            if (auto shaders = m_Ctx.renderer->GetShaderCache()) shaders->SetErrorHandler(nullptr);     // the handler points at this editor
    }

    void Editor::WatchShaders()
    {
        auto shaders = m_Ctx.renderer->GetShaderCache();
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
        m_Ctx.device = m_Ctx.renderer->GetDevice();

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
        m_Ctx.renderer->GetMainView().SetHighlights({});
        m_Ctx.renderer->GetMainView().SetHidden({});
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
        if (elsewhere && m_Ctx.renderer) m_Ctx.renderer->CutViews();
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
        if (m_Ctx.renderer) m_Ctx.renderer->RequestReflectionProbes();      // they may have been taken while it was played: doors open, crates fallen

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
        if (SoundEngine* sound = m_Ctx.sounds.Engine()) sound->Mixer().SetVolume(m_Ctx.soundMuted ? 0.0f : m_Ctx.soundVolume);
        if (IsPlaying() && m_Ctx.scene && camera)
        {
            m_Ctx.sounds.mix = m_Volumes.Of(ProjectRoot());
            m_Loop.Show(*m_Ctx.scene, GameHost(), *camera);
            return;
        }
        m_Ctx.sounds.Idle(m_Loop.Clock().Real());
        if (m_Ctx.scene && m_Ctx.renderer) m_Ctx.screenRects.Show(m_Ctx, m_Ctx.renderer->GetMainView(), m_Viewport.TargetSize());
    }

    GameLoop::Host Editor::GameHost()
    {
        GameLoop::Host host;
        host.window = m_Ctx.window;
        host.renderer = m_Ctx.renderer;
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
            return ImageLoader::LoadTexture2D(*m_Ctx.renderer->GetDevice(), AssetNames::FromStoredPath(project.info.game.loadingPicture, ProjectRoot()), TextureColorSpace::Linear);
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
            m_Ctx.renderer->SetSceneTargetSize(0, 0);                       // back into the window
            m_Ui->SetBlockMouseEvents(true);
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
        else if (m_Ctx.window)
        {
            const Window& w = *m_Ctx.window;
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
        if (m_Ctx.window)
        {
            POINT p{};
            if (GetCursorPos(&p) && ScreenToClient(m_Ctx.window->GetHwnd(), &p))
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
        if (m_Ctx.navigation.Active() && m_Ctx.window && !m_Ctx.window->IsCursorCaptured())
            m_Ctx.navigation.Cancel();

        EditorCamera::FlyKeys keys;
        if (m_Ctx.navigation.Current() == ViewportNavigation::Drag::Fly && m_Ctx.window)
        {
            const Input& input = m_Ctx.window->GetInput();
            const auto down = [&](int key) { return input.IsKeyPressed(key) ? 1.0f : 0.0f; };
            keys.forward = down('W') - down('S');
            keys.right = down('D') - down('A');
            keys.up = down('E') - down('Q');                            // Q down, E up (as Unreal and Unity)
            keys.fast = input.IsKeyPressed(VK_SHIFT);
        }
        float height = m_Viewport.ImageRect().height;
        if ((!m_Enabled || height < 1.0f) && m_Ctx.window) height = static_cast<float>(m_Ctx.window->GetHeight());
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
        return m_Ctx.viewportFocused && !m_Ui->WantsTextInput();
    }

    bool Editor::OnEvent(Event& e)
    {
        if (e.GetEventType() == EventType::FilesDropped)                // from the Explorer: over the viewport they also come into the scene
        {
            const FilesDroppedEvent& drop = static_cast<const FilesDroppedEvent&>(e);
            const auto over = m_Viewport.ImageRect();
            const float x = static_cast<float>(drop.GetX()), y = static_cast<float>(drop.GetY());
            if (IsPlaying()) m_Ctx.notice = "Stop the game first: files are imported while editing";
            else m_Assets.Imports().ImportFiles(drop.GetPaths(), x >= over.x && y >= over.y && x < over.x + over.width && y < over.y + over.height);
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
}
