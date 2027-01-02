// AssetsPanel, one file: its menu, what is said about it while the mouse rests on it, and the right column with its picture, its facts and what can be done with it.
#include "dxpch.h"
#include "AssetsPanel.h"
#include "AssetBrowserWidgets.h"
#include "EditorContext.h"
#include "EditorIcons.h"
#include "EditorTheme.h"
#include "MaterialTools.h"
#include "PlatformDialogs.h"
#include "PrefabTools.h"
#include "assets/AssetNames.h"
#include "assets/FileOps.h"
#include "assets/model/ModelAsset.h"
#include "inspector/SoundField.h"
#include "imgui.h"
#include <algorithm>
#include <cstdio>
#include <filesystem>

namespace fs = std::filesystem;

namespace DXEngine
{
    using namespace BrowserUi;
    using Assets::AssetEntry;
    using Assets::AssetKind;
    using FileOps::ToPath;
    using FileOps::Utf8;

    // What the scene's own list offers for a file, as menu items or as buttons.
    void AssetsPanel::DrawUsedActions(EditorContext& ctx, const SceneAsset& asset, bool menu)
    {
        const EditorTheme::Palette& c = EditorTheme::Colors();
        const auto action = [&](const char* label, bool primary)
        {
            if (menu) return ImGui::MenuItem(label);
            if (primary) ImGui::PushStyleColor(ImGuiCol_Button, c.accent);
            const bool clicked = ImGui::Button(label, ImVec2(-1.0f, primary ? ImGui::GetFrameHeight() * 1.1f : 0.0f));
            if (primary) ImGui::PopStyleColor();
            return clicked;
        };
        const bool another = asset.lacks || asset.unreadable;
        if ((asset.missing || another) && !asset.ground && action(asset.missing ? "Find file..." : "Use another file...", true)) ctx.sceneAssets.AskWhereIs(asset);
        if ((asset.notLoaded || another) && action("Load again", asset.notLoaded)) ctx.sceneAssets.LoadAgain();
        if (SceneAssets::CanCopyIn(asset) && !ctx.sceneAssets.IsCopying(asset.stored) && action("Copy into the project", !asset.lacks && !asset.notLoaded)) ctx.sceneAssets.CopyIn(ctx, { asset.stored });
        if (!asset.users.empty() && ctx.scene && action("Select the objects that use it", false))
        {
            std::vector<Entity> users;
            for (const Uuid& id : asset.users) if (const Entity e = ctx.scene->FindByUuid(id); e.IsValid()) users.push_back(e);
            ctx.selection.SetMany(users);
            ctx.revealSelection = true;
        }
    }

