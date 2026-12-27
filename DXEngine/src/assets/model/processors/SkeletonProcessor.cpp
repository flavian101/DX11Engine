#include "dxpch.h"
#include "core/Log.h"
#include "SkeletonProcessor.h"
#include "scene/animation/AnimationController.h"
#include "scene/animation/AnimationClip.h"
#include <algorithm>
#include <cmath>

namespace DXEngine
{
	std::shared_ptr<Skeleton> SkeletonProcessor::ProcessSkeleton(const aiScene* scene, const aiMesh* mesh)
	{
		if (!mesh || !mesh->HasBones() || !scene)
		{
			Log::Warning("Import", "SkeletonProcessor: Empty aiScene or emtpy aiMesh");
			return nullptr;
		}

		auto skeleton = std::make_shared<Skeleton>();
		std::unordered_map<std::string, int> boneMapping;                      // name -> its number
		std::vector<std::pair<std::string, DirectX::XMFLOAT4X4>> found;        // every bone and its offset, as they are found

		// ========================================================================
		// PASS 1: Create bones from the bone data of 'mesh', then of all others (get offset matrices)
		// ========================================================================
		const auto add = [&](const std::string& boneName, const DirectX::XMFLOAT4X4& offset)
		{
			if (boneMapping.emplace(boneName, static_cast<int>(found.size())).second) found.push_back({ boneName, offset });
		};
		for (unsigned int i = 0; i < mesh->mNumBones; i++)
			add(mesh->mBones[i]->mName.C_Str(), ConvertMatrix(mesh->mBones[i]->mOffsetMatrix));

		// The other meshes of the model: a character in several pieces (head, coat, boots) has bones that move only one of them. Without
		// them that piece found no bone for its corners, and fell together into one point.
		for (unsigned int m = 0; m < scene->mNumMeshes; m++)
			for (unsigned int i = 0; i < scene->mMeshes[m]->mNumBones; i++)
				add(scene->mMeshes[m]->mBones[i]->mName.C_Str(), ConvertMatrix(scene->mMeshes[m]->mBones[i]->mOffsetMatrix));

		// And the joints that move no corner themselves but carry bones that do ("Root", "Body"): what a clip does to them, and where they
		// stand between two bones, belongs to the bones below.
		if (scene->mRootNode)
		{
			DirectX::XMFLOAT4X4 none;
			DirectX::XMStoreFloat4x4(&none, DirectX::XMMatrixIdentity());
			for (const std::string& joint : JointsBetween(scene, boneMapping)) add(joint, none);
		}

		// In the order they were found, but a bone's parents before it: a pose is chained in one pass from the first bone to the last
		// (AnimationPose::ToModelMatrices).
		std::vector<bool> placed(found.size(), false);
		const auto place = [&](size_t which)
		{
			if (placed[which]) return;
			placed[which] = true;
			Bone bone;
			bone.Name = found[which].first;
			bone.OffsetMatrix = found[which].second;
			bone.ParentIndex = -1; // to be set in the hierarchy pass
			boneMapping[bone.Name] = static_cast<int>(skeleton->GetBoneCount());
			skeleton->AddBone(bone);
		};
		const std::unordered_map<std::string, int> foundAt = boneMapping;
		for (size_t i = 0; i < found.size(); ++i)
		{
			std::vector<size_t> above;
			if (const aiNode* node = scene->mRootNode ? scene->mRootNode->FindNode(found[i].first.c_str()) : nullptr)
				for (node = node->mParent; node; node = node->mParent)
					if (const auto it = foundAt.find(node->mName.C_Str()); it != foundAt.end()) above.push_back(static_cast<size_t>(it->second));
			for (auto it = above.rbegin(); it != above.rend(); ++it) place(*it);
			place(i);
		}
		// ========================================================================
		// PASS 2: Build hierarchy from scene node structure/
		// ========================================================================
		if (scene->mRootNode)
		{
			ProcessNodeHierarchy(scene->mRootNode, scene, skeleton, -1, boneMapping);
		}

		// ========================================================================
		// PASS 3: Validate skeleton
	    // ========================================================================
		if (!ValidateSkeleton(skeleton))
		{
			Log::Warning("Import", "SkeletonProcessor: Skeleton validation failed");
			return nullptr;
		}

		m_BonesProcessed += static_cast<uint32_t>(skeleton->GetBoneCount());

		Log::Trace("Import", "SkeletonProcessor: Created skeleton with " +
			std::to_string(skeleton->GetBoneCount()) + " bones");

		return skeleton;
	}
	namespace
	{
		// Does a clip move this node away from where it stands in the file?
		bool IsMoved(const aiScene* scene, const aiNode* node)
		{
			aiVector3D scaling, position;
			aiQuaternion rotation;
			node->mTransformation.Decompose(scaling, rotation, position);
			const auto turned = [&](const aiQuaternion& q) { return std::fabs(q.w * rotation.w + q.x * rotation.x + q.y * rotation.y + q.z * rotation.z) < 0.99999f; };
			const float reach = (std::max)(position.Length(), 1e-6f) * 1e-3f;
			for (unsigned int a = 0; a < scene->mNumAnimations; ++a)
				for (unsigned int c = 0; c < scene->mAnimations[a]->mNumChannels; ++c)
				{
					const aiNodeAnim* channel = scene->mAnimations[a]->mChannels[c];
					if (channel->mNodeName != node->mName) continue;
					for (unsigned int k = 0; k < channel->mNumPositionKeys; ++k) if ((channel->mPositionKeys[k].mValue - position).Length() > reach) return true;
					for (unsigned int k = 0; k < channel->mNumRotationKeys; ++k) if (turned(channel->mRotationKeys[k].mValue)) return true;
					for (unsigned int k = 0; k < channel->mNumScalingKeys; ++k) if ((channel->mScalingKeys[k].mValue - scaling).Length() > scaling.Length() * 1e-3f) return true;
				}
			return false;
		}

