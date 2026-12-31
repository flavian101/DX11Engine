#include "dxpch.h"
#include "core/BusyWork.h"
#include "core/Log.h"
#include "ReflectionProbeSystem.h"
#include "../Cache/ResourceCache.h"
#include "../ShaderCache.h"
#include "RHI/GraphicsDevice.h"
#include "camera/Camera.h"
#include "scene/ReflectionProbeComponent.h"
#include "scene/Scene.h"
#include "scene/ViewVolume.h"
#include <DirectXCollision.h>
#include <algorithm>
#include <cmath>
#include <unordered_set>

namespace DXEngine
{
    using namespace DirectX;

    namespace
    {
        constexpr float kSettled = 0.3f;                 // seconds without a change before pictures are taken again
        constexpr float kLongestWait = 10.0f;            // for what is being loaded; then they are taken all the same
        constexpr float kNearest = 0.05f;
        constexpr int   kLightWidth = 9;                 // texels of a row of m_Light: the SH coefficients

        bool Same(const XMFLOAT3& a, const XMFLOAT3& b)
        {
            return std::fabs(a.x - b.x) < 0.001f && std::fabs(a.y - b.y) < 0.001f && std::fabs(a.z - b.z) < 0.001f;
        }

        XMFLOAT3 PlaceOf(const XMFLOAT4X4& world) { return { world._41, world._42, world._43 }; }
    }

    bool ReflectionProbeSystem::Initialize(RenderServices& services)
    {
        m_Services = &services;
        m_Probes = services.resources->GetOrCreateStructuredBuffer("Scene.ReflectionProbes", sizeof(ReflectionProbeGPU), kMaxProbes);
        m_FilterConstants = services.resources->GetOrCreateConstantBuffer("ReflectionProbe.Filter", sizeof(ProbeFilterConstants));
        return m_Probes && m_FilterConstants;
    }

    void ReflectionProbeSystem::Release()
    {
        m_Slots.clear();
        m_TooMany.clear();
        m_Work = {};
        m_Taken.reset();
        m_Cubes.reset();
        m_Light.reset();
        m_Layers = 0;
        m_Requested = m_Newer = false;
        m_Failed = false;
        m_WaitsSince = -1.0f;
    }

    void ReflectionProbeSystem::Shutdown()
    {
        Release();
        m_Probes.reset();
        m_FilterConstants.reset();
        m_Services = nullptr;
        m_Scene = nullptr;
    }

    // ------------------------------------------------------------------ the sums
    void ReflectionProbeSystem::AimAt(Camera& camera, int face, const XMFLOAT3& at, float farthest)
    {
        // The camera looks down -z when it is not turned; a side of a cube is laid out as seen from inside, left-handed (up is -v), which is
        // how this camera sees the world. Of the two upright ones the top of the picture is -z (looking up) and +z (looking down).
        static const XMFLOAT3 kTurn[6] = { { 0, -XM_PIDIV2, 0 }, { 0, XM_PIDIV2, 0 }, { XM_PIDIV2, XM_PI, 0 }, { -XM_PIDIV2, XM_PI, 0 }, { 0, XM_PI, 0 }, { 0, 0, 0 } };
        camera.SetProjectionParams(XM_PIDIV2, 1.0f, kNearest, std::max(farthest, 1.0f));
        camera.SetPosition(at);
        camera.SetRotation(kTurn[std::clamp(face, 0, 5)]);
    }

