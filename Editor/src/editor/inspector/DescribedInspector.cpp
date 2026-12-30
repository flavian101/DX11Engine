#include "dxpch.h"
#include "editor/inspector/ComponentEditor.h"
#include "editor/inspector/FieldRows.h"

#include "imgui.h"

namespace DXEngine
{
    namespace
    {
        // A component nobody wrote a section for, but that is described: a row for each setting, in the order they are described. What a game adds to the
        // engine is in the Inspector, and in Add component, from its description alone.
        class DescribedEditor final : public IComponentEditor
        {
        public:
            explicit DescribedEditor(const ComponentType& type) : m_Of(type.description), m_Id(type.id), m_Has(type.has), m_Remove(type.remove) {}

            const char* Name() const override { return m_Of->name.c_str(); }
            ComponentCategory Category() const override { return ComponentCategory::Gameplay; }
            entt::id_type Component() const override { return m_Id; }
            bool Has(Entity e) const override { return e.IsValid() && m_Has(*e.GetScene(), e.Id()); }
            bool Removable(Entity) const override { return true; }
            void Remove(EditorContext&, Entity e) override { m_Remove(*e.GetScene(), e.Id()); }
            bool CanAdd(const EditorContext&, Entity e) const override { return !Has(e); }
            bool AddMenu(EditorContext&, Entity e) override
            {
                if (!ImGui::MenuItem(Name())) return false;
                m_Of->add(*e.GetScene(), e.Id());
                return true;
            }

            bool CanCopy() const override { return true; }
            std::shared_ptr<const void> CopyValues(Entity e) const override { return Has(e) ? m_Of->copyOf(Its(e)) : nullptr; }
            bool PasteValues(EditorContext&, Entity e, const void* values) override
            {
                if (!Has(e) || !values) return false;
                m_Of->take(Its(e), values);
                return true;
            }
            bool CanReset() const override { return true; }
            void Reset(EditorContext&, Entity e) override { if (Has(e)) m_Of->take(Its(e), m_Of->usual.get()); }

            void Draw(EditorContext& ctx, Entity e) override { FieldRows(ctx, e, *m_Of, Its(e)).Rest(); }

        private:
            void* Its(Entity e) const { return m_Of->of(*e.GetScene(), e.Id()); }

            std::shared_ptr<const ComponentDescription> m_Of;
            entt::id_type m_Id;
            bool (*m_Has)(const Scene&, entt::entity);
            void (*m_Remove)(Scene&, entt::entity);
        };
    }

    std::unique_ptr<IComponentEditor> MakeDescribedEditor(const ComponentType& type) { return std::make_unique<DescribedEditor>(type); }
}
