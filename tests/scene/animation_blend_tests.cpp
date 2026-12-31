// Pose sampling, blending and crossfades: the animation layer between "a clip at a time" and "the matrices the GPU skins with".
// No GPU, no engine sources beyond the scene and the animation system.
//
//   * sampling: a clip at a time gives a pose; before / after the clip it holds the first / last pose; bones with no track keep
//     their bind pose; the binary keyframe search agrees with a plain scan
//   * blending: weights 0 and 1 are the inputs, rotations take the short way round
//   * the controller's crossfade: the weight follows a smooth curve, the clip being left keeps playing, an interrupted fade
//     starts from the picture on screen (no jump), a cut cancels a fade, a 'Once' clip that ends settles the fade
//   * the AnimationSystem: CrossFade by index and by name, blendTime, "already playing" is a no-op, a copy has its own controller
#include "scene/animation/AnimationClip.h"
#include "scene/animation/AnimationController.h"
#include "scene/animation/AnimationEvaluator.h"
#include "scene/animation/AnimationPose.h"
#include "scene/AnimationSystem.h"
#include "scene/ComponentRegistry.h"
#include "scene/Scene.h"
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <memory>
#include <random>

using namespace DXEngine;
using namespace DirectX;

static int g_failures = 0;
#define CHECK(cond) do { if (!(cond)) { std::printf("FAIL %s:%d  %s\n", __FILE__, __LINE__, #cond); ++g_failures; } } while (0)
static bool Near(float a, float b, float eps = 1e-3f) { return std::fabs(a - b) <= eps; }

// ------------------------------------------------------------------ rigs
static std::shared_ptr<Skeleton> TwoBoneSkeleton()
{
    auto skeleton = std::make_shared<Skeleton>();
    Bone root; root.Name = "root"; root.ParentIndex = -1;
    XMStoreFloat4x4(&root.LocalTransform, XMMatrixTranslation(0, 1, 0));
    Bone child; child.Name = "child"; child.ParentIndex = 0;
    XMStoreFloat4x4(&child.LocalTransform, XMMatrixTranslation(0, 1, 0));
    skeleton->AddBone(root);
    skeleton->AddBone(child);
    return skeleton;
}

static Keyframe Key(float ticks, float x)
{
    Keyframe k;
    k.TimeStamp = ticks;
    k.Translation = { x, 0.0f, 0.0f };
    return k;
}

// A clip one second long (30 ticks at 30 ticks per second) in which the root's x runs from 'x0' to 'x1'.
static std::shared_ptr<AnimationClip> Slide(const char* name, float x0, float x1)
{
    auto clip = std::make_shared<AnimationClip>(name, 30.0f);
    clip->AddBoneAnimation("root", { Key(0.0f, x0), Key(30.0f, x1) });
    return clip;
}

static float RootX(AnimationController& c)
{
    Pose pose;
    c.EvaluatePose(pose);
    return pose.bones[0].translation.x;
}

static float Smooth(float t) { return t * t * (3.0f - 2.0f * t); }

// ------------------------------------------------------------------ sampling
static void SamplingHoldsTheEnds()
{
    auto skeleton = TwoBoneSkeleton();
    auto clip = Slide("slide", 0.0f, 10.0f);
    Pose bind, pose;
    AnimationPose::BindPose(*skeleton, bind);
    const auto binding = AnimationPose::Bind(*clip, *skeleton);

    AnimationPose::Sample(*clip, binding, bind, 0.5f, pose);
    CHECK(Near(pose.bones[0].translation.x, 5.0f));
    AnimationPose::Sample(*clip, binding, bind, 0.0f, pose);
    CHECK(Near(pose.bones[0].translation.x, 0.0f));
    AnimationPose::Sample(*clip, binding, bind, 1.0f, pose);        // the very end shows the LAST pose
    CHECK(Near(pose.bones[0].translation.x, 10.0f));
    AnimationPose::Sample(*clip, binding, bind, 7.0f, pose);        // far past it: held
    CHECK(Near(pose.bones[0].translation.x, 10.0f));
    AnimationPose::Sample(*clip, binding, bind, -3.0f, pose);       // before it: held at the first
    CHECK(Near(pose.bones[0].translation.x, 0.0f));
}