    bool ReflectionProbeSystem::Pack(const ReflectionProbeComponent& probe, const XMFLOAT4X4& world, int layer, ReflectionProbeGPU& out)
    {
        const XMMATRIX w = XMLoadFloat4x4(&world);
        const float size[3] = { probe.size.x, probe.size.y, probe.size.z };
        XMFLOAT4* axes[3] = { &out.axisX, &out.axisY, &out.axisZ };
        for (int i = 0; i < 3; ++i)
        {
            const float scale = XMVectorGetX(XMVector3Length(w.r[i]));
            const float half = 0.5f * std::fabs(size[i]) * scale;
            if (!(half > 0.0001f) || !std::isfinite(half)) return false;
            XMStoreFloat4(axes[i], XMVectorSetW(XMVectorScale(w.r[i], 1.0f / scale), half));
        }
        const XMVECTOR centre = XMVector3TransformCoord(XMLoadFloat3(&probe.offset), w);
        XMStoreFloat4(&out.centre, XMVectorSetW(centre, 1.0f / std::max(probe.blendDistance, 0.001f)));

        // where the pictures were taken from, along the box's axes from its middle
        const XMVECTOR from = XMVectorSubtract(w.r[3], centre);
        out.takenFrom = { XMVectorGetX(XMVector3Dot(from, XMLoadFloat4(&out.axisX))), XMVectorGetX(XMVector3Dot(from, XMLoadFloat4(&out.axisY))),
                          XMVectorGetX(XMVector3Dot(from, XMLoadFloat4(&out.axisZ))), probe.boxProjection ? 1.0f : 0.0f };
        out.what = { static_cast<float>(layer), std::max(probe.intensity, 0.0f), probe.lightsPlace ? 1.0f : 0.0f, 0.0f };
        return true;
    }

    std::vector<uint32_t> ReflectionProbeSystem::WhatMoves(Scene& scene)
    {
        std::vector<uint32_t> moving;
        std::unordered_set<uint32_t> seen;
        const auto add = [&](auto&& self, Entity e) -> void
        {
            if (!seen.insert(static_cast<uint32_t>(e.Id())).second) return;
            moving.push_back(static_cast<uint32_t>(e.Id()));
            for (Entity child = scene.FirstChild(e); child; child = scene.NextSibling(child)) self(self, child);
        };
        entt::registry& registry = scene.Registry();
        for (const entt::entity id : registry.view<CharacterControllerComponent>()) add(add, scene.Wrap(id));
        for (const entt::entity id : registry.view<RotatorComponent>()) add(add, scene.Wrap(id));
        for (const auto [id, animator] : registry.view<AnimatorComponent>().each()) if (animator.playing) add(add, scene.Wrap(id));
        // (a Mover that waits for a Trigger is a door: most of the time it is shut, and belongs in the picture)
        for (const auto [id, mover] : registry.view<MoverComponent>().each()) if (!mover.trigger) add(add, scene.Wrap(id));
        for (const auto [id, follower] : registry.view<PathFollowerComponent>().each()) if (!follower.trigger && follower.path) add(add, scene.Wrap(id));
        return moving;
    }

