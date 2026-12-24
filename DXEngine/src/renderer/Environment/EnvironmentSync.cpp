#include "dxpch.h"
#include "SceneEnvironmentSync.h"
#include "EnvironmentMap.h"
#include "renderer/Renderer.h"
#include "scene/Scene.h"
#include "core/BusyWork.h"
#include "core/LoadProgress.h"
#include <algorithm>
#include <chrono>

namespace DXEngine
{
    struct EnvironmentSync::Job
    {
        Environment::BuiltSky built;
        EnvironmentMap::Prepared prepared;
    };

    void EnvironmentSync::Show(const Job& job, Renderer& renderer)
    {
        std::shared_ptr<EnvironmentMap> map;
        if (job.built.ok())
            if (auto device = renderer.GetDevice())
                map = EnvironmentMap::Upload(*device, job.prepared, job.built.name);

        renderer.SetEnvironmentMap(map);       // a failure shows no sky rather than the previous scene's
        const float light = map ? job.built.skyLightUp : 0.0f;
        // A sky of quite another brightness (more than twice, or less than half) is another place or hour, not the sun moving on: no eye has to
        // get used to it. It arrives some time after its scene, which is why the scene's own cut is not enough.
        const float ratio = std::max(light, 1e-4f) / std::max(m_SkyLightUp, 1e-4f);
        if (ratio > 2.0f || ratio < 0.5f) renderer.RestartExposure();
        m_SkyLightUp = light;
        m_StatusIsError = !map;
        if (map)
            m_Status = job.built.name + ": " + std::to_string(map->GetPrefilterMipCount()) + " roughness levels";
        else
            m_Status = !job.built.error.empty() ? job.built.error : std::string("Could not build the environment (see the output log).");
    }

    void EnvironmentSync::Update(const Scene& scene, Renderer& renderer)
    {
        const SceneEnvironment& wanted = scene.GetEnvironment();
        const bool first = !m_HasApplied;

        // 1. a bake that has finished: upload it, unless the scene has moved on to another sky meanwhile
        if (m_Job.valid() && m_Job.wait_for(std::chrono::seconds(0)) == std::future_status::ready)
        {
            const std::shared_ptr<Job> job = m_Job.get();
            // a procedural sky is shown even when it is a step behind, so dragging the time of day previews live
            const bool live = wanted.sky == SceneEnvironment::Sky::Procedural && m_JobSky.sky == wanted.sky;
            if (live || wanted.SameSky(m_JobSky))
            {
                Show(*job, renderer);
                m_Sky = m_JobSky;
            }
        }

        // 2. the sky, only when it is not the one already shown (or on its way)
        if (first || !wanted.SameSky(m_Sky))
        {
            if (wanted.sky == SceneEnvironment::Sky::None)
            {
                renderer.SetEnvironmentMap(nullptr);
                m_Sky = wanted;
                m_SkyLightUp = 0.0f;
                m_Status = "No environment: the flat ambient colour lights the scene.";
                m_StatusIsError = false;
            }
            else if (!m_Job.valid())        // one bake at a time: a newer request starts when this one is done
            {
                const bool canBake = renderer.GetDevice() != nullptr;
                auto bake = [sky = wanted, canBake]
                {
                    auto job = std::make_shared<Job>();
                    job->built = Environment::BuildSky(sky);
                    EnvironmentQuality quality;
                    if (sky.sky == SceneEnvironment::Sky::Procedural)        // smooth gradients: a small prefilter is enough, and quick
                    {
                        quality.specularSize = 128;
                        quality.sampleCount = 64;
                    }
                    if (canBake && job->built.ok()) job->prepared = EnvironmentMap::Prepare(job->built.cube, quality);
                    return job;
                };
                if (first)                  // start-up: the first picture has its sky
                {
                    const LoadProgress::Scope loading("preparing the sky");
                    Show(*bake(), renderer);
                    m_Sky = wanted;
                }
                else
                {
                    m_JobSky = wanted;
                    // the loading bar shows it while the bake runs (the job holds the task and lets it go when it is done)
                    m_Job = std::async(std::launch::async, [bake, busy = BusyWork::Start("Updating the sky")]() mutable
                    {
                        auto job = bake();
                        busy.reset();
                        return job;
                    });
                }
            }
        }

        // 3. the lighting settings: free, applied at once
        if (first || wanted != m_Applied)
        {
            RenderEnvironment env = renderer.GetEnvironment();
            Environment::ApplyLighting(wanted, env);
            renderer.SetEnvironment(env);
            m_Applied = wanted;
        }
        m_HasApplied = true;
    }
}
