#pragma once
#include "Scene.h"
#include <DirectXMath.h>
#include <cstdint>
#include <vector>

namespace DXEngine
{
    // ==================================================================
    // ViewRange: what a ViewRangeComponent leaves out of the picture. The renderer cannot tell that a mountain hides a whole valley: it
    // draws what is in the view's volume. Whoever builds the scene can, and says from how near a place can be seen (Unreal's cull distance
    // volumes and HLOD layers, Godot's visibility ranges, Unity's LOD Group "culled").
    //
    //     view.SetHidden(ViewRange::HiddenFrom(scene, camera->GetPositionFloat3()));      // each frame of the game, world matrices current
    //
    // Game.exe and the editor's Play do that; while a scene is edited all of it is drawn. A scene without the component costs one lookup.
    // ==================================================================
    namespace ViewRange
    {
        // Is 'eye' further from the centre of the entity's range than it can be seen? False without the component.
        bool IsBeyond(Entity e, const DirectX::XMFLOAT3& eye);

        // Every entity out of its range, and all below it, as RenderView::SetHidden takes them. Empty (no allocation) when there is none.
        std::vector<uint32_t> HiddenFrom(Scene& scene, const DirectX::XMFLOAT3& eye);
    }
}
