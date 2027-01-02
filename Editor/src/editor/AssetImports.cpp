#include "dxpch.h"
#include "AssetImports.h"
#include "AssetFolder.h"
#include "AssetPictures.h"
#include "EditorCamera.h"
#include "EntityBounds.h"
#include "PlatformDialogs.h"
#include "SceneEditing.h"
#include "SoundCreation.h"
#include "assets/AssetCatalog.h"
#include "assets/AssetIndex.h"
#include "assets/AssetNames.h"
#include "assets/FileOps.h"
#include "assets/ImportLog.h"
#include "assets/model/ModelAsset.h"
#include "camera/Camera.h"
#include "core/LoadProgress.h"
#include "editor/ColliderTools.h"
#include "modes/EditorModes.h"
#include "scene/Components.h"
#include "scene/SceneFactory.h"
#include "scene/TransformSystem.h"

#include <algorithm>
#include <cstring>
#include <filesystem>
#include <map>
#include <set>
#include <utility>

namespace fs = std::filesystem;

namespace DXEngine
{
    using Assets::AssetKind;
    using FileOps::ToPath;
    using FileOps::Utf8;

    AssetImports::AssetImports(const AssetFolder& folder, Browser& browser, AssetPictures& pictures, Assets::ImportLog& log)
        : m_Folder(folder), m_Browser(browser), m_Pictures(pictures), m_Log(log)
    {
        SetFilePicker({});
    }

    void AssetImports::SetFilePicker(FilePicker picker)
    {
        m_Picker = picker ? std::move(picker) : FilePicker([] { return PlatformDialogs::OpenModelFiles(); });
    }

    bool AssetImports::IsReading() const
    {
        return m_Importer.IsBusy() || std::any_of(m_Requests.begin(), m_Requests.end(), [](const Request& r) { return r.bringing || (r.asked && !r.ready); });
    }

    // ============================================================================ requests
    void AssetImports::RequestImport(const std::string& path, bool addToScene, bool reload, bool previewOnly)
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

    void AssetImports::WhenLoaded(const std::string& path, EditorContext::ModelReady then, std::function<bool()> wanted)
    {
        if (path.empty() || !then) return;
        RequestImport(path, false);
        m_Requests.back().then = std::move(then);
        m_Requests.back().wanted = std::move(wanted);
    }

    bool AssetImports::IsPending(const std::string& path) const
    {
        const std::string key = Assets::NormalizePath(path);
        return m_Importer.IsOnItsWay(path) || std::any_of(m_Requests.begin(), m_Requests.end(), [&](const Request& r) { return r.key == key; });
    }

    std::vector<std::string_view> AssetImports::OnTheirWay() const
    {
        std::vector<std::string_view> keys;
        for (const Request& r : m_Requests) keys.push_back(r.key);
        return keys;
    }

    bool AssetImports::IsPreviewing() const
    {
        return std::any_of(m_Requests.begin(), m_Requests.end(), [](const Request& r) { return r.previewOnly; });
    }

    size_t AssetImports::WaitingForScene() const
    {
        return static_cast<size_t>(std::count_if(m_Requests.begin(), m_Requests.end(), [](const Request& r) { return r.ForScene(); }));
    }

    std::string AssetImports::CancelNewest(EditorContext& ctx)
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

    void AssetImports::HoldPlacements()
    {
        for (Request& r : m_Requests) r.held = true;
    }

    void AssetImports::DropUnwanted()
    {
        std::erase_if(m_Requests, [](const Request& r) { return r.wanted && !r.wanted(); });
    }

    void AssetImports::SceneReplaced(EditorContext& ctx)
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

    void AssetImports::PickAndImport()
    {
        if (m_Picker) ImportFiles(m_Picker(), true);
    }

