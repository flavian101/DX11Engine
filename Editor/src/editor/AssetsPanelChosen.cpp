// AssetsPanel, the part about what is chosen: the mouse on the tiles, the box, dragging, and what several files and folders can do together.
#include "dxpch.h"
#include "AssetsPanel.h"
#include "AssetBrowserWidgets.h"
#include "EditorContext.h"
#include "EditorTheme.h"
#include "PathPayload.h"
#include "assets/AssetCatalog.h"
#include "assets/AssetNames.h"
#include "assets/FileOps.h"
#include "imgui.h"
#include <algorithm>
#include <cmath>
#include <string_view>
#include <unordered_set>

namespace DXEngine
{
    using Assets::AssetEntry;
    using Assets::AssetKind;

    // ---------------------------------------------------------------- names
    std::string AssetsPanel::NameOf(const GridItem& item) const
    {
        if (item.folder) return item.folder->path;
        const AssetEntry* e = ShownAt(item.asset);
        return e ? e->path : std::string();
    }

    std::vector<std::string> AssetsPanel::ShownPaths() const
    {
        std::vector<std::string> all;
        all.reserve(m_Items.size());
        for (const GridItem& item : m_Items) all.push_back(NameOf(item));
        return all;
    }

    bool AssetsPanel::ShowsSelected() const
    {
        return !m_Selection.Empty() && std::any_of(m_Items.begin(), m_Items.end(), [&](const GridItem& item) { return m_Selection.Has(NameOf(item)); });
    }

    void AssetsPanel::ForgetUnseen()
    {
        if (m_Selection.Empty()) return;
        std::unordered_set<std::string> seen;
        for (const GridItem& item : m_Items) if (std::string name = NameOf(item); m_Selection.Has(name)) seen.insert(std::move(name));
        m_Selection.KeepOnly([&](const std::string& n) { return seen.count(n) != 0; });
    }

    void AssetsPanel::SelectAll()
    {
        std::vector<std::string> all;
        for (const GridItem& item : m_Items) if (!item.folder || m_Chip == Chip::All) all.push_back(NameOf(item));
        m_Selection.SetMany(all);
    }

    AssetFileTools::Targets AssetsPanel::SelectedTargets(const EditorContext& ctx, size_t* others) const
    {
        AssetFileTools::Targets all;
        if (others) *others = 0;
        for (const std::string& name : m_Selection.All())
        {
            const AssetEntry* e = AnyNamed(name);
            AssetFileTools::Target t = e ? TargetOf(ctx, *e) : IsFolder(name) ? AssetFileTools::Target{ StoredFolder(ctx, name), true } : AssetFileTools::Target{};
            if (t.Has()) all.push_back(std::move(t)); else if (others) ++*others;
        }
        return all;
    }

    const AssetsPanel::Chosen& AssetsPanel::AllChosen(const EditorContext& ctx)
    {
        Chosen& all = m_Chosen;
        const auto missing = [&]                                     // which models are not imported yet changes while they load
        {
            std::unordered_set<std::string_view> known;
            for (const ImportedModel& m : ctx.models.All()) known.insert(m.key);
            for (const std::string_view key : m_Imports.OnTheirWay()) known.insert(key);
            all.models.clear();
            for (size_t i = 0; i < all.modelKeys.size(); ++i) if (!known.count(all.modelKeys[i])) all.models.push_back(all.addable[i]);
        };
        if (m_ChosenSelection == m_Selection.Version() && m_ChosenItems == m_ItemsVersion) { missing(); return all; }
        m_ChosenSelection = m_Selection.Version();
        m_ChosenItems = m_ItemsVersion;
        all = {};
        std::vector<std::string> prefabs;
        for (const GridItem& item : m_Items)
        {
            const std::string name = NameOf(item);
            if (!m_Selection.Has(name)) continue;
            if (item.folder) { all.folders.push_back(name); continue; }
            const AssetEntry& e = *ShownAt(item.asset);
            all.files.push_back(e);
            all.bytes += e.sizeBytes;
            if (const SceneAsset* used = UsedInfo(e); used && used->missing) continue;
            if (e.kind == AssetKind::Prefab) prefabs.push_back(FullPath(e.path));
            if (e.kind != AssetKind::Model) continue;
            all.addable.push_back(FullPath(e.path));
            all.modelKeys.push_back(Assets::NormalizePath(all.addable.back()));
        }
        all.addable.insert(all.addable.end(), prefabs.begin(), prefabs.end());      // (the models first, as modelKeys has them)
        for (const std::string& n : m_Selection.All()) if (EntryNamed(n) || IsFolder(n)) all.canStar.push_back(n);
        all.targets = SelectedTargets(ctx, &all.others);
        missing();
        return all;
    }

