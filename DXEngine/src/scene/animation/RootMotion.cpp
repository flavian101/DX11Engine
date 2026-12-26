#include "dxpch.h"
#include "RootMotion.h"
#include <algorithm>
#include <cmath>

namespace DXEngine
{
    using namespace DirectX;

    namespace
    {
        constexpr float kPlacesASecond = 60.0f;
        constexpr int   kMostPlaces = 7200;                  // two minutes; a longer clip has them further apart
        constexpr int   kDeepest = 3;                        // bones below the root that are looked at for one that goes somewhere,
        constexpr float kWholeBody = 0.8f;                   // as long as so much of what hangs from the one above hangs from it: a leg that swings carries nobody

        constexpr float kUpright = 0.75f;                    // cos^2 of half of 60 degrees: tipped further than that, nobody can say which way it faces

        // the bone's place in the model for a pose of single bones: its chain up to the root
        template<typename LocalOf>
        XMMATRIX AboveOf(const Skeleton& skeleton, int bone, const LocalOf& localOf)
        {
            XMMATRIX above = XMMatrixIdentity();
            int b = bone;
            for (int parent; (parent = skeleton.GetBone(b).ParentIndex) >= 0; b = parent) above = above * localOf(parent);
            return above * XMLoadFloat4x4(&skeleton.GetBone(b).RootParentTransform);
        }

        // For every bone, how many hang from it.
        std::vector<int> Descendants(const Skeleton& skeleton)
        {
            std::vector<int> below(skeleton.GetBoneCount(), 0);
            for (int i = 0; i < static_cast<int>(below.size()); ++i)
                for (int p = skeleton.GetBone(i).ParentIndex, k = 0; p >= 0 && k < 512; p = skeleton.GetBone(p).ParentIndex, ++k) ++below[p];
            return below;
        }

        // of 'parent's children (-1: of the roots) the one that carries the most
        int MainChild(const Skeleton& skeleton, const std::vector<int>& below, int parent)
        {
            int best = -1;
            for (int i = 0; i < static_cast<int>(below.size()); ++i)
                if (skeleton.GetBone(i).ParentIndex == parent && (best < 0 || below[i] > below[best])) best = i;
            return best;
        }

        float TallOf(const Skeleton& skeleton)
        {
            Pose bind;
            AnimationPose::BindPose(skeleton, bind);
            std::vector<XMMATRIX> places;
            AnimationPose::ToModelMatrices(skeleton, bind, places);
            XMVECTOR lo = XMVectorReplicate(1e30f), hi = XMVectorReplicate(-1e30f);
            for (const XMMATRIX& m : places) { lo = XMVectorMin(lo, m.r[3]); hi = XMVectorMax(hi, m.r[3]); }
            XMFLOAT3 size;
            XMStoreFloat3(&size, XMVectorSubtract(hi, lo));
            return places.empty() ? 0.0f : (std::max)({ size.x, size.y, size.z });
        }

        RootMotion::Path::Place PlaceAt(const RootMotion::Path& path, float part)
        {
            const float at = std::clamp(part, 0.0f, 1.0f) * static_cast<float>(path.places.size() - 1);
            const size_t i = (std::min)(static_cast<size_t>(at), path.places.size() - 1), k = (std::min)(i + 1, path.places.size() - 1);
            const float t = at - static_cast<float>(i);
            const RootMotion::Path::Place& a = path.places[i];
            const RootMotion::Path::Place& b = path.places[k];
            return { { a.at.x + (b.at.x - a.at.x) * t, a.at.y + (b.at.y - a.at.y) * t, a.at.z + (b.at.z - a.at.z) * t }, a.turn + (b.turn - a.turn) * t };
        }

        // From where the body stood at the clip's start to where it is there: about the bone's own place at the start
        XMMATRIX SinceStart(const RootMotion::Path& path, const RootMotion::Path::Place& p)
        {
            return XMMatrixTranslationFromVector(XMVectorNegate(XMLoadFloat3(&path.places.front().at))) *
                   XMMatrixRotationAxis(XMLoadFloat3(&path.up), p.turn) * XMMatrixTranslationFromVector(XMLoadFloat3(&p.at));
        }
    }

