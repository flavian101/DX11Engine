#include "dxpch.h"
#include "editor/inspector/ComponentEditor.h"
#include <cstring>

namespace DXEngine
{
    const char* CategoryName(ComponentCategory category)
    {
        switch (category)
        {
        case ComponentCategory::General:   return "General";
        case ComponentCategory::Rendering: return "Rendering";
        case ComponentCategory::Lighting:  return "Lighting";
        case ComponentCategory::Effects:   return "Effects";
        case ComponentCategory::Animation: return "Animation";
        case ComponentCategory::World:     return "World";
        }
        return "";
    }

    ComponentEditors ComponentEditors::Default()
    {
        ComponentEditors editors;
        editors.Add(MakeTransformEditor());
        editors.Add(MakeMeshRendererEditor());
        editors.Add(MakeSkyboxEditor());
        editors.Add(MakeLightEditor());
        editors.Add(MakeParticleEmitterEditor());
        editors.Add(MakeAnimatorEditor());
        editors.Add(MakeSkinnedMeshEditor());
        editors.Add(MakeTerrainEditor());
        editors.Add(MakeFoliageEditor());
        for (auto& water : MakeWaterEditors()) editors.Add(std::move(water));
        return editors;
    }

    IComponentEditor* ComponentEditors::Find(const char* name) const
    {
        for (const auto& editor : m_Editors)
            if (std::strcmp(editor->Name(), name) == 0) return editor.get();
        return nullptr;
    }
}
