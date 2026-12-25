#pragma once
#include "MeshResource.h"
#include <memory>
#include <string>
#include <unordered_map>
#include "IndexData.h"
#include "MeshBuffers.h"


namespace DXEngine {
	class Material;
	class Heightfield;
	struct TerrainChunk;
	class InputLayout;
      
    // Main Mesh class - represents a renderable mesh
    class Mesh
    {
    public:
        explicit Mesh(std::shared_ptr<MeshResource> resource,std::shared_ptr<RHI::IGraphicsDevice> device);
        virtual ~Mesh() = default;

        // Resource management
        const std::shared_ptr<MeshResource>& GetResource() const { return m_Resource; }

        // The name a scene file uses for this mesh when it was GENERATED (Mesh::CreateCube ... set it: "primitive/cube?size=2",
        // see utils/AssetNames.h). Empty for any other mesh: an imported model's meshes are named by the model library.
        const std::string& GetSourceName() const { return m_SourceName; }
        void SetSourceName(std::string name) { m_SourceName = std::move(name); }
        void SetResource(std::shared_ptr<MeshResource> resource);

        // Reorders the triangles for the GPU's vertex cache (see MeshResource::OptimizeForRendering) and marks the GPU
        // copy outdated, so it is uploaded again before the next draw. Returns true when something changed.
        bool OptimizeForRendering();
        // Makes the coarser levels of detail (MeshResource::GenerateLods) and marks the GPU copy outdated. Returns the levels made.
        uint32_t GenerateLods(const LodSettings& settings = {});

        // GPU resources
        bool EnsureGPUResources()const;
        void ReleaseGPUResources();
        const MeshBuffers& GetBuffers() const { return m_Buffers; }
        // The buffers for a pass that draws depth alone: the mesh's shape (DepthMesh, laid out as DepthMesh::Layout says), with the first
        // texture coordinate when a cut-out's picture is needed. Asking starts making them, on another thread; until they are ready, and for
        // a mesh that has none, null: draw GetBuffers() then, it is the same picture.
        const MeshBuffers* GetDepthBuffers(bool texCoords) const;
        // Before the device goes (Renderer::Shutdown): waits for the ones being made, and calls off all that nobody has begun.
        static void FinishDepthBuffers();

        // Material management
        void SetMaterial(std::shared_ptr<Material> material);
        void SetMaterial(size_t submeshIndex, std::shared_ptr<Material> material);
        const std::shared_ptr<Material>& GetMaterial(size_t submeshIndex = 0) const;
        void Bind(RHI::ICommandBuffer* cmd) const;
        const std::vector<std::shared_ptr<Material>>& GetMaterials() const { return m_Materials; }

        // Properties
        bool IsValid() const;
        size_t GetSubmeshCount() const;      // the explicit submesh ranges: 0 for a mesh that is simply drawn whole

        // How many draws ONE instance of this mesh makes (and how many material slots it can have): one per submesh range, or ONE
        // when it has no ranges, because the whole mesh is then a single draw. Everything that walks a mesh's submeshes (the
        // extraction of draws and of shadow casters, the Inspector's material list) asks this, so none of them can disagree
        // about a mesh that has no ranges: a list built from GetSubmeshCount() alone is EMPTY for it.
        size_t GetDrawnSubmeshCount() const;
        size_t GetVertexCount()const;
        size_t GetIndexCount()const;
        bool HasMaterial(size_t submeshIndex = 0) const;

        // Bounding information
        const BoundingBox& GetBoundingBox() const;
        const BoundingSphere& GetBoundingSphere() const;

        // Debug
        std::string GetDebugInfo() const;
        size_t GetTotalMemoryUsage() const;

        // Factory methods
        static std::shared_ptr<Mesh> CreateQuad(std::shared_ptr<RHI::IGraphicsDevice> device, float width = 1.0f, float height = 1.0f);
        static std::shared_ptr<Mesh> CreateCube(std::shared_ptr<RHI::IGraphicsDevice> device, float size = 1.0f);
        static std::shared_ptr<Mesh> CreateSphere(std::shared_ptr<RHI::IGraphicsDevice> device, float radius = 1.0f, uint32_t segments = 32);
        static std::shared_ptr<Mesh> CreatePlane(std::shared_ptr<RHI::IGraphicsDevice> device, float width = 10.0f, float depth = 10.0f,
            uint32_t widthSegments = 10, uint32_t depthSegments = 10);

        // A terrain made from a height grid. It has no source name (no name a scene file could use), so a scene that holds one
        // is saved with a warning and Play / Undo in the editor refuse it until terrains get a name (see ROADMAP, P6).
        static std::shared_ptr<Mesh> CreateTerrain(std::shared_ptr<RHI::IGraphicsDevice> device, const Heightfield& heightfield,
            float uvRepeat = 1.0f);

        // One chunk of a terrain (see MeshResource::CreateTerrainChunk): in the terrain's own space, so every chunk is placed by
        // the same transform. No source name either.
        static std::shared_ptr<Mesh> CreateTerrainChunk(std::shared_ptr<RHI::IGraphicsDevice> device, const Heightfield& heightfield,
            const TerrainChunk& chunk, float uvRepeat = 1.0f);

    protected:
        virtual void OnResourceChanged();
        virtual void OnMaterialChanged(size_t submeshIndex);

    private:
        void InvalidateGPUResources();
        void DropDepthBuffers();                         // before the resource changes: a job may be reading it
        void EnsureMaterialSlots();

    private:
        std::shared_ptr<RHI::IGraphicsDevice> m_Device; // use a std::weak_ptr and Test if it still works
        std::shared_ptr<MeshResource> m_Resource;
        std::string m_SourceName;                        // see GetSourceName()
        mutable MeshBuffers m_Buffers;
        std::vector<std::shared_ptr<Material>> m_Materials;
        mutable bool m_GPUResourcesDirty = true;
        struct DepthCopy;
        mutable std::shared_ptr<DepthCopy> m_DepthCopies[2];         // [with texture coordinates]; null = nobody asked yet
    };

   
    // Mesh loading / creation utilities
        namespace MeshUtils
        {
            // Generate common mesh shapes
            std::shared_ptr<MeshResource> GenerateQuad(float width = 1.0f, float height = 1.0f,
                bool generateNormals = true, bool generateTangents = true);

            std::shared_ptr<MeshResource> GenerateCube(float size = 1.0f,
                bool generateNormals = true, bool generateTangents = true);

            std::shared_ptr<MeshResource> GenerateSphere(float radius = 1.0f, uint32_t rings = 32, uint32_t segments = 32,
                bool generateNormals = true, bool generateTangents = true);

            std::shared_ptr<MeshResource> GenerateCylinder(float radius = 1.0f, float height = 2.0f,
                uint32_t segments = 32, uint32_t rings = 1,
                bool generateNormals = true, bool generateTangents = true);

            std::shared_ptr<MeshResource> GeneratePlane(float width = 10.0f, float depth = 10.0f,
                uint32_t widthSegments = 10, uint32_t depthSegments = 10,
                bool generateNormals = true, bool generateTangents = true);

            // Mesh processing utilities
            void ComputeNormals(VertexData& vertices, const IndexData& indices);
            void ComputeTangents(VertexData& vertices, const IndexData& indices);
            void ComputeBounds(const VertexData& vertices, BoundingBox& box, BoundingSphere& sphere);


            // Validation
            bool ValidateMesh(const MeshResource& resource, std::string& errorMessage);
        }
}