    void AssetImports::ImportFiles(const std::vector<std::string>& paths, bool addToScene)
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
                if (models.size() == before) m_Log.Warning("There are no models in " + path);
                continue;
            }
            const AssetKind kind = Assets::ClassifyFile(path.substr(path.find_last_of("/\\") + 1));
            if (kind == AssetKind::Texture || kind == AssetKind::Skybox || kind == AssetKind::Sound || kind == AssetKind::Font) BringFile(path);
            else if (kind == AssetKind::Other && paths.size() > 1) ++unknown;       // (a .bin or .mtl that was chosen with its model: it comes with it)
            else add(path);                                      // (one that is no model says so when it is read)
        }
        if (unknown && models.empty()) m_Log.Warning("Nothing there that can be imported");

        const std::shared_ptr<Together> together = addToScene && models.size() > 1 ? std::make_shared<Together>() : nullptr;
        const std::string from = m_Browser.ImportsGoTo();
        for (const std::string& path : models)
        {
            RequestImport(path, addToScene);
            Request& r = m_Requests.back();
            r.together = together;
            if (m_Folder.IsOwn(path)) continue;
            r.bringTo = FolderFor(path);
            r.bringFrom = from;
            r.seenThen = m_Browser.SeenNow();
        }
        if (models.size() > 1) m_Log.Info("Importing " + std::to_string(models.size()) + " models");
    }

    void AssetImports::AddAllToScene(EditorContext& ctx, const std::vector<std::string>& paths, Placing how)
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
                m_Browser.NoteUsed(path);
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
            m_Browser.NoteUsed(prefabs.front());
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

    void AssetImports::PlacePrefabs(EditorContext& ctx, const std::shared_ptr<Together>& together, bool select)
    {
        for (const std::string& file : together->prefabs)
        {
            ctx.prefabs.Place(file, {}, std::shared_ptr<RowPlacement>(together, &together->Row(ctx)), select);
            m_Browser.NoteUsed(AssetNames::FromStoredPath(file, ctx.projectRoot));
        }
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
    void AssetImports::AddToScene(EditorContext& ctx, const Request& request, bool select)
    {
        const ImportedModel* model = ctx.models.Find(request.path);
        if (!model || !ctx.scene) return;

        Entity root = SceneEditing::InstantiateModel(*ctx.scene, model->asset, model->name, request.how == Placing::OwnPlaces ? DirectX::XMFLOAT3{} : request.at);
        ctx.MarkEdited();
        if (request.together && root.IsValid()) request.together->placed.push_back(ctx.scene->GetUuid(root));
        if (!root.IsValid())
        {
            ctx.notice = "Could not add " + model->name + ": the model is empty";
            m_Log.Error(ctx.notice);
            return;
        }
        const std::string name = model->name;
        ctx.models.NoteInstance(request.path);
        ColliderTools::Placed(ctx, root);
        m_Log.Info("Added " + name + " to the scene");
        m_Browser.NoteUsed(request.path);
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

    // The folder that is shown; from the top of the assets, the usual one for its kind.
    std::string AssetImports::FolderFor(const std::string& file) const
    {
        const std::string folder = m_Browser.ImportsGoTo();
        return folder.empty() ? ProjectImport::UsualFolder(file) : folder;
    }

    void AssetImports::BringImages()
    {
        for (const std::string& source : PlatformDialogs::OpenImageFiles()) BringFile(source);
    }

    // Any file that is only copied. The browser shows it.
    void AssetImports::BringFile(const std::string& source)
    {
        if (source.empty()) return;
        const std::string askedIn = m_Browser.ImportsGoTo(), relative = m_Folder.Relative(CopyIntoProject(source, FolderFor(source)));
        if (relative.empty()) return;
        m_Browser.NoteUsed(m_Folder.Full(relative));
        m_Browser.ShowFile(relative, askedIn);
    }

    std::string AssetImports::CopyIntoProject(const std::string& source, const std::string& folder)
    {
        if (const std::string relative = m_Folder.Relative(source); !relative.empty()) return m_Folder.Full(relative);          // it is in the project
        const std::string what = "copying " + Utf8(ToPath(source).filename()) + " into the project";
        const LoadProgress::Scope loading(what);
        const ProjectImport::Result r = ProjectImport::Bring(source, m_Folder.Full(folder), [&](uint64_t done, uint64_t total)
            { LoadProgress::Report(what, static_cast<size_t>(done >> 10), static_cast<size_t>(total >> 10)); });
        NoteCopy(source, r);
        return r.ok ? m_Folder.Full(m_Folder.Relative(r.file)) : std::string();
    }

    std::string AssetImports::NoteCopy(const std::string& source, const ProjectImport::Result& r)
    {
        const std::string what = ProjectImport::Describe(source, r);
        if (r.ok) m_Log.Info(what); else m_Log.Error(what);
        if (r.ok && !r.wasThere) m_Browser.FilesCame();
        return what;
    }

    // A file from outside is in the project now (or could not be copied): from here on the copy is what the request is about.
    void AssetImports::BroughtIn(EditorContext& ctx, uint64_t tag, const std::string& source, const ProjectImport::Result& result)
    {
        const std::string what = NoteCopy(source, result);
        if (!result.ok) ctx.notice = what;
        else ctx.files.FileCameIn();
        for (size_t i = 0; i < m_Requests.size(); ++i)
        {
            Request& r = m_Requests[i];
            if (r.bringing != tag) continue;
            r.bringTo.clear();
            r.bringing = 0;
            if (result.ok)
            {
                r.path = m_Folder.Full(m_Folder.Relative(result.file));
                r.key = Assets::NormalizePath(r.path);
                if (m_Browser.StillSees(r.seenThen)) m_Browser.ShowFile(m_Folder.Relative(r.path), r.bringFrom);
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

    // ============================================================================ per frame
    // How things stand now, for the requests that are new: where the model goes, and what the user was busy with.
    void AssetImports::NoteRequests(EditorContext& ctx)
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
    void AssetImports::AskForModels(EditorContext& ctx)
    {
        for (Request& r : m_Requests)
        {
            if (r.ready) continue;
            if (!r.bringTo.empty())
            {
                if (!r.bringing && !ctx.files.IsPending()) m_Copier.Ask(r.path, m_Folder.Full(r.bringTo), r.bringing = ++m_LastCopy);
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
    void AssetImports::Arrived(EditorContext& ctx, ModelImporter::Arrival& arrival)
    {
        const std::string path = arrival.loaded.path, key = Assets::NormalizePath(path);
        const std::shared_ptr<ModelAsset> asset = arrival.loaded.asset;
        const bool reload = arrival.loaded.reload;
        bool preview = false, others = false;
        for (const Request& r : m_Requests)
            if (r.key == key) (r.previewOnly ? preview : others) = true;

        // Read only to be drawn: it does not go into the library, so its memory is given back at once.
        if (others || !preview || !asset)
            m_Importer.Finish(ctx.models, m_Log, arrival);
        if (asset && reload)
        {
            m_Pictures.Changed(path);                            // it may look different now: drawn again
            if (arrival.before && ctx.scene && arrival.before != asset)      // the copies in the scene move to the new asset
                if (const size_t changed = SceneFactory::UpdateInstances(*ctx.scene, *arrival.before, *asset))
                    m_Log.Info("Updated " + std::to_string(changed) + " part" + (changed == 1 ? "" : "s") + " of its copies in the scene");
        }
        if (preview)
        {
            if (asset) m_Pictures.DrawModel(ctx.renderer, path, asset);
            else       m_Pictures.CannotDraw(path);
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

    bool AssetImports::Request::Undisturbed(const EditorContext& ctx, const std::vector<Uuid>& selected) const
    {
        return noted && state == ctx.sceneState && selection == selected && thing == ctx.hand.Thing();
    }

    // The oldest request whose model is there does what it was made for. One per frame: each is an undo step of its own.
    void AssetImports::UseOne(EditorContext& ctx)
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
            else if (r.previewOnly) m_Pictures.DrawModel(ctx.renderer, r.path, asset);
            else                    m_Log.Info(Assets::FileStem(r.path) + " is already imported");
            return;
        }
    }

    // Those that come together: when the last one is there, all of them, in the order they were asked for. False: not yet.
    bool AssetImports::UseTogether(EditorContext& ctx, const std::shared_ptr<Together>& together)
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

    void AssetImports::FilesMoved(const RenamedFiles& renamed, const std::function<void(std::string&)>& now)
    {
        for (Request& r : m_Requests)
        {
            if (!r.path.empty()) r.path = renamed.Path(r.path);
            r.key = Assets::NormalizePath(r.path);
            for (std::string* name : { &r.bringTo, &r.bringFrom, &r.seenThen.folder }) now(*name);
            for (std::string& name : r.seenThen.selected) now(name);
            if (r.together) for (std::string& prefab : r.together->prefabs) prefab = renamed.Now(prefab);
        }
    }

    void AssetImports::Update(EditorContext& ctx)
    {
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
                BroughtIn(ctx, m_LastCopy, source, ProjectImport::Bring(source, m_Folder.Full(bring.bringTo)));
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
    }
}