    RootMotion::Path RootMotion::PathOf(const AnimationClip& clip, const Skeleton& skeleton, const XMFLOAT3& up, const std::string& bone)
    {
        Path out;
        out.up = up;
        const float duration = clip.GetDurationSeconds();
        if (!(duration > 0.0f) || !skeleton.GetBoneCount()) return out;
        const float tall = TallOf(skeleton);
        const XMVECTOR upward = XMLoadFloat3(&out.up);
        const int count = std::clamp(static_cast<int>(std::ceil(duration * kPlacesASecond)), 1, kMostPlaces) + 1;

        // one bone's way through the clip; true when it goes somewhere
        bool still = true;                                   // it does not: nor does it move at all
        const auto follow = [&](int b)
        {
            std::vector<std::pair<const BoneAnimation*, BoneTransform>> chain(skeleton.GetBoneCount(), { nullptr, {} });
            bool moves = false;
            for (int i = b; i >= 0; i = skeleton.GetBone(i).ParentIndex)
            {
                const BoneAnimation* track = clip.GetBoneAnimation(skeleton.GetBone(i).Name);
                if (track && track->Keyframes.size() > 1) moves = true;
                chain[i] = { track && !track->Keyframes.empty() ? track : nullptr, AnimationPose::Decompose(skeleton.GetBone(i).LocalTransform) };
            }
            still = true;
            if (!moves) return false;
            out.places.clear();
            out.places.reserve(count);
            XMVECTOR first = XMQuaternionIdentity();
            float farthest = 0.0f, most = 0.0f;
            int upright = 0;                                 // the last place where it was
            XMVECTOR start = XMVectorZero();
            for (int k = 0; k < count; ++k)
            {
                const float ticks = clip.GetDuration() * static_cast<float>(k) / static_cast<float>(count - 1);
                const auto local = [&](int i) { return AnimationPose::ToMatrix(chain[i].first ? AnimationPose::SampleTrack(*chain[i].first, ticks) : chain[i].second); };
                const XMMATRIX m = local(b) * AboveOf(skeleton, b, local);
                Path::Place p{};
                XMStoreFloat3(&p.at, XMVectorSubtract(m.r[3], XMVectorScale(upward, XMVectorGetX(XMVector3Dot(m.r[3], upward)))));
                if (k == 0) start = m.r[3];
                if (XMVectorGetX(XMVector3Length(XMVectorSubtract(m.r[3], start))) > tall * 0.01f) still = false;
                XMVECTOR s, r, t;
                if (XMMatrixDecompose(&s, &r, &t, m))
                {
                    r = XMQuaternionNormalize(r);
                    if (k == 0) first = r;
                    // What it has turned since the start, and of that only what is about up; never the long way from one place to the next.
                    // While it is tipped over (a fall, a roll, a horse that rears) it keeps the turn it had; upright again, what it turned
                    // meanwhile is spread over that time.
                    const XMVECTOR since = XMQuaternionMultiply(XMQuaternionConjugate(first), r);
                    if (std::fabs(XMVectorGetW(since)) < 0.999f) still = false;           // (5 degrees)
                    const float about = XMVectorGetX(XMVector3Dot(since, upward)), w = XMVectorGetW(since);
                    const float before = k ? out.places.back().turn : 0.0f;
                    p.turn = before;
                    if (about * about + w * w >= kUpright)
                    {
                        p.turn += std::remainder(2.0f * std::atan2(about, w) - before, XM_2PI);
                        for (int i = upright + 1; i < k; ++i) out.places[i].turn = before + (p.turn - before) * static_cast<float>(i - upright) / static_cast<float>(k - upright);
                        upright = k;
                    }
                }
                else if (k) p.turn = out.places.back().turn;
                out.places.push_back(p);
                farthest = (std::max)(farthest, XMVectorGetX(XMVector3Length(XMVectorSubtract(XMLoadFloat3(&p.at), XMLoadFloat3(&out.places.front().at)))));
                most = (std::max)(most, std::fabs(p.turn));
            }
            if (upright != count - 1)                        // it fell, or got up: what that turned is no turn, and stays in the picture
            {
                for (Path::Place& p : out.places) p.turn = 0.0f;
                most = 0.0f;
            }
            const Path::Place& a = out.places.front();
            const Path::Place& z = out.places.back();
            out.distance = XMVectorGetX(XMVector3Length(XMVectorSubtract(XMLoadFloat3(&z.at), XMLoadFloat3(&a.at))));
            out.turned = z.turn;
            // the sway of the hips is no way somebody goes
            out.travels = out.distance > (std::max)(tall * 0.1f, 1e-5f) || farthest > (std::max)(tall * 0.25f, 1e-5f);
            out.turns = std::fabs(out.turned) > XMConvertToRadians(20.0f) || most > XMConvertToRadians(45.0f);
            return out.Goes();
        };

        int found = -1;
        if (!bone.empty())
        {
            const int named = skeleton.GetBoneIndex(bone);
            if (named >= 0 && follow(named)) found = named;
        }
        else
        {
            const std::vector<int> below = Descendants(skeleton);
            int b = MainChild(skeleton, below, -1);
            for (int depth = 0; b >= 0 && depth <= kDeepest; ++depth)
            {
                if (follow(b)) { found = b; break; }
                if (!still) break;                           // this one carries the body, and goes nowhere: what is below only moves about on it
                const int child = MainChild(skeleton, below, b);
                b = child >= 0 && static_cast<float>(below[child] + 1) >= kWholeBody * static_cast<float>(below[b]) ? child : -1;
            }
        }
        if (found < 0) { out = Path(); out.up = up; return out; }
        out.bone = found;
        for (Path::Place& p : out.places)                    // what is not the way it goes stays in the picture
        {
            if (!out.travels) p.at = out.places.front().at;
            if (!out.turns) p.turn = 0.0f;
        }
        if (!out.travels) out.distance = 0.0f;
        if (!out.turns) out.turned = 0.0f;
        return out;
    }

