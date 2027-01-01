#include "dxpch.h"
#include "SceneFileController.h"
#include "assets/AssetIds.h"
#include "assets/AssetNames.h"
#include "assets/FileOps.h"
#include "project/FileUsers.h"
#include "assets/RenamedFiles.h"
#include "SceneCopy.h"
#include "SceneIO.h"
#include "core/LoadProgress.h"
#include "scene/terrain/TerrainData.h"
#include "scene/TransformSystem.h"
#include <set>
#include "imgui.h"
#include <cctype>
#include <chrono>
#include <cstdio>
#include <filesystem>

namespace DXEngine
{
    namespace
    {
        // "scenes/Old mill.dxscene" -> "'Old mill'", for the loading bar
        std::string Called(const std::string& path) { return "'" + std::filesystem::path(path).stem().string() + "'"; }
    }

    SceneParts SceneFileController::Current(EditorContext& ctx)
    {
        auto bridge = ctx.scene && m_Hooks.makeBridge ? m_Hooks.makeBridge() : nullptr;
        if (!bridge) return {};
        const KeyframePreview::AtRest rest(ctx);
        std::vector<std::string> unwritten;                                     // (only to compare: saving says so)
        return m_Taker->Take(*ctx.scene, *bridge, &m_Baseline, unwritten);
    }

    void SceneFileController::RememberBaseline(EditorContext& ctx)
    {
        m_Baseline = Current(ctx);
        m_HasBaseline = true;
        ++m_BaselineVersion;
    }

    bool SceneFileController::IsModified(EditorContext& ctx)
    {
        if (!ctx.scene) return false;
        if (!m_HasBaseline) return true;                    // never saved, never loaded: built in code
        return !Current(ctx).Same(m_Baseline);
    }

    bool SceneFileController::IsModified(EditorContext& ctx, uint64_t sceneVersion, const SceneParts* recorded)
    {
        if (!ctx.scene) return false;
        if (sceneVersion != m_CheckedScene || m_BaselineVersion != m_CheckedBaseline)
        {
            m_CheckedModified = recorded ? !m_HasBaseline || !recorded->Same(m_Baseline) : IsModified(ctx);
            if (recorded && !m_CheckedModified) m_Baseline = *recorded;         // (the same, and nothing is kept twice)
            m_CheckedScene = sceneVersion;
            m_CheckedBaseline = m_BaselineVersion;
        }
        return m_CheckedModified;
    }

    // ---------------------------------------------------------------- commands
    void SceneFileController::New(EditorContext& ctx)
    {
        if (!ctx.scene) return;
        m_Requested = {};
        if (IsModified(ctx)) { m_Pending = Action::New; m_OpenPopup = true; return; }
        Proceed(ctx, Action::New);
    }

    void SceneFileController::Open(EditorContext& ctx)
    {
        if (!ctx.scene) return;
        m_Requested = {};
        if (IsModified(ctx)) { m_Pending = Action::Open; m_OpenPopup = true; return; }
        Proceed(ctx, Action::Open);
    }

    void SceneFileController::OpenPath(EditorContext& ctx, const std::string& path)
    {
        if (!ctx.scene || path.empty()) return;
        m_Requested = { .path = path };
        const LoadProgress::Scope loading("opening " + Called(path));
        if (IsModified(ctx)) { m_Pending = Action::Open; m_OpenPopup = true; return; }
        Proceed(ctx, Action::Open);
    }

    void SceneFileController::OpenCopy(EditorContext& ctx, const std::string& folder, const std::string& path, std::function<void()> opened)
    {
        if (!ctx.scene || folder.empty()) return;
        m_Requested = { path, folder, std::move(opened) };
        if (IsModified(ctx)) { m_Pending = Action::Open; m_OpenPopup = true; return; }
        Proceed(ctx, Action::Open);
    }

    bool SceneFileController::SaveCopy(EditorContext& ctx, const std::string& folder, std::string& why)
    {
        auto bridge = ctx.scene && m_Hooks.makeBridge ? m_Hooks.makeBridge() : nullptr;
        if (!bridge) { why = "there is no scene"; return false; }
        const KeyframePreview::AtRest rest(ctx);
        return SceneCopy::Write(*ctx.scene, *bridge, folder, why);
    }

    bool SceneFileController::OpenFile(EditorContext& ctx, const std::string& path)
    {
        if (!ctx.scene || path.empty()) return false;
        m_Pending = Action::None;
        return ReadFrom(ctx, path);
    }

