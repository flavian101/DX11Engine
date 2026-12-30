#include "dxpch.h"
#include "OpenNames.h"
#include "SceneFileController.h"
#include "project/LoadedNames.h"
#include "scene/SceneSerializer.h"
#include "scene/material/MaterialLibrary.h"
#include "scene/prefab/PrefabLibrary.h"

namespace DXEngine
{
    UndoHistory::Outcome OpenNames::Tell(RenamedFiles& renamed, const std::vector<Entity>& keep) const
    {
        UndoHistory::Outcome out;
        out.kept = keep;
        out.ok = true;
        if (renamed.Empty()) return out;
        if (loaded) ModelLoader::Rename(*loaded, renamed);
        LoadedNames::Change(ctx.models, ctx.scene, renamed);
        const std::unique_ptr<IAssetBridge> bridge = ctx.makeBridge ? ctx.makeBridge() : nullptr;
        if (bridge)
        {
            bridge->Materials().Renamed(renamed);                      // (first: reading the prefabs again reads their materials)
            bridge->Prefabs().Renamed(renamed, *bridge);
            if (history.IsActive()) out = history.Rename(ctx, *bridge, renamed, keep);
        }
        if (file) file->Renamed(renamed, written);
        ctx.sceneState = history.State();
        ctx.sceneAssets.LookAgain();
        return out;
    }
}