    float RootMotion::Metres(const Path& path, FXMMATRIX world, bool farthest)
    {
        if (path.places.empty()) return 0.0f;
        const auto to = [&](const Path::Place& p) { return XMVectorGetX(XMVector3Length(XMVector3TransformNormal(XMVectorSubtract(XMLoadFloat3(&p.at), XMLoadFloat3(&path.places.front().at)), world))); };
        float out = to(path.places.back());
        if (farthest) for (const Path::Place& p : path.places) out = (std::max)(out, to(p));
        return out;
    }

    RootMotionStep RootMotion::Along(const Path& path, const AnimationSpan& span)
    {
        RootMotionStep out;
        out.up = path.up;
        if (path.places.empty()) return out;
        XMMATRIX total = XMMatrixIdentity();
        const auto go = [&](float from, float to)
        {
            const Path::Place a = PlaceAt(path, span.InClip(from)), b = PlaceAt(path, span.InClip(to));
            total = SinceStart(path, b) * XMMatrixInverse(nullptr, SinceStart(path, a)) * total;       // (row vectors: the later one is nearer to the model)
            out.turn += b.turn - a.turn;
        };
        if (span.rounds <= 0) go(span.from, span.to);
        else
        {
            go(span.from, 1.0f);
            for (int i = 1; i < (std::min)(span.rounds, AnimationSpan::kMostRounds); ++i) go(0.0f, 1.0f);
            go(0.0f, span.to);
        }
        XMStoreFloat3(&out.move, total.r[3]);
        return out;
    }

