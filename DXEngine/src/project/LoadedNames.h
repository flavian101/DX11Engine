#pragma once
// ============================================================================
// LoadedNames: what is loaded goes on under the new names of its files (RenamedFiles). A mesh, a material and a texture are saved under the name
// they were loaded from, so a file that was moved must be known by its new one, or the scene would be saved with the old. Nothing is read again.
// ============================================================================
namespace DXEngine
{
    class ModelLibrary;
    class RenamedFiles;
    class Scene;

    namespace LoadedNames
    {
        // The library's models with their pictures, and what the scene's entities hold: textures, and the names that stand in components.
        // (What a scene only keeps the text of, since it could not be loaded, is not reached: UndoHistory::Rename does it.)
        void Change(ModelLibrary& models, Scene* scene, const RenamedFiles& renamed);
    }
}
