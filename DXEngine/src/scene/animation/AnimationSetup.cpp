#include "dxpch.h"
#include "AnimationSetup.h"
#include "AnimationPose.h"
#include <algorithm>
#include <cfloat>
#include <cctype>
#include <cmath>
#include <initializer_list>

namespace DXEngine
{
    namespace AnimationSetup
    {
        using namespace DirectX;

        namespace
        {
            // "Skeleton|7 Jump_LandLoop" -> { "jump", "land", "loop" }: words of letters; a capital after a small letter begins one
            std::vector<std::string> Words(const std::string& clip)
            {
                const size_t bar = clip.find_last_of("|:");
                std::vector<std::string> words;
                bool open = false;
                char last = 0;
                for (size_t i = bar == std::string::npos ? 0 : bar + 1; i < clip.size(); last = clip[i++])
                {
                    const unsigned char c = static_cast<unsigned char>(clip[i]);
                    if (!std::isalpha(c)) { open = false; continue; }
                    if (!open || (std::isupper(c) && std::islower(static_cast<unsigned char>(last)))) words.emplace_back();
                    open = true;
                    words.back() += static_cast<char>(std::tolower(c));
                }
                // words that say nothing about what it is
                std::erase_if(words, [](const std::string& w) { for (const char* n : { "anim", "animation", "action", "loop", "cycle", "inplace", "in", "place", "armature", "mixamo", "com", "rm" }) if (w == n) return true; return false; });
                return words;
            }

            // Where every bone is all through a clip, in metres and with up as up: 'steps' + 1 pictures of every bone
            std::vector<XMFLOAT3> PlacesOf(const AnimationClip& clip, const Skeleton& skeleton, FXMMATRIX toWorld, int steps)
            {
                const size_t bones = skeleton.GetBoneCount();
                Pose bind, pose;
                AnimationPose::BindPose(skeleton, bind);
                const AnimationPose::ClipBinding tracks = AnimationPose::Bind(clip, skeleton);
                std::vector<XMFLOAT3> at((steps + 1) * bones);
                std::vector<XMMATRIX> world;
                for (int k = 0; k <= steps; ++k)
                {
                    AnimationPose::Sample(clip, tracks, bind, clip.GetDurationSeconds() * k / steps, pose);
                    AnimationPose::ToModelMatrices(skeleton, pose, world);
                    for (size_t b = 0; b < bones; ++b)
                        XMStoreFloat3(&at[k * bones + b], XMVector3TransformNormal(XMVector3Transform(XMVectorZero(), world[b]), toWorld));
                }
                return at;
            }
        }

        std::string Readable(const std::string& clip)
        {
            const size_t bar = clip.find_last_of("|:");
            std::string out;
            bool space = false;
            for (size_t i = bar == std::string::npos ? 0 : bar + 1; i < clip.size(); ++i)
            {
                const unsigned char c = static_cast<unsigned char>(clip[i]);
                if (c == '_' || c == ' ' || c == '.' || c == '-') { space = !out.empty(); continue; }
                if (space) out += ' ';
                space = false;
                out += static_cast<char>(c);
            }
            // a number in front of the name is the artist's list, not its name
            const size_t letter = out.find_first_not_of("0123456789 ");
            return letter == std::string::npos ? out : out.substr(letter);
        }

