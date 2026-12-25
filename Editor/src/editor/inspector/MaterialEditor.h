#pragma once
// ============================================================================
// MaterialEditor: the material panel, for anything that draws with materials. The Mesh renderer's Inspector section and a Scatter's
// items use the same one.
//
// An asset's materials (a model's) are SHARED by everything made from it, so they are never written to: the first change of one gives
// the owner an OVERRIDE (MaterialFactory::CreateOverride, copy on write) and edits that; Reset drops it again. The scene file saves an
// override as "the model's material + what differs", so the edit survives a reload, an undo and Play.
//
// A slot may also use a material FILE (MaterialLibrary, MaterialTools): one material for many objects. An edit of it is seen on all of them,
// unless "Only for this object" makes an override of it first.
//
//     MaterialEditor::Slots(ctx, overrides, count, [&](size_t i) { return mesh->GetMaterial(i); }, hasTangents);
// ============================================================================
#include <cstddef>
#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace DXEngine
{
    struct EditorContext;
    class Material;
    namespace RHI { class IGraphicsDevice; }

    namespace MaterialEditor
    {
        // Where an edit of the material on screen goes. The panel SHOWS one material but may not WRITE to it: an asset's material is
        // shared, so the first call makes the owner's override and returns that. Every write goes through it, never through the
        // material that is drawn.
        using Edit = std::function<Material&()>;

        // Whose material the one on screen is, which decides what an edit does and what the panel tells the user.
        enum class Origin
        {
            FromModel,      // the asset's own: shared. The first edit makes an override
            Override,       // the owner's override of an asset's material
            Own,            // set on the owner itself: edited in place (shared with whatever else uses the same object)
            Copy,           // the same in a copy of a prefab: a change is that copy's
            File,           // a material file's: edited in place, for everybody
            FileOverride,   // the owner's override of a material file's
        };

        // What was asked for besides an edit: the caller does it AFTER the call (the block may still be using the material).
        struct Wish
        {
            enum class What
            {
                Nothing,
                Reset,      // drop the override
                UseFile,    // the material of 'file' instead
                LeaveFile,  // no file any more
                MakeFile,   // a new file that looks like this
                OnlyHere,   // an override of the file's material
                IntoFile,   // what the override changed goes into the file
                UseGraph,   // the material graph of 'file'; "": none any more
                MakeGraph,  // a new one: 'starter' says which (-1: an empty one)
                OpenGraph,  // the one it has, in its window
            } what = What::Nothing;
            std::string file;
            int starter = -1;
        };

        // One material's block (a tree node titled with its name and a colour swatch). 'index' keeps blocks apart (ImGui ids); 'meshHasTangents'
        // decides whether a normal map gets a warning.
        Wish Draw(Material& shown, const Edit& edit, const std::shared_ptr<RHI::IGraphicsDevice>& device, Origin origin, int index, bool meshHasTangents);

        struct SlotsResult
        {
            bool   changed = false;       // something was edited, an override made or reset, a file taken
            size_t shown = 0;             // blocks drawn (a slot with no material at all draws none)
        };
        // A block per slot 0..count-1 (or per entry of 'overrides' when it has more). Slot i shows overrides[i] when set, else base(i). The
        // first edit of a base material puts an override of it into overrides[i] (the list grows as needed; entries before it stay null);
        // Reset makes overrides[i] null again. 'own' (when given) is asked before a slot's own material is written to, for the one to write
        // to instead: copies of a prefab share theirs (Prefabs::OwnMaterial). It may change 'overrides' itself.
        using OwnOf = std::function<std::shared_ptr<Material>(const std::shared_ptr<Material>&)>;
        SlotsResult Slots(EditorContext& ctx, std::vector<std::shared_ptr<Material>>& overrides, size_t count,
                          const std::function<std::shared_ptr<Material>(size_t)>& base, bool meshHasTangents, int idBase = 0, const OwnOf& own = {});
    }
}