static void BonesWithoutATrackKeepTheirBindPose()
{
    auto skeleton = TwoBoneSkeleton();
    auto clip = Slide("slide", 0.0f, 10.0f);                        // animates "root" only
    Pose bind, pose;
    AnimationPose::BindPose(*skeleton, bind);
    AnimationPose::Sample(*clip, AnimationPose::Bind(*clip, *skeleton), bind, 0.5f, pose);
    CHECK(pose.bones.size() == 2);
    CHECK(Near(pose.bones[1].translation.y, 1.0f) && Near(pose.bones[1].translation.x, 0.0f));   // the child stays where it was
}

static void BindPoseSurvivesTheRoundTrip()
{
    // a bone with a rotation, a non uniform scale and a translation: taken apart and put back together it is the same matrix
    Skeleton skeleton;
    Bone bone; bone.Name = "b"; bone.ParentIndex = -1;
    const XMMATRIX local = XMMatrixScaling(1.0f, 2.0f, 3.0f) * XMMatrixRotationRollPitchYaw(0.3f, -0.7f, 1.1f) * XMMatrixTranslation(4, -5, 6);
    XMStoreFloat4x4(&bone.LocalTransform, local);
    skeleton.AddBone(bone);

    Pose bind;
    AnimationPose::BindPose(skeleton, bind);
    const XMMATRIX back = AnimationPose::ToMatrix(bind.bones[0]);
    CHECK(XMMatrixIsIdentity(XMMatrixMultiply(XMMatrixInverse(nullptr, local), back)) ||
          XMVector4NearEqual(back.r[3], local.r[3], XMVectorReplicate(1e-3f)));
    XMFLOAT4X4 a, b;
    XMStoreFloat4x4(&a, local);
    XMStoreFloat4x4(&b, back);
    bool same = true;
    for (int i = 0; i < 16; ++i) same = same && Near(reinterpret_cast<float*>(&a)[i], reinterpret_cast<float*>(&b)[i], 1e-3f);
    CHECK(same);
}

static void EvaluatorStillGivesTheSameMatrices()
{
    // the one-clip shortcut and the pose pipeline are the same thing
    auto skeleton = TwoBoneSkeleton();
    auto clip = Slide("slide", 0.0f, 10.0f);
    std::vector<XMFLOAT4X4> viaEvaluator, viaPose;
    AnimationEvaluator().Evaluate(*clip, *skeleton, 0.4f, viaEvaluator);

    Pose bind, pose;
    AnimationPose::BindPose(*skeleton, bind);
    AnimationPose::Sample(*clip, AnimationPose::Bind(*clip, *skeleton), bind, 0.4f, pose);
    AnimationPose::ToSkinMatrices(*skeleton, pose, viaPose);
    CHECK(viaEvaluator.size() == 2 && viaPose.size() == 2);
    bool same = true;
    for (size_t b = 0; b < 2; ++b)
        for (int i = 0; i < 16; ++i)
            same = same && Near(reinterpret_cast<float*>(&viaEvaluator[b])[i], reinterpret_cast<float*>(&viaPose[b])[i], 1e-6f);
    CHECK(same);
}