    // ------------------------------------------------------------------ which probes there are
    bool ReflectionProbeSystem::Match(const Frame& frame)
    {
        Scene& scene = *frame.scene;
        entt::registry& registry = scene.Registry();
        const auto view = registry.view<ReflectionProbeComponent, TransformComponent>();
        if (view.begin() == view.end())
        {
            if (m_Scene == &scene || !m_Slots.empty()) Release();
            m_Scene = &scene;
            m_Sky = frame.sky;
            return false;
        }
        if (m_Scene != &scene) { m_Scene = &scene; m_Requested = true; m_Work = {}; }
        if (m_Sky != frame.sky) { m_Sky = frame.sky; m_Newer = true; }

        std::vector<bool> there(m_Slots.size(), false);
        std::vector<Entity> fresh;
        for (const entt::entity id : view)
        {
            Entity e = scene.Wrap(id);
            const Uuid uuid = scene.GetUuid(e);
            const auto found = std::find_if(m_Slots.begin(), m_Slots.end(), [&](const Slot& s) { return s.id == uuid; });
            if (found == m_Slots.end()) { fresh.push_back(e); continue; }
            const int index = static_cast<int>(found - m_Slots.begin());
            there[index] = true;
            found->always = e.Get<ReflectionProbeComponent>().update == ProbeUpdate::Always;
            const XMFLOAT3 place = PlaceOf(e.Get<TransformComponent>().world);
            if (Same(place, found->place)) continue;
            found->place = place;
            // One that takes them always does so as it goes, in its turn: wanted again with every step it would never let another one have a turn.
            if (found->always && found->captured) continue;
            found->changedAt = frame.time;
            found->wanted = true;
            // (one with no pictures yet that is carried about goes on, too: it might never stand still)
            if (m_Work.slot == index && found->captured) m_Work = {};
        }
        for (size_t i = 0; i < there.size(); ++i)
            if (!there[i] && m_Slots[i].id)
            {
                m_Slots[i] = {};
                if (m_Work.slot == static_cast<int>(i)) m_Work = {};
            }

        if (std::none_of(there.begin(), there.end(), [](bool t) { return t; })) m_WaitsSince = -1.0f;      // another scene: it waits for its own models

        m_TooMany.clear();
        for (Entity e : fresh)
        {
            auto free = std::find_if(m_Slots.begin(), m_Slots.end(), [](const Slot& s) { return !s.id; });
            if (free == m_Slots.end())
            {
                if (m_Slots.size() >= kMaxProbes) { m_TooMany.push_back(scene.GetUuid(e)); continue; }
                free = m_Slots.insert(m_Slots.end(), Slot{});
            }
            *free = {};
            free->id = scene.GetUuid(e);
            free->place = PlaceOf(e.Get<TransformComponent>().world);
            free->changedAt = frame.time;
            free->always = e.Get<ReflectionProbeComponent>().update == ProbeUpdate::Always;
        }

        if (m_Requested)
        {
            m_Requested = false;
            for (Slot& s : m_Slots) { s.wanted = true; s.changedAt = frame.time; }
            m_Work = {};
        }
        // Something came by itself. Pictures under way are finished first: under a sky that goes on and on there would never be any.
        if (m_Newer)
            for (size_t i = 0; i < m_Slots.size(); ++i)
            {
                m_Slots[i].wanted = true;
                m_Slots[i].again = m_Work.slot == static_cast<int>(i);
            }
        m_Newer = false;
        TakeLackingAgain();
        return true;
    }

    // Another place that had no pictures yet was black in some that were taken. Once none is left without, those are taken once more.
    void ReflectionProbeSystem::TakeLackingAgain()
    {
        if (std::any_of(m_Slots.begin(), m_Slots.end(), IsEmpty)) return;
        for (Slot& s : m_Slots)
            if (s.lacking) { s.lacking = false; s.wanted = true; }
    }

    ReflectionProbeState ReflectionProbeSystem::StateOf(Uuid id) const
    {
        if (std::find(m_TooMany.begin(), m_TooMany.end(), id) != m_TooMany.end()) return ReflectionProbeState::TooMany;
        for (size_t i = 0; i < m_Slots.size(); ++i)
        {
            if (!id || m_Slots[i].id != id) continue;
            if (m_Work.slot == static_cast<int>(i) && m_Slots[i].wanted) return ReflectionProbeState::Capturing;
            if (m_Slots[i].wanted) return ReflectionProbeState::Waiting;
            return m_Slots[i].captured ? ReflectionProbeState::Ready : ReflectionProbeState::Unknown;      // (they could not be taken)
        }
        return ReflectionProbeState::Unknown;
    }

    uint32_t ReflectionProbeSystem::Pending() const
    {
        return static_cast<uint32_t>(std::count_if(m_Slots.begin(), m_Slots.end(), [](const Slot& s) { return s.id && s.wanted; }));
    }

