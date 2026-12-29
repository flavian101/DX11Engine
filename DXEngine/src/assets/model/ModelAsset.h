#pragma once
// ============================================================================
// ModelAsset: what the importer produces for one model file. IMMUTABLE DATA, shared by every instance: the node tree
// (names + local transforms + which meshes hang on which node), the meshes, their materials, the skeleton and the clips.
//
// It is not an object that lives in the world. Scene::Instantiate (SceneFactory::Instantiate) turns it into entities;
// from then on the scene owns the instance and the asset only supplies the shared data (meshes, materials, skeleton,
// clips). This replaces the Model class, which was both the import result and a thing with a position and an animation.
// ============================================================================
#include "particles/ParticleSim.h"
#include "scene/animation/AnimationClip.h"
#include <DirectXMath.h>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace DXEngine
{
    class Mesh;
    class Material;

    // Is a node of the file there to be bumped into (processors/CollisionImport.h)? Each instance gets a Collider from it.
    enum class ModelSolid : uint32_t { No, Exact, Wrap };           // its triangles as they are; one tight wrap round them

    struct ModelNode
    {
        std::string name;
        int         parent = -1;                       // index of the parent node; -1 only for the root (nodes[0])
        DirectX::XMFLOAT3 position = { 0.0f, 0.0f, 0.0f };      // local transform
        DirectX::XMFLOAT4 rotation = { 0.0f, 0.0f, 0.0f, 1.0f };  // quaternion
        DirectX::XMFLOAT3 scale    = { 1.0f, 1.0f, 1.0f };
        std::vector<uint32_t> meshes;                  // indices into ModelAsset::meshes
        ModelSolid  solid = ModelSolid::No;
        bool        seen = true;                       // false: its meshes are only there to be bumped into
    };

    struct ModelMesh
    {
        std::string           name;
        std::shared_ptr<Mesh> mesh;
        bool                  skinned = false;         // the vertices carry bone indices and weights
        bool                  seen = true;             // false: a collision shape (ModelNode::seen), not part of the picture
    };

    // A lamp or a sun of the file, on one of its nodes (processors/LightImport.h). Each instance gets a Light of its own from it.
    struct ModelLight
    {
        enum class Kind : uint32_t { Directional, Point, Spot };
        std::string name;
        uint32_t    node = 0;
        Kind        kind = Kind::Point;
        DirectX::XMFLOAT3 color{ 1.0f, 1.0f, 1.0f };
        float       intensity = 1.0f;
        float       range = 10.0f;                              // metres (point, spot)
        float       innerConeDegrees = 20.0f, outerConeDegrees = 30.0f;     // spot, from its middle to its edge
        bool        inverseSquare = false;                      // fades as real light does, not as the engine's gentle curve
        DirectX::XMFLOAT3 position{ 0.0f, 0.0f, 0.0f };         // on its node
        DirectX::XMFLOAT3 direction{ 0.0f, 0.0f, 1.0f };        // the way it shines, on its node, of length 1
    };

    // Something that burns, smokes or falls, on one of its nodes (GltfNotes.h). Each instance gets a Particle emitter from it.
    struct ModelEffect
    {
        std::string name;
        uint32_t    node = 0;
        Particles::EmitterSettings settings;                    // its picture: the file, where it lies on this disk
    };

    class ModelAsset
    {
    public:
        std::string name;                              // file name without folders
        std::string sourcePath;                        // where it was imported from

        std::vector<ModelNode> nodes;                  // nodes[0] is the root; a parent always comes before its children
        std::vector<ModelMesh> meshes;
        std::vector<ModelLight> lights;
        std::vector<ModelEffect> effects;
        std::vector<std::shared_ptr<Material>>      materials;   // every material the meshes use, each once
        std::shared_ptr<Skeleton>                   skeleton;    // null when nothing in the file is skinned
        std::vector<std::shared_ptr<AnimationClip>> clips;

        // Problems found while importing that did not stop the import (a texture that could not be read, a clip without a
        // skeleton, ...). The editor shows them: an import that quietly drops things is worse than one that says so.
        std::vector<std::string> warnings;

        // How long the import took, in seconds (0 for an asset made in code). For the import report.
        struct LoadTimes
        {
            double read = 0;              // the file parsed (assimp)
            double textures = 0;          // the textures made ready and uploaded (side by side, see TextureLoader::Prefetch)
            double build = 0;             // meshes, materials, skeleton, animations
            double lods = 0;              // the levels of detail made (part of build)
            double total = 0;
            uint32_t textureCount = 0;    // textures loaded for it
            uint32_t lodMeshes = 0;       // meshes that got coarser levels
            bool     cooked = false;      // read from its cooked copy (ModelCache): nothing was parsed or optimised
        } loadTimes;

        // ---- building (the importer, tests)
        // 'local' is the node's transform relative to its parent, in the engine's row-vector convention.
        uint32_t AddNode(const std::string& nodeName, int parent, const DirectX::XMFLOAT4X4& local);
        uint32_t AddNode(const ModelNode& node);
        uint32_t AddMesh(const std::string& meshName, std::shared_ptr<Mesh> mesh);   // 'skinned' is read from the vertex layout
        void     AttachMesh(uint32_t node, uint32_t mesh);

        // A uniform scale on the whole model (the root node carries it: every instance gets it).
        void ApplyScale(float factor);
        // The file is Z-up (Blender, 3ds Max, CAD): a quarter turn about X on the root node makes its up the engine's +Y (it expects
        // the importer's left-handed conversion: ModelLoadOptions::makeLeftHanded).
        void TurnZUpToYUp();

        // The box around every mesh at its node, in the model's space (the root node's scale and turn included): what one instance
        // placed with an identity transform covers, in metres. False when there is nothing to measure. Collision shapes count only when there is nothing else.
        bool ComputeBounds(DirectX::XMFLOAT3& min, DirectX::XMFLOAT3& max) const;

        // ---- queries
        bool   IsSkinned() const { return skeleton && skeleton->GetBoneCount() > 0; }
        size_t GetTotalVertexCount() const;
        size_t GetTotalTriangleCount() const;          // (what is seen)
        size_t GetSolidCount() const;                  // nodes that are bumped into
        size_t GetMemoryUsage() const;

        // Everything wrong with the structure, one line each (empty = fine): a node whose parent does not come first, a
        // mesh index that does not exist, a null mesh, skinned meshes without a skeleton, a clip that is null, a light or an effect on no node.
        std::vector<std::string> Validate() const;
    };

    // true when the mesh's vertices carry bone indices AND weights
    bool MeshHasSkinning(const Mesh& mesh);
}
