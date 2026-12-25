#pragma once
// ============================================================================
// PrefabTools: prefabs in the editor (scene/prefab/Prefab.h says what they are). The menu items, the dialog that asks for a name, the strip in
// the Inspector with what a copy has of its own, and carrying it all out.
//
// Asking and doing are apart: a menu or a button only asks (Make, Place, Update ...), because Update and Revert load the scene's contents anew,
// which must not happen while a panel is walking through them. The editor calls Apply at the start of a frame. What is asked for is kept by id.
// ============================================================================
#include "scene/Scene.h"
#include "scene/prefab/Prefab.h"
#include <memory>
#include <string>
#include <vector>

namespace DXEngine
{
    struct EditorContext;
    class RowPlacement;

    class PrefabTools
    {
    public:
        // The Content Browser's payload for a prefab file: its path as text (as AssetsPanel::kModelPayload).
        static constexpr const char* kPayload = "DX_ASSET_PREFAB";

        // ---- asking
        void AskName(EditorContext& ctx, Entity root);                          // the dialog, then Make
        void Make(EditorContext& ctx, Entity root, const std::string& file);
        // Ahead of the camera; 'file' as the project stores paths. Several that are asked for at once stand beside each other; 'row': beside what stands
        // in it already. 'select': it is selected then, with the others of its row; else the selection stays (the user has gone on to something else).
        void Place(const std::string& file, Uuid parent = {}, std::shared_ptr<RowPlacement> row = {}, bool select = true);
        void Update(EditorContext& ctx, Entity copy);
        void Revert(EditorContext& ctx, Entity copy);
        void RevertChange(EditorContext& ctx, Entity copy, const Prefabs::Change& change);
        void Unpack(EditorContext& ctx, Entity copy);
        bool IsPending() const { return !m_Asked.empty(); }
        void Drop() { m_Asked.clear(); }                                        // not now

        // ---- doing what was asked. The selection stays on what it was on; so does 'keep' (entities the editor holds): the result's 'kept',
        // in the same order.
        struct Outcome
        {
            bool ok = true;
            bool newFile = false;                                               // a prefab file was made
            std::string message;                                                // for the status bar
            std::vector<std::string> warnings;
            std::vector<Entity> kept;
        };
        Outcome Apply(EditorContext& ctx, const std::vector<Entity>& keep);

        // ---- drawing
        void DrawMenuItems(EditorContext& ctx, const std::vector<Entity>& chosen);   // inside an open menu, for these entities
        void DrawStrip(EditorContext& ctx, Entity entity);                           // the Inspector's, below the name
        void DrawDialog(EditorContext& ctx);                                         // once a frame, outside every window

        // The stored path a prefab of that name has: assets/prefabs/<name>.dxprefab.
        static std::string PathOf(const std::string& name);
        static std::string NameOfFile(const std::string& file);                      // "assets/prefabs/Lamp.dxprefab" -> "Lamp"
        // "Bulb: Light, intensity"
        static std::string Describe(const Prefabs::Change& change);

    private:
        enum class What { Make, Place, Update, Revert, RevertChange, Unpack };
        struct Request
        {
            What what;
            Uuid entity;
            std::string file;
            Prefabs::Change change;
            std::shared_ptr<RowPlacement> row;
            bool select = true;
        };
        const std::vector<Prefabs::Change>& ChangesOf(EditorContext& ctx, Entity copy);

        std::vector<Request> m_Asked;
        // the dialog
        Uuid m_Naming;
        bool m_OpenDialog = false;
        char m_Name[96] = {};
        // the Inspector's list: made anew a few times a second while it is shown (it compares the whole copy with its file)
        Uuid m_ShownCopy;
        std::vector<Prefabs::Change> m_Shown;
        double m_ShowAgain = 0.0;
    };
}