    // ------------------------------------------------------------------ the textures
    bool ReflectionProbeSystem::Prepare(uint32_t slots)
    {
        const uint32_t layers = slots + 1;
        if (m_Cubes && m_Taken && m_Light && layers <= m_Layers) return true;
        if (m_Failed)
        {
            // Those there is no room for do nothing, and the sky is in their box; the others go on.
            for (size_t i = 0; i < m_Slots.size(); ++i)
            {
                if (m_Cubes && i + 1 < m_Layers) continue;
                m_Slots[i].wanted = m_Slots[i].again = m_Slots[i].lacking = false;
                if (m_Work.slot == static_cast<int>(i)) m_Work = {};
            }
            TakeLackingAgain();
            return m_Cubes && m_Taken && m_Light;
        }
        uint32_t room = 4;                               // (a cube is about 4 MB)
        while (room < layers) room *= 2;
        room = std::min(room, kMaxProbes + 1);

        RHI::TextureDesc cubes;
        cubes.type = RHI::TextureType::TextureCube;
        cubes.format = RHI::TextureFormat::RGBA16_FLOAT;
        cubes.width = cubes.height = kFaceSize;
        cubes.isRenderTarget = true;
        RHI::TextureDesc taken = cubes;
        taken.width = taken.height = kPictureSize;
        cubes.mipLevels = kMips;
        cubes.arraySize = room;
        cubes.debugName = "ReflectionProbes.Cubes";
        taken.mipLevels = 10;                            // all of them: the blur reads the coarse ones
        taken.generateMips = true;
        taken.debugName = "ReflectionProbes.Taken";
        RHI::TextureDesc light;
        light.format = RHI::TextureFormat::RGBA32_FLOAT;
        light.width = kLightWidth;
        light.height = kMaxProbes + 1;
        light.isRenderTarget = true;
        light.debugName = "ReflectionProbes.Light";
        try
        {
            RHI::IGraphicsDevice& device = *m_Services->device;
            std::shared_ptr<RHI::ITexture> bigger = device.CreateTexture(cubes);
            if (!m_Taken) m_Taken = device.CreateTexture(taken);
            if (!m_Light) m_Light = device.CreateTexture(light);
            if (m_Cubes)                                 // what there is moves over
            {
                const std::shared_ptr<RHI::ICommandBuffer> cmd = device.CreateCommandBuffer();
                cmd->Begin();
                for (uint32_t slice = 0; slice < m_Layers * 6; ++slice)
                    for (uint32_t mip = 0; mip < kMips; ++mip) cmd->CopyTextureSlice(m_Cubes.get(), mip, slice, bigger.get(), mip, slice);
                cmd->End();
                device.Submit(cmd.get());
            }
            m_Cubes = std::move(bigger);
            m_Layers = room;
        }
        catch (const std::exception& e)
        {
            m_Failed = true;                             // (the next call sorts out who has a layer)
            Log::Warning("Renderer", std::string("Reflection probes: no room for their pictures, the sky is reflected everywhere: ") + e.what());
            return false;
        }
        return true;
    }

    // ------------------------------------------------------------------ taking them
    bool ReflectionProbeSystem::PickNext(const Frame& frame, bool patient)
    {
        const XMFLOAT3 eye = frame.eye ? frame.eye->GetPositionFloat3() : XMFLOAT3{};
        int best = -1;
        int bestRank = 0;
        float bestScore = 0.0f;
        for (size_t i = 0; i < m_Slots.size(); ++i)
        {
            const Slot& s = m_Slots[i];
            if (!s.id) continue;
            if (patient && s.wanted && s.captured && !s.always && std::fabs(frame.time - s.changedAt) < kSettled) continue;
            if (!s.wanted && !(patient && s.always && s.captured)) continue;
            // those with nothing to show first, the nearest of them; then wanted ones; then those that go on for ever: the oldest pictures first
            const int rank = !s.captured ? 0 : s.wanted ? 1 : 2;
            const float score = !s.captured ? std::hypot(s.place.x - eye.x, s.place.y - eye.y, s.place.z - eye.z) : s.takenAt;
            if (best >= 0 && (bestRank != rank ? bestRank < rank : score >= bestScore)) continue;
            best = static_cast<int>(i);
            bestRank = rank;
            bestScore = score;
        }
        if (best < 0) return false;
        m_Work = {};
        m_Work.slot = best;
        m_Work.at = m_Slots[best].place;
        m_Work.rounds = bestRank < 2 ? kRounds : 1;        // (one that goes on for ever adds a bounce to its own last pictures each time)
        m_Work.hidden = WhatMoves(*frame.scene);
        return true;
    }