static void BinarySearchAgreesWithAScan()
{
    std::mt19937 rng(7);
    for (int round = 0; round < 200; ++round)
    {
        BoneAnimation track;
        const int count = 1 + static_cast<int>(rng() % 12);
        float t = static_cast<float>(rng() % 5);
        for (int i = 0; i < count; ++i)
        {
            track.Keyframes.push_back(Key(t, static_cast<float>(i)));
            t += static_cast<float>(rng() % 4);                      // 0 = a duplicate time stamp
        }
        // times: before, on every stamp, between, after
        std::vector<float> times = { -1.0f, track.Keyframes.back().TimeStamp + 3.0f };
        for (const Keyframe& k : track.Keyframes) { times.push_back(k.TimeStamp); times.push_back(k.TimeStamp + 0.5f); }

        for (float time : times)
        {
            size_t f0 = 99, f1 = 99;
            float w = -1.0f;
            track.GetFrameIndices(time, f0, f1, w);

            // the plain scan this replaced
            size_t r0, r1;
            float rw;
            if (time < track.Keyframes.front().TimeStamp) { r0 = r1 = 0; rw = 0.0f; }
            else
            {
                r0 = r1 = track.Keyframes.size() - 1;
                rw = 0.0f;
                for (size_t i = 0; i + 1 < track.Keyframes.size(); ++i)
                    if (time >= track.Keyframes[i].TimeStamp && time < track.Keyframes[i + 1].TimeStamp)
                    {
                        r0 = i; r1 = i + 1;
                        const float dt = track.Keyframes[i + 1].TimeStamp - track.Keyframes[i].TimeStamp;
                        rw = dt > 0.0f ? (time - track.Keyframes[i].TimeStamp) / dt : 0.0f;
                        break;
                    }
            }
            CHECK(f0 == r0 && f1 == r1 && Near(w, rw, 1e-6f));
        }
    }
}

// ------------------------------------------------------------------ blending
static void BlendEndsAreTheInputs()
{
    BoneTransform a, b;
    a.translation = { 1, 2, 3 };  a.scale = { 1, 1, 1 };
    b.translation = { 5, 6, 7 };  b.scale = { 3, 3, 3 };
    XMStoreFloat4(&b.rotation, XMQuaternionRotationAxis(XMVectorSet(0, 1, 0, 0), 1.0f));

    BoneTransform at0 = AnimationPose::Blend(a, b, 0.0f), at1 = AnimationPose::Blend(a, b, 1.0f), mid = AnimationPose::Blend(a, b, 0.5f);
    CHECK(Near(at0.translation.x, 1.0f) && Near(at0.scale.x, 1.0f) && Near(at0.rotation.w, 1.0f));
    CHECK(Near(at1.translation.z, 7.0f) && Near(at1.scale.y, 3.0f) && Near(at1.rotation.y, b.rotation.y));
    CHECK(Near(mid.translation.x, 3.0f) && Near(mid.scale.z, 2.0f));

    Pose pa, pb;
    pa.bones = { a };
    pb.bones = { b };
    AnimationPose::Blend(pa, pb, 2.0f, pa);                          // out may be an input; the weight is clamped
    CHECK(Near(pa.bones[0].translation.x, 5.0f));
}

static void RotationsTakeTheShortWay()
{
    // 170 degrees and -170 degrees are 20 degrees apart (through 180), not 340 (through 0)
    BoneTransform a, b;
    XMStoreFloat4(&a.rotation, XMQuaternionRotationAxis(XMVectorSet(0, 1, 0, 0), XMConvertToRadians(170.0f)));
    XMStoreFloat4(&b.rotation, XMQuaternionRotationAxis(XMVectorSet(0, 1, 0, 0), XMConvertToRadians(-170.0f)));
    const BoneTransform mid = AnimationPose::Blend(a, b, 0.5f);
    const XMVECTOR x = XMVector3Rotate(XMVectorSet(1, 0, 0, 0), XMLoadFloat4(&mid.rotation));
    CHECK(Near(XMVectorGetX(x), -1.0f, 1e-3f));                      // the long way would give +1

    // and the same rotation written with the opposite sign does not matter
    BoneTransform c = b;
    c.rotation = { -b.rotation.x, -b.rotation.y, -b.rotation.z, -b.rotation.w };
    const BoneTransform mid2 = AnimationPose::Blend(a, c, 0.5f);
    const XMVECTOR x2 = XMVector3Rotate(XMVectorSet(1, 0, 0, 0), XMLoadFloat4(&mid2.rotation));
    CHECK(Near(XMVectorGetX(x2), -1.0f, 1e-3f));
}