    // ---------------------------------------------------------------- the mouse
    void AssetsPanel::Pressed(const std::string& name, const BrowserUi::ItemResult& result)
    {
        if (ImGui::IsItemClicked(ImGuiMouseButton_Right) && !m_Selection.Has(name)) m_Selection.Set(name);
        if (!result.clicked) return;
        m_PressedOn.clear();
        const ImGuiIO& io = ImGui::GetIO();
        if (io.KeyCtrl || io.KeyShift)
        {
            ForgetUnseen();
            m_Selection.Click(name, ShownPaths(), io.KeyCtrl, io.KeyShift);
        }
        else if (m_Selection.Has(name) && m_Selection.Count() > 1) m_PressedOn = name;       // all of them are dragged, or, released, only this one is chosen
        else m_Selection.Set(name);
    }

    // An empty place of the tiles was pressed: nothing is chosen, and a box may be drawn from there. 'origin': where the first tile is, in the contents.
    void AssetsPanel::BoxSelect(ImVec2 origin, float width, float tile)
    {
        const ImGuiIO& io = ImGui::GetIO();
        const float scale = EditorTheme::Scale();
        const ImVec2 window = ImGui::GetWindowPos(), size = ImGui::GetWindowSize(), scroll(ImGui::GetScrollX(), ImGui::GetScrollY());
        const ImVec2 mouse(io.MousePos.x - window.x + scroll.x, io.MousePos.y - window.y + scroll.y);
        if (ImGui::IsWindowHovered() && ImGui::IsMouseClicked(ImGuiMouseButton_Left) && !ImGui::IsAnyItemHovered())
        {
            const bool more = io.KeyCtrl || io.KeyShift;
            ForgetUnseen();
            m_BoxKeeps = more ? m_Selection.All() : std::vector<std::string>{};
            if (!more) m_Selection.Clear();
            m_PressedOn.clear();
            m_Box = true;
            m_BoxFrom = mouse;
        }
        if (!m_Box) return;
        if (!ImGui::IsMouseDown(ImGuiMouseButton_Left)) { m_Box = false; return; }
        if (!ImGui::IsMouseDragging(ImGuiMouseButton_Left)) return;

        const float above = window.y - io.MousePos.y, below = io.MousePos.y - (window.y + size.y);               // beyond the edge: on it goes
        if (above > 0.0f) ImGui::SetScrollY(scroll.y - (200.0f * scale + above * 8.0f) * io.DeltaTime);
        else if (below > 0.0f) ImGui::SetScrollY(std::min(ImGui::GetScrollMaxY(), scroll.y + (200.0f * scale + below * 8.0f) * io.DeltaTime));

        const ImVec2 min(std::min(m_BoxFrom.x, mouse.x), std::min(m_BoxFrom.y, mouse.y)), max(std::max(m_BoxFrom.x, mouse.x), std::max(m_BoxFrom.y, mouse.y));
        const float gap = 8.0f * scale;
        const int columns = m_ListView ? 1 : TileColumns(width, tile, gap);
        const ImVec2 cell = m_ListView ? ImVec2(width, BrowserUi::RowHeight()) : ImVec2(tile, BrowserUi::TileHeight(tile));
        const ImVec2 step(cell.x + gap, cell.y + (m_ListView ? 2.0f * scale : gap));
        std::vector<std::string> chosen = m_BoxKeeps;
        for (size_t i = 0; i < m_Items.size(); ++i)
        {
            if (m_Items[i].folder && m_Chip != Chip::All) continue;       // (as SelectAll)
            const float x = origin.x + step.x * static_cast<float>(i % static_cast<size_t>(columns)), y = origin.y + step.y * static_cast<float>(i / static_cast<size_t>(columns));
            if (x <= max.x && x + cell.x >= min.x && y <= max.y && y + cell.y >= min.y) chosen.push_back(NameOf(m_Items[i]));
        }
        m_Selection.SetMany(chosen);

        const EditorTheme::Palette& c = EditorTheme::Colors();
        const ImVec2 from(min.x + window.x - scroll.x, min.y + window.y - scroll.y), to(max.x + window.x - scroll.x, max.y + window.y - scroll.y);
        ImGui::GetWindowDrawList()->AddRectFilled(from, to, BrowserUi::Tint(c.accent, 0.18f));
        ImGui::GetWindowDrawList()->AddRect(from, to, BrowserUi::Tint(c.accent, 0.9f));
    }