        Character FindCharacter(const std::vector<std::shared_ptr<AnimationClip>>& clips)
        {
            // The clip that is called one of these, with as little else in its name as possible ("Walk" before "Walk_L"); of several alike the
            // first. Earlier words count more. A name with one of 'never' in it is something else ("Run_Jump" is no run).
            const auto find = [&](std::initializer_list<const char*> called, std::initializer_list<const char*> never)
            {
                int best = -1;
                size_t bestScore = 0;
                for (size_t i = 0; i < clips.size(); ++i)
                {
                    if (!clips[i]) continue;
                    const std::vector<std::string> words = Words(clips[i]->GetName());
                    const auto has = [&](const char* w) { return std::find(words.begin(), words.end(), w) != words.end(); };
                    if (std::any_of(never.begin(), never.end(), has)) continue;
                    size_t rank = 0;
                    for (const char* w : called) { if (has(w)) break; ++rank; }
                    if (rank == called.size()) continue;
                    const size_t score = words.size() * 100 + rank;
                    if (best < 0 || score < bestScore) { best = static_cast<int>(i); bestScore = score; }
                }
                return best;
            };
            Character c;
            c.idle = find({ "idle", "ilde", "stand", "standing", "breathing", "rest" }, { "walk", "run", "jump", "fall", "attack", "turn", "to" });
            c.walk = find({ "walk", "walking" }, { "run", "jump", "idle", "back", "backward", "backwards", "start", "stop", "turn", "to", "crouch", "strafe", "attack" });
            c.run  = find({ "run", "running", "gallop", "sprint", "jog", "jogging", "trot" }, { "walk", "jump", "idle", "back", "backward", "backwards", "start", "stop", "turn", "to", "strafe", "attack", "slide" });
            c.jump = find({ "jump", "jumping", "leap" }, { "land", "landing", "fall", "falling", "end", "down", "attack" });
            c.fall = find({ "fall", "falling", "airborne", "air" }, { "land", "landing", "attack", "death", "dead", "over", "back" });
            c.land = find({ "land", "landing" }, { "attack" });
            return c;
        }

        Ground GroundOf(const AnimationClip& clip, const Skeleton& skeleton, FXMMATRIX toWorld)
        {
            Ground out;
            const float duration = clip.GetDurationSeconds();
            const size_t bones = skeleton.GetBoneCount();
            if (!(duration > 0.0f) || !bones) return out;

            constexpr int kSteps = 60;
            const std::vector<XMFLOAT3> at = PlacesOf(clip, skeleton, toWorld, kSteps);

            // how far the body goes by itself: its bones on average, from the first picture to the last
            XMFLOAT2 moved{ 0.0f, 0.0f };
            float lowest = at[0].y, highest = at[0].y;
            for (const XMFLOAT3& p : at) { lowest = (std::min)(lowest, p.y); highest = (std::max)(highest, p.y); }
            for (size_t b = 0; b < bones; ++b)
            {
                moved.x += (at[kSteps * bones + b].x - at[b].x) / bones;
                moved.y += (at[kSteps * bones + b].z - at[b].z) / bones;
            }
            const float tall = highest - lowest;
            out.travels = std::sqrt(moved.x * moved.x + moved.y * moved.y);
            if (out.travels < tall * 0.1f) { out.travels = 0.0f; moved = { 0.0f, 0.0f }; }

            // What stays where the body is cannot be a foot that walks: a root bone on the floor between the feet, a shadow's or a camera's bone.
            std::vector<size_t> walking;
            lowest = highest;
            for (size_t b = 0; b < bones; ++b)
            {
                XMFLOAT3 lo{ FLT_MAX, FLT_MAX, FLT_MAX }, hi{ -FLT_MAX, -FLT_MAX, -FLT_MAX };
                for (int k = 0; k <= kSteps; ++k)
                {
                    const float part = static_cast<float>(k) / kSteps;
                    const XMFLOAT3 p{ at[k * bones + b].x - moved.x * part, at[k * bones + b].y, at[k * bones + b].z - moved.y * part };
                    lo = { (std::min)(lo.x, p.x), (std::min)(lo.y, p.y), (std::min)(lo.z, p.z) };
                    hi = { (std::max)(hi.x, p.x), (std::max)(hi.y, p.y), (std::max)(hi.z, p.z) };
                }
                if (std::sqrt((hi.x - lo.x) * (hi.x - lo.x) + (hi.z - lo.z) * (hi.z - lo.z)) < tall * 0.03f) continue;
                walking.push_back(b);
                lowest = (std::min)(lowest, lo.y);
            }
            if (walking.empty()) return out;

            // the lowest bone is a foot; while it is down it goes with the ground. (The middle one of all: a foot that lands or lifts is slower.)
            const float step = duration / kSteps;
            std::vector<float> speeds;
            for (int k = 0; k < kSteps; ++k)
            {
                size_t foot = walking.front();
                const auto height = [&](size_t b) { return at[k * bones + b].y + at[(k + 1) * bones + b].y; };
                for (const size_t b : walking) if (height(b) < height(foot)) foot = b;
                if (height(foot) * 0.5f > lowest + tall * 0.05f) continue;        // in the air
                const XMFLOAT3& p = at[k * bones + foot];
                const XMFLOAT3& q = at[(k + 1) * bones + foot];
                const float x = (q.x - p.x) / step - moved.x / duration, z = (q.z - p.z) / step - moved.y / duration;
                speeds.push_back(std::sqrt(x * x + z * z));
            }
            if (speeds.empty()) return out;
            std::nth_element(speeds.begin(), speeds.begin() + speeds.size() / 2, speeds.end());
            out.speed = speeds[speeds.size() / 2];
            return out;
        }

