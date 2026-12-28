#pragma once
// ============================================================================
// ViewportIcons: the icons that show where the things without a mesh are (lights, cameras, particle emitters, triggers), drawn over the viewport
// the way Unreal's sprite components and Unity's gizmo icons are: a constant size on screen, tinted by what they are (a light by its
// colour), faded with distance, the selected ones in the selection's colour, and clickable: a click on an icon selects its entity
// (ViewportPanel asks HitTest before it picks meshes).
//
// Reusable: it reads a scene and a camera, knows nothing of modes or panels. Collect is pure (testable); Draw only paints.
// ============================================================================
#include "EditorIcons.h"
#include "scene/Scene.h"
#include <DirectXMath.h>
#include <vector>

namespace DXEngine
{
    class EditorSelection;

    struct ViewportIconSettings
    {
        bool  lights = true;
        bool  cameras = true;
        bool  particles = true;
        bool  triggers = true;
        bool  paths = true;
        bool  sounds = true;
        float size = 28.0f;              // pixels (times the UI scale)
        float maxDistance = 250.0f;      // metres: beyond it an icon is not drawn
        float fadeFrom = 0.6f;           // of maxDistance: from there it fades out
    };

    struct ViewportIcon
    {
        Entity  entity;
        Icon    icon = Icon::Entity;
        ImU32   colour = 0;              // with the fade in its alpha
        ImVec2  centre{ 0.0f, 0.0f };    // screen pixels (the image's rect included)
        float   size = 0.0f;
        float   distance = 0.0f;         // from the camera, metres
        bool    selected = false;
        bool    pickable = true;         // false: locked (EditorFlags), drawn but not clicked
    };

    namespace ViewportIcons
    {
        // The icons in view, far to near (the order they are drawn in, so the nearest is on top). The picture is at (x, y), w x h pixels.
        std::vector<ViewportIcon> Collect(Scene& scene, const DirectX::XMFLOAT4X4& view, const DirectX::XMFLOAT4X4& projection,
                                          const DirectX::XMFLOAT3& eye, float x, float y, float w, float h,
                                          const ViewportIconSettings& settings, const EditorSelection& selection, ImU32 selectedColour);

        // The entity of the nearest icon under 'mouse' (invalid when none).
        Entity HitTest(const std::vector<ViewportIcon>& icons, ImVec2 mouse);

        void Draw(ImDrawList* list, const std::vector<ViewportIcon>& icons);
    }
}
