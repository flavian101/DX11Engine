#pragma once
// ============================================================================
// Follow path: moves every entity with a PathFollowerComponent along its path (PathComponent) while the game runs. Where it is depends only on
// how long the game runs, not on the frame rate. The path may move itself (on a ship): what follows it goes along.
// ============================================================================
#include "scene/GameRuntime.h"
#include "scene/path/PathComponent.h"
#include <memory>

namespace DXEngine
{
    class PathLine;

    namespace GameSystems
    {
        std::unique_ptr<IGameSystem> MakePathsSystem();
    }

    namespace PathFollowing
    {
        // Seconds from one end of 'length' metres to the other, with getting going and coming to rest.
        float SecondsFor(const PathFollowerComponent& follower, float length);
        // Metres gone after 'seconds' of that way, and the other way round.
        float MetresAfter(const PathFollowerComponent& follower, float length, float seconds);
        float SecondsAt(const PathFollowerComponent& follower, float length, float metres);

        // Where on the line it is 'metres' from the beginning, with its place beside and above it, and the way it goes there (unit length).
        void PlaceOn(const PathFollowerComponent& follower, const PathLine& line, float metres, bool goesBack, DirectX::XMFLOAT3& at, DirectX::XMFLOAT3& direction);
    }
}
