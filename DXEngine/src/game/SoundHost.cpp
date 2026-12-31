#include "dxpch.h"
#include "SoundHost.h"
#include "camera/Camera.h"
#include "physics/Triggers.h"
#include "physics/TriggerComponent.h"
#include "scene/Components.h"
#include <algorithm>
#include <cmath>
#include <set>

namespace DXEngine
{
    using namespace DirectX;

    namespace
    {
        constexpr float kSound = 343.0f;                 // metres a second
        constexpr size_t kAtOnce = 4;                    // of one Sound: a quick step does not cut off the one before
        constexpr uint32_t kKept = 8;                    // voices that the sounds of the world leave to music, menus and voices
        constexpr float kLate = 0.3f;                    // seconds a footstep may wait for its file; later it is wrong
        constexpr float kOpen = 20000.0f;                // Hz

        bool GoesOn(SoundGroup group) { return group == SoundGroup::Music || group == SoundGroup::Menus; }

        bool Within(const ColliderComponent& shape, const XMFLOAT4X4& into, const XMFLOAT3& point)
        {
            XMFLOAT3 p;
            XMStoreFloat3(&p, XMVector3TransformCoord(XMLoadFloat3(&point), XMLoadFloat4x4(&into)));
            p = { p.x - shape.offset.x, p.y - shape.offset.y, p.z - shape.offset.z };
            if (shape.shape == ColliderShape::Box) return std::fabs(p.x) <= 0.5f * shape.size.x && std::fabs(p.y) <= 0.5f * shape.size.y && std::fabs(p.z) <= 0.5f * shape.size.z;
            if (shape.shape == ColliderShape::Capsule)
            {
                const float half = std::max(0.5f * shape.height - shape.radius, 0.0f);
                p.y -= std::clamp(p.y, -half, half);
            }
            return p.x * p.x + p.y * p.y + p.z * p.z <= shape.radius * shape.radius;
        }

        float SizeOf(const ColliderComponent& s, const XMMATRIX& world)
        {
            const float scale = std::fabs(XMVectorGetX(XMMatrixDeterminant(world)));
            return scale * (s.shape == ColliderShape::Box ? s.size.x * s.size.y * s.size.z : 4.0f * s.radius * s.radius * std::max(s.radius, s.height));
        }
    }

    SoundEar SoundEar::Of(const Camera& camera) { return { camera.GetPositionFloat3(), camera.GetScreenRight(), camera.GetForwardVector() }; }

    Entity SoundHost::TriggerOf(Scene& scene, Entity entity, Uuid named)
    {
        Entity e = named ? scene.FindByUuid(named) : entity;
        return e.IsValid() && e.Has<TriggerComponent>() ? e : Entity();
    }

    // ---------------------------------------------------------------- one hearing begins, all of them end
    // True when that is settled: it is on its way, or never will be (its file cannot be read). False: its file is not there yet.
    bool SoundHost::Begin(State& state, const SoundComponent& s)
    {
        if (s.files.empty()) return true;
        Playing p;
        if (state.music)
            for (auto it = m_Music.begin(); it != m_Music.end(); ++it)
                if (std::find(s.files.begin(), s.files.end(), it->name) != s.files.end())       // it was heard in the scene before: it goes on
                {
                    state.playing.push_back(std::move(*it));
                    m_Music.erase(it);
                    return true;
                }
        size_t which = 0;
        if (s.files.size() > 1)
        {
            const size_t choices = s.files.size() - (state.last < s.files.size() ? 1 : 0);
            which = std::min(static_cast<size_t>(Random(0.0f, static_cast<float>(choices))), choices - 1);
            if (state.last < s.files.size() && which >= state.last) ++which;
        }
        p.file = Engine().Library().Get(s.files[which]);
        if (p.file->GetState() == SoundFile::State::Loading) return false;
        state.last = which;
        if (p.file->GetState() == SoundFile::State::Failed) return true;
        p.name = s.files[which];
        p.volume = (1.0f - Random(0.0f, std::clamp(s.volumeVaries, 0.0f, 1.0f))) * state.loud;
        p.at = state.asked;
        p.pitch = std::exp2(Random(-1.0f, 1.0f) * std::clamp(s.pitchVaries, 0.0f, 1.0f));
        p.gapless = s.Gapless();
        size_t going = 0;
        for (const Playing& other : state.playing) going += !other.stopping;
        for (Playing& other : state.playing)
        {
            if (going < kAtOnce) break;
            if (other.stopping) continue;
            other.stopping = true;
            Engine().Mixer().Stop(other.voice, 0.05f);
            --going;
        }
        state.playing.push_back(std::move(p));
        return true;
    }