    void SceneFileController::Quit(EditorContext& ctx)
    {
        m_Requested = {};
        const LoadProgress::Scope loading("closing");
        if (ctx.scene && IsModified(ctx)) { m_Pending = Action::Quit; m_OpenPopup = true; return; }
        Proceed(ctx, Action::Quit);
    }

    bool SceneFileController::Save(EditorContext& ctx)
    {
        if (!ctx.scene) return false;
        return m_Path.empty() ? SaveAs(ctx) : WriteTo(ctx, m_Path);
    }

    bool SceneFileController::SaveAs(EditorContext& ctx)
    {
        if (!ctx.scene) return false;
        if (m_Hooks.pickSavePath)
        {
            const std::string suggested = m_Path.empty() ? std::string("scene") + SceneIO::kExtension : m_Path;
            const std::string chosen = m_Hooks.pickSavePath(suggested);
            if (chosen.empty()) return false;               // cancelled: nothing happened
            return WriteTo(ctx, SceneIO::WithSceneExtension(chosen));
        }
        if (!m_Hooks.askSavePath || m_AskingName) return false;
        m_AskingName = true;
        EditorContext* context = &ctx;                      // (the editor's: it outlives any dialog)
        m_Hooks.askSavePath(m_Path, [this, context](const std::string& path) { FinishSaveAs(*context, path); });
        return false;                                       // not saved yet: FinishSaveAs does it
    }

    void SceneFileController::FinishSaveAs(EditorContext& ctx, const std::string& path)
    {
        if (!m_AskingName) return;
        m_AskingName = false;
        const Action after = m_AfterSave;
        m_AfterSave = Action::None;
        if (!path.empty() && WriteTo(ctx, SceneIO::WithSceneExtension(path)))
        {
            if (after != Action::None) Proceed(ctx, after);  // the New / Open / Quit that asked for the save
            return;
        }
        m_Requested = {};                                   // cancelled or failed: stay where we are
    }

    void SceneFileController::Renamed(const RenamedFiles& renamed, const std::vector<std::string>* written)
    {
        // What counts as saved says the new names if the scene's file does. One that was left as it is (it lies outside the project) has to be saved.
        const std::string file = m_Path.empty() ? m_Path : RenamedFiles::KeyOf(renamed.Now(m_Path), renamed.Root());
        bool says = m_Path.empty() || !written || std::any_of(written->begin(), written->end(), [&](const std::string& w) { return RenamedFiles::KeyOf(w, renamed.Root()) == file; });
        if (!says)                                          // it names none of them itself (a prefab in it does): there is nothing to save
        {
            std::set<std::string> was, names;
            renamed.ForEach([&](const std::string& key, const std::string&) { was.insert(key); });
            std::string text;
            says = FileOps::Read(FileOps::ToPath(AssetNames::FromStoredPath(renamed.Now(m_Path), renamed.Root())), text) && FileUsers::NamesIn(text, renamed.Root(), was, names) && names.empty();
        }
        if (m_HasBaseline && says)
        {
            SceneParts::Done done;
            m_Baseline.Rewrite([&](const std::string& text) { return renamed.In(text); }, m_Taker->pieces, done);
            ++m_BaselineVersion;
        }
        const std::string now = renamed.Path(m_Path);
        if (now == m_Path) return;
        m_Path = now;
        PathChanged();
    }

    void SceneFileController::Proceed(EditorContext& ctx, Action action)
    {
        m_Pending = Action::None;
        if (action == Action::New)
        {
            LoadProgress::HoldUntilDrawn("making a new scene");
            ctx.scene->Clear();
            TerrainDataStore::Instance().Clear();                // nothing names the old scene's sculpted grounds any more
            ctx.selection.Clear();
            ctx.hand.Clear();
            ctx.measure.Clear();                                // (they were places in the old scene)
            m_Path.clear();
            m_KeepOriginal.clear();
            if (m_Hooks.newScene) m_Hooks.newScene(*ctx.scene);
            else                  ctx.scene->SetEnvironment(SceneEnvironment());     // not the last scene's sky
            TransformSystem::Update(*ctx.scene);
            RememberBaseline(ctx);
            Report("new scene", false);
            Replaced();
            PathChanged();
        }
        else if (action == Action::Quit)
        {
            if (m_Hooks.quit) m_Hooks.quit();
        }
        else if (action == Action::Open)
        {
            Request chosen = std::exchange(m_Requested, {});          // chosen already (OpenPath, OpenCopy) or asked for now
            if (!chosen.Any())
            {
                if (!m_Hooks.pickOpenPath) return;
                chosen.path = m_Hooks.pickOpenPath();
            }
            if (chosen.Any() && ReadFrom(ctx, chosen.path, chosen.copy) && chosen.opened) chosen.opened();
        }
    }