    int ReflectionProbeSystem::LayerWhileDrawing(int slot) const
    {
        if (slot != m_Work.slot) return m_Slots[slot].captured ? slot + 1 : -1;
        if (m_Work.rounds == 1) return slot + 1;
        return m_Work.round == 0 ? -1 : 0;
    }

    bool ReflectionProbeSystem::TakePicture(const Frame& frame)
    {
        // A shader is still being made: something would be missing in the picture, for as long as it stays. The same one again in the next frame.
        ShaderCache& shaders = *m_Services->shaders;
        const uint64_t unanswered = shaders.Unanswered();
        for (const char* filter : { "ProbeBlur.ps.hlsl", "ProbeLight.ps.hlsl" }) shaders.GetPostProcessShader(filter);
        if (shaders.Unanswered() != unanswered) return false;

        Slot& slot = m_Slots[m_Work.slot];
        const auto camera = std::make_shared<Camera>();
        AimAt(*camera, m_Work.face, m_Work.at, frame.eye ? frame.eye->GetFarPlane() : 1000.0f);
        m_Drawing = true;
        RHI::ITexture* picture = frame.draw(camera, m_Work.hidden);
        m_Drawing = false;
        if (shaders.Unanswered() != unanswered) return false;
        if (!picture || picture->GetWidth() != kPictureSize || picture->GetHeight() != kPictureSize)
        {
            slot.wanted = false;                         // (it has been said why; not every frame again)
            m_Work = {};
            TakeLackingAgain();
            return false;
        }
        bool done = true;
        RHI::ICommandBuffer& cmd = *frame.cmd;
        cmd.Begin();
        cmd.CopyTextureSlice(picture, 0, 0, m_Taken.get(), 0, static_cast<uint32_t>(m_Work.face));
        if (++m_Work.face == 6)
        {
            const bool last = m_Work.round + 1 >= m_Work.rounds;
            const bool blurred = Blur(cmd, last ? m_Work.slot + 1 : 0);
            m_Work.face = 0;
            ++m_Work.round;
            if (!blurred)
            {
                slot.wanted = false;                     // what there was stays: older pictures, or the sky
                m_Work = {};
                TakeLackingAgain();
            }
            else if (last)
            {
                slot.captured = true;
                slot.wanted = slot.again || (!slot.always && !Same(slot.place, m_Work.at));
                slot.again = false;
                slot.takenAt = frame.time;
                slot.takenFrom = m_Work.at;
                slot.lacking = std::any_of(m_Slots.begin(), m_Slots.end(), IsEmpty);
                m_Work = {};
                TakeLackingAgain();
            }
            done = blurred;
        }
        cmd.End();
        m_Services->device->Submit(&cmd);
        return done;
    }