    void SoundHost::End(State& state, float fadeOut)
    {
        for (Playing& p : state.playing)
        {
            if (p.stopping) continue;
            p.stopping = true;
            if (p.voice) Engine().Mixer().Stop(p.voice, fadeOut);
        }
    }

    // ---------------------------------------------------------------- when
    void SoundHost::When(Scene& scene, Entity entity, SoundComponent& s, State& state, float seconds)
    {
        SoundRuntime& rt = entity.Runtime<SoundComponent>();
        const bool asked = std::exchange(rt.asked, 0) > 0;
        state.music = s.group == SoundGroup::Music && !s.inWorld && s.Gapless();
        if (!s.on)
        {
            End(state, s.fadeOut);
            state.begun = false;
            state.inside = false;
            state.due = state.wait = -1.0f;
            return;
        }
        bool want = true, start = false;
        switch (s.plays)
        {
        case SoundPlays::FromTheStart: start = !state.begun; break;
        case SoundPlays::WhenAsked:
            start = asked;
            want = state.begun || asked;
            if (asked) { state.loud = std::clamp(rt.loud, 0.0f, 1.0f); state.asked = rt.at; }
            break;
        case SoundPlays::InTrigger:
        {
            const Entity trigger = TriggerOf(scene, entity, s.trigger);
            const bool inside = trigger.IsValid() && Triggers::Occupied(scene, scene.GetUuid(trigger));
            if (s.once && state.inside && !inside) state.spent = true;
            want = inside && !state.spent;
            start = want && !state.inside;
            state.inside = inside;
            break;
        }
        }
        state.begun |= start;
        size_t going = 0;
        for (const Playing& p : state.playing) going += !p.stopping;

        if (s.repeats)
        {
            if (!want)
            {
                state.due = state.wait = -1.0f;
                if (s.Gapless()) End(state, s.fadeOut);
            }
            else if (s.Gapless()) { if (going == 0) state.due = 1.0e9f; }
            else if (start && going == 0) state.due = 1.0e9f;
            else if (going == 0 && state.due < 0.0f)
            {
                if (state.wait < 0.0f) state.wait = Random(s.pauseLeast, std::max(s.pauseMost, s.pauseLeast));
                else if ((state.wait -= seconds) <= 0.0f) { state.wait = -1.0f; state.due = 1.0e9f; }
            }
        }
        else if (start) state.due = s.plays == SoundPlays::WhenAsked ? kLate : 1.0e9f;

        if (state.due < 0.0f) return;
        if (Begin(state, s)) state.due = -1.0f;
        else if ((state.due -= std::max(seconds, 0.001f)) < 0.0f) state.due = -1.0f;
    }

