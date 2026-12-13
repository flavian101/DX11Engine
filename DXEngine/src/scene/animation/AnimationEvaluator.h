#pragma once
#include <algorithm>
#include "AnimationClip.h"
#include "AnimationPose.h"
#include <DirectXMath.h>
#include <vector>

namespace DXEngine
{
	namespace AnimationMath
	{
		inline DirectX::XMFLOAT3 LerpVector(const DirectX::XMFLOAT3& a, const DirectX::XMFLOAT3& b, float t)
		{
			DirectX::XMVECTOR va = DirectX::XMLoadFloat3(&a);
			DirectX::XMVECTOR vb = DirectX::XMLoadFloat3(&b);
			DirectX::XMVECTOR result = DirectX::XMVectorLerp(va, vb, t);

			DirectX::XMFLOAT3 output;
			DirectX::XMStoreFloat3(&output, result);
			return output;
		}
		
		inline DirectX::XMFLOAT4 SlerpQuaternion(const DirectX::XMFLOAT4& a, const DirectX::XMFLOAT4& b, float t)
		{
			DirectX::XMVECTOR qa = DirectX::XMLoadFloat4(&a);
			DirectX::XMVECTOR qb = DirectX::XMLoadFloat4(&b);
			DirectX::XMVECTOR result = DirectX::XMQuaternionSlerp(qa, qb, t);
			DirectX::XMFLOAT4 output;
			DirectX::XMStoreFloat4(&output, result);

			return output;
		}

		inline Keyframe InterpolateKeyframes(const Keyframe& k0, const Keyframe& k1, float t)
		{
			Keyframe result;
			result.TimeStamp = k0.TimeStamp + (k1.TimeStamp - k0.TimeStamp) * t;
			result.Translation = LerpVector(k0.Translation, k1.Translation, t);
			result.Rotation = SlerpQuaternion(k0.Rotation, k1.Rotation, t);
			result.Scale = LerpVector(k0.Scale, k1.Scale, t);
			return result;
		}

	}

	// One clip, one moment, straight to skinning matrices. For mixing clips, sample Poses (AnimationPose.h) and blend them: this is
	// the one-clip shortcut (a controller keeps its own bindings and bind pose; this builds them on every call).
	class AnimationEvaluator
	{
	public:
		AnimationEvaluator() = default;

		// 'time' is in seconds (the keyframes are in ticks); it is kept inside the clip, so a time at the very end shows the LAST
		// pose (wrapping it showed the first one, and a clip that ends flashed back to its start).
		void Evaluate(const AnimationClip& clip,
			const Skeleton& skeleton,
			float time,
			std::vector<DirectX::XMFLOAT4X4>& outBoneMatrices)
		{
			Pose bind, pose;
			AnimationPose::BindPose(skeleton, bind);
			AnimationPose::Sample(clip, AnimationPose::Bind(clip, skeleton), bind, time, pose);
			AnimationPose::ToSkinMatrices(skeleton, pose, outBoneMatrices);
		}
	};
}
