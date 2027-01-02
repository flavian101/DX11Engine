// Editor, its window: what is drawn in a frame and in which order, the menu bar, the dock space, the keys that work everywhere.
#include "dxpch.h"
#include "Editor.h"
#include "EditorChrome.h"
#include "EditorTheme.h"
#include "ImGuiLayer.h"
#include "LoadingBar.h"
#include "ProjectStartup.h"
#include "SceneEditing.h"
#include "ShortcutsWindow.h"
#include "assets/AssetNames.h"
#include "assets/model/ModelLoaderAdapter.h"
#include "camera/Camera.h"
#include "core/CpuProfiler.h"
#include "editor/ColliderTools.h"
#include "editor/CollisionView.h"
#include "project/EngineAssetBridge.h"
#include "renderer/Renderer.h"
#include "platform/windows/Window.h"
#include "imgui.h"
#include "imgui_internal.h"      // DockBuilder: the default layout
#include <algorithm>
#include <filesystem>
#include <utility>

namespace DXEngine
{
    namespace
    {
        // The next window, when the saved layout does not know it yet: a tab beside the Content Browser, or afloat in this size where there is none.
        void BesideTheBrowser(float width, float height)
        {
            if (const ImGuiWindow* assets = ImGui::FindWindowByName(AssetsPanel::kWindowTitle); assets && assets->DockId)
                ImGui::SetNextWindowDockID(assets->DockId, ImGuiCond_FirstUseEver);
            else if (width > 0.0f)
                ImGui::SetNextWindowSize(ImVec2(width * EditorTheme::Scale(), height * EditorTheme::Scale()), ImGuiCond_FirstUseEver);
        }

        // The next window was asked for by a button somewhere else: its tab comes to the front.
        void ToTheFront(const char* title)
        {
            const ImGuiWindow* window = ImGui::FindWindowByName(title);
            if (window && window->DockNode && window->DockNode->TabBar) window->DockNode->TabBar->NextSelectedTabId = window->TabId;
            else ImGui::SetNextWindowFocus();
        }
    }

    void Editor::OnImGui()
    {
        if (!m_Ui || !m_Ui->IsActive()) return;                     // no UI backend (not D3D11): the scene simply stays in the window

        if (!m_ThemeApplied)
        {
            m_ThemeApplied = true;
            EditorTheme::Apply(m_Prefs.uiScale);
        }

        m_TitleBar.Hide();
        m_TitleBar.UseLogo(*m_Ctx.renderer->GetDevice());
        struct TellWindow                                           // however this frame ends
        {
            Editor& editor;
            ~TellWindow() { TitleBar::Tell(editor.m_Ctx.window, editor.m_TitleBar.Drawn()); }
        } tell{ *this };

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
            m_Ctx.renderer->GetMainView().SetLines(wanted ? CollisionView::Collect(*m_Ctx.scene, m_Ctx.selection, m_Ctx.showCollision, IsPlaying(), eye ? &at : nullptr) : std::vector<DrawnLines>{});
        }

        KeepRendererPrefs();
        if (!m_Enabled)
        {
            DrawPlayTitleBar();
            DrawPlayHint();
            return;
        }

        m_Ctx.flying = IsFlying();
        m_Ctx.device = m_Ctx.renderer->GetDevice();
        if (!m_Ctx.buildTerrain) ConnectAssets();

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