    // ---------------------------------------------------------------- how loud, from where
    void SoundHost::Place(Entity entity, const SoundComponent& s, State& state, const SoundEar& ear, const SoundFrame& frame, float seconds)
    {
        // What of it reaches the ear from one place, and through which ear
        struct Heard { VoiceSettings v; float gain; bool within = true, stillWithin = true; };
        const float full = std::clamp(s.volume, 0.0f, SoundComponent::kLoudest) * mix.Of(s.group) * (GoesOn(s.group) ? 1.0f : 1.0f - std::clamp(frame.cover, 0.0f, 1.0f));
        const bool world = s.inWorld && entity.Has<TransformComponent>();
        const auto shutOut = [&](Heard& h, float& cutoff) { h.gain *= 1.0f - m_ShutOut; cutoff *= std::pow(0.05f, m_ShutOut); };
        const auto from = [&](const XMFLOAT3& at)
        {
            Heard h{ {}, full };
            const XMVECTOR way = XMLoadFloat3(&at) - XMLoadFloat3(&ear.at);
            const float distance = XMVectorGetX(XMVector3Length(way));
            const float nearest = std::max(s.nearest, 0.01f), farthest = std::max(s.farthest, nearest + 0.01f);
            const float part = std::clamp((distance - nearest) / (farthest - nearest), 0.0f, 1.0f);
            h.within = distance < farthest;
            h.stillWithin = distance < farthest * 1.05f;
            if (distance > nearest) h.gain *= nearest / distance * (1.0f - part * part);

            // ---- left or right: from the middle when it is all around, never quite gone from the other ear
            const XMVECTOR to = distance > 1.0e-4f ? way / distance : XMVectorZero();
            const float close = std::clamp(distance / nearest, 0.0f, 1.0f);
            const float side = XMVectorGetX(XMVector3Dot(XMLoadFloat3(&ear.right), to)) * close * 0.9f;
            const float angle = (std::clamp(side, -1.0f, 1.0f) + 1.0f) * XM_PIDIV4;
            const float left = std::cos(angle) * 0.6f, right = std::sin(angle) * 0.6f;                 // (of its left and its right together)
            h.v.toLeft[0] = h.v.toLeft[1] = left;
            h.v.toRight[0] = h.v.toRight[1] = right;

            // ---- duller: far away, behind the head, behind a wall, outside
            float cutoff = kOpen * std::pow(0.25f, part);
            cutoff *= 1.0f + (0.55f - 1.0f) * std::max(-XMVectorGetX(XMVector3Dot(XMLoadFloat3(&ear.forward), to)), 0.0f) * close;
            if (s.walls)
            {
                const float behind = std::clamp(entity.Runtime<SoundComponent>().behind, 0.0f, 1.0f);
                h.gain *= 1.0f - 0.45f * behind;
                cutoff *= std::pow(0.06f, behind);
            }
            if (m_ShutOut > 0.0f && m_SpaceHasShape && !Within(m_SpaceShape, m_IntoSpace, at)) shutOut(h, cutoff);
            h.v.cutoff = cutoff < kOpen * 0.95f ? std::max(cutoff, 150.0f) : 0.0f;
            h.v.echo = 0.6f + part;
            return h;
        };

        Heard here{ {}, full };
        if (world)
        {
            const XMFLOAT4X4& m = entity.Get<TransformComponent>().world;
            const XMFLOAT3 at{ m._41, m._42, m._43 };
            here = from(at);

            // ---- it comes or goes
            float doppler = 1.0f;
            if (s.doppler > 0.0f && state.known && m_EarKnown && seconds > 1.0e-4f)
            {
                const float before = XMVectorGetX(XMVector3Length(XMLoadFloat3(&state.at) - XMLoadFloat3(&m_Ear)));
                const float nearer = (before - XMVectorGetX(XMVector3Length(XMLoadFloat3(&at) - XMLoadFloat3(&ear.at)))) / seconds;
                if (std::fabs(nearer) < 150.0f) doppler = std::pow(kSound / (kSound - nearer), s.doppler);    // (further than that it was put there)
            }
            if (seconds > 0.0f) state.pitch += (doppler - state.pitch) * (1.0f - std::exp(-seconds * 10.0f));
            state.at = at;
            state.known = true;
        }
        else
        {
            if (s.group == SoundGroup::Effects || s.group == SoundGroup::Voices) here.v.echo = 0.5f;
            if (s.group == SoundGroup::Ambience && m_ShutOut > 0.0f && m_SpaceHasShape)
            {
                float cutoff = kOpen;
                shutOut(here, cutoff);
                here.v.cutoff = cutoff < kOpen * 0.95f ? std::max(cutoff, 150.0f) : 0.0f;
            }
            state.pitch = 1.0f;
        }
        const bool held = !GoesOn(s.group) && (frame.held || frame.game <= 0.0f);                  // (nor before a new scene is seen: it begins with the picture)

        SoundMixer& mixer = Engine().Mixer();
        std::erase_if(state.playing, [&](Playing& p)
        {
            const double length = p.file->Format().Seconds();
            const bool own = world && p.at.has_value();                                                 // (where it struck, not where that went since)
            const Heard h = own ? from(*p.at) : here;
            VoiceSettings v = h.v;
            v.held = held;
            v.pitch = std::clamp(p.pitch * s.pitch * (own ? 1.0f : state.pitch), 0.05f, 8.0f);
            if (!p.fresh) p.time += static_cast<double>(seconds) * v.pitch;
            if (p.voice && !mixer.IsPlaying(p.voice)) return true;                                     // its end
            if (!p.voice && (p.stopping || (!p.gapless && length > 0.0 && p.time >= length))) return true;

            const float loud = h.gain * p.volume;
            for (float* side : { v.toLeft, v.toRight }) { side[0] *= loud; side[1] *= loud; }
            p.loud = h.within ? loud : 0.0f;
            if (p.voice)
            {
                if (h.stillWithin || p.stopping) { mixer.Set(p.voice, v); return false; }
                mixer.Stop(p.voice, 0.2f);                                                              // out of hearing: only its time goes on
                p.voice = 0;
                return false;
            }
            if (h.within && (!world || mixer.PlayingCount() + kKept < SoundMixer::kVoices))
                p.voice = mixer.Start(p.file, p.gapless, p.time, v, p.fresh || p.time < s.fadeIn ? s.fadeIn : 0.25f);
            p.fresh = false;
            return false;
        });
    }