    bool ReflectionProbeSystem::Blur(RHI::ICommandBuffer& cmd, int layer)
    {
        ResourceCache& resources = *m_Services->resources;
        const std::shared_ptr<RHI::IPipeline> blur = resources.GetFullscreenPipeline(m_Services->shaders->GetPostProcessShader("ProbeBlur.ps.hlsl"));
        const std::shared_ptr<RHI::IPipeline> light = resources.GetFullscreenPipeline(m_Services->shaders->GetPostProcessShader("ProbeLight.ps.hlsl"));
        if (!blur || !light) return false;                   // a shader that does not compile: it has been said

        cmd.SetRenderTarget(nullptr, nullptr);
        for (const uint32_t slot : { SRV_ProbeCubes, SRV_ProbeLight, SRV_Probes })      // what is drawn into now is still bound from the pictures
            cmd.SetTexture(nullptr, slot, RHI::ShaderStage::Pixel);
        m_Taken->GenerateMips();

        const auto draw = [&](float x, float y, float width, float height, const ProbeFilterConstants& constants)
        {
            m_FilterConstants->Update(&constants, sizeof(constants), 0);
            RHI::ViewportDesc vp;
            vp.x = x; vp.y = y; vp.width = width; vp.height = height;
            vp.minDepth = 0.0f; vp.maxDepth = 1.0f;
            cmd.SetViewport(vp);
            cmd.Draw(3);
        };
        const auto bind = [&](RHI::IPipeline* pipeline)
        {
            cmd.SetPipeline(pipeline);
            cmd.SetConstantBuffer(m_FilterConstants.get(), CB_Post_Process, RHI::ShaderStage::Pixel);
            cmd.SetSampler(resources.GetLinearClampSampler(), 2, RHI::ShaderStage::Pixel);
            cmd.SetTexture(m_Taken.get(), SRV_PostSource, RHI::ShaderStage::Pixel);
        };

        bind(blur.get());
        for (int mip = 0; mip < kMips; ++mip)
        {
            const float size = static_cast<float>(std::max(kFaceSize >> mip, 1));
            for (int face = 0; face < 6; ++face)
            {
                cmd.SetRenderTargetSlice(m_Cubes.get(), static_cast<uint32_t>(mip), static_cast<uint32_t>(layer * 6 + face));
                draw(0.0f, 0.0f, size, size, { static_cast<float>(face), static_cast<float>(mip) / (kMips - 1), size, static_cast<float>(kPictureSize) });
            }
        }
        cmd.SetRenderTarget(m_Light.get(), nullptr);
        bind(light.get());
        draw(0.0f, static_cast<float>(layer), static_cast<float>(kLightWidth), 1.0f, { 0.0f, 0.0f, 0.0f, static_cast<float>(kPictureSize) });
        cmd.SetTexture(nullptr, SRV_PostSource, RHI::ShaderStage::Pixel);
        cmd.SetRenderTarget(nullptr, nullptr);
        return true;
    }

    void ReflectionProbeSystem::Update(const Frame& frame)
    {
        if (!m_Services || !frame.scene || !frame.cmd || !frame.draw || !Match(frame)) return;

        // What is being loaded will be in the pictures too: wait for it, and take them again when something arrived.
        // But not for ever: a game whose hour goes by makes one new sky after another.
        const bool busy = !BusyWork::Now().empty();
        if (!busy && m_WasBusy) m_Newer = true;
        m_WasBusy = busy;
        const bool wanted = std::any_of(m_Slots.begin(), m_Slots.end(), [](const Slot& s) { return s.id && s.wanted; });
        if (!wanted) m_WaitsSince = -1.0f;
        else if (m_WaitsSince < 0.0f || frame.time < m_WaitsSince) m_WaitsSince = frame.time;
        if (busy && wanted && frame.time - m_WaitsSince < kLongestWait) return;

        // A few at once while a place has none at all (it just appeared), else one a frame.
        int pictures = 1;
        for (const Slot& s : m_Slots) if (s.id && s.wanted && !s.captured) pictures = 3;
        if (!Prepare(static_cast<uint32_t>(m_Slots.size()))) return;
        for (; pictures > 0; --pictures)
        {
            if (m_Work.slot < 0 && !PickNext(frame, true)) return;
            TakePicture(frame);
        }
    }

