#include "dxpch.h"
#include "editor/ColliderTools.h"
#include "assets/AssetNames.h"
#include "AssetsPanel.h"
#include "AssetBrowserWidgets.h"
#include "EditorContext.h"
#include "modes/EditorModes.h"
#include "EditorIcons.h"
#include "EditorTheme.h"
#include "MaterialTools.h"
#include "ModelThumbnailRenderer.h"
#include "resources/material/Material.h"
#include "scene/SceneSerializer.h"
#include "scene/material/MaterialLibrary.h"
#include "renderer/Renderer.h"
#include "renderer/ShaderCache.h"
#include "resources/material/graph/MaterialGraphAsset.h"
#include "MaterialGraphPanel.h"
#include "serialization/Json.h"
#include "EntityBounds.h"
#include "PathPayload.h"
#include "PlatformDialogs.h"
#include "PropertyGrid.h"
#include "SceneEditing.h"
#include "SoundCreation.h"
#include "inspector/SoundField.h"
#include "assets/FileOps.h"
#include "assets/model/ModelAsset.h"
#include "core/LoadProgress.h"
#include "resources/material/Material.h"
#include "resources/mesh/Mesh.h"
#include "resources/texture/ImageLoader.h"
#include "resources/texture/TextureNaming.h"
#include "scene/Components.h"
#include "scene/SceneFactory.h"
#include "scene/TransformSystem.h"
#include "renderer/Environment/SceneEnvironmentSync.h"

#include "imgui.h"
#include <algorithm>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <map>
#include <unordered_set>
#include <utility>

namespace fs = std::filesystem;

namespace DXEngine
{
    using Assets::AssetEntry;
    using Assets::AssetKind;

    namespace
    {
        // file names are UTF-8 everywhere in the engine; std::filesystem would read a narrow string in the ANSI code page on Windows
        fs::path ToPath(const std::string& utf8)
        {
            return FileOps::ToPath(utf8);
        }

        std::string Utf8(const fs::path& p)
        {
            const std::u8string s = p.u8string();
            return std::string(reinterpret_cast<const char*>(s.data()), s.size());
        }

        const char* TextureTypeName(TextureType type)
        {
            switch (type)
            {
            case TextureType::Diffuse:          return "Albedo";
            case TextureType::Normal:           return "Normal";
            case TextureType::Specular:         return "Specular";
            case TextureType::Roughness:        return "Roughness";
            case TextureType::Metallic:         return "Metallic";
            case TextureType::AmbientOcclusion: return "Ambient occlusion";
            case TextureType::Height:           return "Height";
            case TextureType::Emissive:         return "Emissive";
            case TextureType::Opacity:          return "Opacity";
            default:                            return nullptr;
            }
        }

        // "Texture - Normal", "Skybox - cube map", "Model", "TXT file": the second line of a tile
        std::string Caption(const AssetEntry& e)
        {
            switch (e.kind)
            {
            case AssetKind::Model:   return "Model";
            case AssetKind::Scene:   return "Scene";
            case AssetKind::Prefab:  return "Prefab";
            case AssetKind::Material: return "Material";
            case AssetKind::MaterialGraph: return "Material graph";
            case AssetKind::Font:    return "Font";
            case AssetKind::Sound:   return "Sound";
            case AssetKind::Shader:  return "Shader";
            case AssetKind::Skybox:  return e.isCubeMap ? "Skybox - cube map" : "Skybox - HDRI";
            case AssetKind::Texture:
            {
                const char* type = TextureTypeName(TextureUtils::DetectTextureType(e.name));
                return type ? std::string("Texture - ") + type : std::string("Texture");
            }
            case AssetKind::Other:
            {
                std::string ext = e.extension.empty() ? std::string() : e.extension.substr(1);
                for (char& c : ext) c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
                return ext.empty() ? "File" : ext + " file";
            }
            }
            return "File";
        }

        std::string Title(const AssetEntry& e)
        {
            return (e.kind == AssetKind::Shader || e.kind == AssetKind::Other) ? e.name : e.Stem();
        }
    }

    // ============================================================================ set up
    AssetsPanel::AssetsPanel()
    {
        m_Picker = [] { return PlatformDialogs::OpenModelFiles(); };

        // finished thumbnails live in <working folder>/.cache/thumbnails (the scan skips folders that start with a dot)
        std::error_code ec;
        const fs::path cache = fs::current_path(ec) / ".cache" / "thumbnails";
        if (!ec) m_Thumbs.SetCacheFolder(Utf8(cache));
    }

    AssetsPanel::~AssetsPanel()
    {
        KeepView();
        m_Memory.SaveIfChanged();
    }

    // ---------------------------------------------------------------- what is remembered
    namespace
    {
        constexpr const char* kViewNames[] = { "folder", "used", "favourites", "recent" };                       // (in the order of AssetsPanel::View)
        constexpr const char* kChipNames[] = { "all", "models", "textures", "skyboxes", "scenes", "prefabs", "materials", "sounds", "other" };
        template<size_t N> size_t IndexIn(const char* const (&names)[N], const std::string& name)
        {
            for (size_t i = 0; i < N; ++i) if (name == names[i]) return i;
            return 0;
        }
    }

    void AssetsPanel::OpenMemory(const std::string& file)
    {
        std::error_code ec;
        m_Memory.Open(Utf8(fs::absolute(ToPath(file), ec)));
        TakeView();
    }

    void AssetsPanel::TakeView()
    {
        static_assert(std::size(kChipNames) == static_cast<size_t>(Chip::Other) + 1 && std::size(kViewNames) == static_cast<size_t>(View::Recent) + 1);
        const BrowserMemory::View& v = m_Memory.Left();
        m_View = static_cast<View>(IndexIn(kViewNames, v.source));
        m_Chip = static_cast<Chip>(IndexIn(kChipNames, v.kind));
        m_Current = v.folder;                                    // (one that is gone: Rescan goes up to one that is not)
        m_ListView = v.list;
        m_ShowTree = v.tree;
        m_ShowDetails = v.details;
        m_TileSize = v.tile;
        m_TreeWidth = v.treeWidth;
        m_DetailsWidth = v.detailsWidth;
        m_RevealCurrent = true;
        m_ItemsKey.clear();
    }

    void AssetsPanel::KeepView()
    {
        BrowserMemory::View v;
        v.source = kViewNames[static_cast<size_t>(m_View)];
        v.kind = kChipNames[static_cast<size_t>(m_Chip)];
        v.folder = m_Current;
        v.list = m_ListView;
        v.tree = m_ShowTree;
        v.details = m_ShowDetails;
        v.tile = m_TileSize;
        v.treeWidth = m_TreeWidth;
        v.detailsWidth = m_DetailsWidth;
        m_Memory.SetLeft(v);
    }

    void AssetsPanel::Show(View view)
    {
        m_PressedOn.clear();
        m_Box = false;
        if (view == View::Recent) m_RecentOrder.clear();         // (the newest first again)
        if (view != m_View || view == View::Recent) m_ItemsKey.clear();
        m_View = view;
    }

    // The favourites and the recent files that are there right now.
    void AssetsPanel::RefreshLists()
    {
        if (m_ListsVersion == m_Memory.Version() && m_ListsGeneration == m_Generation) return;
        m_ListsVersion = m_Memory.Version();
        m_ListsGeneration = m_Generation;
        if (m_View == View::Favourites || m_View == View::Recent) m_ItemsKey.clear();

        std::map<std::string, std::string> folderNames;
        for (const std::string& f : m_Folders) folderNames.emplace(FileOps::Lower(f), f);
        std::vector<std::string> files;
        m_FavouriteNames.clear();
        for (const std::string& name : m_Memory.Favourites())
            if (const AssetEntry* e = EntryNamed(name)) files.push_back(e->path);
            else if (const auto it = folderNames.find(FileOps::Lower(name)); it != folderNames.end()) m_FavouriteNames.push_back(it->second);
        const auto byName = [](const std::string& a, const std::string& b)
        {
            const std::string x = FileOps::Lower(a.substr(a.rfind('/') + 1)), y = FileOps::Lower(b.substr(b.rfind('/') + 1));
            return x != y ? x < y : a < b;
        };
        std::sort(m_FavouriteNames.begin(), m_FavouriteNames.end(), byName);     // the folders, then the files
        std::sort(files.begin(), files.end(), byName);
        m_FavouriteNames.insert(m_FavouriteNames.end(), files.begin(), files.end());

        m_RecentNames.clear();
        for (const std::string& name : m_Memory.Recent()) if (const AssetEntry* e = EntryNamed(name)) m_RecentNames.push_back(e->path);
    }

    std::vector<const AssetEntry*> AssetsPanel::UsedLast() const
    {
        std::vector<const AssetEntry*> all;
        for (const std::string& name : m_Memory.Recent()) if (const AssetEntry* e = EntryNamed(name)) all.push_back(e);
        return all;
    }

    std::vector<const AssetEntry*> AssetsPanel::Favourites() const
    {
        std::vector<const AssetEntry*> all;
        for (const std::string& name : m_Memory.Favourites()) if (const AssetEntry* e = EntryNamed(name)) all.push_back(e);
        return all;
    }

    void AssetsPanel::NoteUsed(const std::string& fullPath)
    {
        std::string name = fullPath.empty() ? std::string() : RelativeOf(fullPath);
        for (const AssetEntry& e : m_Entries)                    // one of the six pictures of a sky: the sky
            if (e.isCubeMap && std::find(e.faces.begin(), e.faces.end(), name) != e.faces.end()) { name = e.path; break; }
        m_Memory.NoteUsed(name);
    }

    void AssetsPanel::SetAssetsFolder(const std::string& folder)
    {
        m_Folder = folder;
        m_Scanned = false;
        m_Current.clear();
        m_Back.clear();
        m_Forward.clear();
        m_Selection.Clear();
    }

    void AssetsPanel::SetFilePicker(FilePicker picker)
    {
        m_Picker = picker ? std::move(picker) : FilePicker([] { return PlatformDialogs::OpenModelFiles(); });
    }

    std::string AssetsPanel::FullPath(const std::string& relative) const
    {
        return ToPath(relative).is_absolute() ? relative : m_Folder + "/" + relative;     // (one the scene uses may be anywhere)
    }

    Assets::KindMask AssetsPanel::ChipMask() const
    {
        using namespace Assets;
        switch (m_Chip)
        {
        case Chip::Models:   return KindBit(AssetKind::Model);
        case Chip::Textures: return KindBit(AssetKind::Texture);
        case Chip::Skyboxes: return KindBit(AssetKind::Skybox);
        case Chip::Scenes:   return KindBit(AssetKind::Scene);
        case Chip::Prefabs:  return KindBit(AssetKind::Prefab);
        case Chip::Materials: return KindBit(AssetKind::Material) | KindBit(AssetKind::MaterialGraph);
        case Chip::Sounds:   return KindBit(AssetKind::Sound);
        case Chip::Other:    return kMaskOther;
        case Chip::All:      break;
        }
        return kMaskContent;
    }

    void AssetsPanel::Rescan()
    {
        m_LastScan = ImGui::GetCurrentContext() ? ImGui::GetTime() : 0.0;
        m_Entries = Assets::ScanAssets(m_Folder);
        m_ByName.clear();
        for (size_t i = 0; i < m_Entries.size(); ++i) m_ByName.emplace(FileOps::Lower(m_Entries[i].path), i);
        std::set<std::string> cubes;                             // (a cube map's folder is one thing, not a place)
        for (const AssetEntry& e : m_Entries) if (e.isCubeMap) cubes.insert(e.path);
        m_Folders = Assets::ScanFolders(m_Folder);
        std::erase_if(m_Folders, [&](const std::string& f) { return cubes.count(f) != 0; });
        m_TreeAll = Assets::BuildFolderTree(m_Entries, Assets::kMaskEverything, m_Folders);
        ++m_Generation;
        m_Scanned = true;
        m_ItemsKey.clear();
        m_Items.clear();                                         // (they point into what was read before; it may be the middle of a frame)
        ++m_ItemsVersion;

        while (!m_Current.empty() && !Assets::FindFolder(m_TreeAll, m_Current))       // the folder is gone: go up to one that is not
            m_Current = Assets::ParentFolder(m_Current);
        m_Selection.KeepOnly([&](const std::string& name) { return AnyNamed(name) || IsFolder(name); });
    }

    std::string AssetsPanel::StoredFolder(const EditorContext& ctx, const std::string& folder) const
    {
        const std::string base = AssetNames::ToStoredPath(m_Folder, ctx.projectRoot);
        return folder.empty() ? base : base + "/" + folder;
    }

    AssetFileTools::Target AssetsPanel::TargetOf(const EditorContext& ctx, const AssetEntry& e) const
    {
        if (const SceneAsset* used = UsedInfo(e); used && (used->missing || used->engine || used->outside || used->ground)) return {};
        const std::string stored = AssetNames::ToStoredPath(FullPath(e.path), ctx.projectRoot);
        if (AssetNames::IsEngineName(stored) || ToPath(stored).is_absolute()) return {};
        return { stored, e.isCubeMap };
    }

    AssetFileTools::Target AssetsPanel::SelectedTarget(const EditorContext& ctx) const
    {
        if (const AssetEntry* e = Selected()) return TargetOf(ctx, *e);
        const std::string folder = m_Selection.Primary();
        return IsFolder(folder) && m_View != View::Used ? AssetFileTools::Target{ StoredFolder(ctx, folder), true } : AssetFileTools::Target{};
    }

    void AssetsPanel::FilesChanged(EditorContext& ctx, const AssetFileTools::Outcome& what)
    {
        const std::string base = StoredFolder(ctx, {}) + "/";
        std::unordered_map<std::string, const FileMoves::Move*> moved;               // in small letters: a name may have been kept with others
        for (const FileMoves::Move& m : what.moved) if (m.to.rfind(base, 0) == 0) moved.emplace(FileOps::Lower(m.from), &m);
        // a file or folder seen from the assets folder
        const auto now = [&](std::string& name)
        {
            if (name.empty() || moved.empty()) return;
            const std::string stored = ToPath(name).is_absolute() ? name : base + name;
            for (size_t end = stored.size(); end != std::string::npos && end > 0; end = stored.rfind('/', end - 1))      // it, or a folder it is in
                if (const auto it = moved.find(FileOps::Lower(stored.substr(0, end))); it != moved.end()) { name = it->second->to.substr(base.size()) + stored.substr(end); return; }
        };
        const auto path = [&](std::string& p) { if (!p.empty()) p = what.renamed.Path(p); };
        // ... and one that went along with another
        const auto any = [&](std::string& name)
        {
            const std::string was = name, prefix = m_Folder + "/";
            now(name);
            if (name.empty() || name != was || what.renamed.Empty()) return;
            if (const std::string from = FullPath(name), to = what.renamed.Path(from); to != from && to.rfind(prefix, 0) == 0) name = to.substr(prefix.size());
        };
        if (!what.renamed.Empty())
        {
            const auto picture = [&](const std::string& relative) { const std::string from = FullPath(relative), to = what.renamed.Path(from); if (to != from) m_Thumbs.Renamed(from, to); };
            for (const AssetEntry& e : m_Entries)
            {
                if (e.isCubeMap) for (const std::string& face : e.faces) picture(face);
                else picture(e.path);
            }
            std::set<std::string> failed;
            for (std::string key : m_RenderFailed) { path(key); failed.insert(Assets::NormalizePath(key)); }
            m_RenderFailed = std::move(failed);
            for (std::string& queued : m_PreviewQueue) path(queued);
            for (Request& r : m_Requests)
            {
                path(r.path);
                r.key = Assets::NormalizePath(r.path);
                for (std::string* name : { &r.bringTo, &r.bringFrom, &r.folderThen }) now(*name);
                for (std::string& name : r.selectedThen) now(name);
                if (r.together) for (std::string& prefab : r.together->prefabs) prefab = what.renamed.Now(prefab);
            }
        }
        for (std::string* name : { &m_Current, &m_BroughtTo, &m_BroughtFrom }) now(*name);
        m_Selection.Rename(any);
        m_Memory.Rename(any);
        for (std::string& name : m_RecentOrder) any(name);
        BrowserMemory::OnlyOnce(m_RecentOrder);
        for (std::vector<std::string>* list : { &m_Back, &m_Forward }) for (std::string& name : *list) now(name);
        for (const std::string& file : what.deleted) m_Thumbs.Invalidate(AssetNames::FromStoredPath(file, ctx.projectRoot));
        Rescan();
        m_RevealCurrent = true;
        if (what.made.rfind(base, 0) == 0) SelectFolder(what.made.substr(base.size()));
    }

