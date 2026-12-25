#pragma once
// ============================================================================
// MaterialTools: material files (scene/material/MaterialLibrary.h) in the editor: making one, and putting one on things. The Inspector's
// material panel, the Content Browser and the viewport all ask here. What goes wrong is said in the status bar (EditorContext::notice).
//
// A folder is named as the project stores paths ("assets/materials"); a file that is made shows in the Content Browser a moment later.
// ============================================================================
#include "scene/Scene.h"
#include <memory>
#include <string>
#include <vector>

namespace DXEngine
{
    struct EditorContext;
    struct PickResult;
    class Material;
    namespace Assets { struct AssetEntry; }

    namespace MaterialTools
    {
        // The material of a file, as every object that uses it has it. Null: it could not be read.
        std::shared_ptr<Material> Load(EditorContext& ctx, const std::string& file);

        // ---- making a file: its material (Material::GetFile says its name), or null
        std::shared_ptr<Material> MakeFile(EditorContext& ctx, const std::shared_ptr<Material>& from, const std::string& folder = {});    // looks like 'from'
        std::shared_ptr<Material> MakeNew(EditorContext& ctx, const std::string& folder = {});                                          // a plain one
        // ... of pictures: which is for what is told by their names (TextureNames)
        std::shared_ptr<Material> MakeOf(EditorContext& ctx, const std::vector<std::string>& images, const std::string& folder = {});
        // The pictures of the same thing beside one: "rock_normal.png" and "rock_arm.png" for "rock_diffuse.png". That one is the first.
        std::vector<std::string> SetOf(const Assets::AssetEntry& image, const std::vector<Assets::AssetEntry>& entries);

        // ---- using one
        // Every material of these objects (of what is below one that draws nothing itself). How many objects changed; an undo step.
        size_t PutOn(EditorContext& ctx, const std::vector<Entity>& entities, const std::string& file);
        // The one material that was hit.
        bool PutOnHit(EditorContext& ctx, const PickResult& hit, const std::string& file);

        // The same look, without the file.
        std::shared_ptr<Material> Detached(const std::shared_ptr<Material>& material);
    }
}
