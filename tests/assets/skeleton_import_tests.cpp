// The skeleton of an imported model (SkeletonProcessor): the bones of ALL its meshes, and the joints between them. A scene made by hand:
// no file, no GPU.
//
// A character in pieces (coat, head, boots) has bones that move only one piece. The skeleton was once made from the piece with the most
// bones alone: the others found none, and fell together into a point.
#include "assets/model/processors/SkeletonProcessor.h"
#include "assets/model/processors/AnimationProcessor.h"
#include "scene/animation/AnimationClip.h"
#include "scene/animation/AnimationPose.h"
#include <assimp/scene.h>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <vector>

using namespace DXEngine;

static int g_failures = 0;
#define CHECK(cond) do { if (!(cond)) { std::printf("FAIL %s:%d  %s\n", __FILE__, __LINE__, #cond); ++g_failures; } } while (0)

static aiNode* Node(aiNode* parent, const char* name, const aiVector3D& at)
{
    aiNode* node = new aiNode(name);
    aiMatrix4x4::Translation(at, node->mTransformation);
    if (parent) parent->addChildren(1, &node);
    return node;
}

static aiMesh* Mesh(const std::vector<const char*>& bones)
{
    aiMesh* mesh = new aiMesh;
    mesh->mNumBones = static_cast<unsigned int>(bones.size());
    mesh->mBones = new aiBone*[bones.size()];
    for (size_t i = 0; i < bones.size(); ++i)
    {
        mesh->mBones[i] = new aiBone;
        mesh->mBones[i]->mName = bones[i];
        aiMatrix4x4::Translation(aiVector3D(static_cast<float>(i + 1), 0, 0), mesh->mBones[i]->mOffsetMatrix);
    }
    return mesh;
}

// file > Armature > Root > Hips > Spine > Head,  Hips > Leg. The clip moves Root (up) and holds Armature still.
static void Fill(aiScene& scene, const std::vector<std::vector<const char*>>& meshes)
{
    scene.mRootNode = Node(nullptr, "file", {});
    aiNode* armature = Node(scene.mRootNode, "Armature", { 0, 0, 5 });
    aiNode* root = Node(armature, "Root", { 0, 1, 0 });
    aiNode* hips = Node(root, "Hips", { 0, 1, 0 });
    Node(Node(hips, "Spine", { 0, 0.5f, 0 }), "Head", { 0, 0.5f, 0 });
    Node(hips, "Leg", { 0.2f, 0, 0 });
    Node(armature, "Lamp", { 3, 3, 3 });                      // carries nobody
    scene.mNumMeshes = static_cast<unsigned int>(meshes.size());
    scene.mMeshes = new aiMesh*[meshes.size()];
    for (size_t i = 0; i < meshes.size(); ++i) scene.mMeshes[i] = Mesh(meshes[i]);

    aiAnimation* clip = new aiAnimation;
    clip->mName = "Rise"; clip->mDuration = 1; clip->mTicksPerSecond = 1;
    const struct { const char* node; aiVector3D from, to; } channels[] = { { "Armature", { 0, 0, 5 }, { 0, 0, 5 } }, { "Root", { 0, 1, 0 }, { 0, 3, 0 } }, { "Lamp", { 3, 3, 3 }, { 0, 0, 0 } } };
    clip->mNumChannels = 3;
    clip->mChannels = new aiNodeAnim*[3];
    for (int c = 0; c < 3; ++c)
    {
        aiNodeAnim* channel = clip->mChannels[c] = new aiNodeAnim;
        channel->mNodeName = channels[c].node;
        channel->mNumPositionKeys = 2;
        channel->mPositionKeys = new aiVectorKey[2]{ { 0, channels[c].from }, { 1, channels[c].to } };
        channel->mNumRotationKeys = channel->mNumScalingKeys = 1;             // (assimp always gives one of each)
        channel->mRotationKeys = new aiQuatKey[1]{ { 0, aiQuaternion() } };
        channel->mScalingKeys = new aiVectorKey[1]{ { 0, aiVector3D(1, 1, 1) } };
    }
    scene.mNumAnimations = 1;
    scene.mAnimations = new aiAnimation*[1]{ clip };
}