    // The scene's files as entries: the ones in the assets folder are the entries they have there, a cube map's six pictures are one.
    void AssetsPanel::RefreshUsed(EditorContext& ctx)
    {
        if (m_UsedVersion == ctx.sceneAssets.Version() && m_UsedGeneration == m_Generation) return;
        m_UsedVersion = ctx.sceneAssets.Version();
        m_UsedGeneration = m_Generation;
        m_Used.clear();
        m_UsedByPath.clear();
        m_ItemsKey.clear();

        const std::string prefix = m_Folder + "/";
        std::map<std::string, const AssetEntry*> faces;          // a picture -> the cube map it is one of
        for (const AssetEntry& e : m_Entries) if (e.isCubeMap) for (const std::string& face : e.faces) faces.emplace(face, &e);
        std::map<std::string, size_t> cubes;
        for (const SceneAsset& asset : ctx.sceneAssets.All())
        {
            const bool inside = asset.path.rfind(prefix, 0) == 0;
            const std::string path = inside ? asset.path.substr(prefix.size())
                                   : ToPath(asset.path).is_absolute() ? asset.path : AssetNames::FromStoredPath(asset.path, ctx.projectRoot);
            if (const auto face = faces.find(path); !asset.missing && face != faces.end())
            {
                const auto [known, first] = cubes.emplace(face->second->path, m_Used.size());
                if (first) { m_Used.push_back({ *face->second, asset }); m_Used.back().info.sizeBytes = face->second->sizeBytes; continue; }
                SceneAsset& info = m_Used[known->second].info;
                info.environment = info.environment || asset.environment;
                info.notLoaded = info.notLoaded || asset.notLoaded;
                info.lacks = info.lacks || asset.lacks;
                info.unreadable = info.unreadable || asset.unreadable;
                for (const Uuid& user : asset.users) if (std::find(info.users.begin(), info.users.end(), user) == info.users.end()) info.users.push_back(user);
                continue;
            }
            AssetEntry e;
            e.path = path;
            e.name = asset.ground ? "Sculpted ground" : Utf8(ToPath(path).filename());
            e.folder = Assets::ParentFolder(path);
            e.kind = asset.kind;
            e.extension = Utf8(ToPath(path).extension());
            for (char& c : e.extension) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
            e.sizeBytes = asset.sizeBytes;
            m_Used.push_back({ std::move(e), asset });
        }
        for (size_t i = 0; i < m_Used.size(); ++i) m_UsedByPath.emplace(m_Used[i].entry.path, i);
    }

    const AssetEntry* AssetsPanel::ShownAt(size_t index) const
    {
        if (m_View == View::Used) return index < m_Used.size() ? &m_Used[index].entry : nullptr;
        return index < m_Entries.size() ? &m_Entries[index] : nullptr;
    }

    const SceneAsset* AssetsPanel::UsedInfo(const AssetEntry& entry) const
    {
        if (m_View != View::Used) return nullptr;
        const auto it = m_UsedByPath.find(entry.path);
        return it != m_UsedByPath.end() ? &m_Used[it->second].info : nullptr;
    }

    void AssetsPanel::RefreshItems(EditorContext& ctx)
    {
        RefreshUsed(ctx);
        RefreshLists();
        if (!m_RevealUsed.empty())
        {
            for (const UsedEntry& u : m_Used)
                if (u.info.stored == m_RevealUsed || u.info.path == m_RevealUsed) { SelectPath(u.entry.path); m_RevealUsed.clear(); break; }
            if (m_RevealUntil == 0.0) m_RevealUntil = ImGui::GetTime() + 5.0;
            if (!m_RevealUsed.empty() && (!ctx.sceneAssets.IsLooking() || ImGui::GetTime() > m_RevealUntil))
            {
                ctx.notice = "The scene does not name " + m_RevealUsed + " itself: a model that it uses does";
                m_RevealUsed.clear();
            }
        }

        const std::string key = std::to_string(static_cast<int>(m_View)) + '\x1f' + m_Current + '\x1f' + m_Filter + '\x1f' + std::to_string(static_cast<int>(m_Chip)) + '\x1f' + std::to_string(m_Generation);
        if (key == m_ItemsKey) return;
        m_ItemsKey = key;
        ++m_ItemsVersion;

        // What is chosen is what is seen: of several, those that are not among the tiles any more are not.
        struct Prune
        {
            AssetsPanel& panel;
            ~Prune() { if (panel.m_Selection.Count() > 1) panel.ForgetUnseen(); }
        } prune{ *this };

        const Assets::KindMask mask = m_View != View::Folders && m_Chip == Chip::All ? Assets::kMaskEverything : ChipMask();
        if (m_View == View::Used)                                          // no folders: they lie anywhere
        {
            m_Items.clear();
            std::vector<AssetEntry> entries;
            for (const UsedEntry& u : m_Used) entries.push_back(u.entry);
            m_Counts = Assets::CountByKind(entries, "", true);
            Assets::AssetQuery query;
            query.recursive = true;
            query.text = m_Filter;
            query.kinds = mask;
            std::vector<size_t> found = Assets::QueryAssets(entries, query);
            std::sort(found.begin(), found.end());               // (in the order of the list: what is missing first)
            for (const size_t index : found) m_Items.push_back({ nullptr, index });
            return;
        }
        std::vector<std::string> empty;                          // a folder with nothing at all in it is of no kind: it shows under All
        if (m_Chip == Chip::All)
            for (const std::string& f : m_Folders) if (const Assets::FolderNode* node = Assets::FindFolder(m_TreeAll, f); node && node->itemCount == 0) empty.push_back(f);
        m_TreeShown = Assets::BuildFolderTree(m_Entries, mask, empty);
        m_Items.clear();

        if (m_View != View::Folders)                             // the favourites, or the files used last: they lie anywhere, too
        {
            if (m_View == View::Recent)                          // in the order they had when the list was opened; what is new since comes first
            {
                const auto has = [](const std::vector<std::string>& list, const std::string& n) { return std::find(list.begin(), list.end(), n) != list.end(); };
                std::vector<std::string> order;
                for (const std::string& n : m_RecentNames) if (!has(m_RecentOrder, n)) order.push_back(n);
                for (const std::string& n : m_RecentOrder) if (has(m_RecentNames, n)) order.push_back(n);
                m_RecentOrder = std::move(order);
            }
            m_Counts = {};
            const std::string text = FileOps::Lower(m_Filter);
            for (const std::string& name : m_View == View::Recent ? m_RecentOrder : m_FavouriteNames)
            {
                const AssetEntry* e = EntryNamed(name);
                if (e) ++m_Counts[static_cast<size_t>(e->kind)];
                if (!text.empty() && FileOps::Lower(name).find(text) == std::string::npos) continue;
                if (e) { if (Assets::KindBit(e->kind) & mask) m_Items.push_back({ nullptr, static_cast<size_t>(e - m_Entries.data()) }); }
                else if (const Assets::FolderNode* node = Assets::FindFolder(m_Chip == Chip::All ? m_TreeAll : m_TreeShown, name)) m_Items.push_back({ node, 0 });
            }
            return;
        }

        const bool searching = m_Filter[0] != '\0';
        if (!searching)                                          // folders are tiles too, but not in the middle of a search
            if (const Assets::FolderNode* node = Assets::FindFolder(m_TreeShown, m_Current))
                for (const Assets::FolderNode& child : node->children)
                    m_Items.push_back({ &child, 0 });

        Assets::AssetQuery query;
        query.folder = m_Current;
        query.recursive = searching;                             // a search looks in this folder and everything below it
        query.text = m_Filter;
        query.kinds = mask;
        for (size_t index : Assets::QueryAssets(m_Entries, query))
            m_Items.push_back({ nullptr, index });
    }

    const AssetEntry* AssetsPanel::Selected() const
    {
        return m_Selection.Empty() ? nullptr : AnyNamed(m_Selection.Primary());
    }

    const AssetEntry* AssetsPanel::EntryNamed(const std::string& name) const
    {
        const auto it = m_ByName.find(FileOps::Lower(name));
        return it != m_ByName.end() && it->second < m_Entries.size() ? &m_Entries[it->second] : nullptr;
    }

    const AssetEntry* AssetsPanel::AnyNamed(const std::string& name) const
    {
        if (m_View == View::Used) if (const auto it = m_UsedByPath.find(name); it != m_UsedByPath.end()) return &m_Used[it->second].entry;
        const AssetEntry* e = EntryNamed(name);
        return e && e->path == name ? e : nullptr;
    }

    bool AssetsPanel::IsFolder(const std::string& name) const
    {
        return !name.empty() && !EntryNamed(name) && Assets::FindFolder(m_TreeAll, name) != nullptr;
    }

    void AssetsPanel::NavigateTo(const std::string& folder, bool recordHistory)
    {
        if (m_View != View::Folders) Show(View::Folders);
        m_BroughtTo.clear();
        if (folder == m_Current) return;
        if (recordHistory)
        {
            m_Back.push_back(m_Current);
            m_Forward.clear();
        }
        m_Current = folder;
        m_Selection.KeepOnly([&](const std::string& n) { return !IsFolder(n); });     // (its tile was in the folder before)
        m_RevealCurrent = true;
        m_ItemsKey.clear();
    }

    // ============================================================================ requests
    void AssetsPanel::RequestImport(const std::string& path, bool addToScene, bool reload, bool previewOnly)
    {
        if (path.empty()) return;
        Request r;
        r.path = path;
        r.key = Assets::NormalizePath(path);
        r.addToScene = addToScene;
        r.reload = reload;
        r.previewOnly = previewOnly;
        m_Requests.push_back(std::move(r));
    }

    void AssetsPanel::WhenLoaded(const std::string& path, EditorContext::ModelReady then, std::function<bool()> wanted)
    {
        if (path.empty() || !then) return;
        RequestImport(path, false);
        m_Requests.back().then = std::move(then);
        m_Requests.back().wanted = std::move(wanted);
    }

    bool AssetsPanel::IsPending(const std::string& path) const
    {
        const std::string key = Assets::NormalizePath(path);
        return m_Importer.IsOnItsWay(path) || std::any_of(m_Requests.begin(), m_Requests.end(), [&](const Request& r) { return r.key == key; });
    }

    bool AssetsPanel::IsPreviewing() const
    {
        return std::any_of(m_Requests.begin(), m_Requests.end(), [](const Request& r) { return r.previewOnly; });
    }

    size_t AssetsPanel::WaitingForScene() const
    {
        return static_cast<size_t>(std::count_if(m_Requests.begin(), m_Requests.end(), [](const Request& r) { return r.ForScene(); }));
    }

    std::string AssetsPanel::CancelNewest(EditorContext& ctx)
    {
        if (ctx.editsPending) return {};                         // something was done since: that is what is undone
        DropUnwanted();
        for (size_t i = m_Requests.size(); i-- > 0;)
        {
            if (!m_Requests[i].ForScene()) continue;
            if (m_Requests[i].noted && m_Requests[i].state != ctx.sceneState) return {};
            const Request r = std::move(m_Requests[i]);
            m_Requests.erase(m_Requests.begin() + static_cast<std::ptrdiff_t>(i));
            if (r.then) r.then(ctx, nullptr, false);
            if (r.together)                                      // they came together, and go together
            {
                const size_t n = 1 + r.together->prefabs.size() + std::erase_if(m_Requests, [&](const Request& other) { return other.together == r.together; });
                return n == 1 ? Assets::FileStem(r.path) : Assets::FileStem(r.path) + " and " + std::to_string(n - 1) + " more";
            }
            return Assets::FileStem(r.path);                     // (it goes on being imported, and is there when it is asked for again)
        }
        return {};
    }

    void AssetsPanel::HoldPlacements()
    {
        for (Request& r : m_Requests) r.held = true;
    }

    void AssetsPanel::DropUnwanted()
    {
        std::erase_if(m_Requests, [](const Request& r) { return r.wanted && !r.wanted(); });
    }

    void AssetsPanel::SceneReplaced(EditorContext& ctx)
    {
        std::vector<EditorContext::ModelReady> gone;
        size_t dropped = 0;
        for (Request& r : m_Requests)
        {
            if (!r.ForScene()) continue;
            ++dropped;
            r.addToScene = false;
            r.together.reset();
            if (r.then) gone.push_back(std::exchange(r.then, nullptr));
        }
        std::erase_if(m_Requests, [](const Request& r) { return r.failed; });      // (nobody is left to be told)
        for (const auto& then : gone) then(ctx, nullptr, false);
        if (dropped) m_Log.Info(std::to_string(dropped) + (dropped == 1 ? " model that was" : " models that were") + " still loading for the last scene: imported, not added to this one");
    }

    void AssetsPanel::PickAndImport()
    {
        if (m_Picker) ImportFiles(m_Picker(), true);
    }

    void AssetsPanel::ImportFiles(const std::vector<std::string>& paths, bool addToScene)
    {
        std::vector<std::string> models;
        const auto add = [&](const std::string& path) { if (std::find(models.begin(), models.end(), path) == models.end()) models.push_back(path); };
        size_t unknown = 0;
        for (const std::string& path : paths)
        {
            if (path.empty()) continue;
            std::error_code ec;
            if (fs::is_directory(ToPath(path), ec))
            {
                const size_t before = models.size();
                for (fs::recursive_directory_iterator it(ToPath(path), fs::directory_options::skip_permission_denied, ec), end; !ec && it != end && models.size() < 1000; it.increment(ec))
                {
                    const std::string file = Utf8(it->path());
                    if (it->is_regular_file(ec) && Assets::ClassifyFile(file.substr(file.find_last_of("/\\") + 1)) == AssetKind::Model) add(file);
                }
                if (models.size() == before) { m_Status = "There are no models in " + path; m_Log.Warning(m_Status); }
                continue;
            }
            const AssetKind kind = Assets::ClassifyFile(path.substr(path.find_last_of("/\\") + 1));
            if (kind == AssetKind::Texture || kind == AssetKind::Skybox || kind == AssetKind::Sound || kind == AssetKind::Font) BringPicture(path);
            else if (kind == AssetKind::Other && paths.size() > 1) ++unknown;       // (a .bin or .mtl that was chosen with its model: it comes with it)
            else add(path);                                      // (one that is no model says so when it is read)
        }
        if (unknown && models.empty()) { m_Status = "Nothing there that can be imported"; m_Log.Warning(m_Status); }

        const std::shared_ptr<Together> together = addToScene && models.size() > 1 ? std::make_shared<Together>() : nullptr;
        const std::string from = ImportsGoTo();
        for (const std::string& path : models)
        {
            RequestImport(path, addToScene);
            Request& r = m_Requests.back();
            r.together = together;
            if (IsOwn(path)) continue;
            r.bringTo = FolderFor(path);
            r.bringFrom = from;
            r.folderThen = m_Current;
            r.selectedThen = m_Selection.All();
        }
        if (models.size() > 1) m_Log.Info("Importing " + std::to_string(models.size()) + " models");
    }

