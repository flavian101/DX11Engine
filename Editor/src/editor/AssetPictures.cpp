#include "dxpch.h"
#include "AssetPictures.h"
#include "AssetFolder.h"
#include "EditorContext.h"
#include "ModelThumbnailRenderer.h"
#include "assets/AssetCatalog.h"
#include "assets/AssetIndex.h"
#include "assets/AssetNames.h"
#include "assets/FileOps.h"
#include "assets/ImportLog.h"
#include "assets/model/ModelAsset.h"
#include "assets/model/ModelImporter.h"
#include "assets/RenamedFiles.h"
#include "renderer/Renderer.h"
#include "renderer/ShaderCache.h"
#include "resources/material/Material.h"
#include "scene/SceneSerializer.h"
#include "scene/material/MaterialLibrary.h"
#include "serialization/Json.h"
#include <algorithm>
#include <filesystem>

namespace DXEngine
{
    using Assets::AssetEntry;
    using Assets::AssetKind;

    namespace
    {
        // Goes up while something is drawn whose shader is still being made (ShaderCache::Unanswered).
        uint64_t ShadersUnanswered(const Renderer* renderer)
        {
            const auto shaders = renderer ? renderer->GetShaderCache() : nullptr;
            return shaders ? shaders->Unanswered() : 0;
        }
    }

    AssetPictures::AssetPictures(const AssetFolder& folder) : m_Folder(folder)
    {
        // finished pictures live in <working folder>/.cache/thumbnails (the scan skips folders that start with a dot)
        std::error_code ec;
        const std::filesystem::path cache = std::filesystem::current_path(ec) / ".cache" / "thumbnails";
        if (!ec) m_Cache.SetCacheFolder(FileOps::Utf8(cache));
    }

    AssetPictures::~AssetPictures() = default;

    void AssetPictures::BeginFrame(EditorContext& ctx) { m_Cache.BeginFrame(ctx.device); }

    ThumbnailCache::Thumb AssetPictures::Of(const AssetEntry& e, int size)
    {
        switch (e.kind)
        {
        case AssetKind::Model:
        case AssetKind::Material: return m_Cache.Model(m_Folder.Full(e.path));
        case AssetKind::Texture:  return m_Cache.Image(m_Folder.Full(e.path), size);
        case AssetKind::Skybox:   return m_Cache.Image(m_Folder.Full(e.isCubeMap ? e.faces[2] : e.path), size);
        default:                  return {};
        }
    }

    ModelThumbnailRenderer& AssetPictures::Artist()
    {
        if (!m_Artist) m_Artist = std::make_unique<ModelThumbnailRenderer>();
        return *m_Artist;
    }

    bool AssetPictures::DrawModel(Renderer* renderer, const std::string& path, const std::shared_ptr<ModelAsset>& asset)
    {
        if (!asset) return false;
        const std::string key = Assets::NormalizePath(path);
        if (m_Failed.count(key)) return false;

        Assets::Pixels8 pixels;
        const uint64_t unanswered = ShadersUnanswered(renderer);
        const bool drawn = Artist().Render(renderer, asset, ThumbnailCache::kModelSize, pixels);
        std::erase_if(m_AwaitsShaders, [&](const auto& waits) { return Assets::NormalizePath(waits.first) == key; });
        if (ShadersUnanswered(renderer) != unanswered)           // a shader is still being made: something is missing in it. Again in the next frame
        {
            m_AwaitsShaders.push_back({ path, asset });
            return false;
        }
        if (!drawn || !m_Cache.SetModelThumbnail(path, pixels))
        {
            m_Failed.insert(key);                                // not every frame again
            return false;
        }
        return true;
    }

    void AssetPictures::CannotDraw(const std::string& path) { m_Failed.insert(Assets::NormalizePath(path)); }

    // Every imported model without a picture gets one: a model imported through the browser, the File menu or by loading a scene all end up with one.
    void AssetPictures::DrawOneMissing(EditorContext& ctx, const std::vector<std::string>& materials)
    {
        if (!ctx.device) return;
        if (!m_AwaitsShaders.empty())
        {
            const auto [path, asset] = m_AwaitsShaders.front();
            DrawModel(ctx.renderer, path, asset);
            return;
        }
        if (DrawOneMaterial(ctx, materials)) return;
        for (const ImportedModel& model : ctx.models.All())
        {
            if (m_Failed.count(Assets::NormalizePath(model.path))) continue;
            if (m_Cache.Model(model.path).state == ThumbnailCache::State::Missing)       // Missing: the disk cache had none either
            {
                DrawModel(ctx.renderer, model.path, model.asset);
                return;
            }
        }
    }

