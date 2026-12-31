#include "dxpch.h"
#include "RippleGpu.h"
#include "RHI/GraphicsDevice.h"
#include "scene/Scene.h"
#include "scene/water/WaterRipplesComponent.h"
#include <algorithm>

namespace DXEngine
{
    void RippleGpu::Update(Scene& scene, const std::shared_ptr<RHI::IGraphicsDevice>& device)
    {
        if (!device) return;
        std::vector<uint32_t> texels;
        for (const entt::entity id : scene.Registry().view<WaterRipplesComponent>())
        {
            WaterRipplesRuntime& rt = RuntimeOf<WaterRipplesComponent>(scene.Registry(), id);
            if (rt.draw && rt.draw->version == rt.version) continue;
            if (!rt.draw) rt.draw = std::make_shared<RippleDraw>();
            RippleDraw& draw = *rt.draw;
            const RippleField* field = rt.field.get();
            const uint32_t size = field ? static_cast<uint32_t>(field->Cells()) : 1u;
            if (field) field->Write(rt.between, texels);
            else texels.assign(1, 0u);

            // only the rows with something in them, now or before
            int first = 0, last = -1;
            const bool any = field && field->WrittenRows(first, last);
            const int from = !any ? draw.first : draw.last < draw.first ? first : std::min(first, draw.first);
            const int to = !any ? draw.last : std::max(last, draw.last);
            const bool fits = draw.slopes && draw.slopes->GetWidth() == size;
            const bool written = fits && (from > to || draw.slopes->UpdateRegion(texels.data() + static_cast<size_t>(from) * size, 0, from, size, to - from + 1));
            draw.first = any ? first : 0;
            draw.last = any ? last : -1;
            if (!written)
            {
                RHI::TextureDesc desc;
                desc.type = RHI::TextureType::Texture2D;
                desc.format = RHI::TextureFormat::RG16_FLOAT;
                desc.width = desc.height = size;
                desc.mipLevels = 1;
                desc.initialData = texels.data();
                desc.debugName = "water ripples";
                try { draw.slopes = device->CreateTexture(desc); }
                catch (...) { draw.slopes = nullptr; }            // (unbound it reads as 0: still water)
            }
            draw.constants = field ? WaterRipplesConstants{ field->Left(), field->Front(), 1.0f / field->Width(), static_cast<float>(size) } : WaterRipplesConstants{};
            draw.version = rt.version;
            ++draw.uploads;
        }
    }
}