    void AssetsPanel::Drag(EditorContext& ctx, const char* type, const std::string& held)
    {
        m_PressedOn.clear();                                         // (it is being dragged: all of them stay chosen)
        if (const ImGuiPayload* under = ImGui::GetDragDropPayload(); under && under->IsDataType(type)) { PathPayload::Keep(type); return; }
        const auto path = [&](const std::string& name)
        {
            const AssetEntry* e = AnyNamed(name);
            if (!e) return IsFolder(name) ? StoredFolder(ctx, name) : std::string();
            const SceneAsset* used = UsedInfo(*e);
            return used && used->missing ? std::string() : FullPath(e->path);
        };
        std::vector<std::string> paths{ path(held) };
        if (m_Selection.Has(held)) for (const GridItem& item : m_Items) if (const std::string name = NameOf(item); name != held && m_Selection.Has(name)) paths.push_back(path(name));
        PathPayload::Set(type, paths);
    }

    // ---------------------------------------------------------------- several at once
    void AssetsPanel::DrawFavouriteItem(const std::vector<std::string>& names)
    {
        if (names.empty()) return;
        const bool all = std::all_of(names.begin(), names.end(), [&](const std::string& n) { return m_Memory.IsFavourite(n); });
        if (ImGui::MenuItem(all ? "Remove from favourites" : "Add to favourites")) m_Memory.SetFavourites(names, !all);
    }

