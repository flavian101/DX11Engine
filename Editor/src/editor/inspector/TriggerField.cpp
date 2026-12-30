#include "dxpch.h"
#include "TriggerField.h"
#include "EntityField.h"

namespace DXEngine
{
    Entity TriggerField::Of(Scene& scene, Uuid trigger) { return EntityField::Of(scene, trigger, LinkTo::Trigger); }

    void TriggerField::Draw(EditorContext& ctx, Uuid& trigger, const char* tooltip, const char* none, const char* label)
    {
        EntityField::Draw(ctx, label, trigger, LinkTo::Trigger, tooltip, none);
    }
}