    // ---------------------------------------------------------------- the place the ear is in: the smallest one, when there are several
    void SoundHost::HearSpace(Scene& scene, const SoundEar& ear, float seconds)
    {
        const SoundSpaceComponent* best = nullptr;
        float smallest = INFINITY;
        for (auto [id, space] : scene.Registry().view<SoundSpaceComponent>().each())
        {
            const Entity trigger = TriggerOf(scene, scene.Wrap(id), space.trigger);
            if (!trigger.IsValid())
            {
                if (!space.trigger && !best) { best = &space; m_SpaceHasShape = false; }
                continue;
            }
            const ColliderComponent shape = Entity(trigger).Get<TriggerComponent>().AsCollider();
            const XMMATRIX world = Entity(trigger).Has<TransformComponent>() ? XMLoadFloat4x4(&Entity(trigger).Get<TransformComponent>().world) : XMMatrixIdentity();
            const float size = SizeOf(shape, world);
            if (!(size > 0.0f) || size >= smallest) continue;
            XMFLOAT4X4 into;
            XMStoreFloat4x4(&into, XMMatrixInverse(nullptr, world));
            if (!Within(shape, into, ear.at)) continue;
            best = &space;
            smallest = size;
            m_SpaceHasShape = true;
            m_SpaceShape = shape;
            m_IntoSpace = into;
        }
        if (best) m_SpaceFade = best->fade;
        const float share = m_SpaceFade > 0.0f ? 1.0f - std::exp(-3.0f * seconds / m_SpaceFade) : 1.0f;
        m_Echo.amount += ((best ? best->echo : 0.0f) - m_Echo.amount) * share;
        m_ShutOut += ((best ? best->shutsOut : 0.0f) - m_ShutOut) * share;
        if (!best && m_ShutOut < 0.001f) m_ShutOut = 0.0f;
        if (!best && m_Echo.amount < 0.001f) m_Echo.amount = 0.0f;
        if (best) { m_Echo.seconds = best->seconds; m_Echo.dull = best->dull; }
    }

    // ----------------------------------------------------------------
    void SoundHost::Update(Scene& scene, const SoundEar& ear, const SoundFrame& frame)
    {
        auto view = scene.Registry().view<SoundComponent>();
        if (view.empty() && m_States.empty() && m_Music.empty() && m_Listening.empty() && !m_Engine && !SoundEngine::Exists()) return;
        SoundEngine& engine = Engine();
        scene.Registry().ctx().insert_or_assign(ear);
        ++m_Frame;
        HearSpace(scene, ear, frame.real);
        engine.Mixer().SetEcho(m_Echo);
        for (auto [id, sound] : view.each())
        {
            const auto [place, fresh] = m_States.try_emplace(id);
            State& state = place->second;
            if (fresh) for (const std::string& file : sound.files) engine.Library().Get(file);          // on their way, before the first is asked for
            state.seen = m_Frame;
            const float seconds = GoesOn(sound.group) ? frame.real : frame.held ? 0.0f : std::max(frame.game, 0.0f);
            const Entity entity = scene.Wrap(id);
            When(scene, entity, sound, state, seconds);
            Place(entity, sound, state, ear, frame, seconds);
        }
        // what is no more: what it began dies away
        for (auto it = m_States.begin(); it != m_States.end();)
        {
            if (it->second.seen == m_Frame) { ++it; continue; }
            End(it->second, 0.2f);
            it = m_States.erase(it);
        }
        if (!m_Music.empty() && (m_MusicWaits -= frame.real) <= 0.0f)
        {
            for (const Playing& p : m_Music) engine.Mixer().Stop(p.voice, 1.5f);
            m_Music.clear();
        }
        m_Ear = ear.at;
        m_EarKnown = true;
        HearFile();
        engine.Update(frame.real);
    }

