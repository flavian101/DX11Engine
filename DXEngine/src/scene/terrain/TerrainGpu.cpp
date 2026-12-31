#include "dxpch.h"
#include "scene/terrain/TerrainGpu.h"
#include "scene/terrain/Heightfield.h"
#include "scene/Components.h"
#include "scene/Scene.h"
#include "RHI/GraphicsDevice.h"
#include "resources/mesh/Mesh.h"
#include "resources/mesh/MeshResource.h"
#include <algorithm>
#include <cmath>
#include <vector>

namespace DXEngine
{
    TerrainGpuGround::TerrainGpuGround() = default;
    TerrainGpuGround::~TerrainGpuGround() = default;

    namespace
    {
        std::shared_ptr<RHI::ITexture> MakeImage(const std::shared_ptr<RHI::IGraphicsDevice>& device, RHI::TextureFormat format,
                                                 uint32_t width, uint32_t height, const void* texels, const char* name)
        {
            RHI::TextureDesc desc;
            desc.type = RHI::TextureType::Texture2D;
            desc.format = format;
            desc.width = width;
            desc.height = height;
            desc.mipLevels = 1;
            desc.initialData = texels;
            desc.debugName = name;
            try { return device->CreateTexture(desc); }
            catch (...) { return nullptr; }                       // D3D11Texture reports failure by throwing
        }

        bool WriteHeights(TerrainGpuGround& g, const Heightfield& ground, uint32_t c0, uint32_t r0, uint32_t columns, uint32_t rows)
        {
            std::vector<float> texels;
            TerrainGpu::HeightTexels(ground, c0, r0, columns, rows, texels);
            return g.heights->UpdateRegion(texels.data(), c0, r0, columns + 2, rows + 2);     // texel (c + 1) is sample c: the rect starts at its rim
        }

        bool WriteHoles(TerrainGpuGround& g, const Heightfield& ground, uint32_t c0, uint32_t r0, uint32_t columns, uint32_t rows)
        {
            if (columns == 0 || rows == 0) return true;
            std::vector<uint8_t> texels;
            TerrainGpu::HoleTexels(ground, c0, r0, columns, rows, texels);
            return g.holes->UpdateRegion(texels.data(), c0, r0, columns, rows);
        }

        bool UploadWhole(TerrainGpuGround& g, const Heightfield& ground, const std::shared_ptr<RHI::IGraphicsDevice>& device)
        {
            const uint32_t columns = ground.Columns(), rows = ground.Rows();
            std::vector<float> heights;
            TerrainGpu::HeightTexels(ground, 0, 0, columns, rows, heights);
            const bool fits = g.heights && g.heights->GetWidth() == columns + 2 && g.heights->GetHeight() == rows + 2;
            if (!(fits && g.heights->Update(heights.data())))
                g.heights = MakeImage(device, RHI::TextureFormat::R32_FLOAT, columns + 2, rows + 2, heights.data(), "terrain heights (with rim)");

            g.holes.reset();
            if (ground.HoleCount() > 0)
            {
                std::vector<uint8_t> holes;
                TerrainGpu::HoleTexels(ground, 0, 0, columns - 1, rows - 1, holes);
                g.holes = MakeImage(device, RHI::TextureFormat::R8_UNORM, columns - 1, rows - 1, holes.data(), "terrain holes");
            }
            ++g.uploads;
            return g.heights != nullptr;
        }
    }

    namespace TerrainGpu
    {
        // The patch: (kPatchCells + 1)^2 vertices at (gx, 0, gz), two triangles per cell wound like the chunk meshes'.
        std::shared_ptr<Mesh> MakePatch(const std::shared_ptr<RHI::IGraphicsDevice>& device)
        {
            constexpr uint32_t n = TerrainQuadtree::kPatchCells + 1;
            auto vertices = std::make_unique<VertexData>(VertexLayout::CreateTerrainPatch());
            vertices->Resize(static_cast<size_t>(n) * n);
            for (uint32_t z = 0; z < n; ++z)
                for (uint32_t x = 0; x < n; ++x)
                {
                    const size_t v = static_cast<size_t>(z) * n + x;
                    vertices->SetAttribute(v, RHI::VertexAttributeType::Position, DirectX::XMFLOAT3(static_cast<float>(x), 0.0f, static_cast<float>(z)));
                }
            std::vector<uint16_t> indices;
            indices.reserve(static_cast<size_t>(n - 1) * (n - 1) * 6);
            for (uint32_t z = 0; z + 1 < n; ++z)
                for (uint32_t x = 0; x + 1 < n; ++x)
                {
                    const uint16_t topLeft = static_cast<uint16_t>(z * n + x), topRight = static_cast<uint16_t>(topLeft + 1);
                    const uint16_t bottomLeft = static_cast<uint16_t>(topLeft + n), bottomRight = static_cast<uint16_t>(bottomLeft + 1);
                    indices.insert(indices.end(), { topLeft, bottomLeft, topRight, topRight, bottomLeft, bottomRight });
                }
            auto indexData = std::make_unique<IndexData>(IndexType::UInt16);
            indexData->SetIndices(indices);
            auto resource = std::make_unique<MeshResource>("Terrain patch");
            resource->SetVertexData(std::move(vertices));
            resource->SetIndexData(std::move(indexData));
            resource->SetTopology(RHI::PrimitiveTopology::TriangleList);
            return std::make_shared<Mesh>(std::move(resource), device);
        }