static std::string ParentOf(const Skeleton& s, const char* name)
{
    const int i = s.GetBoneIndex(name);
    return i < 0 ? "no such bone" : s.GetBone(i).ParentIndex < 0 ? "" : s.GetBone(s.GetBone(i).ParentIndex).Name;
}

static void EveryPieceFindsItsBones()
{
    aiScene scene;
    Fill(scene, { { "Head" }, { "Hips", "Leg" } });
    SkeletonProcessor processor;
    const auto s = processor.ProcessSkeleton(&scene, scene.mMeshes[1]);
    CHECK(s != nullptr);
    if (!s) return;
    CHECK(s->GetBoneCount() == 5);
    CHECK(s->GetBoneIndex("Root") == 0 && s->GetBoneIndex("Hips") == 1 && s->GetBoneIndex("Leg") == 2);       // the given mesh's bones first, each after its parents
    CHECK(s->GetBone(s->GetBoneIndex("Head")).OffsetMatrix._41 == 1.0f && s->GetBone(1).OffsetMatrix._41 == 1.0f && s->GetBone(2).OffsetMatrix._41 == 2.0f);
    for (int i = 0; i < 5; ++i) CHECK(s->GetBone(i).ParentIndex < i);                                       // a pose is chained in one pass

    // where the head stands: armature 5 + root 1 + hips 1 + spine 0.5 + head 0.5
    Pose bind;
    AnimationPose::BindPose(*s, bind);
    std::vector<DirectX::XMMATRIX> places;
    AnimationPose::ToModelMatrices(*s, bind, places);
    DirectX::XMFLOAT4X4 head;
    DirectX::XMStoreFloat4x4(&head, places[s->GetBoneIndex("Head")]);
    CHECK(std::fabs(head._42 - 3.0f) < 1e-4f && std::fabs(head._43 - 5.0f) < 1e-4f);
    // the spine stands between two bones, the root is moved by a clip: both count
    CHECK(ParentOf(*s, "Head") == "Spine" && ParentOf(*s, "Spine") == "Hips" && ParentOf(*s, "Leg") == "Hips" && ParentOf(*s, "Hips") == "Root" && ParentOf(*s, "Root").empty());
    // what stands still above them stays the way to the root, and what carries nobody is no bone
    CHECK(s->GetBoneIndex("Armature") < 0 && s->GetBoneIndex("Lamp") < 0 && s->GetBoneIndex("file") < 0);
    CHECK(s->GetBone(s->GetBoneIndex("Root")).RootParentTransform._43 == 5.0f);

    AnimationProcessor animations;
    const auto clips = animations.ProcessAnimations(&scene, s);
    CHECK(clips.size() == 1 && clips[0]->GetBoneAnimations().size() == 1 && clips[0]->GetBoneAnimations().count("Root") == 1);
}

static void OneMeshWithAllBonesIsAsItWas()
{
    aiScene scene;
    Fill(scene, { { "Root", "Hips", "Spine", "Head", "Leg" }, { "Head" } });
    SkeletonProcessor processor;
    const auto s = processor.ProcessSkeleton(&scene, scene.mMeshes[0]);
    CHECK(s && s->GetBoneCount() == 5);
    if (!s) return;
    const char* order[] = { "Root", "Hips", "Spine", "Head", "Leg" };
    for (int i = 0; i < 5; ++i) CHECK(s->GetBoneIndex(order[i]) == i && s->GetBone(i).OffsetMatrix._41 == static_cast<float>(i + 1));
}

static void ParentsComeFirst()
{
    aiScene scene;
    Fill(scene, { { "Head", "Leg", "Spine", "Hips" } });       // as a file may list them
    SkeletonProcessor processor;
    const auto s = processor.ProcessSkeleton(&scene, scene.mMeshes[0]);
    CHECK(s && s->GetBoneCount() == 5);
    if (!s) return;
    const char* order[] = { "Root", "Hips", "Spine", "Head", "Leg" };
    for (int i = 0; i < 5; ++i) CHECK(s->GetBoneIndex(order[i]) == i);
}

int main()
{
    ParentsComeFirst();
    EveryPieceFindsItsBones();
    OneMeshWithAllBonesIsAsItWas();
    if (g_failures) { std::printf("%d check(s) failed\n", g_failures); return EXIT_FAILURE; }
    std::printf("skeleton_import_tests: all passed\n");
    return EXIT_SUCCESS;
}