        std::vector<float> FootfallsOf(const AnimationClip& clip, const Skeleton& skeleton, FXMMATRIX toWorld, bool loop)
        {
            std::vector<float> falls;
            const float duration = clip.GetDurationSeconds();
            const size_t bones = skeleton.GetBoneCount();
            if (!(duration > 0.0f) || !bones) return falls;
            const int steps = std::clamp(static_cast<int>(duration * 60.0f), 30, 1200);
            const std::vector<XMFLOAT3> at = PlacesOf(clip, skeleton, toWorld, steps);

            std::vector<float> low(bones, FLT_MAX), high(bones, -FLT_MAX);
            float lowest = FLT_MAX, highest = -FLT_MAX;
            for (size_t i = 0; i < at.size(); ++i)
            {
                low[i % bones] = (std::min)(low[i % bones], at[i].y);
                high[i % bones] = (std::max)(high[i % bones], at[i].y);
                lowest = (std::min)(lowest, at[i].y);
                highest = (std::max)(highest, at[i].y);
            }
            const float tall = highest - lowest;
            // what is lifted, and how low the lowest of that comes: there is the ground (a bone that stays on it all the time is no foot)
            const auto lifted = [&](size_t b) { return high[b] - low[b] > tall * 0.03f; };
            float ground = FLT_MAX;
            for (size_t b = 0; b < bones; ++b) if (lifted(b)) ground = (std::min)(ground, low[b]);
            const auto comesDown = [&](size_t b) { return lifted(b) && low[b] <= ground + tall * 0.06f; };

            for (size_t b = 0; b < bones; ++b)
            {
                if (!comesDown(b)) continue;
                // of an ankle and its toes only the lowest: they come down one after the other, but it is one foot
                bool other = false;
                for (size_t o = 0; o < bones && !other; ++o)
                {
                    if (o == b || !comesDown(o) || low[o] > low[b] || (low[o] == low[b] && o > b)) continue;
                    const auto below = [&](size_t child, size_t parent)
                    {
                        for (int p = skeleton.GetBone(child).ParentIndex, k = 0; p >= 0 && k < 512; p = skeleton.GetBone(p).ParentIndex, ++k) if (p == static_cast<int>(parent)) return true;
                        return false;
                    };
                    other = below(o, b) || below(b, o);
                }
                if (other) continue;
                const float range = high[b] - low[b], down = low[b] + range * 0.12f, up = low[b] + range * 0.35f;
                const auto height = [&](int k) { return at[static_cast<size_t>(k) * bones + b].y; };
                bool inAir = height(0) > up;
                for (int round = loop ? 0 : 1; round < 2; ++round)       // (the first time round only finds out whether it begins in the air)
                    for (int k = 1; k <= steps; ++k)
                    {
                        if (height(k) > up) inAir = true;
                        else if (inAir && height(k) <= down)
                        {
                            inAir = false;
                            const float drop = height(k - 1) - height(k), part = drop > 0.0f ? std::clamp((down - height(k)) / drop, 0.0f, 1.0f) : 0.0f;
                            if (round) falls.push_back((static_cast<float>(k) - part) / static_cast<float>(steps));
                        }
                    }
            }
            std::sort(falls.begin(), falls.end());
            const float together = 0.05f / duration;
            for (size_t i = 1; i < falls.size(); )
                if (falls[i] - falls[i - 1] < together) falls.erase(falls.begin() + static_cast<ptrdiff_t>(i)); else ++i;
            if (loop && falls.size() > 1 && falls.front() + 1.0f - falls.back() < together) falls.pop_back();
            return falls;
        }

