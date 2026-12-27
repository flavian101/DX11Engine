#include "dxpch.h"
#include "editor/inspector/ComponentEditor.h"
#include "editor/PropertyGrid.h"
#include "editor/ScreenCreation.h"
#include "editor/TransformEditing.h"
#include "editor/EntityBounds.h"
#include "assets/model/ModelImporter.h"

#include "imgui.h"

namespace DXEngine
{
    namespace
    {
        // Position, rotation (as Euler angles kept between frames, so a drag past 90 degrees does not flip) and scale. Every entity has one.
        class TransformEditor final : public ValueComponentEditor<TransformComponent>
        {
        public:
            const char* Name() const override { return "Transform"; }
            ComponentCategory Category() const override { return ComponentCategory::General; }
            // (what is only on the screen is placed by its Screen Rect)
            bool Has(Entity e) const override { return e.Has<TransformComponent>() && ScreenCreation::HasAPlace(e); }
            void OnSelect(Entity) override { m_Euler.Reset(); }

            void Draw(EditorContext& ctx, Entity e) override
            {
                TransformComponent& t = e.Get<TransformComponent>();

                // Several selected: an edit of one number goes to every one of them (that axis only, the rest stay their own), and a
                // row whose values differ between them says so. This is Unity's and Unreal's multi-object editing.
                std::vector<Entity> others;
                if (ctx.selection.Count() > 1 && ctx.selection.Is(e))
                    for (const Entity& s : ctx.selection.All())
                        if (s != e && s.Has<TransformComponent>()) others.push_back(s);
                bool mixedPosition = false, mixedRotation = false, mixedScale = false;
                for (Entity o : others)
                {
                    const TransformComponent& ot = o.Get<TransformComponent>();
                    mixedPosition |= Differs(ot.position, t.position);
                    mixedRotation |= !TransformEditing::SameRotation(ot.rotation, t.rotation);
                    mixedScale    |= Differs(ot.scale, t.scale);
                }
                const DirectX::XMFLOAT3 positionBefore = t.position, scaleBefore = t.scale;
                const DirectX::XMFLOAT3 eulerBefore = m_Euler.Get(t.rotation);
                DirectX::XMFLOAT3 euler = eulerBefore;

                if (PropertyGrid::Begin("transform"))
                {
                    PropertyGrid::Vec3(mixedPosition ? "Position  (mixed)###Position" : "Position###Position", t.position, 0.05f, { 0, 0, 0 });

                    if (PropertyGrid::Vec3(mixedRotation ? "Rotation  (mixed)###Rotation" : "Rotation###Rotation", euler, 0.5f, { 0, 0, 0 }, "%.1f"))
                        t.rotation = m_Euler.Set(euler);

                    const DirectX::XMFLOAT3 before = t.scale;
                    if (PropertyGrid::Vec3(mixedScale ? "Scale  (mixed)###Scale" : "Scale###Scale", t.scale, 0.01f, { 1, 1, 1 }) && m_UniformScale)
                        t.scale = TransformEditing::ApplyUniformScaleEdit(before, t.scale);
                    PropertyGrid::Checkbox("Uniform scale", m_UniformScale);

                    const DirectX::XMFLOAT3 wp = t.WorldPosition();
                    PropertyGrid::Text("World position", "%.2f  %.2f  %.2f", wp.x, wp.y, wp.z);
                    DirectX::XMFLOAT3 lo, hi;                 // what it takes up in the world, everything under it included
                    if (ComputeSubtreeBox(e, lo, hi))
                        PropertyGrid::Text("Size", "%s", ModelImporter::FormatSize(hi.x - lo.x, hi.y - lo.y, hi.z - lo.z).c_str());
                    PropertyGrid::End();
                }
                if (ImGui::SmallButton(others.empty() ? "Reset transform" : "Reset all selected"))
                {
                    for (Entity o : others) o.Get<TransformComponent>() = TransformComponent{};
                    t.position = { 0, 0, 0 };
                    t.rotation = { 0, 0, 0, 1 };
                    t.scale = { 1, 1, 1 };
                    m_Euler.Reset();
                    ctx.MarkEdited();
                }
                else if (!others.empty())
                {
                    std::vector<TransformComponent*> theirs;
                    for (Entity o : others) theirs.push_back(&o.Get<TransformComponent>());
                    TransformEditing::CopyChangedAxes({ positionBefore, t.position, eulerBefore, euler, scaleBefore, t.scale }, theirs.data(), theirs.size());
                }
            }

        private:
            static bool Differs(const DirectX::XMFLOAT3& a, const DirectX::XMFLOAT3& b)
            {
                return std::fabs(a.x - b.x) > 1e-4f || std::fabs(a.y - b.y) > 1e-4f || std::fabs(a.z - b.z) > 1e-4f;
            }

            TransformEditing::EulerCache m_Euler;
            bool m_UniformScale = false;
        };
    }

    std::unique_ptr<IComponentEditor> MakeTransformEditor() { return std::make_unique<TransformEditor>(); }
}
