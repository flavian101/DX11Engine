#include "dxpch.h"
#include "editor/inspector/ArrivalField.h"
#include "editor/inspector/ComponentEditor.h"
#include "editor/inspector/FieldRows.h"
#include "editor/inspector/InputFields.h"
#include "editor/inspector/TriggerField.h"
#include "editor/EditorContext.h"
#include "editor/PropertyGrid.h"
#include "editor/SoundCreation.h"
#include "game/SceneChanger.h"
#include "input/InputActions.h"
#include "physics/TriggerComponent.h"
#include "ui/Font.h"
#include "ui/ScreenComponents.h"
#include "ui/ScreenLayout.h"
#include <algorithm>
#include <cstdio>

#include "imgui.h"

namespace DXEngine
{
    namespace
    {
        // What the five have in common. All but the rect itself need one: it comes with them.
        template<typename T>
        class ScreenEditor : public ValueComponentEditor<T>
        {
        public:
            ComponentCategory Category() const override { return ComponentCategory::Screen; }
            bool Removable(Entity) const override { return true; }
            void Remove(EditorContext&, Entity e) override { e.Remove<T>(); }
            bool CanAdd(const EditorContext&, Entity e) const override { return !e.Has<T>(); }
            bool AddMenu(EditorContext&, Entity e) override
            {
                if (!ImGui::MenuItem(this->Name())) return false;
                if constexpr (!std::is_same_v<T, ScreenRectComponent>)
                    if (!e.Has<ScreenRectComponent>()) e.Add<ScreenRectComponent>();
                if (!e.Has<T>()) e.Add<T>();
                return true;
            }

        protected:
            static void NeedsARect(EditorContext& ctx, Entity e)
            {
                if (e.Has<ScreenRectComponent>()) return;
                PropertyGrid::Note("It has no Screen rect: it is nowhere on the screen.");
                if (ImGui::SmallButton("Add a Screen rect")) { e.Add<ScreenRectComponent>(); ctx.MarkEdited(); }
            }
        };

        // The nine places of a screen, as nine squares: a click puts the rect there, without a distance.
        class ScreenRectEditor final : public ScreenEditor<ScreenRectComponent>
        {
        public:
            const char* Name() const override { return "Screen Rect"; }

            void Draw(EditorContext& ctx, Entity e) override
            {
                ScreenRectComponent& r = e.Get<ScreenRectComponent>();
                if (!PropertyGrid::Begin("screen rect")) return;
                PropertyGrid::Label("Place", "The point of the screen (or of what it is in) it keeps to, whatever the window's shape. A click puts it there; its distance goes on from there.");
                DrawPlaces(ctx, r);
                FieldRows rows = FieldRows::Of<ScreenRectComponent>(ctx, e);
                rows.Leave({ "anchor", "pivot" });
                for (const char* key : { "offset", "size", "fillWidth", "fillHeight" }) rows.Row(key);
                rows.RowIf(r.fillWidth || r.fillHeight, "margin");
                for (const char* key : { "opacity", "order", "visible" }) rows.Row(key);
                PropertyGrid::End();

                const bool own = e.Has<TriggerComponent>();
                const bool open = rows.BeginGroup("When it is seen");
                rows.Row("trigger", { .none = own ? "Its own Trigger" : "Nothing (seen from the start)" });
                for (const char* key : { "delay", "fadeIn", "fadeOut" }) rows.Row(key);
                rows.Row("seconds", { .format = r.seconds > 0.0f ? nullptr : "as long as it lasts" });
                rows.RowIf(own || r.trigger, "once");
                rows.EndGroup();
                rows.Rest();
                if (!open) return;
                if (r.trigger && ctx.scene && !TriggerField::Of(*ctx.scene, r.trigger).IsValid()) PropertyGrid::Note("There is no such Trigger any more: it is never seen.");
                else if (ScreenLayout::ComesLater(*ctx.scene, e)) PropertyGrid::Note("Here it is shown while it is selected.");
            }