    void AssetsPanel::AddAllToScene(EditorContext& ctx, const std::vector<std::string>& paths, Placing how)
    {
        std::vector<std::string> models, prefabs;
        size_t sounds = 0;
        for (const std::string& path : paths)
        {
            if (ctx.scene && Assets::ClassifyFile(path.substr(path.find_last_of("/\\") + 1)) == AssetKind::Sound)
            {
                // one beside the other
                Entity e = SoundCreation::Create(*ctx.scene, SoundCreation::Kind::Here, {}, {}, AssetNames::ToStoredPath(path, ctx.projectRoot));
                DirectX::XMFLOAT3 at = ctx.SpawnPoint();
                at.x += static_cast<float>(sounds);
                e.Get<TransformComponent>().position = at;
                e.Get<TransformComponent>().MarkDirty();
                if (sounds++ == 0) ctx.selection.Set(e); else ctx.selection.Add(e);
                ctx.revealSelection = true;
                ctx.MarkEdited();
                NoteUsed(path);
                continue;
            }
            const AssetKind kind = Assets::ClassifyFile(path.substr(path.find_last_of("/\\") + 1));
            if (kind == AssetKind::Model) models.push_back(path);
            else if (kind == AssetKind::Prefab) prefabs.push_back(path);
        }
        if (models.size() + prefabs.size() == 1)
        {
            if (!models.empty()) { RequestImport(models.front(), true); m_Requests.back().how = how; return; }
            ctx.prefabs.Place(AssetNames::ToStoredPath(prefabs.front(), ctx.projectRoot));
            NoteUsed(prefabs.front());
            return;
        }
        if (models.empty() && prefabs.empty()) return;

        // Asked for once more while they are being loaded: they would stand in the very same places.
        const DirectX::XMFLOAT3 at = ctx.SpawnPoint();
        std::set<std::string> keys;
        for (const std::string& path : models) keys.insert(Assets::NormalizePath(path));
        for (std::string& path : prefabs) path = AssetNames::ToStoredPath(path, ctx.projectRoot);
        struct Waiting { std::set<std::string> keys; bool here = true, held = false, loading = false; };
        std::map<std::shared_ptr<Together>, Waiting> waiting;
        for (const Request& r : m_Requests)
        {
            if (!r.together || keys.empty() || r.together->how != how) continue;
            Waiting& w = waiting[r.together];
            w.keys.insert(r.key);
            w.here = w.here && (!r.waited || std::memcmp(&r.at, &at, sizeof(at)) == 0);
            w.held = w.held || r.held;
            w.loading = w.loading || (!r.ready && !ctx.models.Contains(r.path));
        }
        for (const auto& [group, w] : waiting)
        {
            if (!w.here || !(w.loading || w.held) || !std::includes(w.keys.begin(), w.keys.end(), keys.begin(), keys.end())) continue;
            for (const std::string& file : prefabs)              // (one that is new comes with them)
                if (std::find(group->prefabs.begin(), group->prefabs.end(), file) == group->prefabs.end()) group->prefabs.push_back(file);
            for (Request& r : m_Requests)                        // wanted now, whatever there is to redo, and asked for as things stand now
            {
                if (r.together != group) continue;
                r.held = r.saidSo = r.noted = false;
                if (r.failed) r.ready = r.failed = r.asked = false;       // (the file may be another one by now)
            }
            if (w.loading) ctx.notice = "They are still loading";
            return;
        }

        const auto together = std::make_shared<Together>();
        together->Row(ctx);
        together->how = how;
        together->prefabs = std::move(prefabs);
        if (models.empty()) { PlacePrefabs(ctx, together, true); return; }
        for (const std::string& path : models)
        {
            RequestImport(path, true);
            m_Requests.back().together = together;
        }
    }

    void AssetsPanel::PlacePrefabs(EditorContext& ctx, const std::shared_ptr<Together>& together, bool select)
    {
        for (const std::string& file : together->prefabs)
        {
            ctx.prefabs.Place(file, {}, std::shared_ptr<RowPlacement>(together, &together->Row(ctx)), select);
            NoteUsed(AssetNames::FromStoredPath(file, ctx.projectRoot));
        }
    }

    bool AssetsPanel::IsOwn(const std::string& path) const
    {
        std::error_code ec;
        return ProjectImport::IsInside(path, m_Folder) || AssetNames::IsEngineName(AssetNames::ToStoredPath(path, Utf8(fs::current_path(ec))));
    }

    // The folder that is shown; from the top of the assets, the usual one for its kind.
    std::string AssetsPanel::FolderFor(const std::string& file) const
    {
        const std::string folder = ImportsGoTo();
        return folder.empty() ? ProjectImport::UsualFolder(file) : folder;
    }

    std::string AssetsPanel::RelativeOf(const std::string& path) const
    {
        if (!ProjectImport::IsInside(path, m_Folder)) return {};
        std::error_code ec;
        std::string relative = Utf8(fs::absolute(ToPath(path), ec).lexically_normal().lexically_relative(fs::absolute(ToPath(m_Folder), ec).lexically_normal()));
        std::replace(relative.begin(), relative.end(), '\\', '/');               // (as the entries have it)
        return relative;
    }

    void AssetsPanel::ImportImageFiles()
    {
        for (const std::string& source : PlatformDialogs::OpenImageFiles()) BringPicture(source);
    }

    // Any file that is only copied. The browser shows it.
    void AssetsPanel::BringPicture(const std::string& source)
    {
        if (source.empty()) return;
        const std::string askedIn = ImportsGoTo(), relative = RelativeOf(CopyIntoProject(source, FolderFor(source)));
        if (relative.empty()) return;
        m_Memory.NoteUsed(relative);
        ShowFile(relative, askedIn);
    }

    void AssetsPanel::ShowFile(const std::string& relative, const std::string& askedIn)
    {
        std::string folder = Assets::ParentFolder(relative), chosen = relative;
        for (const AssetEntry& e : m_Entries)                    // one of the six pictures of a cube map: that is one entry, and its folder none
            if (e.isCubeMap && std::find(e.faces.begin(), e.faces.end(), relative) != e.faces.end()) { folder = e.folder; chosen = e.path; }
        NavigateTo(folder);
        SelectPath(chosen);
        m_BroughtTo = folder;
        m_BroughtFrom = askedIn;
    }

    // ============================================================================ IAssetSource
    const std::vector<AssetEntry>& AssetsPanel::Entries()
    {
        // a picker may be open while files are added outside the editor: look again every few seconds
        const double now = ImGui::GetCurrentContext() ? ImGui::GetTime() : 0.0;
        if (!m_Scanned || now - m_LastScan > 3.0) Rescan();
        return m_Entries;
    }

    ThumbnailCache::Thumb AssetsPanel::Thumbnail(const AssetEntry& e)
    {
        switch (e.kind)
        {
        case AssetKind::Model:
        case AssetKind::Material: return m_Thumbs.Model(FullPath(e.path));
        case AssetKind::Texture: return m_Thumbs.Image(FullPath(e.path), ThumbnailCache::kTileSize);
        case AssetKind::Skybox:  return m_Thumbs.Image(e.isCubeMap ? FullPath(e.faces[2]) : FullPath(e.path), ThumbnailCache::kTileSize);
        default:                 return {};
        }
    }

    std::string AssetsPanel::CopyIntoProject(const std::string& source, const std::string& folder)
    {
        if (const std::string relative = RelativeOf(source); !relative.empty()) return FullPath(relative);          // it is in the project
        const std::string what = "copying " + Utf8(ToPath(source).filename()) + " into the project";
        const LoadProgress::Scope loading(what);
        const ProjectImport::Result r = ProjectImport::Bring(source, FullPath(folder), [&](uint64_t done, uint64_t total)
            { LoadProgress::Report(what, static_cast<size_t>(done >> 10), static_cast<size_t>(total >> 10)); });
        NoteCopy(source, r);
        return r.ok ? FullPath(RelativeOf(r.file)) : std::string();
    }

    void AssetsPanel::NoteCopy(const std::string& source, const ProjectImport::Result& r)
    {
        m_Status = ProjectImport::Describe(source, r);
        if (r.ok) m_Log.Info(m_Status); else m_Log.Error(m_Status);
        if (r.ok && !r.wasThere) Rescan();
    }

    // A file from outside is in the project now (or could not be copied): from here on the copy is what the request is about.
    void AssetsPanel::BroughtIn(EditorContext& ctx, uint64_t tag, const std::string& source, const ProjectImport::Result& result)
    {
        NoteCopy(source, result);
        if (!result.ok) ctx.notice = m_Status;
        else ctx.files.FileCameIn();
        for (size_t i = 0; i < m_Requests.size(); ++i)
        {
            Request& r = m_Requests[i];
            if (r.bringing != tag) continue;
            r.bringTo.clear();
            r.bringing = 0;
            if (result.ok)
            {
                r.path = FullPath(RelativeOf(result.file));
                r.key = Assets::NormalizePath(r.path);
                if (m_View == View::Folders && m_Current == r.folderThen && m_Selection.All() == r.selectedThen) ShowFile(RelativeOf(r.path), r.bringFrom);
                // An impatient second import of it, while the first one is being read: it would put two into the very same place.
                const bool twice = r.addToScene && !ctx.models.Contains(r.path) && std::any_of(m_Requests.begin(), m_Requests.begin() + static_cast<std::ptrdiff_t>(i), [&](const Request& other)
                    { return other.addToScene && !other.failed && other.key == r.key && std::memcmp(&other.at, &r.at, sizeof(r.at)) == 0; });
                if (!twice) return;
                ctx.notice = Assets::FileStem(r.path) + " is still loading";
                m_Requests.erase(m_Requests.begin() + static_cast<std::ptrdiff_t>(i));
            }
            else if (r.then) r.ready = r.failed = true;
            else m_Requests.erase(m_Requests.begin() + static_cast<std::ptrdiff_t>(i));
            return;
        }
    }

    void AssetsPanel::Reveal(const std::string& fullPath)
    {
        const std::string prefix = m_Folder + "/";
        const std::string relative = fullPath.rfind(prefix, 0) == 0 ? fullPath.substr(prefix.size()) : std::string();
        const auto known = [&] { return std::any_of(m_Entries.begin(), m_Entries.end(), [&](const AssetEntry& e) { return e.path == relative; }); };
        if (!m_Scanned || (!relative.empty() && !known())) Rescan();             // (it may have been made since)
        for (const AssetEntry& e : m_Entries)
            if (e.path == relative)
            {
                SetSearch("");
                m_Chip = Chip::All;
                NavigateTo(e.folder);
                SelectPath(e.path);
                m_ShowRequested = m_FocusRequested = true;
                return;
            }
        // not in the assets folder, or not there at all: the scene names it
        SetSearch("");
        m_Chip = Chip::All;
        Show(View::Used);
        m_RevealUsed = fullPath;
        m_RevealUntil = 0.0;
        m_ShowRequested = m_FocusRequested = true;
    }

    static std::vector<Uuid> SelectedIds(const EditorContext& ctx)
    {
        std::vector<Uuid> ids;
        if (ctx.scene) for (Entity e : ctx.selection.All()) ids.push_back(ctx.scene->GetUuid(e));
        return ids;
    }

    // What went to 0, 0, 0 may be anywhere: look at it, unless the camera is in the middle of it already (a level with its ground is a kilometre across).
    static void LookAtPlaced(EditorContext& ctx, const std::vector<Entity>& placed)
    {
        if (!ctx.camera || !ctx.scene || placed.empty()) return;
        TransformSystem::Update(*ctx.scene);
        const DirectX::XMFLOAT3 eye = ctx.camera->GetCamera()->GetPositionFloat3();
        for (const Entity& e : placed)
            if (DirectX::XMFLOAT3 min, max; ComputeSubtreeBox(e, min, max) && eye.x > min.x && eye.x < max.x && eye.y > min.y && eye.y < max.y && eye.z > min.z && eye.z < max.z) return;
        const EntityBounds bounds = ComputeFramingBounds(placed);
        ctx.camera->Frame(bounds.center, bounds.radius);
    }

    // Puts an imported model into the scene where it was asked for.
    void AssetsPanel::AddToScene(EditorContext& ctx, const Request& request, bool select)
    {
        const ImportedModel* model = ctx.models.Find(request.path);
        if (!model || !ctx.scene) return;

        Entity root = SceneEditing::InstantiateModel(*ctx.scene, model->asset, model->name, request.how == Placing::OwnPlaces ? DirectX::XMFLOAT3{} : request.at);
        ctx.MarkEdited();
        if (request.together && root.IsValid()) request.together->placed.push_back(ctx.scene->GetUuid(root));
        if (!root.IsValid())
        {
            m_Status = "Could not add " + model->name + ": the model is empty";
            m_Log.Error(m_Status);
            ctx.notice = m_Status;
            return;
        }
        const std::string name = model->name;
        ctx.models.NoteInstance(request.path);
        ColliderTools::Placed(ctx, root);
        m_Log.Info("Added " + name + " to the scene");
        NoteUsed(request.path);
        if (request.together) return;                            // (UseTogether places and selects them all)
        const PlacedInWhole whole = request.how == Placing::AsTheyFit ? PutInItsWhole(*ctx.scene, root) : PlacedInWhole{};
        const bool origin = request.how == Placing::OwnPlaces || (whole.piece && !whole.with.IsValid());
        if (origin && select) LookAtPlaced(ctx, { root });
        if (Entity with = whole.with; with.IsValid()) ctx.notice = name + " is where " + with.Get<NameComponent>().name + " is: they belong together";
        else if (origin) ctx.notice = name + " is at 0, 0, 0, where its file has it";
        if (!select && !ctx.notice.empty() && whole.piece) return;
        if (!select) { ctx.notice = "Added " + name + " to the scene"; return; }
        ctx.selection.Set(root);
        ctx.revealSelection = true;
    }