    bool ReflectionProbeSystem::CaptureNow(const Frame& frame)
    {
        if (!m_Services || !frame.scene || !frame.cmd || !frame.draw) return false;
        if (!Match(frame)) return true;
        if (!Prepare(static_cast<uint32_t>(m_Slots.size()))) return false;
        for (Slot& s : m_Slots) if (s.id && s.captured && !Same(s.place, s.takenFrom)) s.wanted = true;
        bool all = true;
        while (m_Work.slot >= 0 || PickNext(frame, false)) all = TakePicture(frame) && all;
        return all;
    }

    // ------------------------------------------------------------------ for the shaders
    void ReflectionProbeSystem::Upload(FrameContext& ctx)
    {
        ctx.ibl.probeCount = 0;
        if (!ctx.scene.world || ctx.scene.world != m_Scene || !m_Cubes || !m_Light || !m_Probes || !ctx.camera) return;
        Scene& scene = *ctx.scene.world;

        XMFLOAT4X4 lens;
        XMStoreFloat4x4(&lens, ctx.camera->GetProjectionMatrix());
        const ViewVolume seen = ViewVolume::Of(lens).Moved(XMMatrixInverse(nullptr, ctx.camera->GetViewMatrix()));

        struct Found { ReflectionProbeGPU gpu; int priority; float volume; uint32_t slot; };
        std::vector<Found> found;
        for (size_t i = 0; i < m_Slots.size(); ++i)
        {
            const Slot& s = m_Slots[i];
            Entity e = s.id ? scene.FindByUuid(s.id) : Entity();
            const ReflectionProbeComponent* probe = e.TryGet<ReflectionProbeComponent>();
            const TransformComponent* transform = e.TryGet<TransformComponent>();
            if (!probe || !transform) continue;
            // Nothing to show yet: the sky, as before. (Not in the pictures of another one, if it will have some: the sky is not in a room.)
            if (!s.captured && !(m_Drawing && (s.wanted || m_Work.slot == static_cast<int>(i)))) continue;
            // The pictures are of where they were taken, until they are taken again.
            const int layer = m_Drawing ? LayerWhileDrawing(static_cast<int>(i)) : static_cast<int>(i) + 1;
            Found f{ {}, probe->priority, 0.0f, static_cast<uint32_t>(i) };
            if (!Pack(*probe, transform->world, layer, f.gpu)) continue;
            // Pictures lit by pictures: brighter than they are, they would grow with every round, without end.
            if (m_Drawing) f.gpu.what.y = std::min(f.gpu.what.y, 1.0f);
            f.volume = f.gpu.axisX.w * f.gpu.axisY.w * f.gpu.axisZ.w;
            const float wider = std::max(probe->blendDistance, 0.0f);
            const float reach = std::sqrt(f.gpu.axisX.w * f.gpu.axisX.w + f.gpu.axisY.w * f.gpu.axisY.w + f.gpu.axisZ.w * f.gpu.axisZ.w) + wider;
            if (seen.Contains(BoundingSphere({ f.gpu.centre.x, f.gpu.centre.y, f.gpu.centre.z }, reach)) == DISJOINT) continue;
            found.push_back(f);
        }
        if (found.empty()) return;
        std::sort(found.begin(), found.end(), [](const Found& a, const Found& b)
        {
            if (a.priority != b.priority) return a.priority > b.priority;
            return a.volume != b.volume ? a.volume < b.volume : a.slot < b.slot;
        });
        m_Packed.clear();
        for (const Found& f : found) m_Packed.push_back(f.gpu);
        if (!m_Probes->Update(m_Packed.data(), static_cast<uint32_t>(m_Packed.size() * sizeof(ReflectionProbeGPU)), 0)) return;
        ctx.ibl.probeCount = static_cast<uint32_t>(m_Packed.size());
        ctx.ibl.probeMips = kMips;
        ctx.ibl.probes = m_Probes.get();
        ctx.ibl.probeCubes = m_Cubes.get();
        ctx.ibl.probeLight = m_Light.get();
    }
}
