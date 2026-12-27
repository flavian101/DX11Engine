#include "dxpch.h"
#include "AssetPicker.h"
#include "AssetsPanel.h"
#include "AssetBrowserWidgets.h"
#include "EditorIcons.h"
#include "EditorTheme.h"
#include "PlatformDialogs.h"
#include "PropertyGrid.h"
#include "assets/AssetCatalog.h"
#include "assets/AssetNames.h"
#include "assets/AssetReferences.h"

#include "imgui.h"
#include <algorithm>
#include <atomic>
#include <cctype>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <memory>
#include <thread>
#include <unordered_map>

namespace DXEngine::AssetPicker
{
    namespace
    {
        IAssetSource* g_Source = nullptr;
        char g_Search[96] = {};                  // one list is open at a time: one search box

        std::string Lower(std::string s)
        {
            for (char& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
            return s;
        }

        std::string ExtensionOf(const std::string& path)
        {
            const size_t slash = path.find_last_of("/\\");
            const size_t dot = path.find_last_of('.');
            if (dot == std::string::npos || (slash != std::string::npos && dot < slash)) return {};
            return Lower(path.substr(dot));
        }

        std::string ProjectRoot()
        {
            std::error_code ec;
            return std::filesystem::current_path(ec).generic_string();
        }

        // Every way of naming one file ("assets/a.png", "D:/Game/assets/a.png", "assets\\a.png") as the one the project stores.
        std::string Stored(const std::string& path)
        {
            if (path.empty()) return {};
            return AssetNames::ToStoredPath(path, ProjectRoot());
        }

        Icon KindIcon(Kind kind)
        {
            switch (kind)
            {
            case Kind::Model:       return Icon::Mesh;
            case Kind::Environment: return Icon::Sky;
            case Kind::Foliage:     return Icon::File;
            case Kind::Scatter:     return Icon::File;
            case Kind::Rock:        return Icon::Mesh;
            case Kind::Material:    return Icon::Material;
            case Kind::MaterialGraph: return Icon::States;
            case Kind::Scene:       return Icon::SceneFile;
            case Kind::Font:        return Icon::Letters;
            case Kind::Sound:       return Icon::Sound;
            default:                return Icon::Image;
            }
        }

        const char* KindPlural(Kind kind)
        {
            switch (kind)
            {
            case Kind::Model:       return "models";
            case Kind::Environment: return "sky images";
            case Kind::Heightmap:   return "heightmaps";
            case Kind::Foliage:     return "foliage assets";
            case Kind::Rock:        return "rock files";
            case Kind::Scatter:     return "scatter presets";
            case Kind::Material:    return "materials";
            case Kind::MaterialGraph: return "material graphs";
            case Kind::Scene:       return "scenes";
            case Kind::Font:        return "fonts";
            case Kind::Sound:       return "sounds";
            default:                return "textures";
            }
        }

        std::function<std::string()> DefaultBrowse(Kind kind)
        {
            switch (kind)
            {
            case Kind::Model:       return [] { return PlatformDialogs::OpenModelFile(); };
            case Kind::Environment: return [] { return PlatformDialogs::OpenEnvironmentFile(); };
            case Kind::Heightmap:   return [] { return PlatformDialogs::OpenHeightmapFile(); };
            case Kind::Foliage:     return [] { return PlatformDialogs::OpenFoliageFile(); };
            case Kind::Rock:        return [] { return PlatformDialogs::OpenRockFile(); };
            case Kind::Scatter:     return [] { return PlatformDialogs::OpenScatterFile(); };
            case Kind::Material:    return [] { return PlatformDialogs::OpenMaterialFile(); };
            case Kind::MaterialGraph: return [] { return PlatformDialogs::OpenMaterialGraphFile(); };
            case Kind::Scene:       return [] { return PlatformDialogs::OpenSceneFile(); };
            case Kind::Font:        return [] { return PlatformDialogs::OpenFontFile(); };
            case Kind::Sound:       return [] { return PlatformDialogs::OpenSoundFile(); };
            default:                return [] { return PlatformDialogs::OpenImageFile(); };
            }
        }

        // The project's entry for a stored path (null: not in the assets folder, or no source).
        const Assets::AssetEntry* FindEntry(const std::string& stored)
        {
            if (!g_Source || stored.empty()) return nullptr;
            for (const Assets::AssetEntry& e : g_Source->Entries())
                if (!e.isCubeMap && g_Source->FullPath(e) == stored) return &e;
            return nullptr;
        }

        // A disk of another computer: one that cannot be reached is waited for, for seconds.
        bool IsRemote(const std::string& path)
        {
            if (path.rfind("//", 0) == 0 || path.rfind("\\\\", 0) == 0) return true;
            if (path.size() < 3 || path[1] != ':') return false;
            const char drive[] = { path[0], ':', '\\', '\0' };
            return GetDriveTypeA(drive) == DRIVE_REMOTE;
        }

        // Whether the file a field names is not there; looked at once a second at most, and on another thread where that can take long (until
        // it has an answer, the file counts as there).
        bool IsMissing(const std::string& stored)
        {
            if (stored.empty() || !AssetReferences::LooksLikeAsset(stored)) return false;
            struct Answer { std::atomic<bool> known = false, missing = false; };
            struct Seen { double at = -1.0; bool missing = false; std::shared_ptr<Answer> next; };
            static std::unordered_map<std::string, Seen> all;
            if (all.size() > 512) all.clear();
            const double now = ImGui::GetTime();
            Seen& seen = all[stored];
            if (seen.next)
            {
                if (!seen.next->known) return seen.missing;
                seen.missing = seen.next->missing;
                seen.next.reset();
                seen.at = now;
            }
            if (seen.at >= 0.0 && now >= seen.at && now - seen.at < 1.0) return seen.missing;
            const std::string path = AssetNames::FromStoredPath(stored, ProjectRoot());
            const auto look = [path] { std::error_code ec; return !std::filesystem::exists(std::filesystem::path(std::u8string(path.begin(), path.end())), ec); };
            if (IsRemote(path))
            {
                seen.next = std::make_shared<Answer>();
                std::thread([look, answer = seen.next] { answer->missing = look(); answer->known = true; }).detach();
                return seen.missing;
            }
            seen.at = now;
            return seen.missing = look();
        }

        std::string DisplayName(const std::string& path)
        {
            const std::string stem = Assets::FileStem(path);
            return stem.empty() ? path : stem;
        }

        // A file from outside the project: copied in, with everything it needs.
        std::string FolderOf(const Options& options) { return options.kind == Kind::Model ? "models" : options.importFolder ? options.importFolder : ""; }

        std::string Import(const Options& options)
        {
            const std::function<std::string()> browse = options.browse ? options.browse : DefaultBrowse(options.kind);
            const std::string picked = browse();
            if (picked.empty()) return {};
            const std::string stored = Stored(picked);
            if (!g_Source || AssetNames::IsEngineName(stored) || (!stored.empty() && stored.rfind("assets/", 0) == 0)) return stored;      // already in the project
            const std::string copy = g_Source->CopyIntoProject(picked, FolderOf(options));
            return copy.empty() ? stored : copy;
        }

        void DrawThumb(ImDrawList* dl, ImVec2 min, float side, ImTextureID texture, int w, int h, Kind kind, bool loading)
        {
            const ImVec2 max(min.x + side, min.y + side);
            dl->AddRectFilled(min, max, ImGui::GetColorU32(ImGuiCol_FrameBgActive), 3.0f);
            if (texture)
                BrowserUi::DrawContained(dl, texture, min, max, w > 0 ? w : 1, h > 0 ? h : 1, 3.0f);
            else
            {
                const float alpha = loading ? 0.45f + 0.35f * static_cast<float>(std::sin(ImGui::GetTime() * 5.0)) : 0.9f;
                EditorIcons::Draw(dl, KindIcon(kind), ImVec2(min.x + side * 0.5f, min.y + side * 0.5f), side * 0.6f,
                                  BrowserUi::Tint(EditorTheme::Colors().textDim, alpha));
            }
        }

        // The list under the field. Returns true with 'chosen' set when the user took one.
        bool DrawList(const Options& options, const std::string& current, std::string& chosen)
        {
            const float scale = EditorTheme::Scale();
            const EditorTheme::Palette& c = EditorTheme::Colors();
            bool took = false;

            if (ImGui::IsWindowAppearing()) ImGui::SetKeyboardFocusHere();
            ImGui::SetNextItemWidth(-FLT_MIN);
            const bool enter = ImGui::InputTextWithHint("##search", "Search...", g_Search, sizeof(g_Search), ImGuiInputTextFlags_EnterReturnsTrue);
            const std::string needle = Lower(g_Search);

            const auto fits = [&](const Assets::AssetEntry& e) { return !e.isCubeMap && Accepts(options.kind, e.name); };
            std::vector<const Assets::AssetEntry*> shown;
            if (g_Source)
                for (const Assets::AssetEntry& e : g_Source->Entries())
                    if (fits(e) && (needle.empty() || Lower(e.path).find(needle) != std::string::npos))
                        shown.push_back(&e);
            // Nothing typed yet: what was used last, then the favourites, then all the others as they are.
            std::unordered_map<const Assets::AssetEntry*, bool> marked;          // -> it is a favourite
            if (needle.empty() && g_Source)
            {
                std::vector<const Assets::AssetEntry*> first;
                const auto take = [&](const std::vector<const Assets::AssetEntry*>& entries, size_t most, bool favourite)
                {
                    for (size_t i = 0, n = 0; i < entries.size() && n < most; ++i)
                    {
                        if (!fits(*entries[i])) continue;
                        const auto [mark, fresh] = marked.emplace(entries[i], favourite);
                        if (fresh) { first.push_back(entries[i]); ++n; }
                        else mark->second = mark->second || favourite;
                    }
                };
                take(g_Source->UsedLast(), 6, false);
                take(g_Source->Favourites(), shown.size(), true);
                if (!marked.empty()) std::erase_if(shown, [&](const Assets::AssetEntry* e) { return marked.count(e) != 0; });
                shown.insert(shown.begin(), first.begin(), first.end());
            }
            if (enter && !shown.empty()) { chosen = g_Source->FullPath(*shown.front()); return true; }

            const float rowH = 38.0f * scale;
            const float listH = std::min(static_cast<float>(std::max<size_t>(shown.size(), 1)) * (rowH + ImGui::GetStyle().ItemSpacing.y) + 8.0f * scale,
                                         340.0f * scale);
            if (ImGui::BeginChild("##list", ImVec2(0.0f, listH), ImGuiChildFlags_None))
            {
                if (!g_Source)
                    ImGui::TextColored(c.textDim, "The Content Browser is not open.");
                else if (shown.empty())
                    ImGui::TextColored(c.textDim, needle.empty() ? "There are no %s in the project yet." : "Nothing matches.", KindPlural(options.kind));

                ImGuiListClipper clipper;
                clipper.Begin(static_cast<int>(shown.size()), rowH + ImGui::GetStyle().ItemSpacing.y);
                while (clipper.Step())
                    for (int i = clipper.DisplayStart; i < clipper.DisplayEnd; ++i)
                    {
                        const Assets::AssetEntry& e = *shown[static_cast<size_t>(i)];
                        const std::string full = g_Source->FullPath(e);
                        ImGui::PushID(e.path.c_str());
                        const ImVec2 at = ImGui::GetCursorScreenPos();
                        if (ImGui::Selectable("##row", full == current, 0, ImVec2(0.0f, rowH))) { chosen = full; took = true; }
                        if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", full.c_str());
                        const ThumbnailCache::Thumb thumb = g_Source->Thumbnail(e);
                        ImDrawList* dl = ImGui::GetWindowDrawList();
                        const float side = rowH - 4.0f * scale;
                        DrawThumb(dl, ImVec2(at.x + 2.0f * scale, at.y + 2.0f * scale), side, thumb.Ready() ? thumb.texture : 0,
                                  thumb.width, thumb.height, options.kind, thumb.state == ThumbnailCache::State::Loading);
                        const float textX = at.x + side + 10.0f * scale;
                        const float line = ImGui::GetTextLineHeight();
                        dl->AddText(ImVec2(textX, at.y + rowH * 0.5f - line), ImGui::GetColorU32(ImGuiCol_Text), e.Stem().c_str());
                        const std::string where = (e.folder.empty() ? std::string("assets") : "assets/" + e.folder) + "   " + Assets::FormatBytes(e.sizeBytes);
                        dl->AddText(ImVec2(textX, at.y + rowH * 0.5f), ImGui::ColorConvertFloat4ToU32(c.textDim), where.c_str());
                        if (const auto mark = marked.find(&e); mark != marked.end())
                            EditorIcons::Draw(dl, mark->second ? Icon::Star : Icon::Clock, ImVec2(ImGui::GetItemRectMax().x - 12.0f * scale, at.y + rowH * 0.5f), 13.0f * scale,
                                              BrowserUi::Tint(mark->second ? BrowserUi::StarColor() : c.textDim));
                        ImGui::PopID();
                    }
            }
            ImGui::EndChild();

            ImGui::Separator();
            if (ImGui::Button("Import from disk..."))
            {
                const std::string imported = Import(options);
                if (!imported.empty()) { chosen = imported; took = true; }
            }
            if (ImGui::IsItemHovered())
                ImGui::SetTooltip("Copies a file%s into the project's assets/%s folder and uses it.", options.kind == Kind::Model ? " (a model with the files it needs)" : "", FolderOf(options).c_str());
            return took;
        }
    }