    void SoundHost::SceneChanged(Scene& scene)
    {
        if (!m_Engine && !SoundEngine::Exists()) return;
        std::set<std::string> used;
        for (auto& [id, state] : m_States)
        {
            if (state.music)
                std::erase_if(state.playing, [&](Playing& p)
                {
                    if (p.stopping || !p.voice) return false;
                    m_Music.push_back(std::move(p));
                    return true;
                });
            End(state, 0.6f);
        }
        m_States.clear();
        m_MusicWaits = 0.5f;
        m_EarKnown = false;
        for (auto [id, sound] : scene.Registry().view<SoundComponent>().each()) used.insert(sound.files.begin(), sound.files.end());
        Engine().Library().RetainOnly(used);
        for (const std::string& name : used) Engine().Library().Get(name);
    }

    void SoundHost::Reset()
    {
        const bool there = m_Engine || SoundEngine::Exists();
        if (there)
        {
            for (auto& [id, state] : m_States) End(state, 0.1f);
            for (const Playing& p : m_Music) Engine().Mixer().Stop(p.voice, 0.1f);
            if (m_ListenVoice) Engine().Mixer().Stop(m_ListenVoice, 0.05f);
            Engine().Mixer().SetEcho({});
            Engine().Library().RetainOnly({});
        }
        m_States.clear();
        m_Music.clear();
        m_EarKnown = false;
        m_Echo = {};
        m_ShutOut = 0.0f;
        m_Listening.clear();
        m_ListenVoice = 0;
        m_ListenFile = nullptr;
    }

    void SoundHost::Idle(float seconds)
    {
        if (!m_Engine && !SoundEngine::Exists()) return;
        HearFile();
        Engine().Mixer().SetEcho({});
        Engine().Update(seconds);
    }

    // ---------------------------------------------------------------- one file by itself
    void SoundHost::Listen(const std::string& file)
    {
        if (m_ListenVoice) Engine().Mixer().Stop(m_ListenVoice, 0.05f);
        m_ListenVoice = 0;
        m_ListenFile = nullptr;
        m_Listening = file;
        m_ListenAs = {};
        if (file.empty()) return;
        Engine().Library().Refresh();
        m_ListenFile = Engine().Library().Get(file);
    }

    bool SoundHost::IsSilent()
    {
        if (!m_Engine && !SoundEngine::Exists()) return true;
        if (Engine().Mixer().PlayingCount() > 0) return false;
        Engine().Mixer().SetEcho({});                    // (what came to its end is let go of here)
        return true;
    }

    void SoundHost::ListenAs(float volume, float pitch)
    {
        m_ListenAs.toLeft[0] = m_ListenAs.toRight[1] = volume;
        m_ListenAs.pitch = pitch;
        if (m_ListenVoice) Engine().Mixer().Set(m_ListenVoice, m_ListenAs);
    }

    void SoundHost::HearFile()
    {
        if (m_Listening.empty() || !m_ListenFile || m_ListenFile->GetState() == SoundFile::State::Loading) return;
        if (!m_ListenVoice)
        {
            m_ListenVoice = Engine().Mixer().Start(m_ListenFile, false, 0.0, m_ListenAs);
            if (m_ListenVoice) return;
        }
        else if (Engine().Mixer().IsPlaying(m_ListenVoice)) return;
        m_Listening.clear();                             // its end, or it cannot be read (the log says why)
        m_ListenVoice = 0;
        m_ListenFile = nullptr;
    }

    size_t SoundHost::HeardCount() const { size_t n = 0; for (const auto& [id, state] : m_States) for (const Playing& p : state.playing) n += p.voice != 0; return n; }
    size_t SoundHost::SilentCount() const { size_t n = 0; for (const auto& [id, state] : m_States) for (const Playing& p : state.playing) n += p.voice == 0; return n; }

    float SoundHost::LoudnessOf(entt::entity sound) const
    {
        const auto it = m_States.find(sound);
        float loud = 0.0f;
        if (it != m_States.end()) for (const Playing& p : it->second.playing) if (!p.stopping) loud = std::max(loud, p.loud);
        return loud;
    }
}
