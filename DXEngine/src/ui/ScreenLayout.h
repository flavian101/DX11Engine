#pragma once
// ============================================================================
// ScreenLayout: where on the picture everything with a Screen rect is, in the order it is drawn. No device.
// ============================================================================
#include "scene/Scene.h"
#include <DirectXMath.h>
#include <unordered_set>
#include <vector>

namespace DXEngine
{
    struct ScreenElement
    {
        entt::entity entity = entt::null;
        float x0 = 0, y0 = 0, x1 = 0, y1 = 0;                    // pixels of the picture, y down
        float opacity = 1.0f;                                    // its own, times that of all it is in
        DirectX::XMFLOAT3 tint{ 1.0f, 1.0f, 1.0f };              // of the button it is in (or is)
        entt::entity button = entt::null, menu = entt::null;     // the nearest it is in (or is)
    };

    namespace ScreenLayout
    {
        // Pixels to a unit: the picture is 1080 units high, and a narrow one at least 1440 wide.
        float Scale(float width, float height);

        struct Options
        {
            // The game runs: what is seen goes by GameScreen. Otherwise (the editor) everything that is there from the start is, and what comes later only
            // when 'chosen' has it, something in it or something it is in.
            bool playing = true;
            const std::unordered_set<entt::entity>* chosen = nullptr;
        };
        // Only what is seen at all (visible, opacity above 0).
        std::vector<ScreenElement> Place(Scene& scene, float width, float height, const Options& options);
        // Whose going in lets it be seen: its Trigger, else the one on the object itself. None: it is seen from the start.
        Uuid TriggerOf(Scene& scene, Entity entity);
        // It is not there all the time: it waits for something, goes again, or is a menu that has to be opened.
        bool ComesLater(Scene& scene, Entity entity);
        // What is not seen, too: where 'entity' is, for the editor. False: it has no Screen rect.
        bool RectOf(Scene& scene, Entity entity, float width, float height, ScreenElement& out);
    }
}