    bool SceneFileController::WriteTo(EditorContext& ctx, const std::string& path)
    {
        if (!m_Hooks.makeBridge) return false;
        const LoadProgress::Scope saving("saving " + Called(path));
        auto bridge = m_Hooks.makeBridge();
        if (!bridge) return false;

        // Sculpted ground first: the scene text only names it ("this data, version 7"), so the heights must be in the project before
        // the file that points at them. A failure here stops the save with the old scene file intact.
        for (auto [id, terrain] : ctx.scene->Registry().view<TerrainComponent>().each())
        {
            std::string why;
            if (!bridge->SaveTerrainData(terrain.settings, &why)) { Report("save failed: the terrain's ground could not be saved: " + why + " (the scene file was not replaced)", true); return false; }
        }

        const SceneSerializer::SaveResult saved = [&] { const KeyframePreview::AtRest rest(ctx); return SceneSerializer::Save(*ctx.scene, *bridge); }();

        // A file that opened with problems is about to be replaced by what the scene holds NOW, which lacks whatever was dropped or repaired
        // (a value that made no sense, a component of a newer version). Keep the original once, so that nothing is lost for good. What is only
        // missing (a model whose file moved) is still in the scene: no copy for that.
        if (!m_KeepOriginal.empty() && path == m_Path)
        {
            const SceneIO::BackupResult backup = SceneIO::BackupFile(path);
            if (!backup.ok) { Report("save failed: " + backup.error + " (the file was not replaced)", true); return false; }
            if (!backup.backup.empty())
                Report("save: " + m_KeepOriginal + ", the original is kept as '" + backup.backup + "'", true);
            m_KeepOriginal.clear();
        }

        const SceneIO::IoResult io = SceneIO::WriteTextFile(path, AssetIds(ctx.projectRoot).Stamp(saved.text, path));
        if (!io.ok) { Report("save failed: " + io.error, true); return false; }     // the old file, if any, is intact

        for (const std::string& w : saved.warnings) Report("save: " + w, true);
        m_Path = path;
        RememberBaseline(ctx);
        PathChanged();
        Report("saved " + std::to_string(ctx.scene->EntityCount()) + " entities to '" + path + "'" +
               (saved.warnings.empty() ? std::string() : " (" + std::to_string(saved.warnings.size()) + " warning" + (saved.warnings.size() == 1 ? "" : "s") + ")"), false);
        return true;
    }