    // A cube-map folder becomes the scene's sky: the sky entity's material gets the new cube map (or a sky is made if there is none).
    void AssetsPanel::SetSky(EditorContext& ctx, const AssetEntry& entry)
    {
        if (!ctx.scene) return;
        if (!entry.isCubeMap)                   // one picture (an HDRI): the Environment's "HDR image" sky, which lights the scene too
        {
            SceneEnvironment environment = ctx.scene->GetEnvironment();
            environment.sky = SceneEnvironment::Sky::Image;
            NoteUsed(FullPath(entry.path));
            environment.imagePath = Environment::StoredPath(FullPath(entry.path), std::filesystem::current_path().generic_string());
            ctx.scene->SetEnvironment(environment);
            ctx.MarkEdited();
            m_Status = "The sky is now " + entry.name + " (it lights the scene too; the Environment window has its settings)";
            m_Log.Info(m_Status);
            return;
        }
        if (!ctx.device) return;

        std::array<std::string, 6> faces;
        for (size_t i = 0; i < 6; ++i) faces[i] = FullPath(entry.faces[i]);

        Entity sky;
        for (entt::entity id : ctx.scene->Registry().view<SkyboxComponent>())
        {
            sky = Entity(id, ctx.scene);
            break;
        }

        if (!sky.IsValid())
        {
            sky = SceneFactory::CreateSky(*ctx.scene, ctx.device, faces);
        }
        else
        {
            std::shared_ptr<Material> material;
            if (MeshRendererComponent* renderer = sky.TryGet<MeshRendererComponent>())
            {
                if (!renderer->materials.empty()) material = renderer->materials[0];
                else if (renderer->mesh)          material = renderer->mesh->GetMaterial(0);
            }
            std::shared_ptr<RHI::ITexture> texture = ImageLoader::LoadCubeMapForSlot(*ctx.device, faces, TextureSlot::Environment);
            if (!material || !texture)
            {
                m_Status = "Could not set " + entry.name + " as the sky (see the log)";
                m_Log.Error(m_Status);
                return;
            }
            material->SetTexture(TextureSlot::Environment, std::move(texture));
        }

        // The same six pictures are also the scene's LIGHT: baked into the diffuse light and the reflections of every lit object. Without
        // this the dome is only a picture, and metals (which are all reflection) have nothing around them to show.
        SceneEnvironment environment = ctx.scene->GetEnvironment();
        environment.sky = SceneEnvironment::Sky::Cube;
        const std::string root = std::filesystem::current_path().generic_string();
        for (size_t i = 0; i < 6; ++i) environment.cubeFaces[i] = Environment::StoredPath(faces[i], root);
        ctx.scene->SetEnvironment(environment);

        ctx.MarkEdited();
        NoteUsed(FullPath(entry.path));
        m_Status = "The sky is now " + entry.name + " (it lights the scene too)";
        m_Log.Info(m_Status);
    }

    // ============================================================================ model thumbnails
    // Goes up while something is drawn whose shader is still being made (ShaderCache::Unanswered).
    static uint64_t ShadersUnanswered()
    {
        const auto shaders = Renderer::HasInstance() ? Renderer::Get().GetShaderCache() : nullptr;
        return shaders ? shaders->Unanswered() : 0;
    }

    bool AssetsPanel::RenderModelThumbnail(const std::string& path, const std::shared_ptr<ModelAsset>& asset)
    {
        if (!asset) return false;
        const std::string key = Assets::NormalizePath(path);
        if (m_RenderFailed.count(key)) return false;

        if (!m_ModelRenderer) m_ModelRenderer = std::make_unique<ModelThumbnailRenderer>();
        Assets::Pixels8 pixels;
        const uint64_t unanswered = ShadersUnanswered();
        const bool drawn = m_ModelRenderer->Render(asset, ThumbnailCache::kModelSize, pixels);
        std::erase_if(m_AwaitsShaders, [&](const auto& waits) { return Assets::NormalizePath(waits.first) == key; });
        if (ShadersUnanswered() != unanswered)                   // a shader is still being made: something is missing in it. Again in the next frame
        {
            m_AwaitsShaders.push_back({ path, asset });
            return false;
        }
        if (!drawn || !m_Thumbs.SetModelThumbnail(path, pixels))
        {
            m_RenderFailed.insert(key);                          // not every frame again
            return false;
        }
        return true;
    }

    // Every imported model without a picture gets one, at most one per frame: a model imported through the browser, the File menu or by
    // loading a scene all end up with a thumbnail.
    void AssetsPanel::RenderOneMissingModelThumbnail(EditorContext& ctx)
    {
        if (!ctx.device) return;
        if (!m_AwaitsShaders.empty())
        {
            const auto [path, asset] = m_AwaitsShaders.front();
            RenderModelThumbnail(path, asset);
            return;
        }
        if (RenderOneMaterial(ctx)) return;
        for (const ImportedModel& model : ctx.models.All())
        {
            if (m_RenderFailed.count(Assets::NormalizePath(model.path))) continue;
            if (m_Thumbs.Model(model.path).state == ThumbnailCache::State::Missing)      // Missing: the disk cache had none either
            {
                RenderModelThumbnail(model.path, model.asset);
                return;
            }
        }
    }

    // One of the material files that are shown. Those that are based on a model's material wait until that model is there: a picture is no
    // reason to read a model.
    bool AssetsPanel::RenderOneMaterial(EditorContext& ctx)
    {
        if (!ctx.makeBridge || IsBusy() || ctx.files.IsPending()) return false;
        for (const GridItem& item : m_Items)
        {
            const AssetEntry* e = item.folder ? nullptr : ShownAt(item.asset);
            if (!e || e->kind != AssetKind::Material) continue;
            const std::string full = FullPath(e->path), key = Assets::NormalizePath(full);
            if (m_RenderFailed.count(key) || m_Thumbs.Model(full).state != ThumbnailCache::State::Missing) continue;
            if (const auto waits = m_MaterialWaits.find(key); waits != m_MaterialWaits.end() && !ctx.models.Contains(waits->second)) continue;
            m_MaterialWaits.erase(key);

            const std::unique_ptr<IAssetBridge> bridge = ctx.makeBridge();
            std::string text, model;
            if (!bridge || !bridge->ReadProjectFile(AssetNames::ToStoredPath(full, ctx.projectRoot), text)) { m_RenderFailed.insert(key); continue; }
            AssetNames::ModelPart part;
            size_t index = 0;
            if (AssetNames::ParseModelPart(Json::Parse(text).value["material"]["ref"].AsString(), model, part, index))
                if (model = AssetNames::FromStoredPath(model, ctx.projectRoot); !ctx.models.Contains(model)) { m_MaterialWaits[key] = model; continue; }

            if (!m_ModelRenderer) m_ModelRenderer = std::make_unique<ModelThumbnailRenderer>();
            Assets::Pixels8 pixels;
            const std::shared_ptr<Material> material = bridge->Materials().Get(AssetNames::ToStoredPath(full, ctx.projectRoot), *bridge);
            const uint64_t unanswered = ShadersUnanswered();
            const bool drawn = material && m_ModelRenderer->Render(material, ThumbnailCache::kModelSize, pixels);
            if (ShadersUnanswered() != unanswered) return true;      // (as with a model)
            if (!drawn || !m_Thumbs.SetModelThumbnail(full, pixels)) m_RenderFailed.insert(key);
            return true;
        }
        return false;
    }

    void AssetsPanel::MaterialsChanged(const std::vector<std::string>& files, const std::string& projectRoot)
    {
        for (const std::string& file : files)
            if (const std::string relative = RelativeOf(AssetNames::FromStoredPath(file, projectRoot)); !relative.empty())
            {
                m_Thumbs.Invalidate(FullPath(relative));
                m_RenderFailed.erase(Assets::NormalizePath(FullPath(relative)));
            }
    }

    void AssetsPanel::UseMaterial(EditorContext& ctx, const AssetEntry& e)
    {
        const size_t count = MaterialTools::PutOn(ctx, ctx.selection.All(), AssetNames::ToStoredPath(FullPath(e.path), ctx.projectRoot));
        if (count == 0) return;
        NoteUsed(FullPath(e.path));
        ctx.notice = e.Stem() + " is on " + std::to_string(count) + (count == 1 ? " object" : " objects");
    }

    // 'images': seen from the assets folder. The file goes beside the first.
    void AssetsPanel::MakeMaterialOf(EditorContext& ctx, const std::vector<std::string>& images)
    {
        if (images.empty()) return;
        std::vector<std::string> stored;
        for (const std::string& image : images) stored.push_back(AssetNames::ToStoredPath(FullPath(image), ctx.projectRoot));
        ShowMade(ctx, MaterialTools::MakeOf(ctx, stored, StoredFolder(ctx, Assets::ParentFolder(images.front()))));
    }

    void AssetsPanel::ShowMade(EditorContext& ctx, const std::shared_ptr<Material>& made)
    {
        if (!made) return;
        const std::string relative = RelativeOf(AssetNames::FromStoredPath(made->GetFile(), ctx.projectRoot));
        if (relative.empty()) return;
        ctx.filesAdded = false;                                  // (seen here)
        Rescan();
        m_Memory.NoteUsed(relative);
        NavigateTo(Assets::ParentFolder(relative));
        SelectPath(relative);
    }

    void AssetsPanel::GeneratePreviews()
    {
        m_PreviewQueue.clear();
        for (const AssetEntry& e : m_Entries)
            if (e.kind == AssetKind::Model) m_PreviewQueue.push_back(FullPath(e.path));
        m_PreviewTotal = m_PreviewQueue.size();
        if (m_PreviewTotal > 0)
            m_Log.Info("Generating previews for " + std::to_string(m_PreviewTotal) + " models");
    }

    void AssetsPanel::AdvancePreviewBatch()
    {
        if (m_PreviewQueue.empty())
        {
            if (m_PreviewTotal > 0) { m_Log.Info("Previews are done"); m_PreviewTotal = 0; }
            return;
        }
        const std::string path = m_PreviewQueue.front();
        m_PreviewQueue.pop_front();

        const ThumbnailCache::Thumb thumb = m_Thumbs.Model(path);
        if (thumb.state == ThumbnailCache::State::Unknown || thumb.state == ThumbnailCache::State::Loading)
        {
            m_PreviewQueue.push_back(path);                      // the disk cache has not answered yet
            return;
        }
        if (thumb.state == ThumbnailCache::State::Ready) return;
        RequestImport(path, false, false, true);
    }

    // ============================================================================ per frame
    // How things stand now, for the requests that are new: where the model goes, and what the user was busy with.
    void AssetsPanel::NoteRequests(EditorContext& ctx)
    {
        DropUnwanted();
        const std::vector<Uuid> selected = SelectedIds(ctx);
        for (size_t i = 0; i < m_Requests.size(); ++i)
        {
            Request& r = m_Requests[i];
            if (r.noted) continue;
            r.noted = true;
            if (r.together) r.together->Row(ctx);
            r.selection = selected;
            r.thing = ctx.hand.Thing();
            r.state = ctx.sceneState;
            if (r.waited) continue;                              // (noted before: it stays where it was asked for)
            r.waited = true;
            r.at = ctx.SpawnPoint();
            // An impatient second click while the model loads would put two into the very same place.
            const bool twice = r.addToScene && !r.together && !ctx.models.Contains(r.path) && std::any_of(m_Requests.begin(), m_Requests.begin() + static_cast<std::ptrdiff_t>(i), [&](const Request& other)
                { return other.addToScene && !other.failed && other.key == r.key && std::memcmp(&other.at, &r.at, sizeof(r.at)) == 0; });
            if (!twice) continue;
            ctx.notice = Assets::FileStem(r.path) + " is still loading";
            m_Requests.erase(m_Requests.begin() + static_cast<std::ptrdiff_t>(i--));
        }
    }

    // Every request that needs its file read tells the importer.
    void AssetsPanel::AskForModels(EditorContext& ctx)
    {
        for (Request& r : m_Requests)
        {
            if (r.ready) continue;
            if (!r.bringTo.empty())
            {
                if (!r.bringing && !ctx.files.IsPending()) m_Copier.Ask(r.path, FullPath(r.bringTo), r.bringing = ++m_LastCopy);
                continue;
            }
            if (!r.reload && ctx.models.Contains(r.path)) { r.ready = true; continue; }
            if (r.asked && m_Importer.IsOnItsWay(r.path)) continue;
            if (!r.asked && (ctx.files.IsPending() || (ctx.files.IsLooking() && r.previewOnly))) continue;     // files are about to get other names: nothing new is opened
            m_Importer.Ask(r.path, r.reload, r.previewOnly);
            r.asked = true;
        }
    }

    // A file has been read (or could not be).
    void AssetsPanel::Arrived(EditorContext& ctx, ModelImporter::Arrival& arrival)
    {
        const std::string path = arrival.loaded.path, key = Assets::NormalizePath(path);
        const std::shared_ptr<ModelAsset> asset = arrival.loaded.asset;
        const bool reload = arrival.loaded.reload;
        bool preview = false, others = false;
        for (const Request& r : m_Requests)
            if (r.key == key) (r.previewOnly ? preview : others) = true;

        // Read only to be drawn: it does not go into the library, so its memory is given back at once.
        if (others || !preview || !asset)
        {
            m_Importer.Finish(ctx.models, m_Log, arrival);
            if (others) m_Status = arrival.message;
        }
        if (asset && reload)
        {
            m_Thumbs.Invalidate(path);                           // it may look different now: drawn again
            m_RenderFailed.erase(key);
            if (arrival.before && ctx.scene && arrival.before != asset)      // the copies in the scene move to the new asset
                if (const size_t changed = SceneFactory::UpdateInstances(*ctx.scene, *arrival.before, *asset))
                    m_Log.Info("Updated " + std::to_string(changed) + " part" + (changed == 1 ? "" : "s") + " of its copies in the scene");
        }
        if (preview)
        {
            if (asset) RenderModelThumbnail(path, asset);
            else       m_RenderFailed.insert(key);
        }
        if (!asset && others) ctx.notice = arrival.message;      // (the user may have gone on: the log alone would not be seen)

        for (size_t i = 0; i < m_Requests.size();)
        {
            Request& r = m_Requests[i];
            if (r.key != key || (r.reload && !reload)) { ++i; continue; }       // (a reload is still to come)
            if (asset && r.ForScene()) { r.ready = true; r.failed = r.reload = false; ++i; continue; }
            if (r.then) { r.ready = r.failed = true; ++i; continue; }           // (told in its turn, like the ones that can be read)
            if (r.together && !r.together->prefabs.empty() && std::none_of(m_Requests.begin(), m_Requests.end(), [&](const Request& other) { return &other != &r && other.together == r.together; }))
            {
                r.ready = r.failed = true;                       // none of the models could be read: the prefabs come all the same, in their turn
                ++i;
                continue;
            }
            m_Requests.erase(m_Requests.begin() + static_cast<std::ptrdiff_t>(i));
        }
    }

    bool AssetsPanel::Request::Undisturbed(const EditorContext& ctx, const std::vector<Uuid>& selected) const
    {
        return noted && state == ctx.sceneState && selection == selected && thing == ctx.hand.Thing();
    }

