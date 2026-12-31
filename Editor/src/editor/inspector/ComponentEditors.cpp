#include "dxpch.h"
#include "editor/inspector/ComponentEditor.h"
#include <algorithm>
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
        case ComponentCategory::Physics:   return "Physics";
        case ComponentCategory::Gameplay:  return "Gameplay";
        case ComponentCategory::Screen:    return "Screen";
        case ComponentCategory::Sound:     return "Sound";
        }
        return "";
    }

    ComponentEditors ComponentEditors::Default()
    {
        ComponentEditors editors;
        editors.Add(MakeTransformEditor());
        editors.Add(MakeUnloadedEditor());
        editors.Add(MakeMeshRendererEditor());
        editors.Add(MakeSkyboxEditor());
        editors.Add(MakeLightEditor());
        editors.Add(MakeReflectionProbeEditor());
        editors.Add(MakeParticleEmitterEditor());
        editors.Add(MakeAnimatorEditor());
        editors.Add(MakeAnimationStatesEditor());
        editors.Add(MakeAnimationEventsEditor());
        editors.Add(MakeRootMotionEditor());
        editors.Add(MakeSkinnedMeshEditor());
        editors.Add(MakeKeyframesEditor());
        editors.Add(MakeTerrainEditor());
        editors.Add(MakeCliffsEditor());
        for (auto& water : MakeWaterEditors()) editors.Add(std::move(water));
        for (auto& waves : MakeWaterWavesEditors()) editors.Add(std::move(waves));
        for (auto& ripples : MakeWaterRipplesEditors()) editors.Add(std::move(ripples));
        for (auto& path : MakePathEditors()) editors.Add(std::move(path));
        editors.Add(MakeRockEditor());
        editors.Add(MakeScatterEditor());
        editors.Add(MakeCameraEditor());
        editors.Add(MakeColliderEditor());
        editors.Add(MakeRigidBodyEditor());
        editors.Add(MakeTriggerEditor());
        editors.Add(MakeContactEventsEditor());
        editors.Add(MakeSceneDoorEditor());
        for (auto& screen : MakeScreenEditors()) editors.Add(std::move(screen));
        for (auto& sound : MakeSoundEditors()) editors.Add(std::move(sound));
        for (auto& gameplay : MakeGameplayEditors()) editors.Add(std::move(gameplay));
        editors.AddDescribed();
        return editors;
    }

    void ComponentEditors::AddDescribed()
    {
        const std::vector<ComponentType>& types = ComponentRegistry::Get().All();
        for (; m_Seen < types.size(); ++m_Seen)
        {
            const ComponentType& type = types[m_Seen];
            if (!type.description || std::ranges::any_of(m_Editors, [&](const auto& editor) { return editor->Component() == type.id; })) continue;
            m_Editors.push_back(MakeDescribedEditor(type));
        }
    }

    IComponentEditor* ComponentEditors::Find(const char* name) const
    {
        for (const auto& editor : m_Editors)
            if (std::strcmp(editor->Name(), name) == 0) return editor.get();
        return nullptr;
    }
}
