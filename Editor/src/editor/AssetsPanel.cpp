#include "dxpch.h"
#include "assets/AssetNames.h"
#include "AssetsPanel.h"
#include "EditorContext.h"
#include "MaterialTools.h"
#include "PlatformDialogs.h"
#include "SkyTools.h"
#include "inspector/SoundField.h"
#include "assets/FileOps.h"
#include "resources/material/Material.h"
#include "scene/Components.h"

#include "imgui.h"
#include <algorithm>
#include <cstring>
#include <filesystem>
#include <map>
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

    }

    // ============================================================================ set up
    AssetsPanel::AssetsPanel() = default;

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
        std::string name = fullPath.empty() ? std::string() : m_Folder.Relative(fullPath);
        for (const AssetEntry& e : m_Entries)                    // one of the six pictures of a sky: the sky
            if (e.isCubeMap && std::find(e.faces.begin(), e.faces.end(), name) != e.faces.end()) { name = e.path; break; }
        m_Memory.NoteUsed(name);
    }

    void AssetsPanel::SetAssetsFolder(const std::string& folder)
    {
        m_Folder.path = folder;
        m_Scanned = false;
        m_Current.clear();
        m_Back.clear();
        m_Forward.clear();
        m_Selection.Clear();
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
        m_Entries = Assets::ScanAssets(m_Folder.path);
        m_ByName.clear();
        for (size_t i = 0; i < m_Entries.size(); ++i) m_ByName.emplace(FileOps::Lower(m_Entries[i].path), i);
        std::set<std::string> cubes;                             // (a cube map's folder is one thing, not a place)
        for (const AssetEntry& e : m_Entries) if (e.isCubeMap) cubes.insert(e.path);
        m_Folders = Assets::ScanFolders(m_Folder.path);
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
        const std::string base = AssetNames::ToStoredPath(m_Folder.path, ctx.projectRoot);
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
        // ... and one that went along with another
        const auto any = [&](std::string& name)
        {
            const std::string was = name, prefix = m_Folder.path + "/";
            now(name);
            if (name.empty() || name != was || what.renamed.Empty()) return;
            if (const std::string from = FullPath(name), to = what.renamed.Path(from); to != from && to.rfind(prefix, 0) == 0) name = to.substr(prefix.size());
        };
        if (!what.renamed.Empty())
        {
            m_Pictures.FilesMoved(m_Entries, what.renamed);
            m_Imports.FilesMoved(what.renamed, now);
        }
        for (std::string* name : { &m_Current, &m_BroughtTo, &m_BroughtFrom }) now(*name);
        m_Selection.Rename(any);
        m_Memory.Rename(any);
        for (std::string& name : m_RecentOrder) any(name);
        BrowserMemory::OnlyOnce(m_RecentOrder);
        for (std::vector<std::string>* list : { &m_Back, &m_Forward }) for (std::string& name : *list) now(name);
        for (const std::string& file : what.deleted) m_Pictures.Gone(AssetNames::FromStoredPath(file, ctx.projectRoot));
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

        const std::string prefix = m_Folder.path + "/";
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

    std::string AssetsPanel::ImportsGoTo() const
    {
        if (m_View != View::Folders) return {};
        return !m_BroughtTo.empty() && m_Current == m_BroughtTo ? m_BroughtFrom : m_Current;
    }

    bool AssetsPanel::StillSees(const AssetImports::Seen& then) const
    {
        return m_View == View::Folders && m_Current == then.folder && m_Selection.All() == then.selected;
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

    std::string AssetsPanel::CopyIntoProject(const std::string& source, const std::string& folder) { return m_Imports.CopyIntoProject(source, folder); }

    void AssetsPanel::Reveal(const std::string& fullPath)
    {
        const std::string prefix = m_Folder.path + "/";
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

    void AssetsPanel::MaterialsChanged(const std::vector<std::string>& files, const std::string& projectRoot)
    {
        for (const std::string& file : files)
            if (const std::string relative = m_Folder.Relative(AssetNames::FromStoredPath(file, projectRoot)); !relative.empty()) m_Pictures.Changed(FullPath(relative));
    }

    void AssetsPanel::SetSky(EditorContext& ctx, const AssetEntry& entry)
    {
        if (!ctx.scene || (entry.isCubeMap && !ctx.device)) return;
        std::array<std::string, 6> faces;
        if (entry.isCubeMap) for (size_t i = 0; i < 6; ++i) faces[i] = FullPath(entry.faces[i]);
        if (!(entry.isCubeMap ? SkyTools::UseCubeMap(ctx, faces) : SkyTools::UseImage(ctx, FullPath(entry.path))))
        {
            m_Log.Error("Could not set " + entry.name + " as the sky (see the log)");
            return;
        }
        NoteUsed(FullPath(entry.path));
        m_Log.Info("The sky is now " + entry.name + " (it lights the scene too" + (entry.isCubeMap ? ")" : "; the Environment window has its settings)"));
    }

    void AssetsPanel::GeneratePreviews()
    {
        std::vector<std::string> models;
        for (const AssetEntry& e : m_Entries) if (e.kind == AssetKind::Model) models.push_back(FullPath(e.path));
        m_Pictures.CancelPreviews();
        m_Pictures.AskForPreviews(models);
        if (!models.empty()) m_Log.Info("Generating previews for " + std::to_string(models.size()) + " models");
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
        const std::string relative = m_Folder.Relative(AssetNames::FromStoredPath(made->GetFile(), ctx.projectRoot));
        if (relative.empty()) return;
        ctx.filesAdded = false;                                  // (seen here)
        Rescan();
        m_Memory.NoteUsed(relative);
        NavigateTo(Assets::ParentFolder(relative));
        SelectPath(relative);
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
        m_Pictures.BeginFrame(ctx);

        if (!ctx.droppedAssets.empty())                          // dropped onto the viewport
            m_Imports.AddAllToScene(ctx, std::exchange(ctx.droppedAssets, {}));

        m_Imports.Update(ctx);
        if (!m_Imports.IsPreviewing() && !ctx.files.IsPending() && !ctx.files.IsLooking())
            if (const std::optional<std::string> model = m_Pictures.NextPreview(m_Log)) m_Imports.RequestImport(*model, false, false, true);

        std::vector<std::string> materials;                      // (no file is opened while others are being read, or get other names)
        if (!m_Imports.IsBusy() && !ctx.files.IsPending())
            for (const GridItem& item : m_Items)
                if (const AssetEntry* e = item.folder ? nullptr : ShownAt(item.asset); e && e->kind == AssetKind::Material) materials.push_back(FullPath(e->path));
        m_Pictures.DrawOneMissing(ctx, materials);
    }

    // ============================================================================ what a double click does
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
            m_Imports.RequestImport(FullPath(e.path), true);
            break;
        case AssetKind::Skybox:
            SetSky(ctx, e);
            break;
        case AssetKind::Scene:
            if (m_OpenScene) m_OpenScene(ctx, FullPath(e.path));
            break;
        case AssetKind::Prefab:
            m_Imports.AddAllToScene(ctx, { FullPath(e.path) });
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
}