		// true: 'node' or something below it is a bone
		bool Gather(const aiScene* scene, const aiNode* node, bool belowBone, const std::unordered_map<std::string, int>& bones, std::vector<std::string>& out)
		{
			const bool isBone = bones.count(node->mName.C_Str()) > 0;
			bool carries = false;
			for (unsigned int i = 0; i < node->mNumChildren; ++i) carries |= Gather(scene, node->mChildren[i], belowBone || isBone, bones, out);
			if (!isBone && carries && node != scene->mRootNode && ((belowBone && !node->mTransformation.IsIdentity()) || IsMoved(scene, node))) out.push_back(node->mName.C_Str());
			return isBone || carries;
		}
	}
	std::vector<std::string> SkeletonProcessor::JointsBetween(const aiScene* scene, const std::unordered_map<std::string, int>& bones)
	{
		std::vector<std::string> out;
		Gather(scene, scene->mRootNode, false, bones, out);
		return out;
	}
	void SkeletonProcessor::ProcessNodeHierarchy(const aiNode* node, const aiScene* scene, std::shared_ptr<Skeleton> skeleton, int parentIndex, std::unordered_map<std::string, int>& boneMapping)
	{
		if (!node || !skeleton)
		{
			Log::Warning("Import", "SkeletonProcessor: null node or skeleton");
			return;
		}

		std::string nodeName = node->mName.C_Str();
		int currentBoneIndex = -1;

		//check if this node corresponds to a bone
		auto it = boneMapping.find(nodeName);
		if (it != boneMapping.end())
		{
			currentBoneIndex = it->second;
			Bone& bone = skeleton->GetBone(currentBoneIndex);

			//set Parent index
			bone.ParentIndex = parentIndex;

			// A root bone sits under non-bone nodes (an FBX Armature, unit-conversion nodes): their transforms belong to the bone's
			// world transform, because the offset matrices are relative to the bone placed with them. The model's own root node
			// is left out: SceneFactory::Instantiate puts that one on the root entity.
			if (parentIndex < 0)
			{
				DirectX::XMMATRIX chain = DirectX::XMMatrixIdentity();
				for (const aiNode* ancestor = node->mParent; ancestor && ancestor != scene->mRootNode; ancestor = ancestor->mParent)
				{
					const DirectX::XMFLOAT4X4 up = ConvertMatrix(ancestor->mTransformation);
					chain = DirectX::XMMatrixMultiply(chain, DirectX::XMLoadFloat4x4(&up));
				}
				DirectX::XMStoreFloat4x4(&bone.RootParentTransform, chain);
			}

			// Set local transform from node transformation
			bone.LocalTransform = ConvertMatrix(node->mTransformation);

			// Use this bone as parent for children
			parentIndex = currentBoneIndex;

#ifdef DX_DEBUG
			Log::Trace("Import", "  Bone: " + nodeName +
				" (Index: " + std::to_string(currentBoneIndex) +
				", Parent: " + std::to_string(bone.ParentIndex) + ")");
#endif
		}

		//Recursivley process children
		for (unsigned int i = 0; i < node->mNumChildren; i++)
		{
			ProcessNodeHierarchy(node->mChildren[i], scene, skeleton, parentIndex, boneMapping);
		}
	}
	bool SkeletonProcessor::ValidateSkeleton(std::shared_ptr<Skeleton> skeleton) const
	{
		if (!skeleton)
		{
			Log::Warning("Import", "ValidateSkeleton: skeleton is NULL");
			return false;
		}

		if (skeleton->GetBoneCount() == 0)
		{
			Log::Warning("Import", "ValidateSkeleton: skeleton has 0 bones");
			return false;
		}

		Log::Trace("Import", "Validating skeleton with " +
			std::to_string(skeleton->GetBoneCount()) + " bones...");

		// Check for circular dependencies
		std::vector<bool> visited(skeleton->GetBoneCount(), false);

		for (size_t i = 0; i < skeleton->GetBoneCount(); i++)
		{
			// Reset visited for each bone chain check
			std::fill(visited.begin(), visited.end(), false);

			if (!ValidateBoneHierarchy(skeleton, i, visited))
			{
				Log::Warning("Import", "ValidateSkeleton: Invalid hierarchy at bone " +
					std::to_string(i) + " (" + skeleton->GetBone(i).Name + ")");
				return false;
			}
		}

		// Check for orphaned bones (except root)
		int rootCount = 0;
		for (size_t i = 0; i < skeleton->GetBoneCount(); i++)
		{
			const Bone& bone = skeleton->GetBone(i);
			if (bone.ParentIndex == -1)
			{
				rootCount++;
#ifdef DX_DEBUG
				Log::Trace("Import", "  Root bone found: " + bone.Name);
#endif
			}
		}

		if (rootCount == 0)
		{
			Log::Warning("Import", "ValidateSkeleton: No root bone found");
			return false;
		}

		if (rootCount > 1)
		{
			Log::Warning("Import", "ValidateSkeleton: Multiple root bones found (" +
				std::to_string(rootCount) + ") - this is acceptable");
		}

		Log::Trace("Import", "Skeleton validation passed");
		return true;
	}
	bool SkeletonProcessor::ValidateBoneHierarchy(std::shared_ptr<Skeleton> skeleton, int boneIndex, std::vector<bool>& visited) const
	{
		// Out of bounds check
		if (boneIndex < 0 || boneIndex >= static_cast<int>(skeleton->GetBoneCount()))
			return true;  // End of chain

		// Circular dependency check
		if (visited[boneIndex])
		{
			Log::Warning("Import", "Circular dependency detected at bone " +
				std::to_string(boneIndex) + " (" +
				skeleton->GetBone(boneIndex).Name + ")");
			return false;
		}

		visited[boneIndex] = true;

		const Bone& bone = skeleton->GetBone(boneIndex);

		// Validate parent
		if (bone.ParentIndex >= 0)
		{
			if (bone.ParentIndex >= static_cast<int>(skeleton->GetBoneCount()))
			{
				Log::Warning("Import", "Invalid parent index " +
					std::to_string(bone.ParentIndex) + " for bone " +
					std::to_string(boneIndex) + " (" + bone.Name + ")");
				return false;
			}

			// Check parent hierarchy
			return ValidateBoneHierarchy(skeleton, bone.ParentIndex, visited);
		}

		return true;
	}
	DirectX::XMFLOAT4X4 SkeletonProcessor::ConvertMatrix(const aiMatrix4x4& matrix)
	{
		return DirectX::XMFLOAT4X4(
			matrix.a1, matrix.b1, matrix.c1, matrix.d1,
			matrix.a2, matrix.b2, matrix.c2, matrix.d2,
			matrix.a3, matrix.b3, matrix.c3, matrix.d3,
			matrix.a4, matrix.b4, matrix.c4, matrix.d4
		);
	}
}
