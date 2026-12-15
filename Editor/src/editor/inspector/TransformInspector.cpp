#include "dxpch.h"
#include "editor/inspector/ComponentEditor.h"
#include "editor/PropertyGrid.h"
#include "editor/TransformEditing.h"
#include "editor/EntityBounds.h"
#include "assets/model/ModelImporter.h"

#include "imgui.h"

namespace DXEngine
{
    namespace
    {
        // Position, rotation (as Euler angles kept between frames, so a drag past 90 degrees does not flip) and scale. Every entity has one.
        class TransformEditor final : public IComponentEditor
        {
        public:
            const char* Name() const override { return "Transform"; }
            ComponentCategory Category() const override { return ComponentCategory::General; }
            bool Has(Entity e) const override { return e.Has<TransformComponent>(); }
            void OnSelect(Entity) override { m_Euler.Reset(); }

            void Draw(EditorContext&, Entity e) override
            {
                TransformComponent& t = e.Get<TransformComponent>();

                if (PropertyGrid::Begin("transform"))
                {
                    PropertyGrid::Vec3("Position", t.position, 0.05f, { 0, 0, 0 });

                    DirectX::XMFLOAT3 euler = m_Euler.Get(t.rotation);
                    if (PropertyGrid::Vec3("Rotation", euler, 0.5f, { 0, 0, 0 }, "%.1f"))
                        t.rotation = m_Euler.Set(euler);

                    const DirectX::XMFLOAT3 before = t.scale;
                    if (PropertyGrid::Vec3("Scale", t.scale, 0.01f, { 1, 1, 1 }) && m_UniformScale)
                        t.scale = TransformEditing::ApplyUniformScaleEdit(before, t.scale);
                    PropertyGrid::Checkbox("Uniform scale", m_UniformScale);

                    const DirectX::XMFLOAT3 wp = t.WorldPosition();
                    PropertyGrid::Text("World position", "%.2f  %.2f  %.2f", wp.x, wp.y, wp.z);
                    DirectX::XMFLOAT3 lo, hi;                 // what it takes up in the world, everything under it included
                    if (ComputeSubtreeBox(e, lo, hi))
                        PropertyGrid::Text("Size", "%s", ModelImporter::FormatSize(hi.x - lo.x, hi.y - lo.y, hi.z - lo.z).c_str());
                    PropertyGrid::End();
                }
                if (ImGui::SmallButton("Reset transform"))
                {
                    t.position = { 0, 0, 0 };
                    t.rotation = { 0, 0, 0, 1 };
                    t.scale = { 1, 1, 1 };
                    m_Euler.Reset();
                }
            }

        private:
            TransformEditing::EulerCache m_Euler;
            bool m_UniformScale = false;
        };
    }

    std::unique_ptr<IComponentEditor> MakeTransformEditor() { return std::make_unique<TransformEditor>(); }
}