    // Those that are based on a model's material wait until that model is there: a picture is no reason to read a model.
    bool AssetPictures::DrawOneMaterial(EditorContext& ctx, const std::vector<std::string>& materials)
    {
        if (!ctx.makeBridge) return false;
        for (const std::string& full : materials)
        {
            const std::string key = Assets::NormalizePath(full);
            if (m_Failed.count(key) || m_Cache.Model(full).state != ThumbnailCache::State::Missing) continue;
            if (const auto waits = m_MaterialWaits.find(key); waits != m_MaterialWaits.end() && !ctx.models.Contains(waits->second)) continue;
            m_MaterialWaits.erase(key);

            const std::unique_ptr<IAssetBridge> bridge = ctx.makeBridge();
            std::string text, model;
            if (!bridge || !bridge->ReadProjectFile(AssetNames::ToStoredPath(full, ctx.projectRoot), text)) { m_Failed.insert(key); continue; }
            AssetNames::ModelPart part;
            size_t index = 0;
            if (AssetNames::ParseModelPart(Json::Parse(text).value["material"]["ref"].AsString(), model, part, index))
                if (model = AssetNames::FromStoredPath(model, ctx.projectRoot); !ctx.models.Contains(model)) { m_MaterialWaits[key] = model; continue; }

            Assets::Pixels8 pixels;
            const std::shared_ptr<Material> material = bridge->Materials().Get(AssetNames::ToStoredPath(full, ctx.projectRoot), *bridge);
            const uint64_t unanswered = ShadersUnanswered(ctx.renderer);
            const bool drawn = material && Artist().Render(ctx.renderer, material, ThumbnailCache::kModelSize, pixels);
            if (ShadersUnanswered(ctx.renderer) != unanswered) return true;      // (as with a model)
            if (!drawn || !m_Cache.SetModelThumbnail(full, pixels)) m_Failed.insert(key);
            return true;
        }
        return false;
    }

    void AssetPictures::Changed(const std::string& path)
    {
        m_Cache.Invalidate(path);
        m_Failed.erase(Assets::NormalizePath(path));
    }

    void AssetPictures::FilesMoved(const std::vector<AssetEntry>& entries, const RenamedFiles& renamed)
    {
        const auto picture = [&](const std::string& relative)
        {
            const std::string from = m_Folder.Full(relative), to = renamed.Path(from);
            if (to != from) m_Cache.Renamed(from, to);
        };
        for (const AssetEntry& e : entries)
        {
            if (e.isCubeMap) for (const std::string& face : e.faces) picture(face);
            else picture(e.path);
        }
        std::set<std::string> failed;
        for (const std::string& key : m_Failed) failed.insert(Assets::NormalizePath(renamed.Path(key)));
        m_Failed = std::move(failed);
        for (std::string& queued : m_Queue) queued = renamed.Path(queued);
    }

    void AssetPictures::Clear()
    {
        m_Cache.ClearAll();
        m_Failed.clear();
        m_AwaitsShaders.clear();
        CancelPreviews();
    }

    void AssetPictures::AskForPreviews(const std::vector<std::string>& models)
    {
        m_Queue.insert(m_Queue.end(), models.begin(), models.end());
        m_Asked += models.size();
    }

    std::optional<std::string> AssetPictures::NextPreview(Assets::ImportLog& log)
    {
        if (m_Queue.empty())
        {
            if (m_Asked > 0) { log.Info("Previews are done"); m_Asked = 0; }
            return {};
        }
        const std::string path = m_Queue.front();
        m_Queue.pop_front();
        const ThumbnailCache::State state = m_Cache.Model(path).state;
        if (state == ThumbnailCache::State::Unknown || state == ThumbnailCache::State::Loading)
        {
            m_Queue.push_back(path);                             // the disk cache has not answered yet
            return {};
        }
        if (state == ThumbnailCache::State::Ready) return {};
        return path;
    }
}