    // What can be done with all that is chosen, as menu items or as buttons.
    void AssetsPanel::DrawChosenActions(EditorContext& ctx, const Chosen& chosen, bool menu)
    {
        const EditorTheme::Palette& c = EditorTheme::Colors();
        const auto action = [&](const std::string& label, bool primary = false)
        {
            if (menu) return ImGui::MenuItem(label.c_str());
            if (primary) ImGui::PushStyleColor(ImGuiCol_Button, c.accent);
            const bool clicked = ImGui::Button(label.c_str(), ImVec2(-1.0f, primary ? ImGui::GetFrameHeight() * 1.1f : 0.0f));
            if (primary) ImGui::PopStyleColor();
            return clicked;
        };
        const auto line = [&] { if (menu) ImGui::Separator(); else ImGui::Spacing(); };

        if (!chosen.addable.empty())
        {
            ImGui::BeginDisabled(!ctx.scene);
            if (action(chosen.addable.size() == chosen.files.size() + chosen.folders.size() ? "Add to scene" : "Add " + std::to_string(chosen.addable.size()) + " to scene", true)) m_Imports.AddAllToScene(ctx, chosen.addable);
            if (chosen.addable.size() > 1)
            {
                if (ImGui::IsItemHovered()) ImGui::SetTooltip("All at once, when the last model is loaded: parts of one thing each at their own place,\nothers side by side ahead of the camera");
                if (action("Add at their own places")) m_Imports.AddAllToScene(ctx, chosen.addable, AssetImports::Placing::OwnPlaces);
                if (ImGui::IsItemHovered()) ImGui::SetTooltip("Each where its file has it (0, 0, 0): the parts of a building or a level fit together");
                if (action("Add side by side")) m_Imports.AddAllToScene(ctx, chosen.addable, AssetImports::Placing::SideBySide);
                if (ImGui::IsItemHovered()) ImGui::SetTooltip("In a row ahead of the camera");
            }
            ImGui::EndDisabled();
        }
        if (!chosen.models.empty())
        {
            if (action("Import only")) for (const std::string& path : chosen.models) m_Imports.RequestImport(path, false);
            if (action("Draw previews")) m_Pictures.AskForPreviews(chosen.models);
        }
        std::vector<std::string> pictures;
        for (const AssetEntry& e : chosen.files) if (e.kind == AssetKind::Texture && EntryNamed(e.path)) pictures.push_back(e.path);
        if (!pictures.empty() && pictures.size() == chosen.files.size() && chosen.folders.empty())
        {
            if (action("Make a material")) MakeMaterialOf(ctx, pictures);
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("Of these pictures: their names say which is the colour, the normal map, the ORM map ...");
        }
        if (m_View == View::Used)
        {
            std::vector<std::string> outside;
            std::vector<Uuid> users;
            for (const AssetEntry& e : chosen.files)
                if (const SceneAsset* used = UsedInfo(e))
                {
                    if (SceneAssets::CanCopyIn(*used) && !ctx.sceneAssets.IsCopying(used->stored)) outside.push_back(used->stored);
                    for (const Uuid& id : used->users) if (std::find(users.begin(), users.end(), id) == users.end()) users.push_back(id);
                }
            if (!outside.empty() && action("Copy " + std::to_string(outside.size()) + " into the project")) ctx.sceneAssets.CopyIn(ctx, outside);
            if (!users.empty() && ctx.scene && action("Select the objects that use them"))
            {
                std::vector<Entity> entities;
                for (const Uuid& id : users) if (const Entity e = ctx.scene->FindByUuid(id); e.IsValid()) entities.push_back(e);
                ctx.selection.SetMany(entities);
                ctx.revealSelection = true;
            }
        }
        line();

        const AssetFileTools::Targets& targets = chosen.targets;
        const size_t others = chosen.others;
        if (menu)
        {
            DrawFavouriteItem(chosen.canStar);
            ctx.files.DrawMenuItems(ctx, targets, others);
            ImGui::Separator();
            if (ImGui::MenuItem("Copy paths"))
            {
                std::string text;
                for (const std::string& folder : chosen.folders) text += StoredFolder(ctx, folder) + "\n";
                for (const AssetEntry& e : chosen.files) text += FullPath(e.path) + "\n";
                ImGui::SetClipboardText(text.c_str());
            }
            return;
        }
        const bool all = std::all_of(chosen.canStar.begin(), chosen.canStar.end(), [&](const std::string& n) { return m_Memory.IsFavourite(n); });
        if (!chosen.canStar.empty() && action(all ? "Remove from favourites" : "Add to favourites")) m_Memory.SetFavourites(chosen.canStar, !all);
        if (targets.empty()) return;
        if (action("Move to...")) ctx.files.AskMove(ctx, targets, others);
        if (action("Delete...")) ctx.files.AskDelete(ctx, targets, others);
    }

