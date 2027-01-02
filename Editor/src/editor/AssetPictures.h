#pragma once
#include "ThumbnailCache.h"
#include "assets/AssetIndex.h"
#include <deque>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <utility>
#include <vector>

namespace DXEngine
{
    class Material;
    class ModelAsset;
    class ModelThumbnailRenderer;
    class Renderer;
    class RenamedFiles;
    struct AssetFolder;
    struct EditorContext;
    namespace Assets { class ImportLog; }

    // ==================================================================
    // AssetPictures: the pictures of the project's files. Textures and skies are read and made small in the background (ThumbnailCache); a model and a
    // material are drawn by the engine's renderer (ModelThumbnailRenderer), at most one a frame, and kept on the disk too.
    //
    // It reads no models: a model is drawn once somebody has it (DrawModel), and NextPreview says which ones to read for their picture alone.
    // ==================================================================
    class AssetPictures
    {
    public:
        explicit AssetPictures(const AssetFolder& folder);       // (outlives it)
        ~AssetPictures();

        void BeginFrame(EditorContext& ctx);                     // before anything asks for a picture
        // The picture of a file, for a tile or larger; of a cube map, its top. Nothing for what has none.
        ThumbnailCache::Thumb Of(const Assets::AssetEntry& entry, int size = ThumbnailCache::kTileSize);
        size_t Loading() const { return m_Cache.Loading(); }

        // False: it cannot be drawn, or not yet (then it is drawn again by DrawOneMissing).
        bool DrawModel(Renderer* renderer, const std::string& path, const std::shared_ptr<ModelAsset>& asset);
        void CannotDraw(const std::string& path);                // (it could not be read: it is not asked for every frame)
        // One that has no picture yet: of the imported models, and of 'materials' (full paths; those that are to be seen).
        void DrawOneMissing(EditorContext& ctx, const std::vector<std::string>& materials);

        void Changed(const std::string& path);                   // it may look different now: drawn again
        void Gone(const std::string& path) { m_Cache.Invalidate(path); }
        void FilesMoved(const std::vector<Assets::AssetEntry>& entries, const RenamedFiles& renamed);      // 'entries': as they were before
        void Clear();                                            // all of them, on the disk too

        // ---- pictures of models that nobody has read
        void AskForPreviews(const std::vector<std::string>& models);                                       // full paths; after those that were asked for before
        void CancelPreviews() { m_Queue.clear(); m_Asked = 0; }
        // Once a frame, while nothing is being read for it: the model to read next. None: nothing to do, or not in this frame.
        std::optional<std::string> NextPreview(Assets::ImportLog& log);
        size_t PreviewsAsked() const { return m_Asked; }         // 0: none are being made
        size_t PreviewsLeft() const { return m_Queue.size(); }

    private:
        ModelThumbnailRenderer& Artist();
        bool DrawOneMaterial(EditorContext& ctx, const std::vector<std::string>& materials);

        const AssetFolder& m_Folder;
        ThumbnailCache m_Cache;
        std::unique_ptr<ModelThumbnailRenderer> m_Artist;
        std::map<std::string, std::string> m_MaterialWaits;      // a material file without a picture -> the model it is waiting for
        std::vector<std::pair<std::string, std::shared_ptr<ModelAsset>>> m_AwaitsShaders;      // models to be drawn again: kept here, one that is read for its picture alone is in no library
        std::set<std::string> m_Failed;                          // what could not be drawn (not tried again every frame)
        std::deque<std::string> m_Queue;
        size_t m_Asked = 0;
    };
}
