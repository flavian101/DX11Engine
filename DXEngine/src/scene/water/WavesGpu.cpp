#include "dxpch.h"
#include "WavesGpu.h"
#include "RippleImage.h"
#include "RHI/GraphicsDevice.h"
#include "resources/mesh/IndexData.h"
#include "resources/mesh/Mesh.h"
#include "resources/mesh/MeshResource.h"
#include "scene/Scene.h"
#include "scene/water/WaterBed.h"
#include "scene/water/WaterWavesComponent.h"
#include <DirectXPackedVector.h>
#include <algorithm>
#include <cmath>

namespace DXEngine
{
    using namespace DirectX;

    std::shared_ptr<Mesh> WavesGpu::MakePatch(const std::shared_ptr<RHI::IGraphicsDevice>& device, int order)
    {
        constexpr uint32_t n = WaveGrid::kPatchCells + 1;
        VertexLayout layout;
        layout.Position().Finalize();
        auto vertices = std::make_unique<VertexData>(layout);
        vertices->Resize(static_cast<size_t>(n) * n);
        for (uint32_t i = 0; i < n * n; ++i)
            vertices->SetAttribute(i, RHI::VertexAttributeType::Position, XMFLOAT3(static_cast<float>(i % n), 0.0f, static_cast<float>(i / n)));
        std::vector<uint16_t> indices;
        for (uint32_t row = 0; row + 1 < n; ++row)
            for (uint32_t cell = 0; cell + 1 < n; ++cell)
            {
                uint32_t x = order & 4 ? row : cell, z = order & 4 ? cell : row;
                if (order & 1) x = n - 2 - x;
                if (order & 2) z = n - 2 - z;
                const uint16_t a = static_cast<uint16_t>(z * n + x), b = static_cast<uint16_t>(a + 1), c = static_cast<uint16_t>(a + n), d = static_cast<uint16_t>(c + 1);
                indices.insert(indices.end(), { a, c, b, b, c, d });
            }
        auto indexData = std::make_unique<IndexData>(IndexType::UInt16);
        indexData->SetIndices(indices);
        auto resource = std::make_unique<MeshResource>("Water patch");
        resource->SetVertexData(std::move(vertices));
        resource->SetIndexData(std::move(indexData));
        resource->SetTopology(RHI::PrimitiveTopology::TriangleList);
        return std::make_shared<Mesh>(std::move(resource), device);
    }

    void WavesGpu::Update(Scene& scene, const std::shared_ptr<RHI::IGraphicsDevice>& device)
    {
        if (!device) return;
        for (auto [id, waves] : scene.Registry().view<WaterWavesComponent>().each())
        {
            WaterWavesRuntime& rt = waves.runtime;
            if (!rt.bed || rt.bed->Empty()) { rt.draw.reset(); continue; }
            if (!rt.draw || rt.draw->bed != rt.bed)
            {
                auto draw = std::make_shared<WaveSurfaceDraw>();
                draw->bed = rt.bed;
                if (rt.draw) { draw->patches = rt.draw->patches; draw->ripples = rt.draw->ripples; }
                else
                {
                    for (int order = 0; order < 8; ++order) draw->patches[order] = MakePatch(device, order);
                    const std::vector<PackedVector::XMHALF2> slopes = RippleImage::Slopes();
                    RHI::TextureDesc image;
                    image.format = RHI::TextureFormat::RG16_FLOAT;
                    image.width = image.height = RippleImage::kSize;
                    image.mipLevels = RippleImage::kLevels;
                    image.initialData = slopes.data();
                    image.debugName = "wave ripples";
                    try { draw->ripples = device->CreateTexture(image); }
                    catch (...) { draw->ripples = nullptr; }          // (then the waves are smooth)
                }
                const WaterBed& bed = *rt.bed;
                const int columns = std::max(bed.columns, 1), rows = std::max(bed.rows, 1);
                std::vector<PackedVector::XMHALF2> texels(static_cast<size_t>(columns) * rows, PackedVector::XMHALF2(WaterBed::kDeep, 1.0f));
                if (!bed.depth.empty())
                    for (int r = 0; r < rows; ++r)
                        for (int c = 0; c < columns; ++c)
                        {
                            const bool wet = c + 1 < columns && r + 1 < rows && bed.wet[static_cast<size_t>(r) * (columns - 1) + c] != 0;
                            texels[static_cast<size_t>(r) * columns + c] = PackedVector::XMHALF2(std::clamp(bed.depth[static_cast<size_t>(r) * columns + c], -1000.0f, 1000.0f), wet ? 1.0f : 0.0f);
                        }
                RHI::TextureDesc desc;
                desc.type = RHI::TextureType::Texture2D;
                desc.format = RHI::TextureFormat::RG16_FLOAT;
                desc.width = static_cast<uint32_t>(columns);
                desc.height = static_cast<uint32_t>(rows);
                desc.mipLevels = 1;
                desc.initialData = texels.data();
                desc.debugName = "water bed";
                try { draw->image = device->CreateTexture(desc); }
                catch (...) { draw->image = nullptr; }                // (then it is drawn flat, as without waves)
                rt.draw = std::move(draw);
            }
            if (rt.draw->grid.Empty() || rt.draw->shortest != rt.waves.Shortest())
            {
                rt.draw->grid = WaveGrid(*rt.bed, rt.waves.Shortest());
                rt.draw->shortest = rt.waves.Shortest();
            }
        }
    }

    WaveDraw WavesGpu::DrawFor(const WaterWavesComponent& waves, const XMFLOAT3& eye)
    {
        const WaterWavesRuntime& rt = waves.runtime;
        const WaterBed& bed = *rt.bed;
        const WaveGrid& grid = rt.draw->grid;
        WaveDraw draw;
        draw.bed = rt.draw->image.get();
        draw.ripples = rt.draw->ripples.get();
        WaterWavesConstants& c = draw.constants;
        for (int i = 0; i < WaveSet::kTrains; ++i)
        {
            const WaveSet::Train& t = rt.waves.Trains()[i];
            c.trains[i] = { t.kx, t.kz, t.up, rt.now[i] };
            c.shapes[i] = { t.k, t.across, XM_2PI / t.k, 0.0f };
            const float presses = t.across / t.k;
            c.squeeze[i] = { presses * t.kx * t.kx, presses * t.kz * t.kz, presses * t.kx * t.kz, t.across * t.k };
        }
        c.eye = eye;
        c.level = bed.level;
        c.corner = { grid.Left(), grid.Front() };
        c.spacing = grid.Spacing();
        c.firstRange = grid.FirstRange();
        c.last = { static_cast<float>(grid.Columns()), static_cast<float>(grid.Rows()) };
        c.levels = static_cast<float>(grid.Levels());
        c.highest = std::max(rt.waves.Highest(), 1.0e-3f);
        c.bed = { bed.x0, bed.z0, 1.0f / bed.step, bed.open ? 1.0f : 0.0f };
        // the ripples begin where the waves end, and go their way
        const float turn = XMConvertToRadians(90.0f - waves.settings.direction);
        c.wind = { std::cos(turn), std::sin(turn) };
        c.ripples = std::max(std::min(rt.waves.Shortest() * 0.7f, 2.0f), 0.1f);
        // so far there are six points to the shortest of the four long trains (a cell is a 32nd of its distance at most, WaveGrid::FirstRange)
        c.longUntil = XM_2PI / rt.waves.Trains()[3].k / 6.0f * (grid.FirstRange() / (2.0f * grid.Spacing()));
        return draw;
    }
}
