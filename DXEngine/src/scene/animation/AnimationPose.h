#pragma once
#include "AnimationClip.h"
#include <DirectXMath.h>
#include <algorithm>
#include <cmath>
#include <vector>

namespace DXEngine
{
	// ==================================================================
	// A Pose is what an animation says about a skeleton at one moment: the LOCAL translation, rotation and scale of every bone
	// (relative to its parent), before the bones are chained together or turned into skinning matrices.
	//
	// That is the level at which animations can be mixed. Blending two finished skinning matrices gives a stretched mesh; blending
	// two local poses gives a pose. So the pipeline is
	//
	//     clip + time  --Sample-->  Pose  --Blend-->  Pose  --ToSkinMatrices-->  what the GPU skins with
	//
	// Pure DirectXMath, no GPU.
	// ==================================================================
	struct BoneTransform
	{
		DirectX::XMFLOAT3 translation{ 0.0f, 0.0f, 0.0f };
		DirectX::XMFLOAT4 rotation{ 0.0f, 0.0f, 0.0f, 1.0f };      // unit quaternion
		DirectX::XMFLOAT3 scale{ 1.0f, 1.0f, 1.0f };
	};

	struct Pose
	{
		std::vector<BoneTransform> bones;       // one per bone, in the skeleton's order
	};

	namespace AnimationPose
	{
		// A bone's local matrix as translation / rotation / scale (the bind pose is stored as a matrix). A matrix that cannot be
		// taken apart (zero scale) gives the identity.
		inline BoneTransform Decompose(const DirectX::XMFLOAT4X4& matrix)
		{
			using namespace DirectX;
			BoneTransform out;
			XMVECTOR s, r, t;
			if (XMMatrixDecompose(&s, &r, &t, XMLoadFloat4x4(&matrix)))
			{
				XMStoreFloat3(&out.scale, s);
				XMStoreFloat4(&out.rotation, XMQuaternionNormalize(r));
				XMStoreFloat3(&out.translation, t);
			}
			return out;
		}

		// Scale, then rotate, then translate: the order a bone's local matrix has always been built in here.
		inline DirectX::XMMATRIX ToMatrix(const BoneTransform& b)
		{
			using namespace DirectX;
			return XMMatrixScalingFromVector(XMLoadFloat3(&b.scale)) *
			       XMMatrixRotationQuaternion(XMLoadFloat4(&b.rotation)) *
			       XMMatrixTranslationFromVector(XMLoadFloat3(&b.translation));
		}

		// The skeleton at rest: every bone at its own local transform.
		inline void BindPose(const Skeleton& skeleton, Pose& out)
		{
			out.bones.resize(skeleton.GetBoneCount());
			for (size_t i = 0; i < out.bones.size(); ++i)
				out.bones[i] = Decompose(skeleton.GetBone(i).LocalTransform);
		}

		// ------------------------------------------------------------ sampling
		// For each bone of the skeleton, the clip's track for it (nullptr = the clip does not animate that bone). Names are matched
		// ONCE here, not every frame. The pointers point into the clip: keep the clip alive, and re-bind if tracks are added.
		struct ClipBinding
		{
			std::vector<const BoneAnimation*> tracks;
		};

		inline ClipBinding Bind(const AnimationClip& clip, const Skeleton& skeleton)
		{
			ClipBinding binding;
			binding.tracks.resize(skeleton.GetBoneCount(), nullptr);
			for (size_t i = 0; i < binding.tracks.size(); ++i)
			{
				const BoneAnimation* track = clip.GetBoneAnimation(skeleton.GetBone(i).Name);
				binding.tracks[i] = (track && !track->Keyframes.empty()) ? track : nullptr;
			}
			return binding;
		}

		// One track at a time (in TICKS), blended between the two keyframes around it.
		inline BoneTransform SampleTrack(const BoneAnimation& track, float ticks)
		{
			using namespace DirectX;
			size_t f0, f1;
			float t;
			track.GetFrameIndices(ticks, f0, f1, t);
			const Keyframe& k0 = track.Keyframes[f0];
			const Keyframe& k1 = track.Keyframes[f1];

			BoneTransform out;
			XMStoreFloat3(&out.translation, XMVectorLerp(XMLoadFloat3(&k0.Translation), XMLoadFloat3(&k1.Translation), t));
			XMStoreFloat4(&out.rotation, XMQuaternionNormalize(XMQuaternionSlerp(XMLoadFloat4(&k0.Rotation), XMLoadFloat4(&k1.Rotation), t)));
			XMStoreFloat3(&out.scale, XMVectorLerp(XMLoadFloat3(&k0.Scale), XMLoadFloat3(&k1.Scale), t));
			return out;
		}

