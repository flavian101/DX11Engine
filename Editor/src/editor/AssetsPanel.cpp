#include "dxpch.h"
#include "editor/ColliderTools.h"
#include "assets/AssetNames.h"
#include "AssetsPanel.h"
#include "AssetBrowserWidgets.h"
#include "EditorContext.h"
#include "modes/EditorModes.h"
#include "EditorIcons.h"
#include "EditorTheme.h"
#include "ModelThumbnailRenderer.h"
#include "PlatformDialogs.h"
#include "PropertyGrid.h"
#include "SceneEditing.h"
#include "assets/model/ModelAsset.h"
#include "core/LoadProgress.h"
#include "resources/material/Material.h"
#include "resources/mesh/Mesh.h"
#include "resources/texture/ImageLoader.h"
#include "resources/texture/TextureNaming.h"
#include "scene/Components.h"
#include "scene/SceneFactory.h"
#include "renderer/Environment/SceneEnvironmentSync.h"

#include "imgui.h"
#include <algorithm>
#include <cmath>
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
            return fs::path(std::u8string(reinterpret_cast<const char8_t*>(utf8.data()), utf8.size()));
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
        m_Picker = [] { return PlatformDialogs::OpenModelFile(); };

        // finished thumbnails live in <working folder>/.cache/thumbnails (the scan skips folders that start with a dot)
        std::error_code ec;
        const fs::path cache = fs::current_path(ec) / ".cache" / "thumbnails";
        if (!ec) m_Thumbs.SetCacheFolder(Utf8(cache));
    }

    AssetsPanel::~AssetsPanel() = default;

    void AssetsPanel::SetAssetsFolder(const std::string& folder)
    {
        m_Folder = folder;
        m_Scanned = false;
        m_Current.clear();
        m_Back.clear();
        m_Forward.clear();
        m_Selected.clear();
    }

    void AssetsPanel::SetFilePicker(FilePicker picker)
    {
        m_Picker = picker ? std::move(picker) : FilePicker([] { return PlatformDialogs::OpenModelFile(); });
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
        case Chip::Other:    return kMaskOther;
        case Chip::All:      break;
        }
        return kMaskContent;
    }

    void AssetsPanel::Rescan()
    {
        m_LastScan = ImGui::GetCurrentContext() ? ImGui::GetTime() : 0.0;
        m_Entries = Assets::ScanAssets(m_Folder);
        std::set<std::string> cubes;                             // (a cube map's folder is one thing, not a place)
        for (const AssetEntry& e : m_Entries) if (e.isCubeMap) cubes.insert(e.path);
        m_Folders = Assets::ScanFolders(m_Folder);
        std::erase_if(m_Folders, [&](const std::string& f) { return cubes.count(f) != 0; });
        m_TreeAll = Assets::BuildFolderTree(m_Entries, Assets::kMaskEverything, m_Folders);
        ++m_Generation;
        m_Scanned = true;
        m_ItemsKey.clear();

        while (!m_Current.empty() && !Assets::FindFolder(m_TreeAll, m_Current))       // the folder is gone: go up to one that is not
            m_Current = Assets::ParentFolder(m_Current);
        if (!m_Selected.empty() && !Selected()) m_Selected.clear();
        if (!m_SelectedFolder.empty() && !Assets::FindFolder(m_TreeAll, m_SelectedFolder)) m_SelectedFolder.clear();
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

    bool AssetsPanel::ShowsSelected() const
    {
        return std::any_of(m_Items.begin(), m_Items.end(), [&](const GridItem& item)
        {
            if (item.folder) return !m_SelectedFolder.empty() && item.folder->path == m_SelectedFolder;
            const AssetEntry* e = m_SelectedFolder.empty() || m_ShowUsed ? ShownAt(item.asset) : nullptr;
            return e && !m_Selected.empty() && e->path == m_Selected;
        });
    }

    AssetFileTools::Target AssetsPanel::SelectedTarget(const EditorContext& ctx) const
    {
        if (!m_SelectedFolder.empty() && !m_ShowUsed) return { StoredFolder(ctx, m_SelectedFolder), true };
        const AssetEntry* e = Selected();
        return e ? TargetOf(ctx, *e) : AssetFileTools::Target{};
    }

    void AssetsPanel::FilesChanged(EditorContext& ctx, const AssetFileTools::Outcome& what)
    {
        const std::string base = StoredFolder(ctx, {}) + "/";
        // a file or folder seen from the assets folder
        const auto now = [&](std::string& name)
        {
            if (name.empty()) return;
            const std::string stored = ToPath(name).is_absolute() ? name : base + name;
            for (const FileMoves::Move& m : what.moved)
                if (Assets::IsSameOrInside(stored, m.from) && m.to.rfind(base, 0) == 0) { name = m.to.substr(base.size()) + stored.substr(m.from.size()); return; }
        };
        const auto path = [&](std::string& p) { if (!p.empty()) p = what.renamed.Path(p); };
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
                for (std::string* name : { &r.bringTo, &r.bringFrom, &r.folderThen, &r.selectedThen }) now(*name);
            }
        }
        for (std::string* name : { &m_Current, &m_Selected, &m_SelectedFolder, &m_BroughtTo, &m_BroughtFrom }) now(*name);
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
    }

    const AssetEntry* AssetsPanel::ShownAt(size_t index) const
    {
        if (m_ShowUsed) return index < m_Used.size() ? &m_Used[index].entry : nullptr;
        return index < m_Entries.size() ? &m_Entries[index] : nullptr;
    }

    const SceneAsset* AssetsPanel::UsedInfo(const AssetEntry& entry) const
    {
        if (m_ShowUsed) for (const UsedEntry& u : m_Used) if (u.entry.path == entry.path) return &u.info;
        return nullptr;
    }

    void AssetsPanel::RefreshItems(EditorContext& ctx)
    {
        RefreshUsed(ctx);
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

        const std::string key = (m_ShowUsed ? "used\x1f" : "") + m_Current + '\x1f' + m_Filter + '\x1f' + std::to_string(static_cast<int>(m_Chip)) + '\x1f' + std::to_string(m_Generation);
        if (key == m_ItemsKey) return;
        m_ItemsKey = key;

        const Assets::KindMask mask = m_ShowUsed && m_Chip == Chip::All ? Assets::kMaskEverything : ChipMask();
        if (m_ShowUsed)                                          // no folders: they lie anywhere
        {
            m_Items.clear();
            std::vector<AssetEntry> entries;
            for (const UsedEntry& u : m_Used) entries.push_back(u.entry);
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
        if (m_Selected.empty()) return nullptr;
        if (m_ShowUsed) for (const UsedEntry& u : m_Used) if (u.entry.path == m_Selected) return &u.entry;
        for (const AssetEntry& e : m_Entries)
            if (e.path == m_Selected) return &e;
        return nullptr;
    }

    void AssetsPanel::Select(const AssetEntry* entry)
    {
        m_Selected = entry ? entry->path : std::string();
        m_SelectedFolder.clear();
    }

    void AssetsPanel::NavigateTo(const std::string& folder, bool recordHistory)
    {
        m_ShowUsed = false;
        m_BroughtTo.clear();
        if (folder == m_Current) return;
        if (recordHistory)
        {
            m_Back.push_back(m_Current);
            m_Forward.clear();
        }
        m_Current = folder;
        m_SelectedFolder.clear();                                // (its tile was in the folder before)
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
            if (r.then) gone.push_back(std::exchange(r.then, nullptr));
        }
        std::erase_if(m_Requests, [](const Request& r) { return r.failed; });      // (nobody is left to be told)
        for (const auto& then : gone) then(ctx, nullptr, false);
        if (dropped) m_Log.Info(std::to_string(dropped) + (dropped == 1 ? " model that was" : " models that were") + " still loading for the last scene: imported, not added to this one");
    }

    void AssetsPanel::PickAndImport()
    {
        ImportFile(m_Picker ? m_Picker() : std::string());
    }

    void AssetsPanel::ImportFile(const std::string& path)
    {
        if (path.empty()) return;
        RequestImport(path, true);
        if (IsOwn(path)) return;
        Request& r = m_Requests.back();
        r.bringTo = FolderFor(path);
        r.bringFrom = ImportsGoTo();
        r.folderThen = m_Current;
        r.selectedThen = m_Selected;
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

    void AssetsPanel::ImportImageFile()
    {
        const std::string source = PlatformDialogs::OpenImageFile();
        if (source.empty()) return;
        const std::string askedIn = ImportsGoTo(), relative = RelativeOf(CopyIntoProject(source, FolderFor(source)));
        if (relative.empty()) return;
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
        case AssetKind::Model:   return m_Thumbs.Model(FullPath(e.path));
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
                if (!m_ShowUsed && m_Current == r.folderThen && m_Selected == r.selectedThen) ShowFile(RelativeOf(r.path), r.bringFrom);
                // An impatient second import of it, while the first one is being read: it would put two into the very same place.
                const bool twice = r.addToScene && !ctx.models.Contains(r.path) && std::any_of(m_Requests.begin(), m_Requests.begin() + static_cast<std::ptrdiff_t>(i), [&](const Request& other)
                    { return other.addToScene && other.key == r.key && std::memcmp(&other.at, &r.at, sizeof(r.at)) == 0; });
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
        m_ShowUsed = true;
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

    // Puts an imported model into the scene where it was asked for.
    void AssetsPanel::AddToScene(EditorContext& ctx, const Request& request, bool select)
    {
        const ImportedModel* model = ctx.models.Find(request.path);
        if (!model || !ctx.scene) return;

        Entity root = SceneEditing::InstantiateModel(*ctx.scene, model->asset, model->name, request.at);
        ctx.MarkEdited();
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
        m_Status = "The sky is now " + entry.name + " (it lights the scene too)";
        m_Log.Info(m_Status);
    }

    // ============================================================================ model thumbnails
    bool AssetsPanel::RenderModelThumbnail(const std::string& path, const std::shared_ptr<ModelAsset>& asset)
    {
        if (!asset) return false;
        const std::string key = Assets::NormalizePath(path);
        if (m_RenderFailed.count(key)) return false;

        if (!m_ModelRenderer) m_ModelRenderer = std::make_unique<ModelThumbnailRenderer>();
        Assets::Pixels8 pixels;
        if (!m_ModelRenderer->Render(asset, ThumbnailCache::kModelSize, pixels) || !m_Thumbs.SetModelThumbnail(path, pixels))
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
        if (!ctx.device || ctx.models.Count() == 0) return;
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
            r.selection = selected;
            r.thing = ctx.hand.Thing();
            r.state = ctx.sceneState;
            if (r.waited) continue;                              // (noted before: it stays where it was asked for)
            r.waited = true;
            r.at = ctx.SpawnPoint();
            // An impatient second click while the model loads would put two into the very same place.
            const bool twice = r.addToScene && !ctx.models.Contains(r.path) && std::any_of(m_Requests.begin(), m_Requests.begin() + static_cast<std::ptrdiff_t>(i), [&](const Request& other)
                { return other.addToScene && other.key == r.key && std::memcmp(&other.at, &r.at, sizeof(r.at)) == 0; });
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
                const EditorContext::ModelReady then = std::move(m_Requests[i].then);
                m_Requests.erase(m_Requests.begin() + static_cast<std::ptrdiff_t>(i));
                if (then) then(ctx, nullptr, true);
                return;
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

    void AssetsPanel::Update(EditorContext& ctx)
    {
        m_Thumbs.BeginFrame(ctx.device);

        if (!ctx.droppedModelPath.empty())                       // dropped onto the viewport
            RequestImport(std::exchange(ctx.droppedModelPath, {}), true);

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
            if (const Request& next = m_Requests.front(); !next.bringTo.empty())
            {
                const std::string source = next.path;
                m_Requests.front().bringing = ++m_LastCopy;
                BroughtIn(ctx, m_LastCopy, source, ProjectImport::Bring(source, FullPath(next.bringTo)));
                if (m_Requests.empty()) return;
            }
            Request& first = m_Requests.front();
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
        m_Visible = false;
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
        if (ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows) && !ImGui::GetIO().WantTextInput && !ImGui::IsAnyItemActive()
            && !ImGui::IsPopupOpen("", ImGuiPopupFlags_AnyPopupId | ImGuiPopupFlags_AnyPopupLevel))
            ctx.files.HandleKeys(ctx, ShowsSelected() ? SelectedTarget(ctx) : AssetFileTools::Target{});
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
        ImGui::BeginDisabled(m_Back.empty() && !m_ShowUsed);
        if (EditorIcons::Button("##back", Icon::ChevronLeft, false, "Back"))
        {
            if (m_ShowUsed) m_ShowUsed = false;                  // back to the folder it was opened from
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

        if (IconTextButton("import", Icon::Download, "Import", true)) ImGui::OpenPopup("##importMenu");
        if (ImGui::BeginPopup("##importMenu"))
        {
            if (ImGui::MenuItem("Model file...")) PickAndImport();
            if (ImGui::MenuItem("Texture or image file...")) ImportImageFile();
            ImGui::TextColored(c.textDim, "Copied into the folder you are in, with everything the file needs.");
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
        crumbs.push_back({ m_ShowUsed ? "Used by this scene" : "Assets", "" });
        if (!m_ShowUsed)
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
            if (ImGui::Button(crumbs[i].name.c_str()) && !m_ShowUsed) NavigateTo(crumbs[i].path);
            if (!m_ShowUsed) ctx.files.DropTarget(ctx, StoredFolder(ctx, crumbs[i].path));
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
        ImGui::InputTextWithHint("##search", searching ? "" : m_ShowUsed ? "Search the scene's files" : "Search this folder and below", m_Filter, sizeof(m_Filter));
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
                CancelPreviews();
            }
            ImGui::EndPopup();
        }
    }

    void AssetsPanel::DrawChips(EditorContext& ctx)
    {
        const bool searching = m_Filter[0] != '\0';
        std::vector<AssetEntry> used;
        if (m_ShowUsed) for (const UsedEntry& u : m_Used) used.push_back(u.entry);
        const auto counts = m_ShowUsed ? Assets::CountByKind(used, "", true) : Assets::CountByKind(m_Entries, m_Current, searching);
        auto at = [&](AssetKind k) { return static_cast<int>(counts[static_cast<size_t>(k)]); };
        const int content = at(AssetKind::Model) + at(AssetKind::Texture) + at(AssetKind::Skybox) + at(AssetKind::Scene) + at(AssetKind::Prefab);
        const int other = at(AssetKind::Shader) + at(AssetKind::Other);

        struct ChipInfo { Chip chip; const char* label; int count; };
        const ChipInfo chips[] = {
            { Chip::All,      "All",      m_ShowUsed ? content + other : content },
            { Chip::Models,   "Models",   at(AssetKind::Model) },
            { Chip::Textures, "Textures", at(AssetKind::Texture) },
            { Chip::Skyboxes, "Skyboxes", at(AssetKind::Skybox) },
            { Chip::Scenes,   "Scenes",   at(AssetKind::Scene) },
            { Chip::Prefabs,  "Prefabs",  at(AssetKind::Prefab) },
            { Chip::Other,    "Other",    other },
        };
        for (size_t i = 0; i < std::size(chips); ++i)
        {
            if (i > 0) ImGui::SameLine();
            if (BrowserUi::DrawChip(chips[i].label, chips[i].label, chips[i].count, m_Chip == chips[i].chip))
                m_Chip = chips[i].chip;
        }
        if (m_ShowUsed) DrawUsedHead(ctx);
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
        if (SelectableWithIcon("Local", Icon::Folder, c.kindFolder, !m_ShowUsed)) NavigateTo(m_ShowUsed ? m_Current : std::string());
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("The '%s' folder of this project", m_Folder.c_str());

        const size_t missing = ctx.sceneAssets.MissingCount();
        if (SelectableWithIcon("Used by this scene", missing ? Icon::Warning : Icon::Check, missing ? c.danger : c.kindScene, m_ShowUsed)) m_ShowUsed = true;
        if (ImGui::IsItemHovered())
        {
            if (missing) ImGui::SetTooltip("%s", SceneAssets::Describe(missing).c_str());
            else ImGui::SetTooltip("Every file the open scene uses, also the ones outside the project's folder");
        }
        {
            const std::string number = std::to_string(missing ? missing : m_Used.size());
            const ImVec2 min = ImGui::GetItemRectMin(), max = ImGui::GetItemRectMax();
            const float x = max.x - ImGui::CalcTextSize(number.c_str()).x - 4.0f * EditorTheme::Scale();
            if (x > min.x + ImGui::CalcTextSize(IconPad("Used by this scene ").c_str()).x)
                ImGui::GetWindowDrawList()->AddText(ImVec2(x, min.y + (max.y - min.y - ImGui::GetTextLineHeight()) * 0.5f), BrowserUi::Tint(missing ? c.danger : c.textDim), number.c_str());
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
        const bool selected = node.path == m_Current && !m_ShowUsed;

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
    void AssetsPanel::DrawFolderMenu(EditorContext& ctx, const std::string& folder)
    {
        const std::string stored = StoredFolder(ctx, folder);
        if (!folder.empty() && ImGui::BeginDragDropSource(ImGuiDragDropFlags_SourceNoPreviewTooltip))
        {
            char payload[kPayloadSize] = {};
            std::strncpy(payload, stored.c_str(), sizeof(payload) - 1);
            ImGui::SetDragDropPayload(AssetFileTools::kFolderPayload, payload, sizeof(payload));
            ImGui::SetTooltip("%s\nDrop on a folder to move it there", folder.c_str());
            ImGui::EndDragDropSource();
        }
        ctx.files.DropTarget(ctx, stored);
        if (!ImGui::BeginPopupContextItem("##folderMenu")) return;
        if (!folder.empty())
        {
            if (ImGui::MenuItem("Open")) NavigateTo(folder);
            ImGui::Separator();
        }
        ctx.files.DrawFolderItems(ctx, stored);
        if (!folder.empty())
        {
            ImGui::Separator();
            ctx.files.DrawMenuItems(ctx, { stored, true });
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

        if (m_Items.empty())
        {
            const bool searching = m_Filter[0] != '\0';
            ImGui::Dummy(ImVec2(0.0f, ImGui::GetContentRegionAvail().y * 0.30f));
            if (m_ShowUsed && m_Used.empty())
                CenteredText("The scene uses no files yet.", c.textDim);
            else if (m_ShowUsed)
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
                    for (int i = clipper.DisplayStart; i < clipper.DisplayEnd; ++i)
                        DrawItem(ctx, m_Items[static_cast<size_t>(i)], tile, width);
                ImGui::PopStyleVar();
            }
            else
            {
                ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(gap, gap));
                const int columns = std::max(1, static_cast<int>((width + gap) / (tile + gap)));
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

        // empty space: deselect; right click: the import menu
        if (ImGui::IsWindowHovered() && ImGui::IsMouseClicked(ImGuiMouseButton_Left) && !ImGui::IsAnyItemHovered())
            Select(nullptr);
        if (ImGui::BeginPopupContextWindow("##contentMenu", ImGuiPopupFlags_MouseButtonRight | ImGuiPopupFlags_NoOpenOverItems))
        {
            if (ImGui::MenuItem("Import model...")) PickAndImport();
            if (ImGui::MenuItem("Import texture or image...")) ImportImageFile();
            ImGui::Separator();
            if (!m_ShowUsed) ctx.files.DrawFolderItems(ctx, StoredFolder(ctx, m_Current));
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
            v.selected = path == m_SelectedFolder;
            ImGui::PushID(path.c_str());
            const BrowserUi::ItemResult r = m_ListView ? BrowserUi::DrawRow(v, rowWidth) : BrowserUi::DrawTile(v, tile);
            if (r.clicked || ImGui::IsItemClicked(ImGuiMouseButton_Right)) SelectFolder(path);
            if (r.doubleClicked) NavigateTo(path);
            DrawFolderMenu(ctx, path);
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
        case AssetKind::Model:   thumb = m_Thumbs.Model(full); break;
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
        v.selected = e.path == m_Selected;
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
        if (r.clicked) Select(&e);
        if (r.doubleClicked) PrimaryAction(ctx, e);
        if (ImGui::IsItemClicked(ImGuiMouseButton_Right)) Select(&e);

        // drag: a model onto the viewport adds it there
        if (!v.missing && ImGui::BeginDragDropSource(ImGuiDragDropFlags_SourceNoPreviewTooltip))
        {
            char payload[kPayloadSize] = {};
            std::strncpy(payload, full.c_str(), sizeof(payload) - 1);
            ImGui::SetDragDropPayload(e.kind == AssetKind::Model ? kModelPayload : e.kind == AssetKind::Prefab ? PrefabTools::kPayload : kFilePayload, payload, sizeof(payload));
            ImGui::BeginTooltip();
            if (v.thumb != 0)
            {
                const float side = 64.0f * EditorTheme::Scale();
                const ImVec2 at = ImGui::GetCursorScreenPos();
                BrowserUi::DrawContained(ImGui::GetWindowDrawList(), v.thumb, at, ImVec2(at.x + side, at.y + side), v.thumbWidth, v.thumbHeight, 4.0f);
                ImGui::Dummy(ImVec2(side, side));
                ImGui::SameLine();
            }
            ImGui::TextUnformatted(v.title.c_str());
            ImGui::TextColored(EditorTheme::Colors().textDim, e.kind == AssetKind::Model ? "Drop on the viewport to add it, or on a model field"
                                                               : e.kind == AssetKind::Prefab ? "Drop on the viewport to place a copy"
                                                                                       : "Drop on a field that takes it (a material's or a terrain layer's texture ...)");
            if (TargetOf(ctx, e).Has()) ImGui::TextColored(EditorTheme::Colors().textDim, "Drop on a folder to move it there");
            ImGui::EndTooltip();
            ImGui::EndDragDropSource();
        }

        if (ImGui::BeginPopupContextItem("##assetMenu"))
        {
            DrawAssetMenu(ctx, e);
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
        if (m_ShowUsed) for (const UsedEntry& u : m_Used) if (u.entry.path == path) { PrimaryAction(ctx, AssetEntry(u.entry)); return true; }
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
            ctx.prefabs.Place(AssetNames::ToStoredPath(FullPath(e.path), ctx.projectRoot));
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
        case AssetKind::Scene:
            if (ImGui::MenuItem("Open scene", nullptr, false, static_cast<bool>(m_OpenScene))) m_OpenScene(ctx, full);
            break;
        case AssetKind::Prefab:
        {
            const std::string stored = AssetNames::ToStoredPath(full, ctx.projectRoot);
            if (ImGui::MenuItem("Place in the scene", nullptr, false, ctx.scene != nullptr)) ctx.prefabs.Place(stored);
            if (ImGui::MenuItem("Select its copies", nullptr, false, ctx.scene != nullptr)) ctx.selection.SetMany(Prefabs::Copies(*ctx.scene, stored));
            break;
        }
        case AssetKind::Texture:
            if (ImGui::MenuItem("Show details")) { Select(&e); m_ShowDetails = true; }
            break;
        default:
            break;
        }
        ImGui::Separator();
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
        case AssetKind::Scene:
            ImGui::TextColored(c.textDim, "Double click to open it.");
            break;
        case AssetKind::Prefab:
            ImGui::TextColored(c.textDim, "Double click or drag it into the viewport to place a copy.");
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
        case AssetKind::Model:   thumb = m_Thumbs.Model(full); break;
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
                Field("Contents", std::to_string(a.meshes.size()) + " meshes, " + std::to_string(a.GetTotalTriangleCount()) + " triangles\n" +
                                  std::to_string(a.materials.size()) + " materials, " + std::to_string(a.nodes.size()) + " nodes");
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
            if (ImGui::Button("Place in the scene", wide)) ctx.prefabs.Place(stored);
            ImGui::PopStyleColor();
            ImGui::EndDisabled();
            break;
        }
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
        if (const AssetEntry* selected = Selected())
        {
            ImGui::SameLine();
            ImGui::TextColored(c.textDim, " |  %s selected", selected->name.c_str());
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