        float MaxDisplacement(const TerrainComponent& terrain)
        {
            float most = 0.0f;
            const auto look = [&](const std::vector<TerrainLayer>& layers)
            {
                for (size_t i = 0; i < layers.size() && i < TerrainLayers::kMaxLayers; ++i)
                    if (layers[i].heightMap && layers[i].displacement > 0.0f)
                        most = std::max(most, 0.5f * std::min(layers[i].displacement, TerrainLayers::kMaxDisplacement));
            };
            look(terrain.layers);
            for (size_t s = 0; s < terrain.blends.size() && s < TerrainBlend::kMaxSets; ++s) look(terrain.blends[s].layers);    // (other biomes)
            return most;
        }

        uint32_t FineLevels(const TerrainComponent& terrain)
        {
            if (!terrain.heightfield || MaxDisplacement(terrain) <= 0.0f) return 0;
            const float ratio = terrain.heightfield->Spacing() / kDisplacedVertexSpacing;
            if (!(ratio > 1.0f)) return 0;
            return std::min(static_cast<uint32_t>(std::ceil(std::log2(ratio) - 1e-4f)), TerrainQuadtree::kMaxFine);
        }

        void HeightTexels(const Heightfield& ground, uint32_t column0, uint32_t row0, uint32_t columns, uint32_t rows, std::vector<float>& out)
        {
            ground.CopyWithRim(column0, row0, columns, rows, out);
        }

        void HoleTexels(const Heightfield& ground, uint32_t column0, uint32_t row0, uint32_t columns, uint32_t rows, std::vector<uint8_t>& out)
        {
            out.assign(static_cast<size_t>(columns) * rows, 0);
            if (ground.HoleCount() == 0) return;
            for (uint32_t r = 0; r < rows; ++r)
                for (uint32_t c = 0; c < columns; ++c)
                    if (ground.IsHole(column0 + c, row0 + r)) out[static_cast<size_t>(r) * columns + c] = 255;
        }

        bool Sync(const TerrainComponent& terrain, TerrainRuntime& now, const std::shared_ptr<RHI::IGraphicsDevice>& device)
        {
            const Heightfield* ground = terrain.heightfield.get();
            if (!device || !ground || ground->Columns() < 2 || ground->Rows() < 2) { now.gpu.reset(); return false; }

            // a duplicate whose ground went its own way stops sharing the images of its original; so does one whose layers displace
            // differently (another grid)
            const uint32_t fine = FineLevels(terrain);
            if (!now.gpu || (now.gpu.use_count() > 1 && (now.gpu->source != ground || (!now.gpu->tree.Empty() && now.gpu->tree.Fine() != fine))))
                now.gpu = std::make_shared<TerrainGpuGround>();
            TerrainGpuGround& g = *now.gpu;
            if (!g.patch) g.patch = TerrainGpu::MakePatch(device);

            const TerrainApron* apron = ground->Apron().get();
            if (g.heights && g.source == ground && g.version == ground->Version() && g.apron == apron)          // the heights did not change
            {
                if (g.tree.Empty() || g.tree.Fine() != fine) g.tree.Build(*ground, fine);
                return true;
            }

            // the same ground, written in places since: only the tiles that differ from the copy the images were made from
            bool done = false;
            const Heightfield* before = g.uploaded.get();
            const bool sameShape = before && g.heights && before->Columns() == ground->Columns() && before->Rows() == ground->Rows()
                                && before->Spacing() == ground->Spacing() && g.apron == apron
                                && (ground->HoleCount() > 0) == (g.holes != nullptr);
            uint32_t changed0 = UINT32_MAX, changed1 = 0, changedRow0 = UINT32_MAX, changedRow1 = 0;      // the tiles written, as samples
            if (sameShape)
            {
                done = true;
                const uint32_t tile = Heightfield::kTile;
                const uint32_t columns = ground->Columns(), rows = ground->Rows();
                for (uint32_t r0 = 0; r0 < rows && done; r0 += tile)
                    for (uint32_t c0 = 0; c0 < columns && done; c0 += tile)
                    {
                        if (ground->SharesTileWith(*before, c0, r0)) continue;
                        const uint32_t w = std::min(tile, columns - c0), h = std::min(tile, rows - r0);
                        changed0 = std::min(changed0, c0); changed1 = std::max(changed1, c0 + w - 1);
                        changedRow0 = std::min(changedRow0, r0); changedRow1 = std::max(changedRow1, r0 + h - 1);
                        done = WriteHeights(g, *ground, c0, r0, w, h);
                        if (done && g.holes)
                            done = WriteHoles(g, *ground, c0, r0, std::min(w, columns - 1 - std::min(c0, columns - 1)),
                                              std::min(h, rows - 1 - std::min(r0, rows - 1)));
                    }
                if (done) ++g.partialUploads;
            }
            if (!done && !UploadWhole(g, *ground, device)) { now.gpu.reset(); return false; }

            // the tree was made from what the images held, and the tiles just compared are what differs from that (an undo too: the ground
            // it brings back shares most tiles with the one before)
            const bool treeWasCurrent = !g.tree.Empty() && g.tree.BuiltFrom() == g.version && g.tree.Fine() == fine;
            g.uploaded = std::make_unique<Heightfield>(*ground);       // shares every tile: costs pointers, not heights
            g.source = ground;
            g.version = ground->Version();
            g.apron = apron;
            if (done && treeWasCurrent)
                g.tree.Refit(*ground, changed0, changedRow0, changed1, changedRow1);       // only where the tiles changed
            else if (g.tree.BuiltFrom() != ground->Version() || g.tree.Empty() || g.tree.Fine() != fine)
                g.tree.Build(*ground, fine);
            return true;
        }

        void Update(Scene& scene, const std::shared_ptr<RHI::IGraphicsDevice>& device)
        {
            for (auto [entity, terrain] : scene.Registry().view<TerrainComponent>().each())
                Sync(terrain, RuntimeOf<TerrainComponent>(scene.Registry(), entity), device);
        }
    }
}
