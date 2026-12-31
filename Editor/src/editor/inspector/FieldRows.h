#pragma once
#include "scene/ComponentFields.h"
#include "scene/Scene.h"
#include <initializer_list>
#include <optional>
#include <vector>

namespace DXEngine
{
    struct EditorContext;

    // How a section shows a setting where that is not as its description says. What is not given is as described.
    struct RowAs
    {
        const char* name = nullptr;                      // its label
        const char* hint = nullptr;                      // its tooltip
        const char* format = nullptr;                    // "at once", where a 0 means that
        const char* none = nullptr;                      // an entity, a file or several layers: what it says without one
        const char* usualLayer = nullptr;                // a layer: the one it is on without a choice, here
        std::optional<double> lowest, highest;           // no further than this (an inner cone is not wider than the outer one)
    };

    // ==================================================================
    // FieldRows: the rows of a component that is described setting by setting (scene/ComponentFields.h). Its names, limits, units, choices and
    // tooltips are the description's; a section only says which rows, in which order and when.
    //
    //     FieldRows rows = FieldRows::Of<MoverComponent>(ctx, e);
    //     PropertyGrid::Begin("mover");
    //     rows.Row("offset");
    //     rows.RowIf(bool(m.trigger), "stay");           // (a setting that means nothing right now is not shown)
    //     PropertyGrid::End();
    //     rows.Rest();
    //
    // Rest draws every setting the section did not speak of, so a new one is there from the day it is described. What a section draws in a way of its
    // own (nine squares for a place of the screen) it says with Leave. A section that is nothing but Rest is what a component without an editor gets.
    //
    // A key that is not in the description is a mistake in the code: it throws.
    // ==================================================================
    class FieldRows
    {
    public:
        FieldRows(EditorContext& ctx, Entity entity, const ComponentDescription& of, void* component);
        template<class T> static FieldRows Of(EditorContext& ctx, Entity e) { return { ctx, e, *ComponentRegistry::Get().Find<T>()->description, &e.Get<T>() }; }

        // Between PropertyGrid::Begin and End. True in the frame it was changed. Marks what is no value widget (a choice, an entity, a file) as an edit itself.
        bool Row(const char* key, const RowAs& as = {});
        bool RowIf(bool shown, const char* key, const RowAs& as = {});
        void Leave(std::initializer_list<const char*> keys);

        // Rows under a header of their own, which holds its PropertyGrid. True when it is open: what is no row of this list is drawn only then. While it is
        // closed the rows are not drawn, but they are spoken of. Always followed by EndGroup.
        bool BeginGroup(const char* label, bool defaultOpen = true);
        void EndGroup();

        // Everything that was not spoken of, as a grid of its own. After the last row.
        bool Rest();

    private:
        const ComponentField& Take(const char* key);
        bool Draw(const ComponentField& field, const RowAs& as);

        EditorContext& m_Ctx;
        Entity m_Entity;
        const ComponentDescription& m_Of;
        void* m_Component;
        std::vector<bool> m_Taken;                       // by field
        bool m_Closed = false;                           // in a group that is closed
    };
}