    void AssetsPanel::DrawAssetMenu(EditorContext& ctx, const AssetEntry& e)
    {
        const std::string full = FullPath(e.path);
        if (const SceneAsset* used = UsedInfo(e))
        {
            const SceneAsset asset = *used;
            DrawUsedActions(ctx, asset, true);
            if (asset.missing) { if (ImGui::MenuItem("Copy path")) ImGui::SetClipboardText(full.c_str()); return; }
            ImGui::Separator();
        }
        switch (e.kind)
        {
        case AssetKind::Model:
        {
            const ImportedModel* imported = ctx.models.Find(full);
            const bool idle = !m_Imports.IsPending(full);
            if (ImGui::MenuItem("Add to scene")) m_Imports.RequestImport(full, true);
            if (ImGui::MenuItem("Add at its own place (0, 0, 0)")) m_Imports.AddAllToScene(ctx, { full }, AssetImports::Placing::OwnPlaces);
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("Where its file has it, not ahead of the camera: for a part of a building or a level");
            if (ImGui::MenuItem("Add where I am looking")) m_Imports.AddAllToScene(ctx, { full }, AssetImports::Placing::Ahead);
            ImGui::Separator();
            if (imported)
            {
                if (ImGui::MenuItem("Reimport", nullptr, false, idle)) m_Imports.RequestImport(full, false, true);
                if (ImGui::MenuItem("Unload (what is in the scene stays)", nullptr, false, idle))
                {
                    ctx.models.Remove(full);
                    m_Log.Info("Unloaded " + Assets::FileStem(full));
                }
            }
            else
            {
                if (ImGui::MenuItem("Import only", nullptr, false, idle)) m_Imports.RequestImport(full, false);
                if (ImGui::MenuItem("Draw preview", nullptr, false, idle)) m_Imports.RequestImport(full, false, false, true);
            }
            break;
        }
        case AssetKind::Skybox:
            if (ImGui::MenuItem("Set as scene sky")) SetSky(ctx, e);
            break;
        case AssetKind::Sound:
            if (ImGui::MenuItem(SoundField::IsHeard(ctx, full) ? "Stop" : "Listen to it")) ctx.sounds.Listen(SoundField::IsHeard(ctx, full) ? std::string() : full);
            if (ImGui::MenuItem("Put it into the scene", nullptr, false, ctx.scene != nullptr)) m_Imports.AddAllToScene(ctx, { full });
            break;
        case AssetKind::Scene:
            if (ImGui::MenuItem("Open scene", nullptr, false, static_cast<bool>(m_OpenScene))) m_OpenScene(ctx, full);
            break;
        case AssetKind::Prefab:
        {
            const std::string stored = AssetNames::ToStoredPath(full, ctx.projectRoot);
            if (ImGui::MenuItem("Place in the scene", nullptr, false, ctx.scene != nullptr)) m_Imports.AddAllToScene(ctx, { full });
            if (ImGui::MenuItem("Select its copies", nullptr, false, ctx.scene != nullptr)) ctx.selection.SetMany(Prefabs::Copies(*ctx.scene, stored));
            break;
        }
        case AssetKind::Material:
            if (ImGui::MenuItem("Put on the selected objects", nullptr, false, ctx.scene && ctx.selection.Get().IsValid())) UseMaterial(ctx, e);
            break;
        case AssetKind::MaterialGraph:
            if (ImGui::MenuItem("Open the graph")) MaterialTools::OpenGraph(ctx, full);
            break;
        case AssetKind::Texture:
            if (ImGui::MenuItem("Show details")) { SelectPath(e.path); m_ShowDetails = true; }
            if (EntryNamed(e.path) && ImGui::MenuItem("Make a material")) MakeMaterialOf(ctx, MaterialTools::SetOf(e, m_Entries));
            if (EntryNamed(e.path) && ImGui::IsItemHovered()) ImGui::SetTooltip("With the pictures beside it that belong to it: normal, roughness, ORM ...");
            break;
        default:
            break;
        }
        ImGui::Separator();
        if (EntryNamed(e.path)) DrawFavouriteItem({ e.path });
        if (const AssetFileTools::Target target = TargetOf(ctx, e); target.Has())
        {
            ctx.files.DrawMenuItems(ctx, target);
            ImGui::Separator();
        }
        if (ImGui::MenuItem("Show in file explorer")) PlatformDialogs::RevealInFileBrowser(Utf8(fs::absolute(ToPath(full))));
        if (ImGui::MenuItem("Copy path")) ImGui::SetClipboardText(full.c_str());
    }

    void AssetsPanel::DrawTooltip(EditorContext& ctx, const AssetEntry& e)
    {
        const EditorTheme::Palette& c = EditorTheme::Colors();
        const std::string full = FullPath(e.path);
        ImGui::TextUnformatted(e.name.c_str());
        ImGui::TextColored(c.textDim, "%s", e.path.c_str());
        if (const SceneAsset* used = UsedInfo(e))
        {
            if (used->missing)
            {
                ImGui::TextColored(c.danger, "There is no such file.");
                ImGui::TextColored(c.textDim, used->ground ? "The scene keeps the shape's name; put the file back to have the ground again."
                                                           : "Double click to say where it is now. What the scene says about it is kept until then.");
                return;
            }
            if (used->unreadable) ImGui::TextColored(c.warning, "It could not be read: the log below says why.");
            if (used->notLoaded) ImGui::TextColored(c.warning, "The scene was opened without it.");
            if (used->lacks)     ImGui::TextColored(c.warning, "The scene asks for a part it does not have.");
            if (used->outside)   ImGui::TextColored(c.warning, "Outside the project's folder: moving the project, or giving it to somebody, leaves it behind.");
        }
        ImGui::TextColored(c.textDim, "%s  -  %s", Assets::AssetKindName(e.kind), Assets::FormatBytes(e.sizeBytes).c_str());

        switch (e.kind)
        {
        case AssetKind::Model:
            if (const ImportedModel* model = ctx.models.Find(full))
            {
                const ModelAsset& a = *model->asset;
                ImGui::TextColored(c.success, "Imported: %zu meshes, %zu triangles, %zu materials", a.meshes.size(), a.GetTotalTriangleCount(), a.materials.size());
                if (!a.warnings.empty()) ImGui::TextColored(c.warning, "%zu import warnings", a.warnings.size());
            }
            else
                ImGui::TextColored(c.textDim, "Not imported yet. Double click to import it and add it to the scene.");
            break;
        case AssetKind::Texture:
        case AssetKind::Skybox:
        {
            const ThumbnailCache::Thumb t = m_Pictures.Of(e);
            if (t.sourceWidth > 0) ImGui::TextColored(c.textDim, "%d x %d%s", t.sourceWidth, t.sourceHeight, t.hdr ? "  (HDR)" : "");
            if (t.state == ThumbnailCache::State::Failed) ImGui::TextColored(c.warning, "Cannot show a picture: %s", t.error.c_str());
            if (e.kind == AssetKind::Skybox)
                ImGui::TextColored(c.textDim, e.isCubeMap ? "Six faces. Double click to make it the scene's sky." : "Double click to make it the scene's sky (it lights the scene too).");
            else
                ImGui::TextColored(c.textDim, "Drag it onto a texture field (a material, a terrain layer) to use it.");
            break;
        }
        case AssetKind::Sound:
            ImGui::TextColored(c.textDim, "Double click to listen to it. Drag it into the viewport to have it heard from there.");
            break;
        case AssetKind::Scene:
            ImGui::TextColored(c.textDim, "Double click to open it.");
            break;
        case AssetKind::Prefab:
            ImGui::TextColored(c.textDim, "Double click or drag it into the viewport to place a copy.");
            break;
        case AssetKind::Material:
            ImGui::TextColored(c.textDim, "Drag it onto an object. Double click puts it on the selected ones.");
            break;
        case AssetKind::MaterialGraph:
            ImGui::TextColored(c.textDim, "An effect for materials. Double click to open it; a material takes it in the Inspector, under Graph.");
            break;
        default:
            break;
        }
    }