        AnimationStatesComponent ForCharacter(const std::vector<std::shared_ptr<AnimationClip>>& clips, const Character& found, const Skeleton* skeleton,
                                              FXMMATRIX toWorld, float walkSpeed, float runSpeed)
        {
            AnimationStatesComponent out;
            const auto name = [&](int clip) { return clips[clip]->GetName(); };
            const auto valid = [&](int clip) { return clip >= 0 && clip < static_cast<int>(clips.size()) && clips[clip]; };
            const auto place = [](AnimationState& s, float x, float y) { s.place = { x, y }; };
            const auto to = [&](const char* from, const char* where, float seconds, std::vector<AnimationCondition> conditions, AnimationMoment moment = AnimationMoment::Any)
            {
                AnimationTransition t;
                t.from = from; t.to = where; t.seconds = seconds; t.moment = moment;
                t.conditions = std::move(conditions);
                out.transitions.push_back(std::move(t));
            };

            // ---- on the ground: one state, blended by the speed
            struct Gait { int clip; float at; bool inStep; };
            std::vector<Gait> gaits;
            if (valid(found.idle)) gaits.push_back({ found.idle, 0.0f, false });
            for (const auto& [clip, wanted] : { std::pair{ found.walk, walkSpeed }, std::pair{ found.run, runSpeed } })
            {
                if (!valid(clip)) continue;
                const float feet = skeleton ? GroundOf(*clips[clip], *skeleton, toWorld).speed : 0.0f;
                float at = feet > 0.2f ? feet : wanted;
                if (!gaits.empty() && at <= gaits.back().at + 0.1f) at = (std::max)(wanted, gaits.back().at + 1.0f);     // (a run no faster than the walk)
                gaits.push_back({ clip, std::round(at * 100.0f) / 100.0f, true });
            }
            if (gaits.empty())
            {
                for (size_t i = 0; i < clips.size() && gaits.empty(); ++i)
                    if (valid(static_cast<int>(i))) gaits.push_back({ static_cast<int>(i), 0.0f, true });
                if (gaits.empty()) return out;
                AnimationState& only = AnimationStates::AddState(out, Readable(name(gaits[0].clip)));
                only.clips.push_back({ name(gaits[0].clip) });
                return out;
            }
            {
                AnimationState& move = AnimationStates::AddState(out, "Move");
                for (const Gait& g : gaits) move.clips.push_back({ name(g.clip), g.at, g.inStep });
                move.blendBy = "Speed";
                move.keepUp = gaits.back().inStep;
                place(move, 0.0f, 0.0f);
                AnimationStates::AddValue(out, "Speed", AnimationValueKind::Number).source = AnimationSource::Speed;
            }

            // ---- off it. Stairs and bumps are no fall: that takes a moment in the air, or a speed upwards.
            const bool jumps = valid(found.jump), falls = valid(found.fall), lands = valid(found.land);
            if (!jumps && !falls) return out;
            AnimationStates::AddValue(out, "On the ground", AnimationValueKind::YesNo).source = AnimationSource::OnGround;
            out.values.back().start = 1.0f;
            AnimationStates::AddValue(out, "In the air", AnimationValueKind::Number).source = AnimationSource::SecondsInAir;
            AnimationStates::AddValue(out, "Up", AnimationValueKind::Number).source = AnimationSource::UpSpeed;
            const auto once = [&](const char* state, int clip, bool loop, float x, float y)
            {
                AnimationState& s = AnimationStates::AddState(out, state);
                s.clips.push_back({ name(clip) });
                s.loop = loop;
                place(s, x, y);
            };
            if (jumps) once("Jump", found.jump, false, 260.0f, -110.0f);
            if (falls) once("Fall", found.fall, true, 520.0f, 0.0f);
            if (lands) once("Land", found.land, false, 260.0f, 110.0f);
            const AnimationCondition offGround{ "On the ground", AnimationTest::IsNot }, onGround{ "On the ground", AnimationTest::Is };
            const AnimationCondition upwards{ "Up", AnimationTest::Above, 0.5f }, inAir{ "In the air", AnimationTest::Above, 0.15f };
            const AnimationCondition walks{ "Speed", AnimationTest::Above, 0.5f }, stands{ "Speed", AnimationTest::Below, 0.5f };

            if (jumps) to("Move", "Jump", 0.1f, { offGround, upwards });
            to("Move", falls ? "Fall" : "Jump", 0.2f, { inAir });
            for (const char* air : { "Jump", "Fall" })
            {
                if (!AnimationStates::FindState(out, air)) continue;
                if (lands) to(air, "Land", 0.1f, { onGround, stands });
                to(air, "Move", lands ? 0.2f : 0.15f, { onGround });
            }
            if (jumps && falls) to("Jump", "Fall", 0.3f, {}, AnimationMoment::AtEnd);
            if (lands)
            {
                if (jumps) to("Land", "Jump", 0.1f, { offGround, upwards });
                to("Land", "Move", 0.2f, { walks });
                to("Land", "Move", 0.25f, {}, AnimationMoment::AtEnd);
            }
            return out;
        }