        TakeShortcuts();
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
        { DX_CPU_SCOPE("Environment"); if (EnvironmentPanel::OnImGui(m_Ctx, &m_EnvironmentSync, &m_ShowEnvironment)) m_Ctx.MarkEdited(); }
        { DX_CPU_SCOPE("Tools (active mode)"); m_Ctx.Modes().DrawWindow(m_Ctx, &m_ShowTools); }                 // the active mode's tools (they mark their edits themselves)
        { DX_CPU_SCOPE("Renderer panel"); RendererPanel::OnImGui(m_Ctx, &m_ShowRenderer); }
        { DX_CPU_SCOPE("Statistics"); StatisticsPanel::OnImGui(m_Ctx, &m_ShowStatistics); }
        KeepViewPrefs();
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
        {
            DX_CPU_SCOPE("Console");
            BesideTheBrowser(0.0f, 0.0f);                   // (a layout saved before the Console existed)
            if (std::exchange(m_FocusConsole, false)) ToTheFront(ConsolePanel::kWindowTitle);
            m_Console.OnImGui(&m_ShowConsole);
        }
        {
            DX_CPU_SCOPE("Animation");
            if (AnimationStatesPanel::TakeShowRequest()) { m_ShowAnimation = true; ToTheFront(AnimationStatesPanel::kWindowTitle); }
            BesideTheBrowser(900.0f, 420.0f);               // (under the viewport, where the character is seen while its states are tried)
            m_Animation.OnImGui(m_Ctx, &m_ShowAnimation);
        }
        {
            DX_CPU_SCOPE("Timeline");
            if (TimelinePanel::TakeShowRequest()) { m_ShowTimeline = true; ToTheFront(TimelinePanel::kWindowTitle); }
            BesideTheBrowser(1000.0f, 320.0f);
            m_Timeline.OnImGui(m_Ctx, &m_ShowTimeline);
        }
        {
            DX_CPU_SCOPE("Material graph");
            if (MaterialGraphPanel::ShowRequested()) { m_ShowMaterialGraph = true; ToTheFront(MaterialGraphPanel::kWindowTitle); }
            BesideTheBrowser(1000.0f, 480.0f);
            m_MaterialGraph.OnImGui(m_Ctx, &m_ShowMaterialGraph);
        }
        ShortcutsWindow::OnImGui(&m_ShowShortcuts);

        // Over the scene picture the mouse belongs to the scene (picking, cursor capture); everywhere else to the panels.
        m_Ui->SetBlockMouseEvents(!m_Ctx.viewportHovered);

        if (m_FocusInspector > 0 && --m_FocusInspector == 0) { ImGui::SetWindowFocus(AssetsPanel::kWindowTitle); ImGui::SetWindowFocus("Inspector"); }