    void SetSource(IAssetSource* source) { g_Source = source; }
    IAssetSource* Source() { return g_Source; }

    bool Accepts(Kind kind, const std::string& path)
    {
        const std::string ext = ExtensionOf(path);
        if (ext.empty()) return false;
        const size_t slash = path.find_last_of("/\\");
        const Assets::AssetKind k = Assets::ClassifyFile(slash == std::string::npos ? path : path.substr(slash + 1));
        switch (kind)
        {
        case Kind::Texture:     return k == Assets::AssetKind::Texture;
        case Kind::Model:       return k == Assets::AssetKind::Model;
        case Kind::Environment: return k == Assets::AssetKind::Skybox || k == Assets::AssetKind::Texture;
        case Kind::Heightmap:   return ext == ".png" || ext == ".r16" || ext == ".raw";
        case Kind::Foliage:     return ext == ".dxfoliage";
        case Kind::Rock:        return ext == ".dxrock";
        case Kind::Scatter:     return ext == ".dxscatter";
        case Kind::Material:    return k == Assets::AssetKind::Material;
        case Kind::MaterialGraph: return k == Assets::AssetKind::MaterialGraph;
        case Kind::Scene:       return k == Assets::AssetKind::Scene;
        case Kind::Font:        return k == Assets::AssetKind::Font;
        case Kind::Sound:       return k == Assets::AssetKind::Sound;
        }
        return false;
    }

