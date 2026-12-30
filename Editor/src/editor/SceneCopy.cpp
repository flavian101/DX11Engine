#include "dxpch.h"
#include "SceneCopy.h"
#include "SceneIO.h"
#include "scene/Components.h"
#include "scene/Scene.h"
#include "scene/terrain/TerrainBuilder.h"
#include "scene/terrain/TerrainData.h"
#include <algorithm>
#include <filesystem>
#include <vector>

namespace DXEngine
{
    namespace
    {
        // A version of a ground with all that belongs to it. (It shares the memory of what is kept.)
        struct Ground
        {
            uint64_t id = 0;
            uint32_t revision = 0;
            std::shared_ptr<const Heightfield> heights;
            std::shared_ptr<const Splatmap> paint, mix;
            std::shared_ptr<const FoliageMap> plants;

            static Ground Kept(uint64_t id, uint32_t revision)
            {
                const TerrainDataStore& store = TerrainDataStore::Instance();
                return { id, revision, store.Get(id, revision), store.GetSplat(id, revision), store.GetMix(id, revision), store.GetFoliage(id, revision) };
            }
            void Keep() const { TerrainDataStore::Instance().Put(id, revision, *heights, paint.get(), plants.get(), mix.get()); }
        };

        // The version of a ground that the project has on the disk, 0 when it has none
        uint32_t SavedRevision(IAssetBridge& bridge, uint64_t id)
        {
            std::string bytes;
            if (!bridge.ReadProjectFile(TerrainFile::PathFor(id), bytes)) return 0;
            return TerrainFile::Read(std::vector<uint8_t>(bytes.begin(), bytes.end())).revision;
        }
    }

    std::string SceneCopy::FileIn(const std::string& folder) { return folder + "/scene" + SceneIO::kExtension; }

    bool SceneCopy::Write(Scene& scene, IAssetBridge& bridge, const std::string& folder, std::string& why)
    {
        for (auto [id, terrain] : scene.Registry().view<TerrainComponent>().each())
        {
            const TerrainSettings& s = terrain.settings;
            if (s.source != TerrainSettings::Source::Data) continue;
            const Ground ground = Ground::Kept(s.dataId, s.revision);
            if (!ground.heights) { why = "the sculpted ground (version " + std::to_string(s.revision) + ") is no longer in memory"; return false; }
            if (!TerrainBuilder::WriteFile(folder + "/" + TerrainFile::PathFor(s.dataId),
                                           TerrainFile::Write(*ground.heights, s.revision, ground.paint.get(), ground.plants.get(), ground.mix.get()), &why)) return false;
        }
        const SceneIO::IoResult io = SceneIO::WriteTextFile(FileIn(folder), SceneSerializer::Save(scene, bridge).text);
        why = io.error;
        return io.ok;
    }

    SceneSerializer::LoadResult SceneCopy::Load(const std::string& folder, Scene& scene, IAssetBridge& bridge, const std::string& label)
    {
        SceneSerializer::LoadResult result;
        std::string text;
        if (const SceneIO::IoResult io = SceneIO::ReadTextFile(FileIn(folder), text); !io.ok) { result.error = io.error; return result; }

        // The copy's grounds go where the scene looks first: into memory, under the versions its text names. Something else may be there under the same
        // number, sculpted since the program started: it goes back when the copy cannot be opened.
        std::vector<Ground> replaced;
        std::vector<uint64_t> own;
        std::error_code ec;
        for (std::filesystem::directory_iterator it(folder + "/terrains", ec), end; !ec && it != end; it.increment(ec))
        {
            std::vector<uint8_t> bytes;
            const std::string name = it->path().stem().string();
            if (it->path().extension() != ".terrain" || !TerrainBuilder::ReadFile(it->path().string(), bytes)) continue;
            const TerrainFile::Loaded ground = TerrainFile::Read(bytes);
            const uint64_t id = std::strtoull(name.c_str(), nullptr, 16);
            if (!ground.ok() || id == 0) continue;                    // (the scene says that its ground is missing)
            if (Ground before = Ground::Kept(id, ground.revision); before.heights) replaced.push_back(std::move(before));
            TerrainDataStore::Instance().Put(id, ground.revision, *ground.ground, ground.splat.get(), ground.foliage.get(), ground.mix.get());
            own.push_back(id);
        }

        result = SceneSerializer::Load(text, scene, bridge, { .label = label });
        if (!result.ok)
        {
            for (const Ground& g : replaced) g.Keep();
            return result;
        }
        for (const uint64_t id : own)
        {
            const uint32_t next = std::max(TerrainDataStore::Instance().NextRevision(id), SavedRevision(bridge, id) + 1);
            for (auto [entity, terrain] : scene.Registry().view<TerrainComponent>().each())
            {
                if (terrain.settings.source != TerrainSettings::Source::Data || terrain.settings.dataId != id) continue;
                Ground ground = Ground::Kept(id, terrain.settings.revision);
                if (!ground.heights) continue;
                ground.revision = terrain.settings.revision = next;
                ground.Keep();
            }
        }
        return result;
    }
}