        { DX_CPU_SCOPE("Undo tracking"); TrackEdits(); }                                      // last: every panel has had its say about this frame's edits
    }

    void Editor::KeepRendererPrefs()
    {
        // V-Sync, anti-aliasing and what water mirrors are renderer settings the panel changes directly: the saved choice is applied once, then the renderer
        // leads and a change is saved (also while playing, where the panel is hidden but a key may change it)
        if (!m_VSyncApplied)
        {
            m_VSyncApplied = true;
            m_Ctx.renderer->SetVSync(m_Prefs.vsync);
            RenderEnvironment environment = m_Ctx.renderer->GetEnvironment();
            environment.antiAliasing = m_Prefs.antiAliasing;
            environment.shading.waterMirrorSteps = m_Prefs.waterMirrorSteps;
            m_Ctx.renderer->SetEnvironment(environment);
        }
        else if (m_Ctx.renderer->IsVSyncEnabled() != m_Prefs.vsync)
        {
            m_Prefs.vsync = m_Ctx.renderer->IsVSyncEnabled();
            SaveEditorPrefs(m_Prefs);
        }
        else if (const AntiAliasingSettings now = m_Ctx.renderer->GetEnvironment().antiAliasing; now != m_Prefs.antiAliasing && !ImGui::IsAnyItemActive())
        {
            m_Prefs.antiAliasing = now;                      // (not at every step of a slider that is being dragged)
            SaveEditorPrefs(m_Prefs);
        }
        else if (const int steps = m_Ctx.renderer->GetEnvironment().shading.waterMirrorSteps; steps != m_Prefs.waterMirrorSteps)
        {
            m_Prefs.waterMirrorSteps = steps;
            SaveEditorPrefs(m_Prefs);
        }
    }

    void Editor::KeepViewPrefs()
    {
        // The panels and the viewport's Show menu change these themselves: they are remembered once nothing is being dragged.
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
    }

    void Editor::ConnectAssets()
    {
        // terrain is built through the same bridge a scene load uses, so a heightmap path means the same thing in both
        m_Ctx.projectRoot = ProjectRoot();
        m_Ctx.buildTerrain = [this](const TerrainSettings& settings) { return MakeBridge()->BuildTerrain(settings); };
        m_Ctx.loadModel = [this](const std::string& path) { return MakeBridge()->ResolveModel(path); };
        m_Ctx.whenLoaded = [this](const std::string& path, EditorContext::ModelReady then, std::function<bool()> wanted) { m_Assets.Imports().WhenLoaded(AssetNames::FromStoredPath(path, ProjectRoot()), std::move(then), std::move(wanted)); };
        m_Ctx.makeBridge = [this] { return MakeBridge(); };
        m_Ctx.sceneText = [this] { return m_History.Text(); };
        // Two readers: a model that is ready on the disk does not wait behind one that is imported for the first time. All loaders share what
        // they have loaded (m_Loaded). The device is handed over now: the threads must not ask this editor for it.
        const auto reader = [device = m_Ctx.device, loaded = m_Loaded] { return MakeModelLoaderFunction([device] { return device; }, loaded); };
        m_Assets.Imports().Importer().LoadInBackground({ reader(), reader() });
    }

    void Editor::TakeShortcuts()
    {
        // file shortcuts work anywhere in the editor except while a text field is being edited
        const ImGuiIO& io = ImGui::GetIO();
        if (!io.KeyCtrl || m_Ui->WantsTextInput()) return;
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

    void Editor::DrawPlayTitleBar()
    {
        // The game has the whole window. Its title bar comes when the mouse, not taken by the game, goes to the very top, and stays while it is on it.
        const TitleBar::State state = TitleBar::StateOf(m_Ctx.window);
        if (!state.buttons || m_Ctx.window->IsCursorCaptured()) { m_PlayBar = false; return; }
        const ImVec2 mouse = ImGui::GetIO().MousePos;
        const bool inside = ImGui::IsMousePosValid(&mouse) && mouse.x >= 0.0f && mouse.x < ImGui::GetIO().DisplaySize.x && mouse.y >= 0.0f;
        m_PlayBar = inside && mouse.y < (m_PlayBar ? TitleBar::Height() : 6.0f * EditorTheme::Scale());
        if (!m_PlayBar || !m_TitleBar.Begin(state)) return;
        ImGui::TextDisabled("Playing   -   F1 stops");
        m_TitleBar.End();
    }

    void Editor::DrawPlayHint()
    {
        if (m_PlayHint <= 0.0f) return;
        m_PlayHint -= ImGui::GetIO().DeltaTime;

        std::string text = "Playing   -   F1 stops and puts the scene back      click: look with the mouse   Esc: let it go";
        if (const size_t waiting = m_Assets.Imports().WaitingForScene())
            text += "\n" + std::to_string(waiting) + (waiting == 1 ? " model is" : " models are") + " still loading: added when you stop";
        if (!m_GameCodeError.empty()) text += "\nWithout the game's own code: it failed as the editor started (see the Console)";
        else if (!m_Code.what.empty()) text += "\n" + m_Code.what;
        const ImVec2 size = ImGui::CalcTextSize(text.c_str());
        const float pad = 10.0f * EditorTheme::Scale();
        const ImVec2 display = ImGui::GetIO().DisplaySize;
        const ImVec2 min((display.x - size.x) * 0.5f - pad, 16.0f + static_cast<float>(m_TitleBar.Drawn().height));
        const ImVec2 max(min.x + size.x + pad * 2.0f, min.y + size.y + pad);
        const float fade = std::min(1.0f, m_PlayHint);                    // fades out over the last second
        ImDrawList* dl = ImGui::GetForegroundDrawList();
        dl->AddRectFilled(min, max, IM_COL32(12, 14, 20, static_cast<int>(210 * fade)), 6.0f);
        dl->AddText(ImVec2(min.x + pad, min.y + pad * 0.5f), IM_COL32(235, 237, 242, static_cast<int>(255 * fade)), text.c_str());
    }

    void Editor::DrawMainMenu()
    {
        if (!m_TitleBar.Begin(TitleBar::StateOf(m_Ctx.window))) return;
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
                m_Assets.Imports().PickAndImport();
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
            if (ImGui::MenuItem("Undo", "Ctrl+Z", false, m_History.CanUndo() || m_Assets.Imports().WaitingForScene() > 0)) RequestUndo();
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
        m_TitleBar.KeepSoFar();
        // the project and the scene's file, at the right end of the bar
        {
            const std::string sceneName = m_SceneFile->Path().empty() ? std::string("unsaved scene") : std::filesystem::path(m_SceneFile->Path()).filename().string();
            const std::string label = ProjectStartup::Current().empty() ? sceneName : ProjectStartup::Current().filename().string() + "  /  " + sceneName;
            const float menus = ImGui::GetCursorPosX(), gap = 16.0f * EditorTheme::Scale();
            const float width = ImGui::CalcTextSize(label.c_str()).x;
            const float x = m_TitleBar.Right() - width - gap;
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
        m_TitleBar.End();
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