    bool SceneFileController::ReadFrom(EditorContext& ctx, const std::string& path, const std::string& copy)
    {
        if (!m_Hooks.makeBridge) return false;
        const auto started = std::chrono::steady_clock::now();
        const std::string label = path.empty() ? std::string("opening the scene") : "opening " + Called(path);
        const LoadProgress::Scope loading(label);
        std::string text;
        const SceneIO::IoResult io = copy.empty() ? SceneIO::ReadTextFile(path, text) : SceneIO::IoResult{ true, {} };
        if (!io.ok) { Report("open failed: " + io.error, true); return false; }
        if (copy.empty())
        {
            AssetIds ids(ctx.projectRoot);                       // files that were moved since are the same ones
            text = ids.Read(text);
            if (const std::string moved = ids.Describe(); !moved.empty()) Report("open: " + moved, false);
        }

        auto bridge = m_Hooks.makeBridge();
        if (!bridge) return false;
        const SceneSerializer::LoadResult r = copy.empty() ? SceneSerializer::Load(text, *ctx.scene, *bridge, { .label = label }) : SceneCopy::Load(copy, *ctx.scene, *bridge, label);
        if (!r.ok) { Report("open failed: " + r.error, true); return false; }            // the scene is untouched

        for (const std::string& w : r.warnings) Report("open: " + w, true);
        for (const std::string& w : r.missing) Report("open: " + w, true);
        m_KeepOriginal = r.warnings.empty() ? "" : "the file had problems when it was opened";
        if (!copy.empty() && !path.empty())
        {
            std::error_code none, gone;
            const auto saved = std::filesystem::last_write_time(path, none), copied = std::filesystem::last_write_time(SceneCopy::FileIn(copy), gone);
            if (!none && !gone && saved > copied) m_KeepOriginal = "the file was saved after the copy that was opened";
        }
        {
            // only what the opened scene names can be asked for again (undo history starts over): the rest of the sculpted grounds go
            std::set<uint64_t> named;
            for (auto [id, terrain] : ctx.scene->Registry().view<TerrainComponent>().each())
                if (terrain.settings.source == TerrainSettings::Source::Data) named.insert(terrain.settings.dataId);
            TerrainDataStore::Instance().RetainOnly(named);
        }
        ctx.selection.Clear();                                                          // its entity is not in the loaded scene
        ctx.hand.Clear();
        ctx.measure.Clear();                                                            // nor are the places it measured
        TransformSystem::Update(*ctx.scene);                                            // world matrices are not saved
        m_Path = path;
        RememberBaseline(ctx);                                                          // what a save would write now
        if (!copy.empty()) m_HasBaseline = false;                                       // (its file has something else)
        char took[32];
        std::snprintf(took, sizeof(took), " in %.1f s", std::chrono::duration<double>(std::chrono::steady_clock::now() - started).count());
        Report((copy.empty() ? "opened '" + path + "': " : "opened what was not saved" + (path.empty() ? std::string() : " of '" + path + "'") + ": ") + std::to_string(r.entities) + " entities" + took +
               (r.warnings.empty() ? std::string() : ", " + std::to_string(r.warnings.size()) + " warning" + (r.warnings.size() == 1 ? "" : "s")) +
               (r.missing.empty() ? std::string() : ", " + std::to_string(r.missing.size()) + (r.missing.size() == 1 ? " thing" : " things") + " not loaded (kept)"), false);
        Replaced();
        PathChanged();
        LoadProgress::HoldUntilDrawn(label);      // its shaders, plants and ground are made when it is first drawn
        return true;
    }

    // ---------------------------------------------------------------- the question
    void SceneFileController::OnImGui(EditorContext& ctx)
    {
        if (m_Pending == Action::None) return;
        if (m_OpenPopup) { ImGui::OpenPopup("Unsaved changes"); m_OpenPopup = false; }

        bool open = true;
        if (!ImGui::BeginPopupModal("Unsaved changes", &open, ImGuiWindowFlags_AlwaysAutoResize))
        {
            if (!open) m_Pending = Action::None;           // closed with the X: the same as Cancel
            return;
        }

        const std::string name = m_Path.empty() ? std::string("The scene") : "'" + std::filesystem::path(m_Path).filename().string() + "'";
        ImGui::Text("%s has changes that are not saved.", name.c_str());
        ImGui::Spacing();
        Choice choice = Choice::Cancel;
        bool answered = false;
        if (ImGui::Button("Save"))       { choice = Choice::Save;     answered = true; }
        ImGui::SameLine();
        if (ImGui::Button("Don't save")) { choice = Choice::DontSave; answered = true; }
        ImGui::SameLine();
        if (ImGui::Button("Cancel"))     { choice = Choice::Cancel;   answered = true; }
        if (answered) ImGui::CloseCurrentPopup();
        ImGui::EndPopup();
        if (answered) AnswerPending(ctx, choice);          // after EndPopup: the answer may open a file dialog or replace the scene
    }

    void SceneFileController::AnswerPending(EditorContext& ctx, Choice choice)
    {
        if (m_Pending == Action::None) return;
        const Action action = m_Pending;
        switch (choice)
        {
        case Choice::Save:
            m_Pending = Action::None;
            if (!m_Path.empty() || m_Hooks.pickSavePath)
            {
                if (Save(ctx)) Proceed(ctx, action);
            }
            else
            {
                m_AfterSave = action;                        // the name is asked for first: go on once it is saved (FinishSaveAs)
                SaveAs(ctx);
                if (!m_AskingName && m_AfterSave == action) m_AfterSave = Action::None;    // it could not even ask
            }
            break;
        case Choice::DontSave:
            Proceed(ctx, action);
            break;
        case Choice::Cancel:
            m_Pending = Action::None;
            break;
        }
        if (m_Pending == Action::None && m_AfterSave == Action::None)
            m_Requested = {};                              // an answer that did not go on: a requested file is forgotten
    }
}
