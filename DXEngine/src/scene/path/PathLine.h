#pragma once
#include "scene/path/PathComponent.h"
#include <DirectXMath.h>
#include <cstdint>
#include <memory>
#include <vector>

namespace DXEngine
{
    class Scene;
    class Entity;

    // ==================================================================
    // The line of a path as numbers: a chain of short straight pieces close to the curve through its points. Immutable, so worker threads
    // may read it.
    //
    // Seen from above the curve is a centripetal Catmull-Rom spline (no loops and no overshoot between points that lie at uneven
    // distances). Its height never goes above the higher or below the lower of two neighbouring points, so a road does not dip before a rise.
    // ==================================================================
    struct PathNode
    {
        DirectX::XMFLOAT3 at{};                          // world
        float half = 0.0f;                               // half its width here
        float along = 0.0f;                              // metres from the beginning
    };

    class PathLine
    {
    public:
        PathLine() = default;
        PathLine(const PathComponent& path, const DirectX::XMFLOAT4X4& world);

        const std::vector<PathNode>& Nodes() const { return m_Nodes; }           // of a closed path the last lies on the first
        const std::vector<uint32_t>& PointNodes() const { return m_PointNodes; } // which node each point of the path is
        bool Closed() const { return m_Closed; }
        bool Empty() const { return m_Nodes.empty(); }
        float Length() const { return m_Nodes.empty() ? 0.0f : m_Nodes.back().along; }

        struct Place { DirectX::XMFLOAT3 at{}; DirectX::XMFLOAT3 direction{ 0.0f, 0.0f, 1.0f }; float half = 0.0f; };
        // 'along' metres from the beginning. Past an end it is that end; a closed path goes round.
        Place At(float along) const;

        // The nearest place of the line, seen from above.
        struct Nearest { float distance = 0.0f; float along = 0.0f; float height = 0.0f; float half = 0.0f; };
        // False when there is none within 'reach' metres.
        bool Near(float x, float z, float reach, Nearest& out) const;
        // Metres from (x, z) to the edge of the path, seen from above: 0 on it. 'inside': the area a closed one goes round counts as on it.
        // 'most': no further than this is looked (that is the answer then).
        float Distance(float x, float z, bool inside, float most = 1.0e9f) const;
        // Within the area a closed path goes round (seen from above). Never for an open one.
        bool Inside(float x, float z) const;

        // Half of its width where it is widest.
        float Widest() const { return m_Widest; }

        // What it was made from (Paths::HashOf).
        uint64_t Hash() const { return m_Hash; }

    private:
        // boxes round every few pieces, so that a far part of a long path is passed over at once
        static constexpr size_t kRun = 8;
        struct Run { float x0, z0, x1, z1, half; };
        std::vector<PathNode> m_Nodes;
        std::vector<uint32_t> m_PointNodes;
        std::vector<Run> m_Runs;
        bool m_Closed = false;
        float m_Widest = 0.0f;
        uint64_t m_Hash = 0;
    };

    namespace Paths
    {
        uint64_t HashOf(const PathComponent& path, const DirectX::XMFLOAT4X4& world);
        // The line of the path 'e' has, in the world (made again when it changed). Null when it has none. World matrices must be current.
        std::shared_ptr<const PathLine> LineOf(Entity e);

        // The points, put on the ground as it is there ('over' metres above it). Points over no ground stay. False when nothing moved.
        // World matrices must be current.
        bool LayOnGround(Scene& scene, Entity e, float over = 0.0f);
        // The same line from the other end.
        void Reverse(PathComponent& path);
    }
}