        private:
            static void DrawPlaces(EditorContext& ctx, ScreenRectComponent& r)
            {
                const float cell = ImGui::GetFrameHeight() * 0.72f;
                const ImVec2 at = ImGui::GetCursorScreenPos();
                ImDrawList* dl = ImGui::GetWindowDrawList();
                for (int y = 0; y < 3; ++y)
                    for (int x = 0; x < 3; ++x)
                    {
                        const DirectX::XMFLOAT2 place{ x * 0.5f, y * 0.5f };
                        const bool here = r.anchor.x == place.x && r.anchor.y == place.y;
                        const ImVec2 p(at.x + x * cell * 1.5f, at.y + y * cell);
                        ImGui::SetCursorScreenPos(p);
                        ImGui::PushID(y * 3 + x);
                        if (ImGui::InvisibleButton("##place", ImVec2(cell * 1.5f, cell)))
                        {
                            r.anchor = r.pivot = place;
                            r.offset = {};
                            ctx.MarkEdited();
                        }
                        const bool over = ImGui::IsItemHovered();
                        ImGui::PopID();
                        dl->AddRectFilled(ImVec2(p.x + 1, p.y + 1), ImVec2(p.x + cell * 1.5f - 1, p.y + cell - 1), ImGui::GetColorU32(here ? ImGuiCol_CheckMark : over ? ImGuiCol_FrameBgHovered : ImGuiCol_FrameBg), 2.0f);
                    }
                ImGui::SetCursorScreenPos(at);
                ImGui::Dummy(ImVec2(cell * 4.5f, cell * 3.0f));
            }
        };

        class ScreenTextEditor final : public ScreenEditor<ScreenTextComponent>
        {
        public:
            const char* Name() const override { return "Screen Text"; }

            void Draw(EditorContext& ctx, Entity e) override
            {
                ScreenTextComponent& t = e.Get<ScreenTextComponent>();
                NeedsARect(ctx, e);
                InputFields::Lines("##text", t.text, ImGui::GetTextLineHeight() * 3.6f);
                if (!PropertyGrid::Begin("screen text")) return;
                FieldRows rows = FieldRows::Of<ScreenTextComponent>(ctx, e);
                rows.Leave({ "text" });
                rows.Row("font", { .none = "Roboto (the engine's own)" });
                for (const char* key : { "size", "colour", "align", "place", "wrap", "lineSpacing", "letterSpacing", "outline" }) rows.Row(key);
                rows.RowIf(t.outline > 0.0f, "outlineColour");
                rows.Row("shadow");
                rows.Row("lettersPerSecond", { .format = t.lettersPerSecond > 0.0f ? nullptr : "all at once" });
                PropertyGrid::End();
                rows.Rest();
                if (const std::string problem = Fonts::ProblemOf(t.font); !problem.empty()) PropertyGrid::Note("The font cannot be used: %s", problem.c_str());
            }
        };

        class ScreenImageEditor final : public ScreenEditor<ScreenImageComponent>
        {
        public:
            const char* Name() const override { return "Screen Image"; }

            void Draw(EditorContext& ctx, Entity e) override
            {
                ScreenImageComponent& i = e.Get<ScreenImageComponent>();
                NeedsARect(ctx, e);
                if (!PropertyGrid::Begin("screen image")) return;
                FieldRows rows = FieldRows::Of<ScreenImageComponent>(ctx, e);
                rows.Row("picture", { .none = "None (a plain colour)" });
                rows.Row("colour");
                rows.RowIf(!i.picture.empty(), "fit");
                rows.RowIf(!i.picture.empty(), "border");
                rows.Row("rounding");
                rows.Row("amount");
                rows.RowIf(i.amount < 1.0f, "from");
                PropertyGrid::End();
                rows.Rest();
            }
        };

        class ScreenButtonEditor final : public ScreenEditor<ScreenButtonComponent>
        {
        public:
            const char* Name() const override { return "Screen Button"; }