    std::string AssetsPanel::Describe(const Chosen& chosen)
    {
        std::string text;
        const auto add = [&](size_t n, const char* one, const char* many) { if (n) text += (text.empty() ? "" : ", ") + std::to_string(n) + " " + (n == 1 ? one : many); };
        std::array<size_t, Assets::kAssetKindCount> kinds{};
        for (const AssetEntry& e : chosen.files) ++kinds[static_cast<size_t>(e.kind)];
        const auto of = [&](AssetKind k) { return kinds[static_cast<size_t>(k)]; };
        add(chosen.folders.size(), "folder", "folders");
        add(of(AssetKind::Model), "model", "models");
        add(of(AssetKind::Texture), "texture", "textures");
        add(of(AssetKind::Skybox), "skybox", "skyboxes");
        add(of(AssetKind::Scene), "scene", "scenes");
        add(of(AssetKind::Prefab), "prefab", "prefabs");
        add(of(AssetKind::Material), "material", "materials");
        add(of(AssetKind::MaterialGraph), "material graph", "material graphs");
        add(of(AssetKind::Font), "font", "fonts");
        add(of(AssetKind::Sound), "sound", "sounds");
        add(of(AssetKind::Shader), "shader", "shaders");
        add(of(AssetKind::Other), "other file", "other files");
        return text;
    }

    // The right column while several are chosen.
    void AssetsPanel::DrawChosenDetails(EditorContext& ctx)
    {
        const float scale = EditorTheme::Scale();
        const EditorTheme::Palette& c = EditorTheme::Colors();
        const Chosen& chosen = AllChosen(ctx);

        // small pictures of the first of them
        const float side = 56.0f * scale, gap = 4.0f * scale;
        const size_t columns = std::max<size_t>(1, static_cast<size_t>((ImGui::GetContentRegionAvail().x + gap) / (side + gap)));
        const size_t all = chosen.files.size() + chosen.folders.size(), room = columns * 3, shown = std::min(all, room);
        ImDrawList* list = ImGui::GetWindowDrawList();
        const ImVec2 start = ImGui::GetCursorScreenPos();
        for (size_t i = 0; i < shown; ++i)
        {
            const ImVec2 min(start.x + static_cast<float>(i % columns) * (side + gap), start.y + static_cast<float>(i / columns) * (side + gap)), max(min.x + side, min.y + side);
            const ImVec2 center((min.x + max.x) * 0.5f, (min.y + max.y) * 0.5f);
            list->AddRectFilled(min, max, IM_COL32(22, 24, 29, 255), 4.0f * scale);
            if (i + 1 == shown && all > room)                        // no room for the others
            {
                const std::string more = "+" + std::to_string(all - shown + 1);
                const ImVec2 size = ImGui::CalcTextSize(more.c_str());
                list->AddText(ImVec2(center.x - size.x * 0.5f, center.y - size.y * 0.5f), BrowserUi::Tint(c.textDim), more.c_str());
                break;
            }
            if (i < chosen.folders.size()) { EditorIcons::Draw(list, Icon::Folder, center, side * 0.5f, BrowserUi::Tint(c.kindFolder)); continue; }
            const AssetEntry& e = chosen.files[i - chosen.folders.size()];
            const SceneAsset* used = UsedInfo(e);
            const bool missing = used && used->missing;
            const ThumbnailCache::Thumb thumb = missing ? ThumbnailCache::Thumb{} : Thumbnail(e);
            if (thumb.Ready()) BrowserUi::DrawContained(list, thumb.texture, min, max, thumb.width, thumb.height, 4.0f * scale);
            else EditorIcons::Draw(list, BrowserUi::KindIcon(e.kind), center, side * 0.45f, BrowserUi::Tint(missing ? c.danger : BrowserUi::KindColor(e.kind), 0.8f));
        }
        ImGui::Dummy(ImVec2(static_cast<float>(columns) * (side + gap) - gap, static_cast<float>((shown + columns - 1) / columns) * (side + gap)));

        ImGui::Text("%zu selected", all);
        ImGui::PushTextWrapPos();
        ImGui::TextColored(c.textDim, "%s", Describe(chosen).c_str());
        ImGui::PopTextWrapPos();
        if (!chosen.files.empty()) ImGui::TextColored(c.textDim, "%s%s", Assets::FormatBytes(chosen.bytes).c_str(), chosen.folders.empty() ? "" : " (without the folders)");
        ImGui::Separator();
        ImGui::Spacing();
        DrawChosenActions(ctx, chosen, false);
    }
}