    // The oldest request whose model is there does what it was made for. One per frame: each is an undo step of its own.
    void AssetsPanel::UseOne(EditorContext& ctx)
    {
        std::set<const Together*> incomplete;                    // (each is asked once, however many of its models are there)
        for (size_t i = 0; i < m_Requests.size(); ++i)
        {
            if (!m_Requests[i].ready) continue;
            if (m_Requests[i].held && ctx.canRedo && m_Requests[i].ForScene())
            {
                if (!std::exchange(m_Requests[i].saidSo, true) && !m_Requests[i].failed)
                    ctx.notice = Assets::FileStem(m_Requests[i].path) + " is loaded: it comes in when you redo, or go on editing";
                continue;
            }
            if (m_Requests[i].failed)
            {
                const Request r = std::move(m_Requests[i]);
                m_Requests.erase(m_Requests.begin() + static_cast<std::ptrdiff_t>(i));
                if (r.then) r.then(ctx, nullptr, true);
                else if (r.together)
                {
                    const std::vector<Uuid> selected = SelectedIds(ctx);
                    for (Request& other : m_Requests) if (other.Undisturbed(ctx, selected)) other.noted = false;     // (as below)
                    PlacePrefabs(ctx, r.together, r.Undisturbed(ctx, selected) && ctx.Modes().Active() == EditorModeId::Select);
                }
                return;
            }
            if (m_Requests[i].together)
            {
                const std::shared_ptr<Together> together = m_Requests[i].together;
                if (incomplete.count(together.get())) continue;
                if (UseTogether(ctx, together)) return;
                incomplete.insert(together.get());
                continue;
            }
            const ImportedModel* model = ctx.models.Find(m_Requests[i].path);
            if (!model) { m_Requests[i].ready = m_Requests[i].asked = false; continue; }     // unloaded since: read again
            const Request r = std::move(m_Requests[i]);
            m_Requests.erase(m_Requests.begin() + static_cast<std::ptrdiff_t>(i));
            const std::shared_ptr<ModelAsset> asset = model->asset;

            // It is selected when it arrives, unless the user has gone on to something else since: selected another thing, changed the
            // scene, or works in a mode that is about what is selected (a brush would lose its terrain).
            const std::vector<Uuid> selected = SelectedIds(ctx);
            const bool select = r.Undisturbed(ctx, selected) && ctx.Modes().Active() == EditorModeId::Select;
            if (r.ForScene())
                for (Request& other : m_Requests)
                    if (other.Undisturbed(ctx, selected)) other.noted = false;     // this one is no reason for the next not to be: noted anew
            if (r.then)             r.then(ctx, asset, false);
            else if (r.addToScene)  AddToScene(ctx, r, select);
            else if (r.previewOnly) RenderModelThumbnail(r.path, asset);
            else                    m_Status = Assets::FileStem(r.path) + " is already imported";
            return;
        }
    }

    // Those that come together: when the last one is there, all of them, in the order they were asked for. False: not yet.
    bool AssetsPanel::UseTogether(EditorContext& ctx, const std::shared_ptr<Together>& together)
    {
        if (std::any_of(m_Requests.begin(), m_Requests.end(), [&](const Request& r) { return r.together == together && !r.ready; })) return false;
        bool all = true;
        for (Request& r : m_Requests)
        {
            if (r.together != together) continue;
            if (r.ready && !ctx.models.Find(r.path)) r.ready = r.asked = false;       // unloaded since: read again
            all = all && r.ready;
        }
        if (!all) return false;
        std::vector<Request> mine;
        for (size_t i = 0; i < m_Requests.size();)
        {
            if (m_Requests[i].together != together) { ++i; continue; }
            mine.push_back(std::move(m_Requests[i]));
            m_Requests.erase(m_Requests.begin() + static_cast<std::ptrdiff_t>(i));
        }
        const std::vector<Uuid> selected = SelectedIds(ctx);
        const bool select = mine.front().Undisturbed(ctx, selected) && ctx.Modes().Active() == EditorModeId::Select;
        for (Request& other : m_Requests) if (other.Undisturbed(ctx, selected)) other.noted = false;       // (as in UseOne)
        for (const Request& r : mine) AddToScene(ctx, r, false);
        std::vector<Entity> placed;
        if (ctx.scene) for (const Uuid id : together->placed) if (const Entity e = ctx.scene->FindByUuid(id); e.IsValid()) placed.push_back(e);

        // where they go: known now that all of them are there to be looked at
        bool own = together->how == Placing::OwnPlaces;
        std::vector<Entity> row = placed, unseen;                // (unseen: only lights and effects)
        if (together->how == Placing::AsTheyFit && !placed.empty())
        {
            row.clear();
            TransformSystem::Update(*ctx.scene);
            std::vector<PlacedBox> boxes;
            for (Entity e : placed)
            {
                PlacedBox b;
                if (!ComputeSubtreeBox(e, b.min, b.max)) { unseen.push_back(e); continue; }
                row.push_back(e);
                const DirectX::XMFLOAT3 at = e.Get<TransformComponent>().position;
                b.min = { b.min.x - at.x, b.min.y - at.y, b.min.z - at.z };
                b.max = { b.max.x - at.x, b.max.y - at.y, b.max.z - at.z };
                boxes.push_back(b);
            }
            own = ArePartsOfOneThing(boxes);
            if (row.size() == 1 && PutInItsWhole(*ctx.scene, row.front(), unseen).piece) { row.clear(); own = true; }
        }
        for (Entity e : row)
        {
            if (!own) { together->Row(ctx).Put(*ctx.scene, e); continue; }
            e.Get<TransformComponent>().position = {};
            e.Get<TransformComponent>().MarkDirty();
        }
        while (!unseen.empty())
        {
            const Entity e = unseen.front();
            unseen.erase(unseen.begin());
            if (PutInItsWhole(*ctx.scene, e, unseen).piece && row.empty()) own = true;
        }
        const size_t n = placed.size();
        if (own && n) ctx.notice = std::to_string(n) + (n == 1 ? " model" : " models") + " added, each where its file has it: they are parts of one thing";
        else if (!select && n) ctx.notice = "Added " + std::to_string(n) + (n == 1 ? " model" : " models") + " to the scene";
        if (select && n)
        {
            ctx.selection.SetMany(placed);
            ctx.revealSelection = true;
            if (own) LookAtPlaced(ctx, placed);
        }
        PlacePrefabs(ctx, together, select);
        return true;
    }

    void AssetsPanel::Update(EditorContext& ctx)
    {
        if (const double time = ImGui::GetCurrentContext() ? ImGui::GetTime() : 0.0; time - m_MemoryLooked > 1.0 && !ImGui::IsAnyItemActive())
        {
            m_MemoryLooked = time;
            if (m_Memory.ReadLate()) TakeView();
            KeepView();
            m_Memory.SaveIfChanged();
        }
        m_Thumbs.BeginFrame(ctx.device);

        if (!ctx.droppedAssets.empty())                          // dropped onto the viewport
            AddAllToScene(ctx, std::exchange(ctx.droppedAssets, {}));

        const bool fresh = !m_Requests.empty() && !m_Requests.front().waited;
        NoteRequests(ctx);
        if (m_Importer.LoadsInBackground())
        {
            ProjectImporter::Done copied;
            while (m_Copier.Take(copied)) BroughtIn(ctx, copied.tag, copied.source, copied.result);
            AskForModels(ctx);
            if (!ctx.handsFull)
            {
                ModelImporter::Arrival arrival;
                while (m_Importer.NextArrival(arrival)) Arrived(ctx, arrival);
                UseOne(ctx);
            }
        }
        else if (!m_Requests.empty() && !fresh)                  // here and now, one per frame; not in the frame it was asked for in
        {
            // (some that are read may be waiting for the others they come with)
            const auto next = [&]() -> Request& { const auto it = std::find_if(m_Requests.begin(), m_Requests.end(), [](const Request& r) { return !r.ready; }); return it != m_Requests.end() ? *it : m_Requests.front(); };
            if (Request& bring = next(); !bring.bringTo.empty())
            {
                const std::string source = bring.path;
                bring.bringing = ++m_LastCopy;
                BroughtIn(ctx, m_LastCopy, source, ProjectImport::Bring(source, FullPath(bring.bringTo)));
                if (m_Requests.empty()) return;
            }
            Request& first = next();
            if (!first.reload && ctx.models.Contains(first.path)) first.ready = true;
            if (!first.ready)
            {
                ModelImporter::Arrival arrival = m_Importer.ReadNow(first.path, first.reload);
                Arrived(ctx, arrival);
            }
            UseOne(ctx);
        }
        if (!IsPreviewing() && !ctx.files.IsPending() && !ctx.files.IsLooking()) AdvancePreviewBatch();
        RenderOneMissingModelThumbnail(ctx);
    }

    // ============================================================================ drawing helpers
    namespace
    {
        // A button / selectable with a vector icon in front of its label (the icon is drawn over a few leading spaces).
        std::string IconPad(const char* label)
        {
            const float iconW = 18.0f * EditorTheme::Scale();
            const float spaceW = std::max(1.0f, ImGui::CalcTextSize(" ").x);
            return std::string(static_cast<size_t>(std::ceil(iconW / spaceW)), ' ') + label;
        }

        void DrawIconBeside(ImVec2 itemMin, float itemHeight, Icon icon, const ImVec4& color, float xOffset)
        {
            const float size = 14.0f * EditorTheme::Scale();
            EditorIcons::Draw(ImGui::GetWindowDrawList(), icon, ImVec2(itemMin.x + xOffset + size * 0.5f, itemMin.y + itemHeight * 0.5f), size, BrowserUi::Tint(color));
        }

        bool IconTextButton(const char* id, Icon icon, const char* label, bool primary = false)
        {
            const EditorTheme::Palette& c = EditorTheme::Colors();
            const ImVec2 start = ImGui::GetCursorScreenPos();
            const std::string text = IconPad(label) + "##" + id;
            if (primary) ImGui::PushStyleColor(ImGuiCol_Button, c.accent);
            const bool clicked = ImGui::Button(text.c_str());
            if (primary) ImGui::PopStyleColor();
            DrawIconBeside(start, ImGui::GetItemRectSize().y, icon, primary ? ImVec4(1, 1, 1, 1) : c.text, ImGui::GetStyle().FramePadding.x);
            return clicked;
        }

        bool SelectableWithIcon(const char* label, Icon icon, const ImVec4& color, bool selected)
        {
            const ImVec2 start = ImGui::GetCursorScreenPos();
            const std::string text = IconPad(label);
            const bool clicked = ImGui::Selectable(text.c_str(), selected);
            DrawIconBeside(start, ImGui::GetItemRectSize().y, icon, color, 2.0f * EditorTheme::Scale());
            return clicked;
        }

        // A thin draggable bar between two panes. 'size' is in logical pixels; 'sign' +1: dragging right makes it larger (a pane on its left).
        void Splitter(const char* id, float* size, float minSize, float maxSize, float height, float sign)
        {
            const float scale = EditorTheme::Scale();
            const ImVec2 min = ImGui::GetCursorScreenPos();
            const float thick = 6.0f * scale;
            ImGui::InvisibleButton(id, ImVec2(thick, height));
            const bool active = ImGui::IsItemActive();
            const bool hovered = ImGui::IsItemHovered();
            if (hovered || active) ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeEW);
            if (active) *size = std::clamp(*size + sign * ImGui::GetIO().MouseDelta.x / scale, minSize, maxSize);

            const ImU32 color = active ? BrowserUi::Tint(EditorTheme::Colors().accent) : IM_COL32(255, 255, 255, hovered ? 90 : 20);
            ImGui::GetWindowDrawList()->AddRectFilled(ImVec2(min.x + thick * 0.5f - 1.0f, min.y + 4.0f * scale),
                                                      ImVec2(min.x + thick * 0.5f + 1.0f, min.y + height - 4.0f * scale), color, 1.0f);
        }

        bool BeginPane(const char* id, ImVec2 size, float alpha)
        {
            ImGui::PushStyleColor(ImGuiCol_ChildBg, ImVec4(0.0f, 0.0f, 0.0f, alpha));
            ImGui::PushStyleVar(ImGuiStyleVar_ChildRounding, 6.0f * EditorTheme::Scale());
            const bool visible = ImGui::BeginChild(id, size, ImGuiChildFlags_AlwaysUseWindowPadding);
            ImGui::PopStyleVar();
            ImGui::PopStyleColor();
            return visible;
        }

        void Field(const char* label, const std::string& value)
        {
            ImGui::TextColored(EditorTheme::Colors().textDim, "%s", label);
            ImGui::TextWrapped("%s", value.c_str());
            ImGui::Spacing();
        }

