// Editor, what changes the scene between two frames: the undo history and its steps, models that have arrived, and what the panels asked for that makes
// entities anew (prefabs, files that were found again, moved or deleted).
#include "dxpch.h"
#include "Editor.h"
#include "OpenNames.h"
#include "SceneEditing.h"
#include "assets/AssetNames.h"
#include "assets/FileOps.h"
#include "assets/model/ModelLoaderAdapter.h"
#include "core/Log.h"
#include "renderer/Renderer.h"
#include "renderer/ShaderCache.h"
#include "scene/LinkedCopies.h"
#include "scene/SceneMaterials.h"
#include "scene/WorldSystems.h"
#include "scene/keyframes/Keyframes.h"
#include "scene/material/MaterialLibrary.h"
#include "scene/prefab/PrefabLibrary.h"
#include "ui/Font.h"
#include "imgui.h"
#include "imgui_internal.h"      // the widget that is being used
#include <algorithm>
#include <filesystem>
#include <utility>

namespace DXEngine
{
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
        if (const auto shaders = m_Ctx.renderer ? m_Ctx.renderer->GetShaderCache() : nullptr; shaders && shaders->GraphGeneration() != m_GraphsSeen)
        {
            m_GraphsSeen = shaders->GraphGeneration();
            m_Ctx.renderer->RequestReflectionProbes();
        }
        // A step was made, undone or done again: what the Reflection probes saw may have changed. (They wait until no more steps come.)
        if (m_History.Version() != m_ProbesSaw)
        {
            m_ProbesSaw = m_History.Version();
            if (m_Ctx.renderer) m_Ctx.renderer->RequestReflectionProbes();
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

    // What the editor holds by handle: the stress-test parent, then the expanded rows. Undo, a prefab, a file that was found again make entities anew;
    // they say which ones these are afterwards, in the same order.
    std::vector<Entity> Editor::HeldEntities()
    {
        std::vector<Entity> held{ m_StressTest };
        if (m_Ctx.scene) for (Entity e : m_Hierarchy.Model().ExpandedEntities(*m_Ctx.scene)) held.push_back(e);
        return held;
    }

    void Editor::HoldAgain(const std::vector<Entity>& now)
    {
        if (now.empty()) return;
        m_StressTest = now.front();
        for (size_t i = 1; i < now.size(); ++i) m_Hierarchy.Model().SetExpanded(now[i], true);
    }

    void Editor::ApplyHistory(bool undo)
    {
        if (!m_Ctx.scene) return;
        CommitEdits();                                      // an edit that is still pending belongs in the history before we step back
        m_Ctx.timeline.Rest(m_Ctx);
        if (!m_History.IsActive()) { Notify("Undo is off for this scene"); return; }
        if (undo ? !m_History.CanUndo() : !m_History.CanRedo()) return;

        const std::vector<Entity> keep = HeldEntities();
        const UndoHistory::Outcome r = undo ? m_History.Undo(m_Ctx, *MakeBridge(), keep) : m_History.Redo(m_Ctx, *MakeBridge(), keep);
        for (const std::string& w : r.warnings) LogLine(std::string(undo ? "undo: " : "redo: ") + w, true);
        if (r.whole) Log::Trace("Editor", "the whole scene was made anew to " + std::string(undo ? "undo" : "redo") + " this: " + r.why);      // (right, but slow)
        HoldAgain(r.kept);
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
        const PrefabTools::Outcome r = m_Ctx.prefabs.Apply(m_Ctx, HeldEntities());
        HoldAgain(r.kept);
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
        const SceneAssets::Outcome r = m_Ctx.sceneAssets.Apply(m_Ctx, HeldEntities());
        HoldAgain(r.kept);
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
        if (InAGesture() || ImGui::IsPopupOpen("", ImGuiPopupFlags_AnyPopupId | ImGuiPopupFlags_AnyPopupLevel) || m_Assets.Imports().IsReading() || m_Ctx.sceneAssets.CopyingCount() > 0)
        {
            if (files.Wait() && m_Assets.Imports().IsReading()) Notify("It is done as soon as the files being read are loaded");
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
        m_Views.Renamed(renamed);
        m_ViewScene = renamed.Now(m_ViewScene);
        m_Views.Save();
        const OpenNames open{ m_Ctx, m_History, m_SceneFile.get(), m_Loaded.get(), written };
        const UndoHistory::Outcome told = open.Tell(renamed, HeldEntities());
        HoldAgain(told.kept);
        for (const std::string& w : told.warnings) warnings.push_back(w);
        if (!told.ok) warnings.push_back("the open scene could not take the new names: " + told.error);
        if (const std::string last = renamed.Now(m_Prefs.lastScene); last != m_Prefs.lastScene) { m_Prefs.lastScene = last; SaveEditorPrefs(m_Prefs); }
        return told.ok;
    }

    void Editor::ReadFilesAgain()
    {
        Fonts::Forget();
        if (SoundEngine* sound = m_Ctx.sounds.Engine()) sound->Library().Refresh();
        if (m_Ctx.renderer) m_Ctx.renderer->ForgetSprites();
    }

    // Files the open scene uses were moved in the Explorer, or by another program, and are found by their ids (SceneAssets, AssetIds). The scene goes on with
    // their new names, as after a move in the Content Browser; there is nothing to ask, and no undo step.
    void Editor::FollowMovedFiles()
    {
        if (!m_Ctx.sceneAssets.HasMoved() || !m_Ctx.scene || !m_History.IsActive() || IsPlaying()) return;
        if (m_Ctx.files.IsPending() || InAGesture() || ImGui::IsPopupOpen("", ImGuiPopupFlags_AnyPopupId | ImGuiPopupFlags_AnyPopupLevel) || m_Assets.Imports().IsReading() || m_Ctx.sceneAssets.CopyingCount() > 0) return;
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
            const std::string cancelled = m_Assets.Imports().CancelNewest(m_Ctx);
            if (!cancelled.empty()) { Notify("Undone: " + cancelled + " will not be added"); return; }
        }
        if (undo || redo) { m_Assets.Imports().HoldPlacements(); m_Ctx.sceneAssets.HoldCopies(); }
        if (undo) ApplyHistory(true);
        else if (redo) ApplyHistory(false);
    }
}
