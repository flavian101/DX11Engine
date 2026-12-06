#include "dxpch.h"
#include "SceneEnvironmentSync.h"
#include "EnvironmentMap.h"
#include "renderer/Renderer.h"
#include "scene/Scene.h"

namespace DXEngine
{
    void EnvironmentSync::Update(const Scene& scene, Renderer& renderer)
    {
        const SceneEnvironment& wanted = scene.GetEnvironment();
        if (m_HasApplied && wanted == m_Applied) return;

        // 1. the sky, only when it is not the one already shown
        if (!m_HasApplied || !wanted.SameSky(m_Applied))
        {
            if (wanted.sky == SceneEnvironment::Sky::None)
            {
                renderer.SetEnvironmentMap(nullptr);
                m_SkyLightUp = 0.0f;
                m_Status = "No environment: the flat ambient colour lights the scene.";
                m_StatusIsError = false;
            }
            else
            {
                const Environment::BuiltSky built = Environment::BuildSky(wanted);
                std::shared_ptr<EnvironmentMap> map;
                if (built.ok())
                {
                    auto device = renderer.GetDevice();
                    if (device) map = EnvironmentMap::Bake(*device, built.cube, built.name);
                }

                renderer.SetEnvironmentMap(map);       // a failure shows no sky rather than the previous scene's
                m_SkyLightUp = map ? built.skyLightUp : 0.0f;
                if (map)
                {
                    m_Status = built.name + ": " + std::to_string(map->GetPrefilterMipCount()) + " roughness levels";
                    m_StatusIsError = false;
                }
                else
                {
                    m_Status = !built.error.empty() ? built.error : std::string("Could not build the environment (see the output log).");
                    m_StatusIsError = true;
                }
            }
        }

        // 2. the lighting settings: free, applied at once
        RenderEnvironment env = renderer.GetEnvironment();
        Environment::ApplyLighting(wanted, env);
        renderer.SetEnvironment(env);

        // Remembered even when the sky failed: a missing file is reported once, not retried every frame.
        m_Applied = wanted;
        m_HasApplied = true;
    }
}
