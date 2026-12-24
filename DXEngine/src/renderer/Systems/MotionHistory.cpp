#include "dxpch.h"
#include "MotionHistory.h"
#include <cstring>

namespace DXEngine
{
    void MotionHistory::BeginFrame()
    {
        ++m_Frame;
        if (m_Frame % 128 == 0)                      // what has not been drawn for a while (gone, or out of view)
            std::erase_if(m_Known, [this](const auto& k) { return k.second.frame + 64 < m_Frame; });
    }

    bool MotionHistory::Note(uint32_t entity, const DirectX::XMFLOAT4X4& world, const std::vector<DirectX::XMFLOAT4X4>* bones, Previous& previous)
    {
        const auto [place, fresh] = m_Known.try_emplace(entity);
        Known& k = place->second;
        const bool before = !fresh && k.frame + 1 == m_Frame;
        const bool posed = bones && !bones->empty();
        const auto differ = [](const std::vector<DirectX::XMFLOAT4X4>& a, const std::vector<DirectX::XMFLOAT4X4>& b)
        {
            return a.size() != b.size() || std::memcmp(a.data(), b.data(), a.size() * sizeof(a[0])) != 0;
        };
        const bool newPose = posed ? differ(k.bones, *bones) : !k.bones.empty();
        const bool moved = before && (std::memcmp(&k.world, &world, sizeof(world)) != 0 || newPose);

        previous.world = k.world;
        previous.bones = nullptr;
        if (posed)
        {
            if (moved)
            {
                k.previousBones.swap(k.bones);
                previous.bones = k.previousBones.size() == bones->size() ? &k.previousBones : bones;     // (the pose only just began)
            }
            if (moved || newPose || fresh) k.bones = *bones;
        }
        else if (!k.bones.empty()) k.bones.clear();
        k.world = world;
        k.frame = m_Frame;
        return moved;
    }
}