    // ---------------------------------------------------------------- the right column
    void AssetsPanel::DrawDetails(EditorContext& ctx)
    {
        const float scale = EditorTheme::Scale();
        const EditorTheme::Palette& c = EditorTheme::Colors();
        if (m_Selection.Count() > 1) { DrawChosenDetails(ctx); return; }
        const AssetEntry* selected = Selected();
        if (!selected)
        {
            ImGui::Dummy(ImVec2(0.0f, ImGui::GetContentRegionAvail().y * 0.30f));
            CenteredText("Select an asset to see it larger and what it is.", c.textDim);
            return;
        }
        const AssetEntry e = *selected;                           // a copy: a rescan from the buttons below must not leave it dangling
        const std::string full = FullPath(e.path);

        const SceneAsset* found = UsedInfo(e);
        const std::unique_ptr<const SceneAsset> used = found ? std::make_unique<const SceneAsset>(*found) : nullptr;
        const bool missing = used && used->missing;

        // ---- the picture
        ThumbnailCache::Thumb thumb;
        if (!missing) thumb = m_Pictures.Of(e, ThumbnailCache::kPreviewSize);
        const float side = std::min(ImGui::GetContentRegionAvail().x, (missing ? 72.0f : 300.0f) * scale);      // (nothing to see: what to do about it comes first)
        {
            ImDrawList* list = ImGui::GetWindowDrawList();
            const ImVec2 min = ImGui::GetCursorScreenPos();
            const ImVec2 max(min.x + side, min.y + side);
            ImGui::Dummy(ImVec2(side, side));
            list->AddRectFilled(min, max, IM_COL32(22, 24, 29, 255), 6.0f * scale);
            if (thumb.Ready())
                BrowserUi::DrawContained(list, thumb.texture, ImVec2(min.x + 4.0f * scale, min.y + 4.0f * scale), ImVec2(max.x - 4.0f * scale, max.y - 4.0f * scale),
                                         thumb.width, thumb.height, 4.0f * scale);
            else
                EditorIcons::Draw(list, BrowserUi::KindIcon(e.kind), ImVec2((min.x + max.x) * 0.5f, (min.y + max.y) * 0.5f), side * 0.3f,
                                  BrowserUi::Tint(missing ? c.danger : BrowserUi::KindColor(e.kind), 0.6f));
            list->AddRectFilled(ImVec2(min.x + 4.0f * scale, max.y - 4.0f * scale), ImVec2(max.x - 4.0f * scale, max.y - 1.0f * scale),
                                BrowserUi::Tint(BrowserUi::KindColor(e.kind)), 2.0f);
        }
        ImGui::Spacing();

        // ---- the name and what it is
        ImGui::PushTextWrapPos();
        ImGui::TextUnformatted(Title(e).c_str());
        ImGui::PopTextWrapPos();
        ImGui::TextColored(BrowserUi::KindColor(e.kind), "%s", Caption(e).c_str());
        ImGui::Separator();
        ImGui::Spacing();

        if (used)
        {
            ImGui::PushTextWrapPos();
            if (missing) ImGui::TextColored(c.danger, used->ground ? "This file is missing. The scene keeps its name: put it back to have the ground again."
                                                                  : "This file is missing. The scene keeps what it says about it.");
            else if (used->unreadable) ImGui::TextColored(c.warning, "This file is there, but could not be read (the log below says why). The scene keeps what it says about it.");
            else if (used->notLoaded) ImGui::TextColored(c.warning, "The scene was opened without it.");
            else if (used->lacks)     ImGui::TextColored(c.warning, "The scene asks for a part that this file does not have: it is not quite the file it was. The scene keeps what it says about it.");
            else if (used->outside)   ImGui::TextColored(c.warning, "Outside the project's folder: moving the project, or giving it to somebody, leaves it behind.");
            ImGui::PopTextWrapPos();
            ImGui::Spacing();
            DrawUsedActions(ctx, *used, false);
            ImGui::Spacing();
        }
        Field("Path", e.path);
        if (used)
        {
            const size_t users = used->users.size();
            Field("Used by", (users == 0 ? std::string() : std::to_string(users) + (users == 1 ? " object" : " objects")) + (used->environment ? users ? ", and the sky or its light" : "The sky or its light" : ""));
        }
        if (missing) return;
        Field("Size", Assets::FormatBytes(e.sizeBytes));

        // ---- what it is made of
        if (e.kind == AssetKind::Texture || (e.kind == AssetKind::Skybox && !e.isCubeMap))
        {
            if (thumb.sourceWidth > 0)
                Field("Dimensions", std::to_string(thumb.sourceWidth) + " x " + std::to_string(thumb.sourceHeight) + (thumb.hdr ? "   (floating point)" : ""));
            if (thumb.state == ThumbnailCache::State::Failed)
                Field("Preview", "Cannot be shown: " + thumb.error);
        }
        if (e.isCubeMap)
        {
            std::string faces;
            for (const std::string& face : e.faces)
                faces += (faces.empty() ? "" : "\n") + Utf8(ToPath(face).filename());
            Field("Faces (back, bottom, front, left, right, top)", faces);
        }

        // ---- actions
        const float buttonH = ImGui::GetFrameHeight() * 1.1f;
        const ImVec2 wide(-1.0f, buttonH);
        switch (e.kind)
        {
        case AssetKind::Model:
        {
            const ImportedModel* model = ctx.models.Find(full);
            const bool pending = m_Imports.IsPending(full);
            if (model)
            {
                const ModelAsset& a = *model->asset;
                std::string contents = std::to_string(a.meshes.size()) + " meshes, " + std::to_string(a.GetTotalTriangleCount()) + " triangles\n" +
                                       std::to_string(a.materials.size()) + " materials, " + std::to_string(a.nodes.size()) + " nodes";
                const auto also = [&](size_t n, const char* one, const char* many) { if (n) contents += "\n" + std::to_string(n) + " " + (n == 1 ? one : many); };
                also(a.lights.size(), "light", "lights");
                also(a.effects.size(), "particle effect", "particle effects");
                also(a.GetSolidCount(), "collision shape (solid, not seen)", "collision shapes (solid, not seen)");
                Field("Contents", contents);
                if (a.IsSkinned())
                    Field("Animation", std::to_string(a.skeleton->GetBoneCount()) + " bones, " + std::to_string(a.clips.size()) + " clips");
                char info[96];
                std::snprintf(info, sizeof(info), "%.0f ms, added to the scene %zu times", model->importMs, model->instances);
                Field("Imported", info);
                if (!a.warnings.empty() && ImGui::CollapsingHeader(("Warnings (" + std::to_string(a.warnings.size()) + ")").c_str()))
                    for (const std::string& w : a.warnings)
                    {
                        ImGui::PushStyleColor(ImGuiCol_Text, c.warning);
                        ImGui::TextWrapped("%s", w.c_str());
                        ImGui::PopStyleColor();
                    }
            }
            else
                Field("Imported", pending ? "It is being imported." : "Not yet. Adding it to the scene imports it.");

            if (m_ImportSettings.Draw(full, model ? model->asset.get() : nullptr, pending) == ModelImportSettingsEditor::Action::Reimport)
                m_Imports.RequestImport(full, false, true);
            ImGui::Spacing();

            ImGui::PushStyleColor(ImGuiCol_Button, c.accent);
            if (ImGui::Button("Add to scene", wide)) m_Imports.RequestImport(full, true);
            ImGui::PopStyleColor();
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("A building, a part of one, or its lights: where they fit together (0, 0, 0, or where the rest of it is).\nAnything else: ahead of the camera");
            if (ImGui::Button("Add at its own place", ImVec2(-1.0f, 0.0f))) m_Imports.AddAllToScene(ctx, { full }, AssetImports::Placing::OwnPlaces);
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("Where its file has it (0, 0, 0), not ahead of the camera: for a part of a building or a level");
            ImGui::BeginDisabled(pending);
            if (model)
            {
                if (ImGui::Button("Reimport", ImVec2(-1.0f, 0.0f))) m_Imports.RequestImport(full, false, true);
                if (ImGui::Button("Unload", ImVec2(-1.0f, 0.0f)))
                {
                    ctx.models.Remove(full);
                    m_Log.Info("Unloaded " + Assets::FileStem(full) + " (what is in the scene stays)");
                }
            }
            else if (thumb.state == ThumbnailCache::State::Missing && ImGui::Button("Draw preview only", ImVec2(-1.0f, 0.0f)))
                m_Imports.RequestImport(full, false, false, true);
            ImGui::EndDisabled();
            break;
        }
        case AssetKind::Skybox:
            ImGui::PushStyleColor(ImGuiCol_Button, c.accent);
            if (ImGui::Button("Set as scene sky", wide)) SetSky(ctx, e);
            ImGui::PopStyleColor();
            break;
        case AssetKind::Sound:
        {
            const bool heard = SoundField::IsHeard(ctx, full);
            ImGui::PushStyleColor(ImGuiCol_Button, c.accent);
            if (ImGui::Button(heard ? "Stop" : "Listen to it", wide)) ctx.sounds.Listen(heard ? std::string() : full);
            ImGui::PopStyleColor();
            if (ctx.soundMuted) ImGui::TextColored(c.textDim, "The editor is muted (beside Play).");
            ImGui::BeginDisabled(!ctx.scene);
            if (ImGui::Button("Put it into the scene", ImVec2(-1.0f, 0.0f))) m_Imports.AddAllToScene(ctx, { full });
            ImGui::EndDisabled();
            break;
        }
        case AssetKind::Scene:
            ImGui::BeginDisabled(!m_OpenScene);
            ImGui::PushStyleColor(ImGuiCol_Button, c.accent);
            if (ImGui::Button("Open scene", wide)) m_OpenScene(ctx, full);
            ImGui::PopStyleColor();
            ImGui::EndDisabled();
            break;
        case AssetKind::Prefab:
        {
            const std::string stored = AssetNames::ToStoredPath(full, ctx.projectRoot);
            if (ctx.scene) Field("Copies in this scene", std::to_string(Prefabs::Copies(*ctx.scene, stored).size()));
            ImGui::BeginDisabled(!ctx.scene);
            ImGui::PushStyleColor(ImGuiCol_Button, c.accent);
            if (ImGui::Button("Place in the scene", wide)) m_Imports.AddAllToScene(ctx, { full });
            ImGui::PopStyleColor();
            ImGui::EndDisabled();
            break;
        }
        case AssetKind::Material:
            ImGui::BeginDisabled(!ctx.scene || !ctx.selection.Get().IsValid());
            ImGui::PushStyleColor(ImGuiCol_Button, c.accent);
            if (ImGui::Button("Put on the selected objects", wide)) UseMaterial(ctx, e);
            ImGui::PopStyleColor();
            ImGui::EndDisabled();
            break;
        case AssetKind::MaterialGraph:
            if (ImGui::Button("Open the graph", wide)) MaterialTools::OpenGraph(ctx, full);
            break;
        case AssetKind::Texture:
            if (m_TextureSettings.Draw(full, static_cast<uint32_t>(std::max(thumb.sourceWidth, 0)), static_cast<uint32_t>(std::max(thumb.sourceHeight, 0)), ctx.device))
                m_Log.Info(Assets::FileStem(full) + ": its settings were saved; what shows it reads it again");
            ImGui::Spacing();
            if (EntryNamed(e.path) && ImGui::Button("Make a material", ImVec2(-1.0f, 0.0f))) MakeMaterialOf(ctx, MaterialTools::SetOf(e, m_Entries));
            break;
        default:
            break;
        }
        if (ImGui::Button("Show in file explorer", ImVec2(-1.0f, 0.0f)))
            PlatformDialogs::RevealInFileBrowser(Utf8(fs::absolute(ToPath(full))));
    }
}
