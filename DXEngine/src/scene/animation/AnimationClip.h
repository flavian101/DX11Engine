#pragma once
#include <DirectXMath.h>
#include <algorithm>
#include <string>
#include <vector>
#include <map>

namespace DXEngine
{
	//Represent a single keyframe of a bone
	struct Keyframe
	{
		float TimeStamp;
		DirectX::XMFLOAT3 Translation;
		DirectX::XMFLOAT4 Rotation;
		DirectX::XMFLOAT3 Scale;

		Keyframe()
			:
			TimeStamp(0.0f),
			Translation(0.0f, 0.0f, 0.0f),
			Rotation(0.0f, 0.0f, 0.0f, 1.0f),
			Scale(1.0f, 1.0f, 1.0f)
		{
		}
	};

	//Animation Track for a single Bone
	struct BoneAnimation
	{
		std::string BoneName;
		std::vector<Keyframe> Keyframes;

		// Helper to find keyframes for interpolation
		void GetFrameIndices(float time, size_t& frame0, size_t& frame1, float& interpolation)const
		{
			if (Keyframes.empty())
			{
				frame0 = frame1 = 0;
				interpolation = 0.0f;
				return;
			}

			// before the first keyframe: hold the first pose (this used to fall through to the LAST frame)
			if (time < Keyframes.front().TimeStamp)
			{
				frame0 = frame1 = 0;
				interpolation = 0.0f;
				return;
			}
			// the first keyframe AFTER 'time' (binary search: the keyframes are in time order); the one before it starts the segment
			const auto after = std::upper_bound(Keyframes.begin(), Keyframes.end(), time,
				[](float t, const Keyframe& k) { return t < k.TimeStamp; });
			if (after != Keyframes.end())
			{
				frame1 = static_cast<size_t>(after - Keyframes.begin());
				frame0 = frame1 - 1;
				const float dt = Keyframes[frame1].TimeStamp - Keyframes[frame0].TimeStamp;
				interpolation = (dt > 0.0f) ? (time - Keyframes[frame0].TimeStamp) / dt : 0.0f;
				return;
			}

			//if we're past the last keyframe, clamp to last frame
			frame0 = frame1 = Keyframes.size() - 1;
			interpolation = 0.0f;
		}
	};

	class AnimationClip
	{
	public:
		AnimationClip(const std::string& name, float duration)
			: m_Name(name)
			, m_Duration(duration)
			, m_TicksPerSecond(30.0f)  // Default 30 FPS
		{
		}

		//Add Animation data for a bone
		void AddBoneAnimation(const std::string& boneName, const std::vector<Keyframe>& keyframes)
		{
			BoneAnimation boneAnim;
			boneAnim.BoneName = boneName;
			boneAnim.Keyframes = keyframes;
			m_BoneAnimations[boneName] = boneAnim;
		}

		//get animation for a specific bone
		const BoneAnimation* GetBoneAnimation(const std::string& boneName) const
		{
			auto it = m_BoneAnimations.find(boneName);
			return (it != m_BoneAnimations.end()) ? &it->second : nullptr;
		}
		// Properties
		const std::string& GetName() const { return m_Name; }
		// The length in TICKS (the unit the keyframe time stamps are in: what a model file stores) ...
		float GetDuration() const { return m_Duration; }
		// ... and in SECONDS (what a controller plays with): ticks / ticks-per-second. 0 when the clip has no length.
		float GetDurationSeconds() const { return (m_TicksPerSecond > 0.0f && m_Duration > 0.0f) ? m_Duration / m_TicksPerSecond : 0.0f; }
		float GetTicksPerSecond() const { return m_TicksPerSecond; }
		void SetTicksPerSecond(float tps) { m_TicksPerSecond = tps; }

		size_t GetBoneCount() const { return m_BoneAnimations.size(); }
		const std::map<std::string, BoneAnimation>& GetBoneAnimations() const { return m_BoneAnimations; }

	private:
		std::string m_Name;
		float m_Duration;
		float m_TicksPerSecond;
		std::map<std::string, BoneAnimation> m_BoneAnimations;
	};

	//bone Hierachy or simple skeleton
	struct Bone
	{
		std::string Name;
		int ParentIndex;   //-1 root bone
		DirectX::XMFLOAT4X4 OffsetMatrix;            // Transform from mesh space to bone space
		DirectX::XMFLOAT4X4 LocalTransform;          // Local transform relative to parent

		// Only for a ROOT bone (ParentIndex -1): the product of the transforms of the non-bone nodes above it, up to (not
		// including) the model's root node: an FBX "Armature" (rotated 90 degrees, scaled 100), the unit-conversion nodes of a
		// glTF. The offset (inverse bind) matrices are relative to a bone placed WITH them, so the bone's world transform must
		// include them; without it the skinned mesh came out rotated and scaled wrongly (a horse with its head pointing down).
		DirectX::XMFLOAT4X4 RootParentTransform;

		Bone()
			:ParentIndex(-1)
		{
			DirectX::XMStoreFloat4x4(&OffsetMatrix, DirectX::XMMatrixIdentity());
			DirectX::XMStoreFloat4x4(&LocalTransform, DirectX::XMMatrixIdentity());
			DirectX::XMStoreFloat4x4(&RootParentTransform, DirectX::XMMatrixIdentity());
		}
	};


	class Skeleton
	{
	public:
		void AddBone(const Bone& bone)
		{
			m_Bones.push_back(bone);
			m_BoneNameToIndex[bone.Name] = m_Bones.size() - 1;
		}

		size_t GetBoneCount()const { return m_Bones.size(); }
		const Bone& GetBone(size_t index)const { return m_Bones[index]; }
		Bone& GetBone(size_t index) { return m_Bones[index]; }

		int GetBoneIndex(const std::string& boneName) const
		{
			auto it = m_BoneNameToIndex.find(boneName);
			return (it != m_BoneNameToIndex.end()) ? it->second : -1;
		}

		const std::vector<Bone>& GetBones()const { return m_Bones; }
	private:
		std::vector<Bone> m_Bones;
		std::map<std::string, int> m_BoneNameToIndex;
	};


}