            void Draw(EditorContext& ctx, Entity e) override
            {
                ScreenButtonComponent& b = e.Get<ScreenButtonComponent>();
                NeedsARect(ctx, e);
                if (!PropertyGrid::Begin("screen button")) return;
                FieldRows rows = FieldRows::Of<ScreenButtonComponent>(ctx, e);
                rows.Row("does");
                rows.RowIf(b.does == ButtonDoes::GoToScene, "scene", { .none = "Nowhere" });
                rows.Leave({ "arriveAt" });
                if (b.does == ButtonDoes::GoToScene) m_Arrival.Draw(ctx, b.arriveAt, b.scene);
                rows.RowIf(b.does == ButtonDoes::OpenMenu, "menu");
                rows.Row("idle");
                rows.Row("chosen");
                PropertyGrid::End();
                rows.Rest();
                PropertyGrid::Note("The colours of all that is in it are taken times these. The mouse chooses it, or the arrow keys and Enter.");
                if (!e.Has<SoundComponent>())
                {
                    if (ImGui::SmallButton("Give it a sound")) { e.Add<SoundComponent>(SoundCreation::Settings(SoundCreation::Kind::Button)); ctx.MarkEdited(); }
                    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Heard when it is clicked: a Sound that waits to be asked for");
                }
                if (b.does == ButtonDoes::GoToScene)
                    if (const std::string problem = ArrivalField::Problem(b.arriveAt, b.scene); !problem.empty()) PropertyGrid::Note("%s", problem.c_str());
                if (b.does == ButtonDoes::CloseMenu && ctx.scene)
                {
                    Entity menu = e;
                    while (menu && !menu.Has<ScreenMenuComponent>()) menu = ctx.scene->GetParent(menu);
                    if (!menu) PropertyGrid::Note("It is in no Screen Menu: there is nothing to close.");
                }
                else if (ctx.scene && !e.Has<ScreenMenuComponent>())
                {
                    Entity menu = e;
                    while (menu && !menu.Has<ScreenMenuComponent>()) menu = ctx.scene->GetParent(menu);
                    if (!menu) PropertyGrid::Note("It is in no menu: while it is seen the mouse is free and the player stands still.");
                }
            }

        private:
            ArrivalField m_Arrival;
        };

        class ScreenMenuEditor final : public ScreenEditor<ScreenMenuComponent>
        {
        public:
            const char* Name() const override { return "Screen Menu"; }

            void Draw(EditorContext& ctx, Entity e) override
            {
                ScreenMenuComponent& m = e.Get<ScreenMenuComponent>();
                NeedsARect(ctx, e);
                if (!PropertyGrid::Begin("screen menu")) return;
                FieldRows rows = FieldRows::Of<ScreenMenuComponent>(ctx, e);
                rows.Leave({ "key" });
                PropertyGrid::Label("Key", "Opens it, and closes it");
                if (InputFields::OneKey("##key", m.key, false)) ctx.MarkEdited();
                rows.Row("openAtStart");
                rows.Row("pause");
                PropertyGrid::End();
                rows.Rest();
                if (m.key)
                {
                    const Entity player = SceneChanger::Player(*ctx.scene);
                    const std::string also = InputActions::AlsoDoes(player.IsValid() ? InputActions::Of(*ctx.scene, player) : nullptr, { {}, { m.key } });
                    if (!also.empty()) PropertyGrid::Note("This key is the player's '%s', too.", also.c_str());
                }
                if (!m.key && !m.openAtStart) PropertyGrid::Note("No key opens it: only a Screen Button of another menu can.");
            }
        };
    }

    std::vector<std::unique_ptr<IComponentEditor>> MakeScreenEditors()
    {
        std::vector<std::unique_ptr<IComponentEditor>> editors;
        editors.push_back(std::make_unique<ScreenRectEditor>());
        editors.push_back(std::make_unique<ScreenTextEditor>());
        editors.push_back(std::make_unique<ScreenImageEditor>());
        editors.push_back(std::make_unique<ScreenButtonEditor>());
        editors.push_back(std::make_unique<ScreenMenuEditor>());
        return editors;
    }
}
