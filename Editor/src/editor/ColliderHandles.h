#pragma once
// ============================================================================
// ColliderHandles: a box, sphere or capsule, a Collider's, a Trigger's or a Reflection probe's, shaped by hand in the viewport ("Edit shape" in its Inspector). A dot on every face:
// drag it and the face goes along, the opposite one stays (Alt: both go). A sphere and the sides of a capsule change their radius round the
// middle. While it is on it stands in for the gizmo; Esc, another selection or the button ends it.
// ============================================================================
#include "physics/ColliderComponent.h"
#include "scene/Scene.h"
#include <DirectXMath.h>
#include <vector>

struct ImDrawList;

namespace DXEngine
{
    struct EditorContext;
    struct ViewportInput;

    class ColliderHandles
    {
    public:
        enum class Of { Collider, Trigger, Probe };           // whose shape
        static bool CanShape(Entity e, Of of = Of::Collider); // it has a box, a sphere or a capsule
        bool IsOn(const EditorContext& ctx) const;            // for what is selected now
        bool IsOn(const EditorContext& ctx, Of of) const { return m_Of == of && IsOn(ctx); }
        void Toggle(EditorContext& ctx, Of of = Of::Collider);
        void End() { m_Entity = Entity(); m_Held = -1; }

        // Draws the dots and takes the mouse (the viewport calls it every frame it is on). True: it has the mouse, nothing else gets it.
        bool OnViewport(EditorContext& ctx, const ViewportInput& input, bool interactive);
        bool HandleKeys(EditorContext& ctx);                  // Esc

        // ---- the sums, by themselves
        struct Handle
        {
            DirectX::XMFLOAT3 at;                             // in the world
            DirectX::XMFLOAT3 outward;                        // in the world, one metre long
        };
        // Six: +x -x +y -y +z -z of the entity. 'world' is the entity's matrix.
        static std::vector<Handle> HandlesOf(const ColliderComponent& collider, const DirectX::XMFLOAT4X4& world);
        // 'start' with handle 'which' pulled 'metres' outward (negative: pushed in, down to a centimetre).
        static ColliderComponent Drag(const ColliderComponent& start, const DirectX::XMFLOAT4X4& world, int which, float metres, bool bothSides);
        // How far along the line (at, outward) the point nearest to the ray is. False: one looks straight along it.
        static bool Along(const DirectX::XMFLOAT3& at, const DirectX::XMFLOAT3& outward, const DirectX::XMFLOAT3& rayOrigin,
                          const DirectX::XMFLOAT3& rayDirection, float& metres);

    private:
        Entity m_Entity;
        Of m_Of = Of::Collider;
        int m_Held = -1;                                      // the handle being dragged
        Handle m_From{};                                      // as it was when the drag began
        float m_GrabbedAt = 0.0f;
        ColliderComponent m_Start;
    };
}