    bool Field(const char* id, std::string& path, const Options& options)
    {
        const float scale = EditorTheme::Scale();
        const EditorTheme::Palette& c = EditorTheme::Colors();
        const ImGuiStyle& style = ImGui::GetStyle();
        bool changed = false;

        ImGui::PushID(id);
        const std::string current = Stored(path);
        const Assets::AssetEntry* entry = FindEntry(current);
        const bool missing = !entry && IsMissing(current);
        const bool waits = options.notLoaded && !missing;            // it is there by now
        Assets::AssetEntry outside;                                  // one that is not in the assets folder has a picture, too
        if (!entry && !missing && g_Source && AssetReferences::LooksLikeAsset(current))
        {
            outside.path = AssetNames::FromStoredPath(current, ProjectRoot());
            outside.kind = Assets::ClassifyFile(outside.path.substr(outside.path.find_last_of('/') + 1));
            entry = &outside;
        }
        const bool canShow = g_Source && (entry || missing);

        const float h = std::max(ImGui::GetFrameHeight(), 28.0f * scale);
        const float button = ImGui::GetFrameHeight();
        const int buttons = (canShow ? 1 : 0) + (options.allowClear && !path.empty() ? 1 : 0);
        const float width = std::max(h * 3.0f, ImGui::GetContentRegionAvail().x - buttons * (button + style.ItemSpacing.x));

        // ---- the field: a picture, the name, a chevron
        const ImVec2 min = ImGui::GetCursorScreenPos();
        const ImVec2 max(min.x + width, min.y + h);
        const bool clicked = ImGui::InvisibleButton("##field", ImVec2(width, h));
        const bool hovered = ImGui::IsItemHovered();
        ImDrawList* dl = ImGui::GetWindowDrawList();
        dl->AddRectFilled(min, max, ImGui::GetColorU32(hovered ? ImGuiCol_FrameBgHovered : ImGuiCol_FrameBg), style.FrameRounding);

        ImTextureID picture = options.preview;
        int pw = 1, ph = 1;
        bool loading = false;
        if (!picture && entry && g_Source)
        {
            const ThumbnailCache::Thumb thumb = g_Source->Thumbnail(*entry);
            if (thumb.Ready()) { picture = thumb.texture; pw = thumb.width; ph = thumb.height; }
            loading = thumb.state == ThumbnailCache::State::Loading;
        }
        const float pad = 2.0f * scale;
        const float side = h - pad * 2.0f;
        if (missing || waits) EditorIcons::Draw(dl, Icon::Warning, ImVec2(min.x + pad + side * 0.5f, min.y + h * 0.5f), side * 0.6f, BrowserUi::Tint(missing ? c.danger : c.warning));
        else if (!path.empty() || picture) DrawThumb(dl, ImVec2(min.x + pad, min.y + pad), side, picture, pw, ph, options.kind, loading);
        else EditorIcons::Draw(dl, KindIcon(options.kind), ImVec2(min.x + pad + side * 0.5f, min.y + h * 0.5f), side * 0.55f, BrowserUi::Tint(c.textDim, 0.6f));

        const std::string text = path.empty() ? std::string(options.emptyText) : DisplayName(path);
        const float textX = min.x + side + 10.0f * scale;
        const float chevron = 12.0f * scale;
        const std::string fitted = BrowserUi::FitText(text, max.x - textX - chevron - 8.0f * scale);
        dl->AddText(ImVec2(textX, min.y + (h - ImGui::GetTextLineHeight()) * 0.5f),
                    missing ? BrowserUi::Tint(c.danger) : waits ? BrowserUi::Tint(c.warning) : path.empty() ? ImGui::ColorConvertFloat4ToU32(c.textDim) : ImGui::GetColorU32(ImGuiCol_Text), fitted.c_str());
        EditorIcons::Draw(dl, Icon::ChevronDown, ImVec2(max.x - chevron, min.y + h * 0.5f), chevron, BrowserUi::Tint(c.textDim));

        // a picture drawn larger, with the whole name
        if (hovered && !ImGui::IsPopupOpen("##pick") && !ImGui::GetDragDropPayload() && ImGui::BeginTooltip())
        {
            if (missing) ImGui::TextColored(c.danger, "There is no such file. Its name stays until another one is chosen.");
            else if (waits) ImGui::TextColored(c.warning, "This file is not loaded: it was not there when the scene was opened, or could not be read. Choose it again to try, or another one.");
            else if (picture)
            {
                const float big = 128.0f * scale;
                const ImVec2 at = ImGui::GetCursorScreenPos();
                BrowserUi::DrawContained(ImGui::GetWindowDrawList(), picture, at, ImVec2(at.x + big, at.y + big), pw, ph, 4.0f);
                ImGui::Dummy(ImVec2(big, big));
            }
            ImGui::TextUnformatted(path.empty() ? options.emptyText : current.c_str());
            ImGui::TextColored(c.textDim, "Click to choose; or drop one from the Content Browser.");
            ImGui::EndTooltip();
        }

        // ---- a drop from the Content Browser
        if (ImGui::BeginDragDropTarget())
        {
            const ImGuiPayload* peek = ImGui::GetDragDropPayload();
            const bool fits = peek && peek->Data && (peek->IsDataType(AssetsPanel::kFilePayload) || peek->IsDataType(AssetsPanel::kModelPayload))
                              && Accepts(options.kind, static_cast<const char*>(peek->Data));
            if (fits)
                if (const ImGuiPayload* payload = ImGui::AcceptDragDropPayload(peek->DataType))
                {
                    std::string dropped(static_cast<const char*>(payload->Data), strnlen(static_cast<const char*>(payload->Data), payload->DataSize));
                    dropped = Stored(dropped);
                    if (dropped != current || waits) { path = dropped; changed = true; }
                }
            ImGui::EndDragDropTarget();
        }

        // ---- the list
        if (clicked)
        {
            g_Search[0] = '\0';
            ImGui::OpenPopup("##pick");
        }
        ImGui::SetNextWindowPos(ImVec2(min.x, max.y + 2.0f * scale), ImGuiCond_Appearing);
        ImGui::SetNextWindowSize(ImVec2(std::max(width, 340.0f * scale), 0.0f), ImGuiCond_Appearing);
        if (ImGui::BeginPopup("##pick"))
        {
            std::string chosen;
            if (DrawList(options, current, chosen))
            {
                if (chosen != current || waits) { path = chosen; changed = true; }
                ImGui::CloseCurrentPopup();
            }
            ImGui::EndPopup();
        }

        // ---- show it in the Content Browser, clear
        if (canShow)
        {
            ImGui::SameLine();
            ImGui::SetCursorPosY(ImGui::GetCursorPosY() + (h - button) * 0.5f);
            if (EditorIcons::Button("##reveal", Icon::FolderOpen, false, "Show in the Content Browser", button))
                g_Source->Reveal(current);
        }
        if (options.allowClear && !path.empty() && !changed)
        {
            ImGui::SameLine();
            ImGui::SetCursorPosY(ImGui::GetCursorPosY() + (h - button) * 0.5f);
            if (EditorIcons::Button("##clear", Icon::Close, false, "Clear", button)) { path.clear(); changed = true; }
        }
        ImGui::PopID();
        if (changed && !path.empty() && g_Source) g_Source->NoteUsed(path);
        return changed;
    }

    bool MenuItems(const Options& options, std::string& chosen)
    {
        bool any = false, took = false;
        if (g_Source)
            for (const Assets::AssetEntry& e : g_Source->Entries())
            {
                if (e.isCubeMap || !Accepts(options.kind, e.name)) continue;
                any = true;
                ImGui::PushID(e.path.c_str());
                if (ImGui::MenuItem(e.Stem().c_str()) && !took) { chosen = g_Source->FullPath(e); took = true; }
                if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", g_Source->FullPath(e).c_str());
                ImGui::PopID();
            }
        if (!any) ImGui::MenuItem((std::string("(no ") + KindPlural(options.kind) + " in the project yet)").c_str(), nullptr, false, false);
        ImGui::Separator();
        if (ImGui::MenuItem("Browse...") && !took)
        {
            chosen = Import(options);
            took = !chosen.empty();
        }
        if (took && g_Source) g_Source->NoteUsed(chosen);
        return took;
    }

    bool Row(const char* label, std::string& path, const Options& options)
    {
        PropertyGrid::Label(label, options.tooltip);
        return Field(label, path, options);
    }
}