// ------------------------------------------------------------------ the controller's crossfade
static void CrossFadeFollowsTheCurve()
{
    auto skeleton = TwoBoneSkeleton();
    AnimationController c(skeleton);
    c.SetClip(Slide("a", 0.0f, 0.0f));
    c.Play();
    c.CrossFadeTo(Slide("b", 10.0f, 10.0f), 1.0f);
    CHECK(c.IsFading() && Near(c.GetFadeProgress(), 0.0f));
    CHECK(Near(RootX(c), 0.0f));                                     // it starts as what was on screen

    c.Update(0.25f);
    CHECK(c.IsFading() && Near(c.GetFadeProgress(), 0.25f));
    CHECK(Near(RootX(c), 10.0f * Smooth(0.25f)));
    c.Update(0.25f);
    CHECK(Near(RootX(c), 5.0f));                                     // halfway
    c.Update(0.5f);
    CHECK(!c.IsFading() && Near(RootX(c), 10.0f));                   // done: only the new clip, and nothing left to carry
    c.Update(0.5f);
    CHECK(Near(RootX(c), 10.0f));
    CHECK(c.GetBoneMatrices().size() == 2);
}

static void TheClipBeingLeftKeepsPlaying()
{
    auto skeleton = TwoBoneSkeleton();
    AnimationController c(skeleton);
    c.SetClip(Slide("run", 0.0f, 30.0f));                            // x = 30 * seconds
    c.Play();
    c.Update(0.25f);
    CHECK(Near(RootX(c), 7.5f));

    c.CrossFadeTo(Slide("idle", 100.0f, 100.0f), 1.0f);
    c.Update(0.25f);                                                 // 'run' is now at 0.5 s (x = 15), the weight is smooth(0.25)
    const float w = Smooth(0.25f);
    CHECK(Near(RootX(c), 15.0f * (1.0f - w) + 100.0f * w, 1e-2f));   // a frozen 'run' (x = 7.5) would not give this
}

static void AnInterruptedFadeStartsFromWhatIsOnScreen()
{
    auto skeleton = TwoBoneSkeleton();
    AnimationController c(skeleton);
    c.SetClip(Slide("a", 0.0f, 0.0f));
    c.Play();
    c.CrossFadeTo(Slide("b", 10.0f, 10.0f), 1.0f);
    c.Update(0.5f);
    const float before = RootX(c);
    CHECK(Near(before, 5.0f));

    c.CrossFadeTo(Slide("c", -10.0f, -10.0f), 1.0f);                 // ask again, mid fade
    CHECK(c.IsFading() && Near(c.GetFadeProgress(), 0.0f));
    CHECK(Near(RootX(c), before));                                    // no jump
    c.Update(0.5f);
    CHECK(Near(RootX(c), 5.0f * (1.0f - 0.5f) + -10.0f * 0.5f));     // 5 -> -10 at weight 0.5
    c.Update(0.5f);
    CHECK(!c.IsFading() && Near(RootX(c), -10.0f));
}

static void CutsAndNoOps()
{
    auto skeleton = TwoBoneSkeleton();
    auto a = Slide("a", 0.0f, 0.0f), b = Slide("b", 10.0f, 10.0f);
    AnimationController c(skeleton);
    c.CrossFadeTo(a, 1.0f);                                          // nothing playing yet: a cut, not a fade
    CHECK(!c.IsFading() && c.GetCurrentClip() == a);
    c.Play();
    c.CrossFadeTo(a, 1.0f);                                          // the clip that already plays: nothing
    CHECK(!c.IsFading());
    c.CrossFadeTo(b, 0.0f);                                          // no time: a cut
    CHECK(!c.IsFading() && c.GetCurrentClip() == b && Near(RootX(c), 10.0f));

    c.CrossFadeTo(a, 1.0f);
    CHECK(c.IsFading());
    c.SetClip(b);                                                    // a cut ends the fade
    CHECK(!c.IsFading() && Near(RootX(c), 10.0f));

    c.CrossFadeTo(a, 1.0f);
    c.Stop();
    CHECK(!c.IsFading());
}

