#pragma once
// ============================================================================
// ModelCache: imported models kept ready to load, so a model file (glTF, FBX, OBJ...) is parsed and its meshes are optimised once,
// not every time a scene that uses it is opened.
//
// A cooked model is one file in the cache folder (the app sets it: "<project>/.cache/models") that holds everything ModelLoader made:
// the nodes, the meshes as they go to the GPU with their levels of detail, the materials, the skeleton, the clips, the warnings. The
// pictures are not in it: it names them (files, or for a picture inside a .glb its cooked copy in the TextureCache).
//
// Never stale: the cooked file's name carries a hash of the model's file name, size and time of change, of every import option and of
// kVersion. The other files the model was read from (a .bin, a .mtl) and the pictures it named but did not find are listed inside and
// looked at when it is read. Anything that does not match, or is missing or damaged, simply means the model is read the long way.
//
// No GPU here: CookedModel is plain data (ModelLoader makes the meshes and textures of it). Read and Write may run on any thread.
// ============================================================================
#include "ModelAsset.h"
#include "resources/material/MaterialProperties.h"
#include "resources/material/MaterialTypes.h"
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace DXEngine
{
    class MeshResource;

    struct CookedModel
    {
        struct Texture
        {
            TextureSlot slot = TextureSlot::Diffuse;
            std::string name;                          // the file it was loaded from, or "*0": a picture inside the model
            std::string cooked;                        // for one inside the model: its cooked copy (TextureCache)
        };
        struct MaterialData
        {
            std::string name;
            ShadingModel model = ShadingModel::Lit;
            RenderState state;
            MaterialProperties properties;
            std::vector<Texture> textures;
        };
        struct MeshData
        {
            std::string name;
            std::shared_ptr<MeshResource> resource;
            std::vector<int32_t> materials;            // [drawn submesh] -> materials; -1: none
        };
        struct Missing { std::string name, file; };    // a picture that could not be loaded: its name in the model, the file it was found as ("" = none)

        std::vector<ModelNode> nodes;
        std::vector<MeshData> meshes;
        std::vector<ModelLight> lights;
        std::vector<ModelEffect> effects;
        std::vector<MaterialData> materials;
        std::shared_ptr<Skeleton> skeleton;
        std::vector<std::shared_ptr<AnimationClip>> clips;
        std::vector<std::string> warnings;
        uint32_t lodMeshes = 0;

        std::vector<std::string> files;                // the other files it was read from
        std::vector<Missing> missing;
    };

    namespace ModelCache
    {
        constexpr uint32_t kVersion = 12;    // raise it when what the importer makes of a file changes, or what is stored (2: blended leaves are cut-outs; 3: reflectance, clear coat, light through leaves, specular / glossiness; 4: glass; 5: every animation of a file has a name of its own; 6: a model that was copied finds its own files; 8: packed images by their names, gloss maps; 9: a skeleton of all meshes' bones; 10: lights, vertex colours, a file's own levels of detail; 11: collision shapes, particles, sheets of frames, and a glTF's inner sides stay inside; 12: a glTF's lamps by their numbers)

        // "" turns the cache off (the default). The folder is made when the first model is written.
        void SetDirectory(const std::string& directory);
        std::string Directory();

        // The cooked file for this model with these options (ModelLoadOptions::Key). "" when the cache is off or there is no such model file.
        std::string FileFor(const std::string& model, const std::string& optionsKey);
        // Its name alone: the same for a copy of the model in another folder that kept its time of change (a built game).
        std::string NameFor(const std::string& model, const std::string& optionsKey);

        // False when there is none, or it does not fit what is on the disk now ('why' says which).
        bool Read(const std::string& file, const std::string& model, CookedModel& out, std::string* why = nullptr);

        // The whole cooked file as bytes, and those put on the disk (to a temporary name first).
        std::vector<uint8_t> Pack(const std::string& model, const CookedModel& cooked);
        bool Write(const std::string& file, const std::vector<uint8_t>& bytes, std::string* error = nullptr);
        // Write on a worker: the import does not wait for the disk.
        void WriteLater(const std::string& file, std::vector<uint8_t> bytes);
        void WaitForWrites();

        void Forget(const std::string& file);

        // The cooked pictures (files of the TextureCache) a cooked model needs: what a built game takes along. Empty when it cannot be read.
        std::vector<std::string> CookedPictures(const std::string& file, const std::string& model);

        struct Stats { uint32_t read = 0, written = 0; };
        Stats GetStats();
        void ResetStats();
    }
}
