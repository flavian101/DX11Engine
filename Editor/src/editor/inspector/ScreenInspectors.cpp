#include "dxpch.h"
#include "editor/inspector/ArrivalField.h"
#include "editor/inspector/ComponentEditor.h"
#include "editor/inspector/TriggerField.h"
#include "editor/AssetPicker.h"
#include "editor/EditorContext.h"
#include "editor/PropertyGrid.h"
#include "editor/SoundCreation.h"
#include "physics/TriggerComponent.h"
#include "ui/Font.h"
#include "ui/ScreenComponents.h"
#include "ui/ScreenLayout.h"
#include <algorithm>
#include <cstdio>

#include "imgui.h"
#include "imgui_internal.h"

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

        bool Pair(const char* label, DirectX::XMFLOAT2& v, float speed, float min, float max, const char* format, const char* tooltip)
        {
            PropertyGrid::Label(label, tooltip);
            ImGui::PushID(label);
            ImGui::SetNextItemWidth(-FLT_MIN);
            const bool changed = ImGui::DragFloat2("##v", &v.x, speed, min, max, format);
            ImGui::PopID();
            return changed;
        }

        bool Choice(const char* label, int& index, const char* const* names, int count, const char* tooltip)
        {
            PropertyGrid::Label(label, tooltip);
            ImGui::PushID(label);
            ImGui::SetNextItemWidth(-FLT_MIN);
            const bool changed = ImGui::Combo("##v", &index, names, count);
            ImGui::PopID();
            return changed;
        }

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
                Pair("Distance", r.offset, 1.0f, 0.0f, 0.0f, "%.0f", "From that place, to the right and down. The screen is 1080 high.");
                Pair("Size", r.size, 1.0f, 0.0f, 100000.0f, "%.0f", "Wide and high. The screen is 1080 high.");
                PropertyGrid::Checkbox("Full width", r.fillWidth, "As wide as the screen (or what it is in), less the margin");
                PropertyGrid::Checkbox("Full height", r.fillHeight, "As high as the screen (or what it is in), less the margin");
                if (r.fillWidth || r.fillHeight) PropertyGrid::Float("Margin", r.margin, 1.0f, -10000.0f, 10000.0f, "%.0f");
                PropertyGrid::Slider("Opacity", r.opacity, 0.0f, 1.0f, "%.2f", "Of it and of all that is in it");
                PropertyGrid::Label("Order", "The higher one is over the lower one");
                ImGui::SetNextItemWidth(-FLT_MIN);
                ImGui::DragInt("##order", &r.order, 0.1f, -1000, 1000);
                PropertyGrid::Checkbox("Visible", r.visible);
                PropertyGrid::End();

                if (!PropertyGrid::Section("When it is seen") || !PropertyGrid::Begin("screen rect when")) return;
                const bool own = e.Has<TriggerComponent>();
                if (ctx.scene) TriggerField::Draw(ctx, r.trigger, "It is seen while somebody is in this Trigger", own ? "Its own Trigger" : "Nothing (seen from the start)");
                PropertyGrid::Float("After", r.delay, 0.02f, 0.0f, 3600.0f, "%.2f s", "Seconds later");
                PropertyGrid::Float("Fade in", r.fadeIn, 0.02f, 0.0f, 60.0f, "%.2f s");
                PropertyGrid::Float("Fade out", r.fadeOut, 0.02f, 0.0f, 60.0f, "%.2f s");
                PropertyGrid::Float("For", r.seconds, 0.05f, 0.0f, 3600.0f, r.seconds > 0.0f ? "%.2f s" : "as long as it lasts", "Gone again after so many seconds. 0: it stays (with a Trigger: as long as somebody is there)");
                if (own || r.trigger) PropertyGrid::Checkbox("Only once", r.once, "Only the first time somebody goes in. With no end (For: 0) it then stays.");
                PropertyGrid::End();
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
                ImGui::SetNextItemWidth(-FLT_MIN);
                InputText("##text", t.text, ImVec2(-FLT_MIN, ImGui::GetTextLineHeight() * 3.6f));
                if (!PropertyGrid::Begin("screen text")) return;
                AssetPicker::Options font;
                font.kind = AssetPicker::Kind::Font;
                font.importFolder = "fonts";
                font.tooltip = "A .ttf or .otf file. Build Game takes it along.";
                font.emptyText = "Roboto (the engine's own)";
                if (AssetPicker::Row("Font", t.font, font)) ctx.MarkEdited();
                PropertyGrid::Float("Size", t.size, 0.25f, 1.0f, 1000.0f, "%.1f", "The screen is 1080 high");
                PropertyGrid::Color4("Colour", &t.colour.x);
                static const char* const kAlign[] = { "Left", "Centre", "Right" };
                static const char* const kPlace[] = { "Top", "Middle", "Bottom" };
                if (int i = static_cast<int>(t.align); Choice("Across", i, kAlign, 3, "Where in its rect the lines stand")) t.align = static_cast<TextAlign>(i);
                if (int i = static_cast<int>(t.place); Choice("Down", i, kPlace, 3, "Where in its rect the text stands")) t.place = static_cast<TextPlace>(i);
                PropertyGrid::Checkbox("Wrap", t.wrap, "Words that do not fit go on in the next line");
                PropertyGrid::Float("Between lines", t.lineSpacing, 0.01f, 0.1f, 10.0f, "x %.2f");
                PropertyGrid::Float("Between letters", t.letterSpacing, 0.002f, -0.5f, 5.0f, "%.3f", "In parts of the size: wide apart for the name of a place");
                PropertyGrid::Slider("Outline", t.outline, 0.0f, 0.12f, "%.3f", "How thick, in parts of the size");
                if (t.outline > 0.0f) PropertyGrid::Color3("Outline colour", &t.outlineColour.x);
                PropertyGrid::Slider("Shadow", t.shadow, 0.0f, 1.0f, "%.2f", "Behind the letters, so they can be read over anything");
                PropertyGrid::Float("Letters a second", t.lettersPerSecond, 0.2f, 0.0f, 1000.0f, t.lettersPerSecond > 0.0f ? "%.0f" : "all at once", "It appears letter by letter while the game runs");
                PropertyGrid::End();
                if (const std::string problem = Fonts::ProblemOf(t.font); !problem.empty()) PropertyGrid::Note("The font cannot be used: %s", problem.c_str());
            }

        private:
            // ImGui's own field with a text that grows
            static bool InputText(const char* id, std::string& text, ImVec2 size)
            {
                const auto grow = [](ImGuiInputTextCallbackData* data)
                {
                    if (data->EventFlag != ImGuiInputTextFlags_CallbackResize) return 0;
                    std::string& s = *static_cast<std::string*>(data->UserData);
                    s.resize(static_cast<size_t>(data->BufTextLen));
                    data->Buf = s.data();
                    return 0;
                };
                return ImGui::InputTextMultiline(id, text.data(), text.capacity() + 1, size, ImGuiInputTextFlags_CallbackResize, grow, &text);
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
                AssetPicker::Options picture;
                picture.kind = AssetPicker::Kind::Texture;
                picture.tooltip = "Drawn over the scene as it is, without any light. Build Game takes it along.";
                picture.emptyText = "None (a plain colour)";
                if (AssetPicker::Row("Picture", i.picture, picture)) ctx.MarkEdited();
                PropertyGrid::Color4("Colour", &i.colour.x);
                if (!i.picture.empty())
                {
                    static const char* const kFit[] = { "Stretch", "All of it", "Fill" };
                    if (int f = static_cast<int>(i.fit); Choice("Fit", f, kFit, 3, "Stretch: to the rect.  All of it: as large as fits, keeping its shape.  Fill: the rect is full of it, and what is too much is cut off")) i.fit = static_cast<ImageFit>(f);
                    PropertyGrid::Float("Frame", i.border, 0.25f, 0.0f, 4096.0f, "%.0f px", "So many of the picture's pixels at each edge keep their size, and only the middle stretches: a frame for panels of any size");
                }
                PropertyGrid::Float("Rounding", i.rounding, 0.25f, 0.0f, 1000.0f, "%.0f", "Of the corners");
                PropertyGrid::Slider("Amount", i.amount, 0.0f, 1.0f, "%.2f", "How much of it is there: a bar. Keyframes can move it.");
                static const char* const kFrom[] = { "The left", "The right", "The bottom", "The top" };
                if (i.amount < 1.0f)
                    if (int f = static_cast<int>(i.from); Choice("Fills from", f, kFrom, 4, nullptr)) i.from = static_cast<FillFrom>(f);
                PropertyGrid::End();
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
                static const char* const kDoes[] = { "Nothing", "Goes to a scene", "Closes the menu", "Opens a menu", "Quits the game" };
                if (int d = static_cast<int>(b.does); Choice("Clicked", d, kDoes, 5, "What it does")) b.does = static_cast<ButtonDoes>(d);
                if (b.does == ButtonDoes::GoToScene)
                {
                    AssetPicker::Options scene;
                    scene.kind = AssetPicker::Kind::Scene;
                    scene.importFolder = "scenes";
                    scene.tooltip = "Build Game takes it along";
                    scene.emptyText = "Nowhere";
                    if (AssetPicker::Row("Scene", b.scene, scene)) ctx.MarkEdited();
                    m_Arrival.Draw(ctx, b.arriveAt, b.scene);
                }
                if (b.does == ButtonDoes::OpenMenu && ctx.scene) DrawMenu(ctx, b.menu);
                PropertyGrid::Color3("Colour", &b.idle.x);
                PropertyGrid::Color3("Chosen", &b.chosen.x);
                PropertyGrid::End();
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
            static void DrawMenu(EditorContext& ctx, Uuid& menu)
            {
                Scene& scene = *ctx.scene;
                Entity now = menu ? scene.FindByUuid(menu) : Entity();
                if (now && !now.Has<ScreenMenuComponent>()) now = Entity();
                PropertyGrid::Label("Menu", "The object with the Screen Menu that opens. The one this button is in closes.");
                ImGui::SetNextItemWidth(-FLT_MIN);
                if (!ImGui::BeginCombo("##menu", !menu ? "None" : now ? now.Get<NameComponent>().name.c_str() : "(missing)")) return;
                for (const auto [id, m, name] : scene.Registry().view<ScreenMenuComponent, NameComponent>().each())
                {
                    const Uuid uuid = scene.GetUuid(scene.Wrap(id));
                    ImGui::PushID(static_cast<int>(static_cast<uint32_t>(id)));
                    if (ImGui::Selectable(name.name.empty() ? "(no name)" : name.name.c_str(), uuid == menu)) { menu = uuid; ctx.MarkEdited(); }
                    ImGui::PopID();
                }
                ImGui::EndCombo();
            }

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
                PropertyGrid::Label("Key", "Opens it, and closes it");
                ImGui::SetNextItemWidth(-FLT_MIN);
                if (ImGui::BeginCombo("##key", m.key ? ScreenKeys::NameOf(m.key) : "None"))
                {
                    if (ImGui::Selectable("None", m.key == 0)) { m.key = 0; ctx.MarkEdited(); }
                    int count = 0;
                    const ScreenKeys::Key* keys = ScreenKeys::All(count);
                    for (int i = 0; i < count; ++i)
                        if (ImGui::Selectable(keys[i].name, m.key == keys[i].code)) { m.key = keys[i].code; ctx.MarkEdited(); }
                    ImGui::EndCombo();
                }
                PropertyGrid::Checkbox("Open at the start", m.openAtStart, "A title screen");
                PropertyGrid::Checkbox("The game waits", m.pause, "It stands still while the menu is open");
                PropertyGrid::End();
                if (m.key == 'W' || m.key == 'A' || m.key == 'S' || m.key == 'D' || m.key == 'C' || m.key == VK_SPACE)
                    PropertyGrid::Note("The player walks, jumps or crouches with this key, too.");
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