static void PausingHoldsTheFade()
{
    auto skeleton = TwoBoneSkeleton();
    AnimationController c(skeleton);
    c.SetClip(Slide("a", 0.0f, 0.0f));
    c.Play();
    c.CrossFadeTo(Slide("b", 10.0f, 10.0f), 1.0f);
    c.Update(0.25f);
    c.Pause();
    const float held = RootX(c);
    c.Update(5.0f);                                                  // paused: nothing moves, the fade does not run out
    CHECK(c.IsFading() && Near(RootX(c), held));
}

static void AOnceClipThatEndsSettlesTheFade()
{
    auto skeleton = TwoBoneSkeleton();
    AnimationController c(skeleton);
    c.SetPlaybackMode(PlaybackMode::Once);
    c.SetClip(Slide("a", 0.0f, 0.0f));
    c.Play();
    c.CrossFadeTo(Slide("b", 10.0f, 10.0f), 5.0f);                   // a fade longer than the clip it blends into
    c.Update(2.0f);                                                  // the one-shot (1 s) is over after this
    CHECK(!c.IsPlaying());
    CHECK(!c.IsFading());                                            // it settled instead of waiting for a clock that stopped
    CHECK(Near(RootX(c), 10.0f));
}

// ------------------------------------------------------------------ the system
struct Rig
{
    Scene scene;
    Entity entity;
    AnimatorComponent* a = nullptr;

    Rig()
    {
        entity = scene.CreateEntity("model");
        AnimatorComponent animator;
        animator.skeleton = TwoBoneSkeleton();
        animator.clips = { Slide("Idle", 0.0f, 0.0f), Slide("Run", 10.0f, 10.0f), Slide("Jump", -10.0f, -10.0f) };
        entity.Add<AnimatorComponent>(std::move(animator));
        a = &entity.Get<AnimatorComponent>();
    }
};

// (read through the matrices the GPU gets: the child bone sits one unit above the root, so the root's x moves both)
static float RootXOfMatrices(Entity animated)
{
    // matrix of bone 0 = transpose(offset * world); offset is identity here, so the translation is the root's own
    const XMFLOAT4X4& m = animated.Runtime<AnimatorComponent>().boneMatrices[0];
    return m._14;                                                    // transposed: the translation is in the last column
}

static void TheSystemBlendsByNameAndIndex()
{
    Rig rig;
    AnimatorComponent& a = *rig.a;
    a.blendTime = 0.4f;
    AnimationSystem::Update(rig.scene, 0.0f);                        // builds the controller, shows clip 0
    CHECK(a.clip == 0 && !AnimationSystem::IsBlending(rig.entity) && Near(RootXOfMatrices(rig.entity), 0.0f));

    CHECK(AnimationSystem::FindClip(a, "Run") == 1 && AnimationSystem::FindClip(a, "Nope") == -1);
    CHECK(!AnimationSystem::CrossFade(rig.entity, std::string("Nope")));      // an unknown name changes nothing
    CHECK(a.clip == 0);

    CHECK(AnimationSystem::CrossFade(rig.entity, std::string("Run")));        // uses blendTime (0.4 s)
    CHECK(a.clip == 1);
    AnimationSystem::Update(rig.scene, 0.0f);
    CHECK(AnimationSystem::IsBlending(rig.entity) && Near(RootXOfMatrices(rig.entity), 0.0f));          // the blend has not started
    AnimationSystem::Update(rig.scene, 0.2f);
    CHECK(AnimationSystem::IsBlending(rig.entity) && Near(RootXOfMatrices(rig.entity), 10.0f * Smooth(0.5f)));
    AnimationSystem::Update(rig.scene, 0.2f);
    CHECK(!AnimationSystem::IsBlending(rig.entity) && Near(RootXOfMatrices(rig.entity), 10.0f));

    // an explicit time beats blendTime; 0 is a cut
    AnimationSystem::CrossFade(rig.entity, 2, 0.0f);
    AnimationSystem::Update(rig.scene, 0.0f);
    CHECK(a.clip == 2 && !AnimationSystem::IsBlending(rig.entity) && Near(RootXOfMatrices(rig.entity), -10.0f));
    AnimationSystem::CrossFade(rig.entity, 0, 1.0f);
    AnimationSystem::Update(rig.scene, 0.5f);
    CHECK(AnimationSystem::IsBlending(rig.entity) && Near(RootXOfMatrices(rig.entity), -10.0f * 0.5f, 1e-2f));
}

