// AssetsBench with a scene file that is open, and files that are renamed, moved and deleted the way the editor does it. (asset_file_tools_tests, content_browser_tests)
#pragma once
#include "AssetsBench.h"
#include "editor/OpenNames.h"
#include "editor/PlatformDialogs.h"
#include "editor/SceneFileController.h"
#include "assets/AssetReferences.h"
#include <functional>

using FileMoves::Move;

struct Files : Bench
{
    std::unique_ptr<SceneFileController> file;
    std::vector<std::string> binned;
    std::string stuck;                                               // a file that cannot be deleted
    UndoHistory::Outcome told;

    Files()
    {
        SceneFileController::Hooks hooks;
        hooks.makeBridge = [this]() -> std::unique_ptr<IAssetBridge> { return std::make_unique<Through>(*disk); };
        hooks.pickSavePath = [this](const std::string&) { return root + "/assets/scenes/Main.dxscene"; };
        hooks.taker = history.Taker();
        hooks.log = [](const std::string& line, bool warning) { if (warning) std::printf("    ! %s\n", line.c_str()); };
        file = std::make_unique<SceneFileController>(std::move(hooks));
        ctx.files.SetOpenScene([this] { return file->Path(); });
        ctx.files.SetRecycler([this](const std::string& path) { if (!stuck.empty() && path.ends_with(stuck)) return false; binned.push_back(path); fs::create_directories(P(U(folder) + "/bin")); std::error_code ec; fs::rename(P(path), P(U(folder) + "/bin/" + U(P(path).filename())), ec); return !ec; });
        for (const char* f : { "assets/props/lamp.png", "assets/props/old/chair.png" }) File(root + "/" + f);
    }
    void OpenAndSave()
    {
        Open(SceneText());
        fs::create_directories(P(root + "/assets/scenes"));
        CHECK(file->SaveAs(ctx) || file->Save(ctx));
        CHECK(!file->Path().empty() && !Modified());
        panel.Rescan();
    }
    // As the editor asks in every frame, and as it asks before something else is opened
    bool Modified()
    {
        const bool modified = file->IsModified(ctx, history.Version(), history.StateNow());
        CHECK(file->IsModified(ctx) == modified);
        return modified;
    }
    void Record() { CHECK(history.Record(scene, *disk).ok); ctx.sceneState = history.State(); }
    std::string Now() { return SceneSerializer::Save(scene, *disk).text; }
    std::string OnDisk(const std::string& name) { std::string text; std::ifstream in(P(root + "/" + name), std::ios::binary); std::ostringstream s; s << in.rdbuf(); return s.str(); }
    static bool Says(const std::string& text, const std::string& name) { return text.find("\"" + name) != std::string::npos || text.find("/" + name) != std::string::npos; }

    // one frame of the browser and the dialog
    void Frame(const std::function<void()>& before = {})
    {
        if (before) before();
        ImGui::NewFrame();
        ctx.files.DrawDialog(ctx);
        ImGui::SetNextWindowPos(ImVec2(10, 10));
        ImGui::SetNextWindowSize(ImVec2(1260.0f, 440.0f));
        panel.OnImGui(ctx, &open);
        ImGui::Render();
        ServiceTextures();
    }
    void Key(ImGuiKey key) { Frame([&] { ImGui::GetIO().AddKeyEvent(key, true); }); Frame([&] { ImGui::GetIO().AddKeyEvent(key, false); }); Frame(); }
    void Type(const char* text) { Frame([&] { ImGui::GetIO().AddInputCharactersUTF8(text); }); Frame(); }
    // until what is asked for has been looked at
    bool Wait(const std::function<bool()>& until) { for (int i = 0; i < 2000; ++i) { Frame(); if (until()) return true; std::this_thread::sleep_for(std::chrono::milliseconds(1)); } return false; }
    bool Looked() { return Wait([&] { return !ctx.files.IsLooking(); }); }
    void Settle() { for (int i = 0; i < 60; ++i) { Frame(); std::this_thread::sleep_for(std::chrono::milliseconds(2)); } }     // (who uses it is on the list)
    void LookAt(const char* name) { if (g_look.empty()) return; Settle(); Picture(g_look + "/" + name + ".ppm"); }

    // what the editor does between two frames (Editor::ApplyFileRequests)
    AssetFileTools::Outcome Apply()
    {
        CHECK(ctx.files.IsPending());
        AssetFileTools::Outcome r = ctx.files.Apply(ctx);
        std::printf("    %s\n", r.message.c_str());
        if (!r.renamed.Empty())
        {
            const auto rekey = [&](auto& map) { std::remove_reference_t<decltype(map)> now; for (auto& [name, thing] : map) now[r.renamed.Now(name)] = thing; map = std::move(now); };
            rekey(disk->models);                                    // (the stand-in's library; the real one: ModelLibrary::Rename)
            rekey(disk->textures);
            for (auto& [name, texture] : disk->textures) if (texture) texture->SetDebugName(name);
            told = OpenNames{ ctx, history, file.get(), nullptr, &r.written }.Tell(r.renamed, {});
            CHECK(told.ok);
            for (const auto& w : told.warnings) std::printf("    ! %s\n", w.c_str());
        }
        for (const std::string& f : r.deleted) disk->library->Deleted(f);
        panel.FilesChanged(ctx, r);
        ctx.sceneState = history.State();
        ctx.sceneAssets.UpdateNow(ctx);
        return r;
    }
    AssetFileTools::Outcome Go(const std::string& from, const std::string& folder)
    {
        ctx.files.MoveTo(ctx, from, folder);
        CHECK(Looked());
        if (!ctx.files.IsPending()) { std::printf("    (refused)\n"); return { .ok = false }; }
        return Apply();
    }
};
