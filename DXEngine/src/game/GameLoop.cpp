#include "dxpch.h"
#include "GameLoop.h"
#include "camera/Camera.h"
#include "core/CpuProfiler.h"
#include "game/SoundHost.h"
#include "platform/windows/Window.h"
#include "renderer/Environment/SceneEnvironmentSync.h"
#include "renderer/Renderer.h"
#include "resources/texture/TextureStreaming.h"
#include "scene/AnimationSystem.h"
#include "scene/GameRuntime.h"
#include "scene/ParticleSystem.h"
#include "scene/TransformSystem.h"
#include "scene/ViewRange.h"
#include "scene/rock/RockComponent.h"
#include "ui/ScreenDrawList.h"
#include <algorithm>

namespace DXEngine
{
    void GameLoop::OnEvent(Event& event)
    {
        m_Keys.OnEvent(event);
        m_Screen.OnEvent(event);
    }

    GameLoop::Outcome GameLoop::Play(Scene& scene, GameRuntime& game, const Host& host)
    {
        DX_CPU_SCOPE("Gameplay");
        m_Input = m_Keys.Read(host.window ? &host.window->GetInput() : nullptr);
        if (host.window)
        {
            const ScreenAsked asked = m_Screen.Update(scene, *host.window, m_Doors.HoldTheGame() ? 0.0f : m_Clock.Step(), m_Clock.Real(), !m_Doors.IsUnderWay());
            if (asked.quit) { m_Input = {}; return Outcome::Quit; }
            if (asked.scene) m_Doors.GoTo({ asked.scene->first, asked.scene->second });
        }
        StepDoors(scene, game, host);
        if (m_Screen.Paused() || m_Doors.HoldTheGame()) m_Clock.Hold();
        if (m_Doors.IsUnderWay() || m_Screen.HasTheInput()) m_Input = {};
        return game.Update(scene, m_Clock.Step()) ? Outcome::GoesOn : Outcome::Failed;
    }

    void GameLoop::Advance(Scene& scene, const Host& host)
    {
        // The gameplay wrote components; each of these derives from what the ones before it made.
        const float step = m_Clock.Step();
        const std::shared_ptr<RHI::IGraphicsDevice> device = host.renderer ? host.renderer->GetDevice() : nullptr;
        { DX_CPU_SCOPE("Animation"); AnimationSystem::Update(scene, step); }
        Environment::DriveCelestialLights(scene);                                              // the time of day -> the sun's and the moon's light
        { DX_CPU_SCOPE("Transforms"); TransformSystem::Update(scene); }                       // world matrices; the renderer does not make them
        { DX_CPU_SCOPE("World (seams, scatters, water)"); m_World.Update(scene, device, m_Clock.Now()); }
        { DX_CPU_SCOPE("Particles"); ParticleSystem::Update(scene, step); }                   // (they are born where their emitter is now)
        if (host.renderer) host.renderer->SetWorldTime(m_Clock.Now());                        // what moves in the shaders: with everything else
        if (host.sky && host.renderer) host.sky->Update(scene, *host.renderer);
    }

    void GameLoop::Show(Scene& scene, const Host& host, const Camera& camera)
    {
        // (a sound that is not held plays on through a hitch, so for it the frame was as long as it was)
        if (host.sounds) host.sounds->Update(scene, SoundEar::Of(camera), { m_Clock.Held() ? 0.0f : m_Clock.Real(), m_Clock.Real(), m_Screen.Paused(), m_Doors.Cover() });
        if (!host.renderer) return;
        RenderView& view = host.renderer->GetMainView();
        view.SetHidden(ViewRange::HiddenFrom(scene, camera.GetPositionFloat3()));              // places that are seen only from near
        if (host.window) ScreenHost::Show(scene, view, static_cast<float>(host.window->GetWidth()), static_cast<float>(host.window->GetHeight()));
        ShowCover(host);
    }

    void GameLoop::Reset()
    {
        m_Doors.Reset();
        m_Screen.Reset();
        m_Keys.Clear();
        m_Input = {};
        m_LoadingPicture.reset();
    }

    void GameLoop::StepDoors(Scene& scene, GameRuntime& game, const Host& host)
    {
        SceneChanger::Host doors;
        doors.bridge = host.bridge;
        doors.text = host.text;
        doors.log = host.log;
        doors.build = [&](Scene& loaded) { RockSystem::Update(loaded, host.renderer ? host.renderer->GetDevice() : nullptr); };
        doors.changed = [&]
        {
            if (host.changed) host.changed();
            TextureStreaming::Expect();
            ScreenDrawing::Prepare(scene);
            if (host.sounds) host.sounds->SceneChanged(scene);
            if (!host.renderer) return;
            host.renderer->CutViews();
            host.renderer->RequestReflectionProbes();
        };
        doors.settled = [&] { return !(host.sky && host.sky->IsBuilding()) && TextureStreaming::Settled() && (!host.renderer || host.renderer->ShadersReady()); };       // (its pictures are sharp when it is shown)
        m_Doors.Update(scene, game, m_Clock.Real(), doors);
    }

    void GameLoop::ShowCover(const Host& host)
    {
        // (it goes with the cover: the new scene fades in from under it)
        if (!m_Doors.IsUnderWay() && m_Doors.Cover() <= 0.0f) m_LoadingPicture.reset();
        else if (m_Doors.IsUnderWay() && !m_LoadingPicture) m_LoadingPicture = host.loadingPicture ? host.loadingPicture() : nullptr;
        if (!host.renderer) return;
        ScreenCover cover;
        cover.amount = m_Doors.Cover();
        std::copy_n(&m_Doors.Colour().x, 3, cover.colour);
        if (m_LoadingPicture) cover.picture = *m_LoadingPicture;
        host.renderer->GetMainView().SetCover(std::move(cover));
    }
}