        std::string AddOnKey(AnimationStatesComponent& states, const std::string& clip, const std::string& action, OnKey how)
        {
            const bool held = how == OnKey::Held;
            const AnimationValueKind kind = held ? AnimationValueKind::YesNo : AnimationValueKind::Signal;
            const AnimationTest test = AnimationStates::FirstTest(kind);
            std::string value;
            for (const AnimationValue& v : states.values) if (v.source == AnimationSource::Key && v.kind == kind && v.action == action) { value = v.name; break; }
            if (!value.empty())
                for (const AnimationTransition& t : states.transitions)
                {
                    const AnimationState* there = t.from.empty() ? AnimationStates::FindState(states, t.to) : nullptr;
                    if (there && there->clips.size() == 1 && there->clips[0].clip == clip && t.conditions.size() == 1 && t.conditions[0].value == value) return there->name;
                }
            else
            {
                AnimationValue& v = AnimationStates::AddValue(states, action, kind);
                v.source = AnimationSource::Key;
                v.action = action;
                value = v.name;
            }

            const AnimationState* start = AnimationStates::StartOf(states);
            const std::string back = start ? start->name : std::string();
            // their boxes have a row of their own under all the others, with room above it for where they are entered from (Any)
            const auto onKey = [&](const AnimationState& s)
            {
                return std::any_of(states.transitions.begin(), states.transitions.end(), [&](const AnimationTransition& t)
                {
                    const AnimationValue* v = t.from.empty() && t.to == s.name && t.conditions.size() == 1 ? AnimationStates::FindValue(states, t.conditions[0].value) : nullptr;
                    return v && v->source == AnimationSource::Key;
                });
            };
            XMFLOAT2 place{ 0.0f, 0.0f };
            if (start)
            {
                place = { start->place.x, start->place.y };
                for (const AnimationState& s : states.states) if (!onKey(s)) place.y = (std::max)(place.y, s.place.y);
                place.y += 140.0f;
                while (std::any_of(states.states.begin(), states.states.end(), [&](const AnimationState& s) { return std::fabs(s.place.x - place.x) < 170.0f && std::fabs(s.place.y - place.y) < 60.0f; })) place.x += 190.0f;
            }
            AnimationState& made = AnimationStates::AddState(states, Readable(clip), place);
            made.clips.push_back({ clip });
            made.loop = held;
            const std::string name = made.name;

            AnimationTransition in;
            in.to = name;
            in.seconds = 0.12f;
            in.conditions.push_back({ value, test });
            states.transitions.push_back(std::move(in));
            const std::vector<std::string> words = Words(clip);
            const bool stays = !held && std::any_of(words.begin(), words.end(), [](const std::string& w) { return w == "death" || w == "die" || w == "dies" || w == "dying" || w == "dead"; });
            if (back.empty() || stays) return name;
            AnimationTransition out;
            out.from = name;
            out.to = back;
            out.seconds = 0.2f;
            if (held) out.conditions.push_back({ value, AnimationTest::IsNot }); else out.moment = AnimationMoment::AtEnd;
            states.transitions.push_back(std::move(out));
            return name;
        }
    }
}
