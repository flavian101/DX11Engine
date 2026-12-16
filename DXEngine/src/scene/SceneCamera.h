#pragma once
#include "scene/Scene.h"
#include <DirectXMath.h>
#include <array>

namespace DXEngine
{
    class Camera;

    // ==================================================================
    // SceneCamera: a CameraComponent seen as the renderer's Camera. The game (Game.exe) and the editor's Play look through the
    // scene's primary camera with these; the viewport draws a selected camera's view volume with FrustumCorners.
    //
    // A scene camera looks along its entity's +Z axis; the renderer's Camera looks along -Z turned by a pitch and a yaw (no roll),
    // so Apply converts. World matrices must be current (TransformSystem::Update). Pure arithmetic: no GPU.
    // ==================================================================
    namespace SceneCamera
    {
        // An entity with a CameraComponent marked primary (and a transform); when several are, the one created first; none = an
        // invalid entity. Which camera the GAME looks through is CameraDirector::Pick (priorities; primary is +1000 of it).
        Entity FindPrimary(Scene& scene);

        // The renderer Camera's rotation (pitch, yaw, roll = 0; radians) that looks along 'forward' (need not be unit length).
        DirectX::XMFLOAT3 RotationLookingAlong(const DirectX::XMFLOAT3& forward);

        // Puts 'camera' where the entity is, looking where it looks, with the component's lens. The aspect ratio is the camera's
        // own (it follows the window). False, and the camera untouched, when the entity has no camera or transform.
        bool Apply(Entity entity, Camera& camera);
        void Apply(const DirectX::XMFLOAT4X4& world, const CameraComponent& lens, Camera& camera);

        // The corners of the view volume in world space: the near rectangle, then the far one, each bottom-left, bottom-right,
        // top-right, top-left. The far plane is cut at 'farLimit' metres so that a gizmo stays a sensible size.
        std::array<DirectX::XMFLOAT3, 8> FrustumCorners(const DirectX::XMFLOAT4X4& world, const CameraComponent& lens, float aspect,
                                                        float farLimit = 1.0e9f);
    }
}
