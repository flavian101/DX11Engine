#pragma once
#include <DirectXMath.h>
#include <cstdint>
#include <unordered_map>
#include <vector>

namespace DXEngine
{
    // ==================================================================
    // MotionHistory: where the objects of a view were in the picture before, and in which pose. TemporalPass has to know it for what MOVED (the
    // rest follows from the camera). One per view that is drawn with temporal anti-aliasing: two views need not be drawn equally often.
    // ==================================================================
    class MotionHistory
    {
    public:
        struct Previous
        {
            DirectX::XMFLOAT4X4 world;
            const std::vector<DirectX::XMFLOAT4X4>* bones = nullptr;    // null = it has no pose, or had none
        };

        // Before the objects of a picture are noted
        void BeginFrame();
        // 'entity' is drawn at 'world' (with 'bones', or null). True when it was drawn in the picture before and has moved since: 'previous'
        // says from where; its bones stay valid until the next BeginFrame.
        bool Note(uint32_t entity, const DirectX::XMFLOAT4X4& world, const std::vector<DirectX::XMFLOAT4X4>* bones, Previous& previous);
        // Nothing was drawn before (a cut, another scene)
        void Clear() { m_Known.clear(); }
        size_t Size() const { return m_Known.size(); }

    private:
        struct Known
        {
            DirectX::XMFLOAT4X4 world;
            std::vector<DirectX::XMFLOAT4X4> bones, previousBones;
            uint64_t frame = 0;                      // the last picture it was drawn in
        };
        std::unordered_map<uint32_t, Known> m_Known;
        uint64_t m_Frame = 1;
    };
}
