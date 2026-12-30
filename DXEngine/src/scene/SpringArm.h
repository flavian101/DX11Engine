#pragma once
#include "Scene.h"
#include <DirectXMath.h>

namespace DXEngine
{
    // Where a SpringArmComponent holds its camera. (What it does in a game, held back by what is solid and trailing behind: GameSystems::StepSpringArm.)
    namespace SpringArm
    {
        // The camera child an arm holds: its first child with a CameraComponent. Invalid when there is none.
        Entity CameraOf(Scene& scene, Entity arm);

        // How far from the arm the camera is with nothing in the way.
        float Reach(const SpringArmComponent& arm);

        // Puts the arm's camera at 'origin' + the arm's turn applied to the arm's offset and length, cut to 'distance' of it, and
        // returns where that is (world). The camera looks the way the arm looks.
        DirectX::XMFLOAT3 PlaceAt(Scene& scene, Entity arm, Entity camera, const DirectX::XMFLOAT3& origin, const SpringArmComponent& a, float distance);

        // Puts an arm's camera child where the arm holds it at rest (no collision, no lag): what the editor shows, and what a new
        // or edited arm starts from. False when the arm has no camera child.
        bool PlaceCamera(Scene& scene, Entity arm);
    }
}
