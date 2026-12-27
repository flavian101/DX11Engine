#pragma once
// ============================================================================
// TextureNeeds: how finely a view draws the pictures of what is in it, told to TextureStreaming.
//
// For every draw the extraction made: the nearest point of each thing says how many pixels a metre covers there, the mesh how many metres
// one repeat of its texture reaches (MeshResource::GetRepeatLength), the material how often it is repeated. The result is the level the
// graphics card would read, or a finer one, never a coarser one.
// ============================================================================
#include "renderer/Core/RenderTypes.h"
#include "SceneExtraction.h"
#include <unordered_map>

namespace DXEngine
{
    class TextureNeeds
    {
    public:
        // The most pixels one unit of texture coordinate covers in this draw. TextureStreaming::kWhole: it cannot be said.
        static float PixelsPerRepeat(const DrawItem& item, const std::vector<InstanceGPU>& instances, const ExtractionCamera& camera);

        void Tell(const BatchQueue& batches, const ExtractionCamera& camera);

    private:
        std::unordered_map<const Material*, float> m_Materials;      // (kept for its memory)
    };
}