        void CenteredText(const char* text, const ImVec4& color)
        {
            const ImVec2 size = ImGui::CalcTextSize(text, nullptr, false, ImGui::GetContentRegionAvail().x - 20.0f);
            ImGui::SetCursorPosX(std::max(0.0f, (ImGui::GetContentRegionAvail().x - size.x) * 0.5f + ImGui::GetCursorPosX()));
            ImGui::PushStyleColor(ImGuiCol_Text, color);
            ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + size.x + 2.0f);
            ImGui::TextUnformatted(text);
            ImGui::PopTextWrapPos();
            ImGui::PopStyleColor();
        }
    }

    // ============================================================================ the window
    void AssetsPanel::OnImGui(EditorContext& ctx, bool* open)
    {
        m_Visible = m_HasKeyboard = false;
        if (open && !*open) return;
        const float scale = EditorTheme::Scale();
        ImGui::SetNextWindowSize(ImVec2(1100.0f * scale, 340.0f * scale), ImGuiCond_FirstUseEver);
        if (m_FocusRequested) { ImGui::SetNextWindowFocus(); m_FocusRequested = false; }
        if (!ImGui::Begin(kWindowTitle, open)) { ImGui::End(); return; }

        m_Visible = true;
        if (!m_Scanned || m_RescanPending) { Rescan(); m_RescanPending = false; }
        RefreshItems(ctx);

        DrawToolbar(ctx);
        DrawChips(ctx);

        const ImGuiStyle& style = ImGui::GetStyle();
        const float footer = ImGui::GetFrameHeight() + 6.0f * scale;
        const float drawer = m_LogOpen ? 150.0f * scale + style.ItemSpacing.y : 0.0f;
        const float body = std::max(60.0f * scale, ImGui::GetContentRegionAvail().y - footer - drawer - style.ItemSpacing.y);
        DrawBody(ctx, body);

        if (m_LogOpen) DrawLogDrawer();
        DrawFooter(ctx);
        // The keys of the selected file or folder, while the keyboard is in this window and not in a field of it.
        m_HasKeyboard = ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows) && !ImGui::GetIO().WantTextInput;
        if (m_HasKeyboard && !ImGui::IsAnyItemActive() && !ImGui::IsPopupOpen("", ImGuiPopupFlags_AnyPopupId | ImGuiPopupFlags_AnyPopupLevel))
        {
            if (ImGui::GetIO().KeyCtrl && ImGui::IsKeyPressed(ImGuiKey_A, false)) SelectAll();
            if (ImGui::IsKeyPressed(ImGuiKey_F2, false) || ImGui::IsKeyPressed(ImGuiKey_Delete, false))
            {
                size_t others = 0;
                AssetFileTools::Targets targets;
                if (ShowsSelected()) targets = SelectedTargets(ctx, &others);
                ctx.files.HandleKeys(ctx, targets, others);
            }
        }
        ImGui::End();
    }

    void AssetsPanel::DrawToolbar(EditorContext& ctx)
    {
        const float scale = EditorTheme::Scale();
        const EditorTheme::Palette& c = EditorTheme::Colors();
        const ImGuiStyle& style = ImGui::GetStyle();
        const float frame = ImGui::GetFrameHeight();
        const bool searching = m_Filter[0] != '\0';

        // ---- left: back, forward, rescan, import
        ImGui::BeginDisabled(m_Back.empty() && m_View == View::Folders);
        if (EditorIcons::Button("##back", Icon::ChevronLeft, false, "Back"))
        {
            if (m_View != View::Folders) Show(View::Folders);    // back to the folder it was opened from
            else {
            const std::string target = m_Back.back();
            m_Back.pop_back();
            m_Forward.push_back(m_Current);
            NavigateTo(target, false);
            }
        }
        ImGui::EndDisabled();
        ImGui::SameLine();
        ImGui::BeginDisabled(m_Forward.empty());
        if (EditorIcons::Button("##forward", Icon::ChevronRight, false, "Forward"))
        {
            const std::string target = m_Forward.back();
            m_Forward.pop_back();
            m_Back.push_back(m_Current);
            NavigateTo(target, false);
        }
        ImGui::EndDisabled();
        ImGui::SameLine();
        if (EditorIcons::Button("##rescan", Icon::Refresh, false, "Read the assets folder again")) m_RescanPending = true;
        ImGui::SameLine();

        if (IconTextButton("newMaterial", Icon::Material, "Material")) ShowMade(ctx, MaterialTools::MakeNew(ctx, m_View == View::Folders ? StoredFolder(ctx, m_Current) : std::string()));
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("A new material file, for many objects");
        ImGui::SameLine();
        if (IconTextButton("import", Icon::Download, "Import", true)) ImGui::OpenPopup("##importMenu");
        if (ImGui::BeginPopup("##importMenu"))
        {
            if (ImGui::MenuItem("Models...")) PickAndImport();
            if (ImGui::MenuItem("Textures or images...")) ImportImageFiles();
            ImGui::TextColored(c.textDim, "Several at once: Ctrl or Shift + click in the dialog, or drag files and folders here from the Explorer.");
            ImGui::TextColored(c.textDim, "Copied into the folder you are in, with everything the files need.");
            ImGui::EndPopup();
        }
        ImGui::SameLine();

        // ---- the group on the right: search, view, size, options
        const float searchW = 210.0f * scale;
        const float sliderW = m_ListView ? 0.0f : 96.0f * scale;
        const float gap = style.ItemSpacing.x;
        const float rightW = searchW + gap + frame * 2.0f + gap + (m_ListView ? 0.0f : sliderW + gap) + frame + gap;
        const float crumbsW = std::max(60.0f * scale, ImGui::GetContentRegionAvail().x - rightW);
        const float startX = ImGui::GetCursorPosX();

        // ---- breadcrumbs: Assets > textures > grass (the front ones are dropped when there is no room)
        struct Crumb { std::string name, path; };
        std::vector<Crumb> crumbs;
        crumbs.push_back({ m_View == View::Used ? "Used by this scene" : m_View == View::Favourites ? "Favourites" : m_View == View::Recent ? "Recent" : "Assets", "" });
        if (m_View == View::Folders)
        {
            std::string path;
            size_t start = 0;
            while (!m_Current.empty() && start <= m_Current.size())
            {
                const size_t slash = m_Current.find('/', start);
                const std::string part = m_Current.substr(start, slash == std::string::npos ? std::string::npos : slash - start);
                path = Assets::JoinFolder(path, part);
                crumbs.push_back({ part, path });
                if (slash == std::string::npos) break;
                start = slash + 1;
            }
        }
        const float chevron = 16.0f * scale;
        auto crumbWidth = [&](const Crumb& crumb) { return ImGui::CalcTextSize(crumb.name.c_str()).x + style.FramePadding.x * 2.0f + chevron; };
        size_t first = 0;
        float total = 0.0f;
        for (const Crumb& crumb : crumbs) total += crumbWidth(crumb);
        while (first + 1 < crumbs.size() && total + (first > 0 ? 24.0f * scale : 0.0f) > crumbsW)
            total -= crumbWidth(crumbs[first++]);

        ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0, 0, 0, 0));
        ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(0.0f, style.ItemSpacing.y));
        if (first > 0)
        {
            if (ImGui::Button("...")) NavigateTo(crumbs[first - 1].path);
            ImGui::SameLine();
            const ImVec2 at = ImGui::GetCursorScreenPos();
            EditorIcons::Draw(ImGui::GetWindowDrawList(), Icon::ChevronRight, ImVec2(at.x + chevron * 0.5f, at.y + frame * 0.5f), 12.0f * scale, BrowserUi::Tint(c.textDim));
            ImGui::Dummy(ImVec2(chevron, frame));
            ImGui::SameLine();
        }
        for (size_t i = first; i < crumbs.size(); ++i)
        {
            const bool last = i + 1 == crumbs.size();
            ImGui::PushID(static_cast<int>(i));
            ImGui::PushStyleColor(ImGuiCol_Text, last ? c.text : c.textDim);
            if (ImGui::Button(crumbs[i].name.c_str()) && m_View == View::Folders) NavigateTo(crumbs[i].path);
            if (m_View == View::Folders) ctx.files.DropTarget(ctx, StoredFolder(ctx, crumbs[i].path));
            ImGui::PopStyleColor();
            ImGui::PopID();
            if (!last)
            {
                ImGui::SameLine();
                const ImVec2 at = ImGui::GetCursorScreenPos();
                EditorIcons::Draw(ImGui::GetWindowDrawList(), Icon::ChevronRight, ImVec2(at.x + chevron * 0.5f, at.y + frame * 0.5f), 12.0f * scale, BrowserUi::Tint(c.textDim));
                ImGui::Dummy(ImVec2(chevron, frame));
                ImGui::SameLine();
            }
        }
        ImGui::PopStyleVar();
        ImGui::PopStyleColor();

        ImGui::SameLine();
        ImGui::SetCursorPosX(startX + crumbsW);

        // ---- search (the field has room on its left for the magnifier)
        ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(26.0f * scale, style.FramePadding.y));
        ImGui::SetNextItemWidth(searchW);
        const ImVec2 fieldMin = ImGui::GetCursorScreenPos();
        ImGui::SetNextItemAllowOverlap();                    // the clear button sits inside the field and must get the click
        ImGui::InputTextWithHint("##search", searching ? "" : m_View == View::Used ? "Search the scene's files" : m_View == View::Favourites ? "Search the favourites" : m_View == View::Recent ? "Search the recent files" : "Search this folder and below", m_Filter, sizeof(m_Filter));
        ImGui::PopStyleVar();
        EditorIcons::Draw(ImGui::GetWindowDrawList(), Icon::Search, ImVec2(fieldMin.x + 14.0f * scale, fieldMin.y + frame * 0.5f), 14.0f * scale, BrowserUi::Tint(c.textDim));
        if (searching)
        {
            ImGui::SameLine(0.0f, 0.0f);
            ImGui::SetCursorScreenPos(ImVec2(fieldMin.x + searchW - frame, fieldMin.y));
            if (EditorIcons::Button("##clearSearch", Icon::Close, false, "Clear the search", frame)) m_Filter[0] = '\0';
        }
        ImGui::SetCursorScreenPos(ImVec2(fieldMin.x + searchW + gap, fieldMin.y));

        // ---- view
        if (EditorIcons::Button("##grid", Icon::Grid, !m_ListView, "Tiles")) m_ListView = false;
        ImGui::SameLine();
        if (EditorIcons::Button("##list", Icon::List, m_ListView, "List")) m_ListView = true;
        if (!m_ListView)
        {
            ImGui::SameLine();
            ImGui::SetNextItemWidth(sliderW);
            ImGui::SliderFloat("##tileSize", &m_TileSize, 72.0f, 220.0f, "", ImGuiSliderFlags_NoInput);
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("Tile size (Ctrl + mouse wheel over the tiles)");
        }
        ImGui::SameLine();
        if (EditorIcons::Button("##options", Icon::ChevronDown, false, "Options")) ImGui::OpenPopup("##optionsMenu");
        if (ImGui::BeginPopup("##optionsMenu"))
        {
            ImGui::MenuItem("Folder tree", nullptr, &m_ShowTree);
            ImGui::MenuItem("Details", nullptr, &m_ShowDetails);
            ImGui::Separator();
            if (ImGui::MenuItem("Generate model previews", nullptr, false, PreviewsPending() == 0)) GeneratePreviews();
            if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
                ImGui::SetTooltip("Imports every model that has no picture, draws it, and unloads it again.\nOne model per frame; the pictures are kept for the next session.");
            if (ImGui::MenuItem("Clear thumbnail cache"))
            {
                m_Thumbs.ClearAll();
                m_RenderFailed.clear();
                m_AwaitsShaders.clear();
                CancelPreviews();
            }
            ImGui::EndPopup();
        }
    }

    void AssetsPanel::DrawChips(EditorContext& ctx)
    {
        const bool searching = m_Filter[0] != '\0';
        const bool folders = m_View == View::Folders;
        const auto counts = !folders ? m_Counts : Assets::CountByKind(m_Entries, m_Current, searching);
        auto at = [&](AssetKind k) { return static_cast<int>(counts[static_cast<size_t>(k)]); };
        const int content = at(AssetKind::Model) + at(AssetKind::Texture) + at(AssetKind::Skybox) + at(AssetKind::Scene) + at(AssetKind::Prefab) + at(AssetKind::Material) + at(AssetKind::MaterialGraph) + at(AssetKind::Font) + at(AssetKind::Sound);
        const int other = at(AssetKind::Shader) + at(AssetKind::Other);

        struct ChipInfo { Chip chip; const char* label; int count; };
        const ChipInfo chips[] = {
            { Chip::All,      "All",      folders ? content : content + other },
            { Chip::Models,   "Models",   at(AssetKind::Model) },
            { Chip::Textures, "Textures", at(AssetKind::Texture) },
            { Chip::Skyboxes, "Skyboxes", at(AssetKind::Skybox) },
            { Chip::Scenes,   "Scenes",   at(AssetKind::Scene) },
            { Chip::Prefabs,  "Prefabs",  at(AssetKind::Prefab) },
            { Chip::Materials, "Materials", at(AssetKind::Material) + at(AssetKind::MaterialGraph) },
            { Chip::Sounds,   "Sounds",   at(AssetKind::Sound) },
            { Chip::Other,    "Other",    other },
        };
        for (size_t i = 0; i < std::size(chips); ++i)
        {
            if (i > 0) ImGui::SameLine();
            if (BrowserUi::DrawChip(chips[i].label, chips[i].label, chips[i].count, m_Chip == chips[i].chip))
                m_Chip = chips[i].chip;
        }
        if (m_View == View::Used) DrawUsedHead(ctx);
        ImGui::Spacing();
    }

    void AssetsPanel::DrawBody(EditorContext& ctx, float height)
    {
        const float scale = EditorTheme::Scale();
        const float width = ImGui::GetContentRegionAvail().x;
        const float splitter = 6.0f * scale;
        const bool showTree = m_ShowTree && width > 520.0f * scale;
        const bool showDetails = m_ShowDetails && width > 760.0f * scale;

        if (showTree) m_TreeWidth = std::clamp(m_TreeWidth, 120.0f, std::max(120.0f, width / scale * 0.30f));
        if (showDetails) m_DetailsWidth = std::clamp(m_DetailsWidth, 220.0f, std::max(220.0f, width / scale * 0.40f));
        const float treeW = showTree ? m_TreeWidth * scale : 0.0f;
        const float detailsW = showDetails ? m_DetailsWidth * scale : 0.0f;
        const float centerW = std::max(80.0f * scale, width - treeW - detailsW - (showTree ? splitter : 0.0f) - (showDetails ? splitter : 0.0f));

        if (showTree)
        {
            if (BeginPane("##tree", ImVec2(treeW, height), 0.20f))
            {
                DrawSources(ctx);
                DrawFolderTree(ctx, m_TreeAll, true);
            }
            ImGui::EndChild();
            ImGui::SameLine(0.0f, 0.0f);
            Splitter("##splitTree", &m_TreeWidth, 120.0f, 600.0f, height, +1.0f);
            ImGui::SameLine(0.0f, 0.0f);
        }

        if (BeginPane("##content", ImVec2(centerW, height), 0.26f))
            DrawContent(ctx);
        ImGui::EndChild();

        if (showDetails)
        {
            ImGui::SameLine(0.0f, 0.0f);
            Splitter("##splitDetails", &m_DetailsWidth, 220.0f, 700.0f, height, -1.0f);
            ImGui::SameLine(0.0f, 0.0f);
            if (BeginPane("##details", ImVec2(detailsW, height), 0.20f))
                DrawDetails(ctx);
            ImGui::EndChild();
        }
        m_RevealCurrent = false;
    }

    // ---------------------------------------------------------------- left column
    void AssetsPanel::DrawSources(EditorContext& ctx)
    {
        const EditorTheme::Palette& c = EditorTheme::Colors();
        ImGui::TextColored(c.textDim, "SOURCES");
        if (SelectableWithIcon("Local", Icon::Folder, c.kindFolder, m_View == View::Folders)) NavigateTo(m_View != View::Folders ? m_Current : std::string());
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("The '%s' folder of this project", m_Folder.c_str());

        const size_t missing = ctx.sceneAssets.MissingCount();
        if (SelectableWithIcon("Used by this scene", missing ? Icon::Warning : Icon::Check, missing ? c.danger : c.kindScene, m_View == View::Used)) Show(View::Used);
        if (ImGui::IsItemHovered())
        {
            if (missing) ImGui::SetTooltip("%s", SceneAssets::Describe(missing).c_str());
            else ImGui::SetTooltip("Every file the open scene uses, also the ones outside the project's folder");
        }
        const auto number = [&](const char* label, size_t count, const ImVec4& color)      // at the right end of the row
        {
            const std::string number = std::to_string(count);
            const ImVec2 min = ImGui::GetItemRectMin(), max = ImGui::GetItemRectMax();
            const float x = max.x - ImGui::CalcTextSize(number.c_str()).x - 4.0f * EditorTheme::Scale();
            if (x > min.x + ImGui::CalcTextSize(IconPad((std::string(label) + " ").c_str()).c_str()).x)
                ImGui::GetWindowDrawList()->AddText(ImVec2(x, min.y + (max.y - min.y - ImGui::GetTextLineHeight()) * 0.5f), BrowserUi::Tint(color), number.c_str());
        };
        number("Used by this scene", missing ? missing : m_Used.size(), missing ? c.danger : c.textDim);

        if (SelectableWithIcon("Favourites", Icon::Star, BrowserUi::StarColor(), m_View == View::Favourites)) Show(View::Favourites);
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("Files and folders you marked with the star. Drop some here to add them");
        number("Favourites", m_FavouriteNames.size(), c.textDim);
        if (ImGui::BeginDragDropTarget())
        {
            for (const char* type : { kModelPayload, PrefabTools::kPayload, kFilePayload, AssetFileTools::kFolderPayload })
                if (const ImGuiPayload* payload = ImGui::AcceptDragDropPayload(type))
                    for (const std::string& path : PathPayload::Read(*payload))
                        if (const std::string name = RelativeOf(AssetNames::FromStoredPath(path, ctx.projectRoot)); EntryNamed(name) || IsFolder(name)) m_Memory.SetFavourite(name, true);
            ImGui::EndDragDropTarget();
        }
        if (SelectableWithIcon("Recent", Icon::Clock, c.text, m_View == View::Recent)) Show(View::Recent);
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("The files you used last: added to a scene, opened, or chosen for something");
        number("Recent", m_RecentNames.size(), c.textDim);
        if (ImGui::BeginPopupContextItem("##recentMenu"))
        {
            if (ImGui::MenuItem("Clear this list", nullptr, false, !m_Memory.Recent().empty())) m_Memory.ForgetRecent();
            ImGui::EndPopup();
        }

        // Not available yet: a remote source fills the same grid later (search and download, then it is a local asset).
        ImGui::BeginDisabled();
        SelectableWithIcon("Poly Haven", Icon::Cloud, c.kindSky, false);
        ImGui::EndDisabled();
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
            ImGui::SetTooltip("Coming later: search and download CC0 models, textures and HDRIs.");

        ImGui::Spacing();
        ImGui::TextColored(c.textDim, "FOLDERS");
    }

    // The line above the scene's files: what is wrong, and what can be done about all of it.
    void AssetsPanel::DrawUsedHead(EditorContext& ctx)
    {
        const EditorTheme::Palette& c = EditorTheme::Colors();
        if (const size_t missing = ctx.sceneAssets.MissingCount())
        {
            ImGui::TextColored(c.danger, "%s.", SceneAssets::Describe(missing).c_str());
            PropertyGrid::SameLineIfFits("The scene keeps what it says about them. Find one: others that were moved with it are found too.");
            ImGui::TextColored(c.textDim, "The scene keeps what it says about them. Find one: others that were moved with it are found too.");
        }
        if (const size_t bad = ctx.sceneAssets.UnreadableCount())
            ImGui::TextColored(c.warning, bad == 1 ? "1 file could not be read." : "%zu files could not be read.", bad);
        if (const size_t copying = ctx.sceneAssets.CopyingCount())
            ImGui::TextColored(c.textDim, copying == 1 ? "Copying a file into the project ..." : "Copying %zu files into the project ...", copying);
        else if (const size_t outside = ctx.sceneAssets.OutsideCount())
        {
            ImGui::AlignTextToFramePadding();
            ImGui::TextColored(c.warning, outside == 1 ? "1 file lies outside the project's folder." : "%zu files lie outside the project's folder.", outside);
            PropertyGrid::SameLineIfFits("Copy them into the project");
            if (ImGui::Button(outside == 1 ? "Copy it into the project###copyIn" : "Copy them into the project###copyIn")) ctx.sceneAssets.CopyAllIn(ctx);
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("With everything they need, each into the assets folder for its kind. The scene then uses the copies;\nthe originals stay where they are. Undo points the scene at the originals again.");
        }
        if (const size_t back = ctx.sceneAssets.NotLoadedCount())
        {
            ImGui::AlignTextToFramePadding();
            ImGui::TextColored(c.warning, back == 1 ? "1 file is there, but the scene was opened without it." : "%zu files are there, but the scene was opened without them.", back);
            ImGui::SameLine();
            if (ImGui::Button("Load again")) ctx.sceneAssets.LoadAgain();
        }
    }

    void AssetsPanel::DrawFolderTree(EditorContext& ctx, const Assets::FolderNode& node, bool root)
    {
        const EditorTheme::Palette& c = EditorTheme::Colors();
        const bool leaf = node.children.empty();
        const bool selected = node.path == m_Current && m_View == View::Folders;

        ImGuiTreeNodeFlags flags = ImGuiTreeNodeFlags_OpenOnArrow | ImGuiTreeNodeFlags_SpanAvailWidth;
        if (leaf) flags |= ImGuiTreeNodeFlags_Leaf | ImGuiTreeNodeFlags_NoTreePushOnOpen;
        if (selected) flags |= ImGuiTreeNodeFlags_Selected;
        if (root) flags |= ImGuiTreeNodeFlags_DefaultOpen;
        if (m_RevealCurrent && !selected && Assets::IsSameOrInside(m_Current, node.path))
            ImGui::SetNextItemOpen(true);                        // a way was chosen elsewhere (breadcrumbs, a folder tile): show it

        ImGui::PushID(node.path.c_str());
        const std::string label = IconPad(root ? "Assets" : node.name.c_str());
        const bool open = ImGui::TreeNodeEx("##node", flags, "%s", label.c_str());
        const bool toggled = ImGui::IsItemToggledOpen();
        const bool clicked = ImGui::IsItemClicked();
        const ImVec2 min = ImGui::GetItemRectMin();
        DrawIconBeside(min, ImGui::GetItemRectSize().y, selected ? Icon::FolderOpen : Icon::Folder, c.kindFolder, ImGui::GetTreeNodeToLabelSpacing());
        if (clicked && !toggled) NavigateTo(node.path);
        DrawFolderMenu(ctx, node.path);

        if (open && !leaf)
        {
            for (const Assets::FolderNode& child : node.children)
                DrawFolderTree(ctx, child, false);
            ImGui::TreePop();
        }
        ImGui::PopID();
    }

    // What a folder is to the mouse, in the tree and as a tile: it can be dragged, takes what is dropped on it, and has a menu.
    void AssetsPanel::DrawFolderMenu(EditorContext& ctx, const std::string& folder, bool tile)
    {
        const std::string stored = StoredFolder(ctx, folder);
        const bool several = tile && m_Selection.Count() > 1 && m_Selection.Has(folder);
        if (!folder.empty() && ImGui::BeginDragDropSource(ImGuiDragDropFlags_SourceNoPreviewTooltip))
        {
            if (tile) Drag(ctx, AssetFileTools::kFolderPayload, folder);
            else PathPayload::Set(AssetFileTools::kFolderPayload, { stored });
            if (several) ImGui::SetTooltip("%s\nDrop on a folder to move them there", Describe(AllChosen(ctx)).c_str());
            else ImGui::SetTooltip("%s\nDrop on a folder to move it there", folder.c_str());
            ImGui::EndDragDropSource();
        }
        ctx.files.DropTarget(ctx, stored);
        if (!ImGui::BeginPopupContextItem("##folderMenu")) return;
        if (several) { DrawChosenActions(ctx, AllChosen(ctx), true); ImGui::EndPopup(); return; }
        if (!folder.empty())
        {
            if (ImGui::MenuItem("Open")) NavigateTo(folder);
            ImGui::Separator();
        }
        ctx.files.DrawFolderItems(ctx, stored);
        if (!folder.empty())
        {
            ImGui::Separator();
            if (IsFolder(folder)) DrawFavouriteItem({ folder });
            ctx.files.DrawMenuItems(ctx, AssetFileTools::Target{ stored, true });
        }
        ImGui::Separator();
        if (ImGui::MenuItem("Show in file explorer")) PlatformDialogs::RevealInFileBrowser(Utf8(fs::absolute(ToPath(folder.empty() ? m_Folder : FullPath(folder)))));
        ImGui::EndPopup();
    }

    // ---------------------------------------------------------------- the middle: tiles or rows
    void AssetsPanel::DrawContent(EditorContext& ctx)
    {
        const float scale = EditorTheme::Scale();
        const EditorTheme::Palette& c = EditorTheme::Colors();
        const ImGuiIO& io = ImGui::GetIO();

        const ImVec2 origin = ImGui::GetCursorPos();
        const float wide = ImGui::GetContentRegionAvail().x;
        if (m_Items.empty())
        {
            const bool searching = m_Filter[0] != '\0';
            ImGui::Dummy(ImVec2(0.0f, ImGui::GetContentRegionAvail().y * 0.30f));
            if (m_View == View::Favourites && m_FavouriteNames.empty())
            {
                CenteredText("There are no favourites yet.", c.text);
                CenteredText("Press the star of a file or folder, or drag it onto Favourites.", c.textDim);
            }
            else if (m_View == View::Recent && m_RecentNames.empty())
            {
                CenteredText("No files were used yet.", c.text);
                CenteredText("What you add to a scene, open, or choose for something is listed here.", c.textDim);
            }
            else if (m_View == View::Favourites || m_View == View::Recent)
                CenteredText(searching ? ("Nothing matches '" + std::string(m_Filter) + "'.").c_str() : "There is nothing of the kind chosen above.", c.textDim);
            else if (m_View == View::Used && m_Used.empty())
                CenteredText("The scene uses no files yet.", c.textDim);
            else if (m_View == View::Used)
                CenteredText(searching ? ("Nothing matches '" + std::string(m_Filter) + "'.").c_str() : "The scene uses nothing of the kind chosen above.", c.textDim);
            else if (m_Entries.empty())
            {
                CenteredText(("There is nothing in '" + m_Folder + "' yet.").c_str(), c.text);
                CenteredText("Put models, textures or skyboxes there, or use Import.", c.textDim);
            }
            else if (searching)
                CenteredText(("Nothing matches '" + std::string(m_Filter) + "'.").c_str(), c.text);
            else
                CenteredText("This folder has nothing of the kind chosen above.", c.textDim);
        }
        else
        {
            const float tile = m_TileSize * scale;
            const float gap = 8.0f * scale;
            const float width = ImGui::GetContentRegionAvail().x;

            if (ImGui::IsWindowHovered() && io.KeyCtrl && io.MouseWheel != 0.0f)
                m_TileSize = std::clamp(m_TileSize + io.MouseWheel * 10.0f, 72.0f, 220.0f);

            ImGuiListClipper clipper;
            if (m_ListView)
            {
                ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(gap, 2.0f * scale));
                clipper.Begin(static_cast<int>(m_Items.size()), BrowserUi::RowHeight() + 2.0f * scale);
                while (clipper.Step())
                    for (int i = clipper.DisplayStart; i < clipper.DisplayEnd && static_cast<size_t>(i) < m_Items.size(); ++i)
                        DrawItem(ctx, m_Items[static_cast<size_t>(i)], tile, width);
                ImGui::PopStyleVar();
            }
            else
            {
                ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(gap, gap));
                const int columns = TileColumns(width, tile, gap);
                const int rows = (static_cast<int>(m_Items.size()) + columns - 1) / columns;
                clipper.Begin(rows, BrowserUi::TileHeight(tile) + gap);
                while (clipper.Step())
                    for (int row = clipper.DisplayStart; row < clipper.DisplayEnd; ++row)
                        for (int col = 0; col < columns; ++col)
                        {
                            const size_t index = static_cast<size_t>(row) * static_cast<size_t>(columns) + static_cast<size_t>(col);
                            if (index >= m_Items.size()) break;
                            if (col > 0) ImGui::SameLine();
                            DrawItem(ctx, m_Items[index], tile, width);
                        }
                ImGui::PopStyleVar();
            }
        }

        BoxSelect(origin, wide, m_TileSize * scale);              // (empty space: nothing is chosen)
        if (!m_PressedOn.empty() && !ImGui::IsMouseDown(ImGuiMouseButton_Left)) m_Selection.Set(std::exchange(m_PressedOn, {}));
        // right click: the import menu
        if (ImGui::BeginPopupContextWindow("##contentMenu", ImGuiPopupFlags_MouseButtonRight | ImGuiPopupFlags_NoOpenOverItems))
        {
            if (ImGui::MenuItem("Import models...")) PickAndImport();
            if (ImGui::MenuItem("Import textures or images...")) ImportImageFiles();
            ImGui::Separator();
            if (ImGui::MenuItem("Select all", "Ctrl+A", false, !m_Items.empty())) SelectAll();
            ImGui::Separator();
            if (m_View == View::Folders && ImGui::MenuItem("New material")) ShowMade(ctx, MaterialTools::MakeNew(ctx, StoredFolder(ctx, m_Current)));
            if (m_View == View::Folders) ctx.files.DrawFolderItems(ctx, StoredFolder(ctx, m_Current));
            if (ImGui::MenuItem("Refresh")) m_RescanPending = true;
            ImGui::EndPopup();
        }
    }

    void AssetsPanel::DrawItem(EditorContext& ctx, const GridItem& item, float tile, float rowWidth)
    {
        using BrowserUi::ItemVisual;

        // ---- a folder
        if (item.folder)
        {
            const Assets::FolderNode& node = *item.folder;
            ItemVisual v;
            v.isFolder = true;
            v.title = node.name;
            v.caption = std::to_string(node.itemCount) + (node.itemCount == 1 ? " item" : " items");
            v.detail = "";
            const std::string path = node.path;                    // (a copy: the menu may show another folder)
            v.selected = m_Selection.Has(path);
            v.canStar = true;
            v.starred = m_Memory.IsFavourite(path);
            ImGui::PushID(path.c_str());
            const BrowserUi::ItemResult r = m_ListView ? BrowserUi::DrawRow(v, rowWidth) : BrowserUi::DrawTile(v, tile);
            Pressed(path, r);
            if (r.star) m_Memory.SetFavourite(path, !v.starred);
            if (r.doubleClicked && !ImGui::GetIO().KeyCtrl && !ImGui::GetIO().KeyShift) NavigateTo(path);
            DrawFolderMenu(ctx, path, true);
            ImGui::PopID();
            return;
        }

        // ---- an asset
        const AssetEntry* shown = ShownAt(item.asset);
        if (!shown) return;                                        // the list is older than a rescan: the next frame has a new one
        const AssetEntry e = *shown;                               // (a copy: a menu may read the folder again, or show another list)
        const SceneAsset* used = UsedInfo(e);
        const std::string full = FullPath(e.path);
        const ImportedModel* imported = e.kind == AssetKind::Model ? ctx.models.Find(full) : nullptr;

        ThumbnailCache::Thumb thumb;
        if (!used || !used->missing) switch (e.kind)
        {
        case AssetKind::Model:
        case AssetKind::Material: thumb = m_Thumbs.Model(full); break;
        case AssetKind::Texture: thumb = m_Thumbs.Image(full, ThumbnailCache::kTileSize); break;
        case AssetKind::Skybox:  thumb = m_Thumbs.Image(e.isCubeMap ? FullPath(e.faces[2]) : full, ThumbnailCache::kTileSize); break;
        default: break;
        }

        ItemVisual v;
        v.title = Title(e);
        v.caption = Caption(e);
        v.detail = Assets::FormatBytes(e.sizeBytes);
        v.kind = e.kind;
        v.thumb = thumb.Ready() ? thumb.texture : 0;
        v.thumbWidth = thumb.width;
        v.thumbHeight = thumb.height;
        v.loading = thumb.state == ThumbnailCache::State::Loading;
        v.failed = thumb.state == ThumbnailCache::State::Failed;
        v.selected = m_Selection.Has(e.path);
        v.canStar = EntryNamed(e.path) != nullptr && !(used && used->missing);
        v.starred = v.canStar && m_Memory.IsFavourite(e.path);
        v.badgeCheck = imported != nullptr;
        if (used)
        {
            v.missing = used->missing;
            if (used->missing)        { v.caption = "Missing"; v.detail.clear(); }
            else if (used->unreadable) { v.caption += " - not readable"; v.failed = true; v.badgeCheck = false; }
            else if (used->notLoaded) { v.caption += " - not loaded"; v.failed = true; v.badgeCheck = false; }
            else if (used->lacks)     { v.caption += " - a part is missing"; v.failed = true; v.badgeCheck = false; }
            else if (used->engine)    v.caption += " - engine";
            else if (used->outside)   v.caption += " - outside";
        }

        ImGui::PushID(e.path.c_str());
        const BrowserUi::ItemResult r = m_ListView ? BrowserUi::DrawRow(v, rowWidth) : BrowserUi::DrawTile(v, tile);
        Pressed(e.path, r);
        if (r.star) m_Memory.SetFavourite(e.path, !v.starred);
        if (r.doubleClicked && !ImGui::GetIO().KeyCtrl && !ImGui::GetIO().KeyShift) PrimaryAction(ctx, e);
        const bool several = m_Selection.Count() > 1 && m_Selection.Has(e.path);

        // drag: a model onto the viewport adds it there
        if (!v.missing && ImGui::BeginDragDropSource(ImGuiDragDropFlags_SourceNoPreviewTooltip))
        {
            Drag(ctx, e.kind == AssetKind::Model ? kModelPayload : e.kind == AssetKind::Prefab ? PrefabTools::kPayload : kFilePayload, e.path);
            ImGui::BeginTooltip();
            if (v.thumb != 0)
            {
                const float side = 64.0f * EditorTheme::Scale();
                const ImVec2 at = ImGui::GetCursorScreenPos();
                BrowserUi::DrawContained(ImGui::GetWindowDrawList(), v.thumb, at, ImVec2(at.x + side, at.y + side), v.thumbWidth, v.thumbHeight, 4.0f);
                ImGui::Dummy(ImVec2(side, side));
                ImGui::SameLine();
            }
            ImGui::TextUnformatted(several ? Describe(AllChosen(ctx)).c_str() : v.title.c_str());
            ImGui::TextColored(EditorTheme::Colors().textDim, several ? (e.kind == AssetKind::Model || e.kind == AssetKind::Prefab ? "Drop on the viewport to add the models and prefabs" : "Drop on Favourites to add them there") : e.kind == AssetKind::Model ? "Drop on the viewport to add it, or on a model field"
                                                               : e.kind == AssetKind::Prefab ? "Drop on the viewport to place a copy"
                                                               : e.kind == AssetKind::Material ? "Drop on an object, or on a material in the Inspector"
                                                               : e.kind == AssetKind::MaterialGraph ? "Drop on a material's Graph in the Inspector"
                                                               : e.kind == AssetKind::Sound ? "Drop on the viewport to hear it from there, or on a Sound in the Inspector"
                                                               : e.kind == AssetKind::Font ? "Drop on a Screen text's Font in the Inspector"
                                                                                       : "Drop on a field that takes it (a material's or a terrain layer's texture ...)");
            if (TargetOf(ctx, e).Has()) ImGui::TextColored(EditorTheme::Colors().textDim, several ? "Drop on a folder to move them there" : "Drop on a folder to move it there");
            ImGui::EndTooltip();
            ImGui::EndDragDropSource();
        }

        if (ImGui::BeginPopupContextItem("##assetMenu"))
        {
            if (several) DrawChosenActions(ctx, AllChosen(ctx), true); else DrawAssetMenu(ctx, e);
            ImGui::EndPopup();
        }
        else if (ImGui::IsItemHovered(ImGuiHoveredFlags_ForTooltip | ImGuiHoveredFlags_DelayNormal) && ImGui::BeginTooltip())
        {
            DrawTooltip(ctx, e);
            ImGui::EndTooltip();
        }
        ImGui::PopID();
    }

    void AssetsPanel::SetSearch(const std::string& text)
    {
        std::strncpy(m_Filter, text.c_str(), sizeof(m_Filter) - 1);
        m_Filter[sizeof(m_Filter) - 1] = '\0';
    }

    size_t AssetsPanel::VisibleFolderCount() const
    {
        return static_cast<size_t>(std::count_if(m_Items.begin(), m_Items.end(), [](const GridItem& g) { return g.folder != nullptr; }));
    }

    bool AssetsPanel::Activate(EditorContext& ctx, const std::string& path)
    {
        if (m_View == View::Used) for (const UsedEntry& u : m_Used) if (u.entry.path == path) { PrimaryAction(ctx, AssetEntry(u.entry)); return true; }
        for (const AssetEntry& e : m_Entries)
            if (e.path == path) { PrimaryAction(ctx, e); return true; }
        return false;
    }

    void AssetsPanel::PrimaryAction(EditorContext& ctx, const AssetEntry& e)
    {
        if (const SceneAsset* used = UsedInfo(e); used && used->missing) { ctx.sceneAssets.AskWhereIs(SceneAsset(*used)); return; }
        switch (e.kind)
        {
        case AssetKind::Model:
            RequestImport(FullPath(e.path), true);
            break;
        case AssetKind::Skybox:
            SetSky(ctx, e);
            break;
        case AssetKind::Scene:
            if (m_OpenScene) m_OpenScene(ctx, FullPath(e.path));
            break;
        case AssetKind::Prefab:
            AddAllToScene(ctx, { FullPath(e.path) });
            break;
        case AssetKind::Material:
            UseMaterial(ctx, e);
            break;
        case AssetKind::MaterialGraph:
            MaterialTools::OpenGraph(ctx, FullPath(e.path));
            break;
        case AssetKind::Sound:
            ctx.sounds.Listen(SoundField::IsHeard(ctx, FullPath(e.path)) ? std::string() : FullPath(e.path));
            break;
        case AssetKind::Texture:
            m_ShowDetails = true;                                // the details pane has the big picture
            break;
        default:
            PlatformDialogs::RevealInFileBrowser(Utf8(fs::absolute(ToPath(FullPath(e.path)))));
            break;
        }
    }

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
            const bool idle = !IsPending(full);
            if (ImGui::MenuItem("Add to scene")) RequestImport(full, true);
            if (ImGui::MenuItem("Add at its own place (0, 0, 0)")) AddAllToScene(ctx, { full }, Placing::OwnPlaces);
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("Where its file has it, not ahead of the camera: for a part of a building or a level");
            if (ImGui::MenuItem("Add where I am looking")) AddAllToScene(ctx, { full }, Placing::Ahead);
            ImGui::Separator();
            if (imported)
            {
                if (ImGui::MenuItem("Reimport", nullptr, false, idle)) RequestImport(full, false, true);
                if (ImGui::MenuItem("Unload (what is in the scene stays)", nullptr, false, idle))
                {
                    ctx.models.Remove(full);
                    m_Log.Info("Unloaded " + Assets::FileStem(full));
                }
            }
            else
            {
                if (ImGui::MenuItem("Import only", nullptr, false, idle)) RequestImport(full, false);
                if (ImGui::MenuItem("Draw preview", nullptr, false, idle)) RequestImport(full, false, false, true);
            }
            break;
        }
        case AssetKind::Skybox:
            if (ImGui::MenuItem("Set as scene sky")) SetSky(ctx, e);
            break;
        case AssetKind::Sound:
            if (ImGui::MenuItem(SoundField::IsHeard(ctx, full) ? "Stop" : "Listen to it")) ctx.sounds.Listen(SoundField::IsHeard(ctx, full) ? std::string() : full);
            if (ImGui::MenuItem("Put it into the scene", nullptr, false, ctx.scene != nullptr)) AddAllToScene(ctx, { full });
            break;
        case AssetKind::Scene:
            if (ImGui::MenuItem("Open scene", nullptr, false, static_cast<bool>(m_OpenScene))) m_OpenScene(ctx, full);
            break;
        case AssetKind::Prefab:
        {
            const std::string stored = AssetNames::ToStoredPath(full, ctx.projectRoot);
            if (ImGui::MenuItem("Place in the scene", nullptr, false, ctx.scene != nullptr)) AddAllToScene(ctx, { full });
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
            const ThumbnailCache::Thumb t = m_Thumbs.Image(e.isCubeMap ? FullPath(e.faces[2]) : full, ThumbnailCache::kTileSize);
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
        if (!missing) switch (e.kind)
        {
        case AssetKind::Model:
        case AssetKind::Material: thumb = m_Thumbs.Model(full); break;
        case AssetKind::Texture: thumb = m_Thumbs.Image(full, ThumbnailCache::kPreviewSize); break;
        case AssetKind::Skybox:  thumb = m_Thumbs.Image(e.isCubeMap ? FullPath(e.faces[2]) : full, ThumbnailCache::kPreviewSize); break;
        default: break;
        }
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
            const bool pending = IsPending(full);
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
                RequestImport(full, false, true);
            ImGui::Spacing();

            ImGui::PushStyleColor(ImGuiCol_Button, c.accent);
            if (ImGui::Button("Add to scene", wide)) RequestImport(full, true);
            ImGui::PopStyleColor();
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("A building, a part of one, or its lights: where they fit together (0, 0, 0, or where the rest of it is).\nAnything else: ahead of the camera");
            if (ImGui::Button("Add at its own place", ImVec2(-1.0f, 0.0f))) AddAllToScene(ctx, { full }, Placing::OwnPlaces);
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("Where its file has it (0, 0, 0), not ahead of the camera: for a part of a building or a level");
            ImGui::BeginDisabled(pending);
            if (model)
            {
                if (ImGui::Button("Reimport", ImVec2(-1.0f, 0.0f))) RequestImport(full, false, true);
                if (ImGui::Button("Unload", ImVec2(-1.0f, 0.0f)))
                {
                    ctx.models.Remove(full);
                    m_Log.Info("Unloaded " + Assets::FileStem(full) + " (what is in the scene stays)");
                }
            }
            else if (thumb.state == ThumbnailCache::State::Missing && ImGui::Button("Draw preview only", ImVec2(-1.0f, 0.0f)))
                RequestImport(full, false, false, true);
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
            if (ImGui::Button("Put it into the scene", ImVec2(-1.0f, 0.0f))) AddAllToScene(ctx, { full });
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
            if (ImGui::Button("Place in the scene", wide)) AddAllToScene(ctx, { full });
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

    // ---------------------------------------------------------------- the strip at the bottom, and the log it opens
    void AssetsPanel::DrawFooter(EditorContext& ctx)
    {
        (void)ctx;
        const float scale = EditorTheme::Scale();
        const EditorTheme::Palette& c = EditorTheme::Colors();
        const float frame = ImGui::GetFrameHeight();

        ImGui::BeginChild("##footer", ImVec2(0.0f, frame + 6.0f * scale), ImGuiChildFlags_None, ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);

        // left: counts and background work
        ImGui::AlignTextToFramePadding();
        const size_t folders = static_cast<size_t>(std::count_if(m_Items.begin(), m_Items.end(), [](const GridItem& g) { return g.folder != nullptr; }));
        const size_t assets = m_Items.size() - folders;
        ImGui::TextColored(c.textDim, "%zu %s", assets, assets == 1 ? "item" : "items");
        if (m_Selection.Count() > 1)
        {
            ImGui::SameLine();
            ImGui::TextColored(c.textDim, " |  %zu selected", m_Selection.Count());
        }
        else if (const AssetEntry* selected = Selected())
        {
            ImGui::SameLine();
            ImGui::TextColored(c.textDim, " |  %s selected", selected->name.c_str());
        }
        if (m_Selection.Count() < 2 && assets + folders > 1 && m_PreviewTotal == 0 && m_Thumbs.Loading() == 0 && ImGui::GetWindowWidth() > 1000.0f * scale)
        {
            ImGui::SameLine();
            ImGui::TextColored(ImVec4(c.textDim.x, c.textDim.y, c.textDim.z, 0.6f), "   Ctrl / Shift + click or draw a box for several");
        }
        if (m_PreviewTotal > 0)
        {
            ImGui::SameLine();
            ImGui::TextColored(c.accent, "   Previews %zu / %zu", m_PreviewTotal - std::min(m_PreviewTotal, m_PreviewQueue.size()), m_PreviewTotal);
            ImGui::SameLine();
            if (ImGui::SmallButton("Cancel")) CancelPreviews();
        }
        else if (m_Thumbs.Loading() > 0)
        {
            ImGui::SameLine();
            ImGui::TextColored(c.textDim, "   Loading pictures (%zu)", m_Thumbs.Loading());
        }

        // right: the last log line; a click opens the log
        const float width = std::min(ImGui::GetWindowWidth() * 0.55f, 560.0f * scale);
        ImGui::SameLine();
        ImGui::SetCursorPosX(ImGui::GetWindowWidth() - width);
        const ImVec2 min = ImGui::GetCursorScreenPos();
        if (ImGui::InvisibleButton("##status", ImVec2(width, frame))) m_LogOpen = !m_LogOpen;
        ImDrawList* list = ImGui::GetWindowDrawList();
        if (ImGui::IsItemHovered()) list->AddRectFilled(min, ImVec2(min.x + width, min.y + frame), IM_COL32(255, 255, 255, 16), 4.0f * scale);

        Assets::LogSeverity severity = Assets::LogSeverity::Info;
        std::string text = m_Status.empty() ? std::string("Ready") : m_Status;
        if (!m_Log.Lines().empty())
        {
            severity = m_Log.Lines().back().severity;
            text = m_Log.Lines().back().text;
        }
        const ImVec4& color = severity == Assets::LogSeverity::Error ? c.danger : severity == Assets::LogSeverity::Warning ? c.warning : c.textDim;
        const Icon icon = severity == Assets::LogSeverity::Error ? Icon::Error : severity == Assets::LogSeverity::Warning ? Icon::Warning : Icon::Info;
        EditorIcons::Draw(list, icon, ImVec2(min.x + 14.0f * scale, min.y + frame * 0.5f), 14.0f * scale, BrowserUi::Tint(color));
        const size_t warnings = m_Log.Count(Assets::LogSeverity::Warning), errors = m_Log.Count(Assets::LogSeverity::Error);
        std::string badges;
        if (errors > 0) badges += "  " + std::to_string(errors) + (errors == 1 ? " error" : " errors");
        if (warnings > 0) badges += "  " + std::to_string(warnings) + (warnings == 1 ? " warning" : " warnings");
        const float badgeW = badges.empty() ? 0.0f : ImGui::CalcTextSize(badges.c_str()).x;
        const float textX = min.x + 28.0f * scale;
        list->AddText(ImVec2(textX, min.y + (frame - ImGui::GetTextLineHeight()) * 0.5f), BrowserUi::Tint(color),
                      BrowserUi::FitText(text, width - 28.0f * scale - badgeW - 26.0f * scale).c_str());
        if (!badges.empty())
            list->AddText(ImVec2(min.x + width - badgeW - 22.0f * scale, min.y + (frame - ImGui::GetTextLineHeight()) * 0.5f), BrowserUi::Tint(c.textDim), badges.c_str());
        EditorIcons::Draw(list, m_LogOpen ? Icon::ChevronDown : Icon::ChevronRight, ImVec2(min.x + width - 10.0f * scale, min.y + frame * 0.5f), 12.0f * scale, BrowserUi::Tint(c.textDim));
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("The import log: click to %s", m_LogOpen ? "close it" : "open it");

        ImGui::EndChild();
    }

    void AssetsPanel::DrawLogDrawer()
    {
        const float scale = EditorTheme::Scale();
        const EditorTheme::Palette& c = EditorTheme::Colors();
        if (!BeginPane("##log", ImVec2(0.0f, 150.0f * scale), 0.26f)) { ImGui::EndChild(); return; }

        ImGui::TextColored(c.textDim, "IMPORT LOG");
        ImGui::SameLine();
        if (ImGui::SmallButton("Clear")) m_Log.Clear();
        ImGui::Separator();
        for (const Assets::LogLine& line : m_Log.Lines())
        {
            const ImVec4& color = line.severity == Assets::LogSeverity::Error   ? c.danger
                                : line.severity == Assets::LogSeverity::Warning ? c.warning : c.text;
            ImGui::PushStyleColor(ImGuiCol_Text, color);
            ImGui::TextWrapped("%s", line.text.c_str());
            ImGui::PopStyleColor();
        }
        if (m_Log.Lines().size() != m_LogSeen)                    // new lines: keep the newest in view
        {
            ImGui::SetScrollHereY(1.0f);
            m_LogSeen = m_Log.Lines().size();
        }
        ImGui::EndChild();
    }
}