		// The clip at 'seconds' (kept inside the clip: its end shows the LAST pose). Bones the clip does not animate keep their
		// pose from 'bind', which also gives the size of the result.
		inline void Sample(const AnimationClip& clip, const ClipBinding& binding, const Pose& bind, float seconds, Pose& out)
		{
			const float ticks = std::clamp(seconds * clip.GetTicksPerSecond(), 0.0f, clip.GetDuration());
			out.bones.resize(bind.bones.size());
			for (size_t i = 0; i < out.bones.size(); ++i)
			{
				const BoneAnimation* track = i < binding.tracks.size() ? binding.tracks[i] : nullptr;
				out.bones[i] = track ? SampleTrack(*track, ticks) : bind.bones[i];
			}
		}

		// ------------------------------------------------------------ blending
		// weight 0 = a, 1 = b. Rotations take the SHORT way round (q and -q are the same rotation, so a plain lerp of the two can
		// swing the long way), and the result is normalised.
		inline BoneTransform Blend(const BoneTransform& a, const BoneTransform& b, float weight)
		{
			using namespace DirectX;
			BoneTransform out;
			XMStoreFloat3(&out.translation, XMVectorLerp(XMLoadFloat3(&a.translation), XMLoadFloat3(&b.translation), weight));
			XMStoreFloat4(&out.rotation, XMQuaternionNormalize(XMQuaternionSlerp(XMLoadFloat4(&a.rotation), XMLoadFloat4(&b.rotation), weight)));
			XMStoreFloat3(&out.scale, XMVectorLerp(XMLoadFloat3(&a.scale), XMLoadFloat3(&b.scale), weight));
			return out;
		}

		// 'out' may be 'a' or 'b'. Both poses must be for the same skeleton (the smaller size wins if they are not).
		inline void Blend(const Pose& a, const Pose& b, float weight, Pose& out)
		{
			const size_t n = (std::min)(a.bones.size(), b.bones.size());
			weight = std::clamp(weight, 0.0f, 1.0f);
			if (&out != &a && &out != &b) out.bones.resize(n);
			for (size_t i = 0; i < n; ++i)
				out.bones[i] = Blend(a.bones[i], b.bones[i], weight);
			if (&out == &a || &out == &b) out.bones.resize(n);
		}

		// The ease of a transition: slow in, slow out, so a fade does not start or end with a visible kink.
		inline float SmoothStep(float t)
		{
			t = std::clamp(t, 0.0f, 1.0f);
			return t * t * (3.0f - 2.0f * t);
		}

		// ------------------------------------------------------------ chained
		// Every bone's place in the model: its local transform chained onto its parents'.
		inline void ToModelMatrices(const Skeleton& skeleton, const Pose& pose, std::vector<DirectX::XMMATRIX>& out)
		{
			using namespace DirectX;
			out.resize(skeleton.GetBoneCount());
			for (size_t i = 0; i < out.size(); ++i)
			{
				const Bone& bone = skeleton.GetBone(i);
				const XMMATRIX local = i < pose.bones.size() ? ToMatrix(pose.bones[i]) : XMLoadFloat4x4(&bone.LocalTransform);
				// a root bone is placed with the non-bone nodes above it (Bone::RootParentTransform)
				out[i] = bone.ParentIndex < 0 ? local * XMLoadFloat4x4(&bone.RootParentTransform)
				                              : local * out[bone.ParentIndex];
			}
		}

		// ------------------------------------------------------------ out to the GPU
		// The chained transforms, each bone's multiplied by its offset (inverse bind) matrix. The result is
		// TRANSPOSED: the shader multiplies column vectors.
		inline void ToSkinMatrices(const Skeleton& skeleton, const Pose& pose, std::vector<DirectX::XMFLOAT4X4>& out)
		{
			using namespace DirectX;
			std::vector<XMMATRIX> world;
			ToModelMatrices(skeleton, pose, world);
			out.resize(world.size());
			for (size_t i = 0; i < world.size(); ++i)
				XMStoreFloat4x4(&out[i], XMMatrixTranspose(XMLoadFloat4x4(&skeleton.GetBone(i).OffsetMatrix) * world[i]));
		}
	}
}