static void TheSystemIgnoresTheClipThatAlreadyPlays()
{
    Rig rig;
    AnimatorComponent& a = *rig.a;
    AnimationSystem::Update(rig.scene, 0.0f);
    AnimationSystem::Update(rig.scene, 0.3f);
    const float time = a.time;
    AnimationSystem::CrossFade(rig.entity, 0, 1.0f);                          // clip 0 is playing: gameplay may ask every frame
    AnimationSystem::Update(rig.scene, 0.1f);
    CHECK(!AnimationSystem::IsBlending(rig.entity));
    CHECK(Near(a.time, time + 0.1f));                                // and it did not restart
}

static void TheInspectorsClipChangeUsesBlendTime()
{
    Rig rig;
    AnimatorComponent& a = *rig.a;
    a.blendTime = 0.5f;
    AnimationSystem::Update(rig.scene, 0.0f);
    AnimationSystem::SetClip(rig.entity, 1);                                  // what the clip combo does
    AnimationSystem::Update(rig.scene, 0.0f);
    CHECK(AnimationSystem::IsBlending(rig.entity));

    a.blendTime = 0.0f;
    AnimationSystem::Update(rig.scene, 5.0f);
    AnimationSystem::SetClip(rig.entity, 2);
    AnimationSystem::Update(rig.scene, 0.0f);
    CHECK(!AnimationSystem::IsBlending(rig.entity) && Near(RootXOfMatrices(rig.entity), -10.0f));        // blendTime 0: a cut

    // restarting the clip that plays is not a blend either
    a.blendTime = 0.5f;
    AnimationSystem::SetClip(rig.entity, 2);
    AnimationSystem::Update(rig.scene, 0.0f);
    CHECK(!AnimationSystem::IsBlending(rig.entity));
}

static void ACopyHasItsOwnController()
{
    Rig rig;
    AnimationSystem::Update(rig.scene, 0.0f);
    AnimationSystem::CrossFade(rig.entity, 1, 1.0f);
    AnimationSystem::Update(rig.scene, 0.1f);
    CHECK(AnimationSystem::IsBlending(rig.entity));

    Entity copy = rig.scene.CreateEntity("copy");
    ComponentRegistry::CopyValue<AnimatorComponent>(rig.scene, rig.entity.Id(), rig.scene, copy.Id());       // duplicating an entity
    CHECK(!copy.Runtime<AnimatorComponent>().controller);            // not shared, and not mid blend
    CHECK(!AnimationSystem::IsBlending(copy));
    CHECK(copy.Runtime<AnimatorComponent>().pendingFade < 0.0f);
}

int main()
{
    SamplingHoldsTheEnds();
    BonesWithoutATrackKeepTheirBindPose();
    BindPoseSurvivesTheRoundTrip();
    EvaluatorStillGivesTheSameMatrices();
    BinarySearchAgreesWithAScan();
    BlendEndsAreTheInputs();
    RotationsTakeTheShortWay();
    CrossFadeFollowsTheCurve();
    TheClipBeingLeftKeepsPlaying();
    AnInterruptedFadeStartsFromWhatIsOnScreen();
    CutsAndNoOps();
    PausingHoldsTheFade();
    AOnceClipThatEndsSettlesTheFade();
    TheSystemBlendsByNameAndIndex();
    TheSystemIgnoresTheClipThatAlreadyPlays();
    TheInspectorsClipChangeUsesBlendTime();
    ACopyHasItsOwnController();
    if (g_failures) { std::printf("%d check(s) failed\n", g_failures); return EXIT_FAILURE; }
    std::printf("animation_blend_tests: all passed\n");
    return EXIT_SUCCESS;
}