    void RootMotion::TakeOut(const Path& path, const Skeleton& skeleton, float part, Pose& pose)
    {
        if (path.places.empty() || path.bone < 0 || path.bone >= static_cast<int>(pose.bones.size())) return;
        const XMMATRIX above = AboveOf(skeleton, path.bone, [&](int i) { return AnimationPose::ToMatrix(pose.bones[i]); });
        XMVECTOR whole;
        const XMMATRIX back = XMMatrixInverse(&whole, above);
        if (!(std::fabs(XMVectorGetX(whole)) > 1e-20f)) return;
        // in the model's space it goes back; seen from the bone's parent that is a turn and a move as well
        const XMMATRIX undo = above * XMMatrixInverse(nullptr, SinceStart(path, PlaceAt(path, part))) * back;
        BoneTransform& b = pose.bones[path.bone];
        XMStoreFloat3(&b.translation, XMVector3Transform(XMLoadFloat3(&b.translation), undo));
        if (path.turns) XMStoreFloat4(&b.rotation, XMQuaternionNormalize(XMQuaternionMultiply(XMLoadFloat4(&b.rotation), XMQuaternionRotationMatrix(undo))));
    }

    XMFLOAT3 RootMotion::UpOf(FXMMATRIX world)
    {
        // each axis, as long as it is: only where it points counts
        float best = 0.0f;
        XMFLOAT3 up{ 0.0f, 1.0f, 0.0f };
        const XMFLOAT3 axes[] = { { 0, 1, 0 }, { 0, 0, 1 }, { 1, 0, 0 } };
        for (const XMFLOAT3& axis : axes)
        {
            const float y = XMVectorGetY(XMVector3Normalize(XMVector3TransformNormal(XMLoadFloat3(&axis), world)));
            if (!(std::fabs(y) > best + 1e-3f)) continue;
            best = std::fabs(y);
            const float sign = y < 0.0f ? -1.0f : 1.0f;
            up = { axis.x * sign, axis.y * sign, axis.z * sign };
        }
        return up;
    }

    // ------------------------------------------------------------------ the paths of a model
    void RootMotionPaths::Follow(const std::shared_ptr<Skeleton>& skeleton, const XMFLOAT3& up, const std::string& bone, bool turn, const std::vector<std::string>& leaveOut)
    {
        if (skeleton == m_Skeleton && up.x == m_Up.x && up.y == m_Up.y && up.z == m_Up.z && bone == m_Bone && turn == m_Turn && leaveOut == m_LeaveOut) return;
        m_Skeleton = skeleton; m_Up = up; m_Bone = bone; m_Turn = turn; m_LeaveOut = leaveOut;
        m_Known.clear();
    }

    const RootMotion::Path* RootMotionPaths::Of(const std::shared_ptr<AnimationClip>& clip)
    {
        if (!clip || !m_Skeleton) return nullptr;
        for (const auto& k : m_Known) if (k->clip == clip) return k->path.Goes() ? &k->path : nullptr;
        auto known = std::make_unique<Known>();
        known->clip = clip;
        if (std::find(m_LeaveOut.begin(), m_LeaveOut.end(), clip->GetName()) == m_LeaveOut.end())
        {
            known->path = RootMotion::PathOf(*clip, *m_Skeleton, m_Up, m_Bone);
            if (!m_Turn)
            {
                known->path.turns = false;
                known->path.turned = 0.0f;
                for (auto& p : known->path.places) p.turn = 0.0f;
            }
        }
        m_Known.push_back(std::move(known));
        return m_Known.back()->path.Goes() ? &m_Known.back()->path : nullptr;
    }

    void RootMotionPaths::TakeOut(const std::shared_ptr<AnimationClip>& clip, float part, Pose& pose)
    {
        if (const RootMotion::Path* path = Of(clip)) RootMotion::TakeOut(*path, *m_Skeleton, part, pose);
    }

    RootMotionStep RootMotionPaths::StepOf(const std::vector<AnimationPlayed>& played)
    {
        RootMotionStep out;
        out.up = m_Up;
        for (const AnimationPlayed& p : played)
        {
            const RootMotion::Path* path = p.weight > 0.0f ? Of(p.clip) : nullptr;
            if (!path) continue;
            const RootMotionStep one = RootMotion::Along(*path, p.span);
            out.move = { out.move.x + one.move.x * p.weight, out.move.y + one.move.y * p.weight, out.move.z + one.move.z * p.weight };
            out.turn += one.turn * p.weight;
            out.weight += p.weight;
        }
        out.weight = std::clamp(out.weight, 0.0f, 1.0f);
        return out;
    }
}
