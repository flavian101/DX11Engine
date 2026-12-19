#pragma once
#include "editor/modes/EditorMode.h"
#include "scene/rock/Rock.h"
#include "scene/Uuid.h"
#include <string>

namespace DXEngine
{
    struct RockComponent;

    // ==================================================================
    // Rock mode: the selected rock (a Rock component, scene/rock), in three tabs. With no rock selected it makes one from a preset.
    //
    //   Shape    a preset to start from, the seed (a different rock of the same kind), its size, and the settings that make it a stone:
    //            lumps, flat broken faces, cracks, layered ledges, a taper, weathering, a flat base, smooth or faceted. Sculpting stays.
    //   Sculpt   brushes on the rock in the viewport: Grab, Inflate, Smooth, Flatten, Chisel, Roughen (keys 1 .. 6). Shift: the other
    //            way (Inflate pushes in, Chisel fills up to its plane). Mirror: the same on the other side. A stroke is one undo step.
    //   Look     the colours baked into it: the stone's colour, patches, dark cracks and hollows, worn edges, and moss, snow or sand on
    //            what faces up. The material (in the Mesh renderer section) can add a texture, laid on from the side it faces.
    //
    //   [ ]  or  Ctrl + wheel  brush size
    //
    // A rock can be saved as a rock file (.dxrock, RockAsset) of the project: then placed again (here, with no rock selected) and scattered
    // over terrains by foliage types (Foliage mode, a type's Rock). Edits to a linked rock are written to its file when each one ends, and
    // every rock and terrain in the scene that uses the file shows them.
    // ==================================================================
    class RockMode final : public IEditorMode
    {
    public:
        enum class Tab : uint8_t { Shape, Sculpt, Look };

        EditorModeId Id() const override { return EditorModeId::Rock; }
        const char* Name() const override { return "Rock"; }
        const char* Tooltip() const override { return "Make a rock from a preset, shape it with settings, sculpt it and colour it.  (Shift+5)"; }
        void OnExit(EditorContext& ctx) override;
        bool DrawPanel(EditorContext& ctx) override;
        bool OnViewport(EditorContext& ctx, const ViewportInput& in) override;
        bool HandleKeys(EditorContext& ctx) override;
        bool ShowsGizmo(const EditorContext& ctx) const override;

        Tab tab = Tab::Shape;
        RockSculpting::Tool tool = RockSculpting::Tool::Inflate;
        float radius = 0.35f;                 // metres in the world
        float strength = 0.5f;
        bool mirror = false;

        // Makes a rock from 'preset' where the camera looks (on the ground, where there is some), selects it and enters Rock mode.
        Entity CreateRock(EditorContext& ctx, const char* preset);
        // The same with the rock of the file 'stored' (a project path), linked to it. Invalid when the file could not be read (the Console says why).
        Entity CreateFromFile(EditorContext& ctx, const std::string& stored);

    private:
        bool ShapeTab(EditorContext& ctx, Entity rock);
        bool SculptTab(EditorContext& ctx, Entity rock);
        bool LookTab(EditorContext& ctx, Entity rock);
        bool CreatePanel(EditorContext& ctx);
        void EndStroke(EditorContext& ctx);
        Entity Place(EditorContext& ctx, Entity rock);          // where the camera looks, selected, in Rock mode
        bool FileRow(EditorContext& ctx, Entity rock);
        // A linked rock that changed since it was last written: its file now (once no edit is under way, unless 'now'), then the rest of
        // the scene that uses the file.
        void WriteBack(EditorContext& ctx, Entity rock, bool now = false);
        void Remember(const Uuid& id, const RockComponent& rock);

        // the stroke under way
        bool m_Stroking = false;
        bool m_Changed = false;                  // the stroke moved a point: one undo step when it ends
        entt::entity m_StrokeRock = entt::null;
        RockSculpting::Dab m_Dab;                // Flatten / Chisel: its plane, chosen when the stroke started
        DirectX::XMFLOAT3 m_GrabPoint{};         // Grab: where the brush was (world), on the plane facing the camera
        DirectX::XMFLOAT3 m_GrabNormal{};
        Tab m_ShownTab = Tab::Sculpt;            // unlike 'tab' at first: the tab bar opens on the chosen tab
        int m_Preset = 0;                        // the preset "Create rock" makes
        const char* m_FileProblem = nullptr;     // why the last rock file could not be used or written

        // What the linked rock's file holds, as this mode last wrote it (or found it): an edit is a difference from this.
        struct Written
        {
            Uuid rock;
            std::string asset;
            RockShape shape;
            RockLook look;
            RockSculpt sculpt;
            std::string preset;
            bool valid = false;
        } m_Written;
    };
}
