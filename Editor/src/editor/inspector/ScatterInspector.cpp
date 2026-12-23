#include "dxpch.h"
#include "editor/inspector/ComponentEditor.h"
#include "editor/AssetPicker.h"
#include "editor/PropertyGrid.h"
#include "editor/TransformEditing.h"
#include "editor/modes/EditorModes.h"
#include "editor/modes/ScatterMode.h"
#include "core/Log.h"
#include "assets/model/ModelAsset.h"
#include "scene/foliage/FoliageModels.h"
#include "scene/rock/RockAsset.h"
#include "scene/scatter/ScatterGenerator.h"
#include "scene/scatter/ScatterSystem.h"
#include "scene/SceneSerializer.h"

#include "imgui.h"
#include <algorithm>
#include <cctype>

// ============================================================================
// A Scatter (scene/scatter) in the Inspector: the surfaces it covers, its area, its items (one row each: on or off, its name, how many
// stand), and of the chosen item what it is drawn with, how many there are, how one stands, and its rules. A rule's controls are made
// from its kind's list of settings, so a new kind of rule needs nothing here. Everything takes effect while it is dragged.
// Above it all, while one thing is chosen (a click on it in the viewport: ScatterHand), that thing: where it stands, its variant, and what
// can be done with it.
// ============================================================================
namespace DXEngine
{
    namespace
    {
        const char* FileName(const std::string& path) { return path.c_str() + (path.find_last_of("/\\") == std::string::npos ? 0 : path.find_last_of("/\\") + 1); }

        bool Contains(const std::string& text, const char* part)
        {
            const std::string p = part;
            return std::search(text.begin(), text.end(), p.begin(), p.end(), [](char a, char b)
            { return std::tolower(static_cast<unsigned char>(a)) == std::tolower(static_cast<unsigned char>(b)); }) != text.end();
        }

        bool TextInput(const char* id, std::string& text)
        {
            char buffer[128];
            std::snprintf(buffer, sizeof buffer, "%s", text.c_str());
            if (!ImGui::InputText(id, buffer, sizeof buffer)) return false;
            text = buffer;
            return true;
        }

        class ScatterEditor final : public ValueComponentEditor<ScatterComponent>
        {
        public:
            const char* Name() const override { return "Scatter"; }
            ComponentCategory Category() const override { return ComponentCategory::World; }
            bool Removable(Entity) const override { return true; }
            void Remove(EditorContext&, Entity e) override { e.Remove<ScatterComponent>(); }
            void OnSelect(Entity) override { m_Item = 0; m_Problem = nullptr; m_Chosen = {}; m_Euler.Reset(); }

            bool CanAdd(const EditorContext&, Entity e) const override { return !e.Has<ScatterComponent>(); }
            bool AddMenu(EditorContext&, Entity e) override
            {
                if (!ImGui::MenuItem(Name())) return false;
                ScatterComponent s;
                // on a thing that has a surface: scattered over that
                if (e.GetScene() && ScatterSystem::HasSurface(*e.GetScene(), e)) s.surfaces.push_back(e.GetScene()->GetUuid(e));
                s.AddItem(ScatterComponent::ItemOf("rock"));
                e.Add<ScatterComponent>(std::move(s));
                return true;
            }

            void Draw(EditorContext& ctx, Entity e) override
            {
                ScatterComponent& s = e.Get<ScatterComponent>();
                if (!ctx.scene) return;
                if (Chosen(ctx, e, s)) return;               // (it is gone, and maybe the selection with it)
                Surfaces(ctx, e, s);

                if (PropertyGrid::Begin("scatter"))
                {
                    int seed = static_cast<int>(s.seed);
                    PropertyGrid::Label("Seed", "Another number, another arrangement by the same rules.");
                    const float button = ImGui::CalcTextSize("New").x + ImGui::GetStyle().FramePadding.x * 2.0f;
                    ImGui::SetNextItemWidth(-(button + ImGui::GetStyle().ItemInnerSpacing.x));
                    if (ImGui::DragInt("##seed", &seed, 0.1f, 0, INT32_MAX)) s.seed = static_cast<uint32_t>(std::max(seed, 0));
                    ImGui::SameLine(0.0f, ImGui::GetStyle().ItemInnerSpacing.x);
                    if (ImGui::Button("New")) { s.seed = (s.seed * 1664525u + 1013904223u) >> 1; ctx.MarkEdited(); }
                    PropertyGrid::Checkbox("Only in an area", s.useArea, "Only inside a rectangle around this object: move and turn the object to place it.");
                    if (s.useArea)
                    {
                        PropertyGrid::Float("Area width", s.area.x, 0.2f, 0.1f, 100000.0f, "%.1f m");
                        PropertyGrid::Float("Area depth", s.area.y, 0.2f, 0.1f, 100000.0f, "%.1f m");
                    }
                    PropertyGrid::End();
                }

                Items(ctx, s);
                if (m_Item < s.items.size()) Item(ctx, e, s, s.items[m_Item]);
            }

        protected:
            void KeepOnReset(ScatterComponent& fresh, const ScatterComponent& current) const override
            {
                fresh.surfaces = current.surfaces;       // where it scatters stays; what it scatters starts again
                fresh.AddItem(ScatterComponent::ItemOf("rock"));
            }

        private:
            // The one thing that is chosen. True when it was taken away.
            bool Chosen(EditorContext& ctx, Entity e, ScatterComponent& s)
            {
                using namespace DirectX;
                ScatterEditing::Standing at;
                if (ctx.hand.Scatter(ctx, &at) != e) { m_Chosen = {}; return false; }
                const ScatterThing thing = ctx.hand.Thing();
                size_t index = 0;
                while (index < s.items.size() && s.items[index].id != thing.item) ++index;
                if (index == s.items.size()) return false;
                // (the same place before and after its first edit: one thing)
                if (!(m_Chosen.id == thing.id && m_Chosen.item == thing.item && m_Chosen.surface == thing.surface)) { m_Item = index; m_Problem = nullptr; m_Euler.Reset(); }
                m_Chosen = thing;
                const ScatterItem& item = s.items[index];
                const ScatterEdit* edit = ScatterEditing::EditOf(s, thing);
                const bool edited = edit != nullptr, added = edit && edit->added;      // (the edits move when one is made below)

                ImGui::SeparatorText("Chosen thing");
                ImGui::PushID("chosen");
                PropertyGrid::Note("%s, %s", item.name.empty() ? "(no name)" : item.name.c_str(),
                                   !edited ? "as the rules put it." : added ? "added by hand. The rules leave it alone." : "changed by hand. The rules leave it alone.");
                if (PropertyGrid::Begin("thing"))
                {
                    if (item.variants.size() > 1)
                    {
                        std::vector<std::string> names;
                        std::vector<const char*> labels;
                        for (size_t v = 0; v < item.variants.size(); ++v)
                            names.push_back(std::to_string(v + 1) + "  " + (item.variants[v].model.empty() ? item.variants[v].shape : FileName(item.variants[v].model)));
                        for (const std::string& n : names) labels.push_back(n.c_str());
                        int variant = static_cast<int>(at.variant);
                        if (PropertyGrid::Combo("Variant", variant, labels.data(), static_cast<int>(labels.size()))) ctx.hand.SetVariant(ctx, static_cast<uint32_t>(variant));
                    }
                    XMVECTOR scale, turn, place;
                    if (XMMatrixDecompose(&scale, &turn, &place, XMLoadFloat4x4(&at.world)))
                    {
                        XMFLOAT3 position, size;
                        XMFLOAT4 rotation;
                        XMStoreFloat3(&position, place);
                        XMStoreFloat3(&size, scale);
                        XMStoreFloat4(&rotation, turn);
                        XMFLOAT3 euler = m_Euler.Get(rotation);
                        bool changed = PropertyGrid::Vec3("Position", position, 0.05f);
                        if (PropertyGrid::Vec3("Rotation", euler, 0.5f, { 0, 0, 0 }, "%.1f")) { rotation = m_Euler.Set(euler); changed = true; }
                        changed |= PropertyGrid::Vec3("Scale", size, 0.01f, { 1, 1, 1 });
                        if (changed)
                        {
                            XMFLOAT4X4 world;
                            XMStoreFloat4x4(&world, XMMatrixScaling(size.x, size.y, size.z) * XMMatrixRotationQuaternion(XMLoadFloat4(&rotation))
                                                    * XMMatrixTranslation(position.x, position.y, position.z));
                            ctx.hand.Place(ctx, world);
                        }
                    }
                    PropertyGrid::End();
                }
                bool gone = false;
                if (ImGui::Button("Duplicate")) ctx.hand.Duplicate(ctx);
                if (ImGui::IsItemHovered()) ImGui::SetTooltip("One more like it, in the same place: move it away.  (Ctrl+D)");
                PropertyGrid::SameLineIfFits("Drop");
                if (ImGui::Button("Drop")) ctx.hand.Drop(ctx);
                if (ImGui::IsItemHovered()) ImGui::SetTooltip("Straight down onto what is under it.  (End)");
                PropertyGrid::SameLineIfFits("Back to the rules");
                ImGui::BeginDisabled(!edited || added);
                if (ImGui::Button("Back to the rules")) { ctx.hand.Reset(ctx); m_Euler.Reset(); }
                ImGui::EndDisabled();
                if (ImGui::IsItemHovered()) ImGui::SetTooltip("Forget what was changed by hand: it stands where the rules put it.");
                PropertyGrid::SameLineIfFits("Make object");
                if (ImGui::Button("Make object")) gone = ctx.hand.MakeObject(ctx).IsValid();
                if (ImGui::IsItemHovered()) ImGui::SetTooltip("An ordinary object in its place, with components of its own. The Scatter leaves that place empty.");
                PropertyGrid::SameLineIfFits("Delete");
                if (!gone && ImGui::Button("Delete")) gone = ctx.hand.Delete(ctx);
                if (ImGui::IsItemHovered()) ImGui::SetTooltip("Only this one. Its place stays empty, whatever the rules say.  (Del)");
                PropertyGrid::SameLineIfFits("Done");
                if (!gone && ImGui::Button("Done")) ctx.hand.Clear();
                if (ImGui::IsItemHovered()) ImGui::SetTooltip("Back to the whole Scatter.  (Esc)");
                ImGui::PopID();
                return gone;
            }

            // What was painted for one item.
            void Painted(EditorContext& ctx, Entity self, ScatterComponent& s, const ScatterItem& item)
            {
                if (!PropertyGrid::Section("Painted")) return;
                size_t surfaces = 0;
                for (const ScatterMask& m : s.masks) surfaces += m.item == item.id && !m.Empty();
                if (surfaces) PropertyGrid::Note("Thinned out or filled up with the brush on %zu surface%s.", surfaces, surfaces == 1 ? "" : "s");
                else PropertyGrid::Note("Nothing: its density is the same everywhere.");
                if (ImGui::Button("Paint..."))
                {
                    ctx.Modes().Enter(ctx, EditorModeId::Scatter);
                    ctx.Modes().Scatter().TickOnly(ctx.scene->GetUuid(self), s, item.id);
                }
                if (ImGui::IsItemHovered()) ImGui::SetTooltip("Scatter mode, with the brush for this item.  (Shift+6 in the viewport)");
                PropertyGrid::SameLineIfFits("Clear paint");
                ImGui::BeginDisabled(surfaces == 0);
                if (ImGui::Button("Clear paint")) { ScatterPainting::ClearAll(s, item.id); ctx.MarkEdited(); }
                ImGui::EndDisabled();
            }

            // What was done by hand to things of one item.
            void ByHand(EditorContext& ctx, ScatterComponent& s, const ScatterItem& item)
            {
                const ScatterEditing::Counts n = ScatterEditing::Count(s, item.id);
                if (!PropertyGrid::Section("By hand")) return;
                if (n.All() == 0) { PropertyGrid::Note("Click one in the viewport to move, turn, resize or delete just that one."); return; }
                std::string text;
                for (const auto& [count, what] : { std::pair{ n.changed, " changed" }, { n.added, " added" }, { n.removed, " deleted" } })
                    if (count) text += (text.empty() ? "" : ", ") + std::to_string(count) + what;
                PropertyGrid::Note("%s. They stay as they are when the rules or the seed change.", text.c_str());
                ImGui::BeginDisabled(n.removed == 0);
                if (ImGui::Button("Bring back deleted")) { ScatterEditing::ResetAll(s, item.id, ScatterEditing::What::Removed); ctx.MarkEdited(); }
                ImGui::EndDisabled();
                PropertyGrid::SameLineIfFits("Reset all");
                if (ImGui::Button("Reset all")) { ScatterEditing::ResetAll(s, item.id); ctx.MarkEdited(); }
                if (ImGui::IsItemHovered()) ImGui::SetTooltip("Every one of this item back to the rules; what was added goes.");
            }

            void Surfaces(EditorContext& ctx, Entity self, ScatterComponent& s)
            {
                ImGui::SeparatorText("Surfaces");
                Objects(ctx, self, s.surfaces, { "Nothing to stand on yet: add a terrain, a rock or a model.", "Scatter nothing on it any more.", "Add surface...", true, ScatterComponent::kMaxItems * 1000 });
            }

            // A list of objects of the scene: a row each, a button to choose more, and a place to drop them on.
            struct ListLook
            {
                const char* none; const char* remove; const char* add;
                bool surfaces;                           // only what things can stand on; else any object but a terrain
                size_t most;
            };
            bool Fits(Scene& scene, const ListLook& look, Entity e) const
            { return look.surfaces ? ScatterSystem::IsSurface(e) || (!e.Has<TerrainComponent>() && ScatterSystem::HasSurface(scene, e)) : !e.Has<TerrainComponent>() && !e.Has<SkyboxComponent>(); }

            void AddTo(EditorContext& ctx, std::vector<Uuid>& list, const ListLook& look, Entity e)
            {
                const Uuid id = ctx.scene->GetUuid(e);
                if (list.size() >= look.most || std::find(list.begin(), list.end(), id) != list.end()) return;
                list.push_back(id);
                ctx.MarkEdited();
            }

            void Objects(EditorContext& ctx, Entity self, std::vector<Uuid>& list, const ListLook& look)
            {
                Scene& scene = *ctx.scene;
                ImGui::BeginGroup();
                if (list.empty()) PropertyGrid::Note("%s", look.none);
                for (size_t i = 0; i < list.size(); ++i)
                {
                    ImGui::PushID(static_cast<int>(i));
                    Entity e = scene.FindByUuid(list[i]);
                    const bool take = ImGui::SmallButton("x");
                    if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", look.remove);
                    ImGui::SameLine();
                    if (!e) ImGui::TextDisabled("(no longer in the scene)");
                    else if (look.surfaces && !ScatterSystem::HasSurface(scene, e)) ImGui::TextDisabled("%s  (has no surface)", e.Get<NameComponent>().name.c_str());
                    else ImGui::TextUnformatted(e.Get<NameComponent>().name.c_str());
                    ImGui::PopID();
                    if (take) { list.erase(list.begin() + static_cast<ptrdiff_t>(i)); ctx.MarkEdited(); break; }
                }
                if (ImGui::Button(look.add, ImVec2(-FLT_MIN, 0))) { m_Search[0] = 0; ImGui::OpenPopup("addobject"); }
                if (ImGui::IsItemHovered()) ImGui::SetTooltip("Or drag objects here from the Hierarchy. An object stands for everything below it.");
                if (ImGui::BeginPopup("addobject"))
                {
                    if (ImGui::IsWindowAppearing()) ImGui::SetKeyboardFocusHere();
                    ImGui::SetNextItemWidth(ImGui::GetFontSize() * 16.0f);
                    ImGui::InputTextWithHint("##search", "Search", m_Search, sizeof m_Search);
                    size_t shown = 0;
                    for (const bool terrains : { true, false })          // the ground first
                        for (Entity root = scene.FirstRoot(); root && shown < 200; root = scene.NextRoot(root))
                            Offer(ctx, list, look, self, root, terrains, shown);
                    if (shown == 0) ImGui::TextDisabled("Nothing found.");
                    ImGui::EndPopup();
                }
                ImGui::EndGroup();
                if (ImGui::BeginDragDropTarget())
                {
                    if (const ImGuiPayload* p = ImGui::AcceptDragDropPayload("DX_ENTITY"); p && p->DataSize == sizeof(uint32_t))      // (HierarchyPanel's)
                        if (const entt::entity id = static_cast<entt::entity>(*static_cast<const uint32_t*>(p->Data)); scene.Registry().valid(id))
                            if (Entity dropped = scene.Wrap(id); dropped != self && (Fits(scene, look, dropped) || (look.surfaces && ScatterSystem::HasSurface(scene, dropped)))) AddTo(ctx, list, look, dropped);
                    ImGui::EndDragDropTarget();
                }
            }

            // One object of the Hierarchy and those below it, as choices.
            void Offer(EditorContext& ctx, std::vector<Uuid>& list, const ListLook& look, Entity self, Entity e, bool terrains, size_t& shown)
            {
                if (e == self || shown >= 200) return;
                const std::string& name = e.Get<NameComponent>().name;
                if (Fits(*ctx.scene, look, e) && e.Has<TerrainComponent>() == terrains && Contains(name, m_Search)
                    && std::find(list.begin(), list.end(), ctx.scene->GetUuid(e)) == list.end())
                {
                    ImGui::PushID(static_cast<int>(static_cast<uint32_t>(e.Id())));
                    if (ImGui::Selectable(name.empty() ? "(no name)" : name.c_str())) AddTo(ctx, list, look, e);
                    ImGui::PopID();
                    ++shown;
                }
                for (Entity c = ctx.scene->FirstChild(e); c; c = ctx.scene->NextSibling(c)) Offer(ctx, list, look, self, c, terrains, shown);
            }

            void Items(EditorContext& ctx, ScatterComponent& s)
            {
                ImGui::SeparatorText("Items");
                if (m_Item >= s.items.size()) m_Item = s.items.empty() ? 0 : s.items.size() - 1;
                if (!s.items.empty() && ImGui::BeginTable("##items", 3, ImGuiTableFlags_RowBg | ImGuiTableFlags_SizingStretchProp))
                {
                    ImGui::TableSetupColumn("on", ImGuiTableColumnFlags_WidthFixed);
                    ImGui::TableSetupColumn("name");
                    ImGui::TableSetupColumn("count", ImGuiTableColumnFlags_WidthFixed);
                    for (size_t i = 0; i < s.items.size(); ++i)
                    {
                        ScatterItem& item = s.items[i];
                        ImGui::PushID(static_cast<int>(item.id));
                        ImGui::TableNextRow();
                        ImGui::TableSetColumnIndex(0);
                        if (ImGui::Checkbox("##on", &item.enabled)) ctx.MarkEdited();
                        ImGui::TableSetColumnIndex(1);
                        ImGui::AlignTextToFramePadding();
                        char label[160];
                        std::snprintf(label, sizeof label, "%s###row", item.name.empty() ? "(no name)" : item.name.c_str());
                        if (ImGui::Selectable(label, m_Item == i)) { m_Item = i; m_Problem = nullptr; }
                        ImGui::TableSetColumnIndex(2);
                        ImGui::Text("%zu", s.Count(item.id));
                        ImGui::PopID();
                    }
                    ImGui::EndTable();
                }
                ImGui::BeginDisabled(s.items.size() >= ScatterComponent::kMaxItems);
                if (ImGui::Button("Add item...")) ImGui::OpenPopup("additem");
                ImGui::EndDisabled();
                if (ImGui::BeginPopup("additem"))
                {
                    for (const char* shape : FoliageTypes::kShapes)
                    {
                        const ScatterItem item = ScatterComponent::ItemOf(shape);
                        if (ImGui::MenuItem(item.name.c_str())) { s.AddItem(item); m_Item = s.items.size() - 1; ctx.MarkEdited(); }
                    }
                    ImGui::EndPopup();
                }
                ImGui::BeginDisabled(m_Item >= s.items.size());
                PropertyGrid::SameLineIfFits("Copy item");
                if (ImGui::Button("Copy item") && s.items.size() < ScatterComponent::kMaxItems)
                {
                    if (ScatterItem* copy = s.CopyItem(m_Item)) copy->name += " (Copy)";
                    m_Item = s.items.size() - 1;
                    ctx.MarkEdited();
                }
                PropertyGrid::SameLineIfFits("Remove item");
                if (ImGui::Button("Remove item") && m_Item < s.items.size())
                {
                    s.RemoveItem(m_Item);
                    ctx.MarkEdited();
                }
                ImGui::EndDisabled();
            }

            void Item(EditorContext& ctx, Entity self, ScatterComponent& s, ScatterItem& item)
            {
                ImGui::PushID(static_cast<int>(item.id));
                if (PropertyGrid::Section("Look") && PropertyGrid::Begin("look"))
                {
                    PropertyGrid::Label("Name");
                    ImGui::SetNextItemWidth(-FLT_MIN);
                    TextInput("##name", item.name);
                    for (size_t v = 0; v < item.variants.size(); ++v)
                    {
                        ImGui::PushID(static_cast<int>(v));
                        const bool removed = Variant(ctx, item, v);
                        ImGui::PopID();
                        if (removed) { s.RemoveVariant(item, v); ctx.MarkEdited(); break; }
                    }
                    PropertyGrid::Label("");
                    ImGui::BeginDisabled(item.variants.size() >= ScatterComponent::kMaxVariants);
                    if (ImGui::Button("Add variant", ImVec2(-FLT_MIN, 0)))
                    {
                        item.variants.push_back(ScatterVariant{ item.variants.back().shape });
                        ctx.MarkEdited();
                    }
                    ImGui::EndDisabled();
                    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Another model for the same item: each thing is one of them.");
                    PropertyGrid::Float("View distance", item.viewDistance, 1.0f, 1.0f, 10000.0f, "%.0f m", "Further away it is not drawn.");
                    PropertyGrid::Checkbox("Casts shadows", item.castsShadows);
                    PropertyGrid::End();
                }
                if (m_Problem) PropertyGrid::Note("%s", m_Problem);

                if (PropertyGrid::Section("How many") && PropertyGrid::Begin("many"))
                {
                    PropertyGrid::Float("Spacing", item.spacing, 0.02f, 0.1f, 1000.0f, "%.2f m", "No two of them are closer than this.");
                    PropertyGrid::Float("Density", item.density, 0.005f, 0.0f, 1.0f, "%.2f",
                                        "How much of the room the spacing leaves is used. Less takes some away; the others stay where they are.");
                    int on = static_cast<int>(item.on);
                    const char* const places[] = { "Anything", "Terrain only", "Models only" };
                    if (PropertyGrid::Combo("Stands on", on, places, 3)) item.on = static_cast<ScatterItem::On>(on);
                    PropertyGrid::End();
                }
                if (s.runtime.placed)
                    for (const ScatterPatch& p : s.runtime.placed->patches)
                        if (p.item == item.id && p.limited)
                        {
                            PropertyGrid::Note("That is more than can be placed on something this large: they stand %.2f m apart. Use a smaller area, or more space between them.", p.spacing);
                            break;
                        }

                if (PropertyGrid::Section("How it stands") && PropertyGrid::Begin("stands"))
                {
                    if (PropertyGrid::Float("Smallest", item.minScale, 0.01f, 0.01f, 100.0f, "%.2f x")) item.maxScale = std::max(item.maxScale, item.minScale);
                    if (PropertyGrid::Float("Biggest", item.maxScale, 0.01f, 0.01f, 100.0f, "%.2f x")) item.minScale = std::min(item.minScale, item.maxScale);
                    PropertyGrid::Float("Random turn", item.turn, 0.005f, 0.0f, 1.0f, "%.2f", "1: turned any way round. 0: they all face the same way.");
                    PropertyGrid::Float("Lean", item.lean, 0.005f, 0.0f, 1.0f, "%.2f", "0: straight up, like a tree. 1: square to the surface, like moss on a rock.");
                    PropertyGrid::Float("Sink", item.sink, 0.005f, -100.0f, 100.0f, "%.2f m", "How deep it stands in the surface, so that no gap shows on a slope.");
                    PropertyGrid::End();
                }

                if (PropertyGrid::Section("Rules")) Rules(ctx, self, item);
                Painted(ctx, self, s, item);
                ByHand(ctx, s, item);
                ImGui::PopID();
            }

            // One model of the item. True when it is to be removed.
            bool Variant(EditorContext& ctx, ScatterItem& item, size_t index)
            {
                ScatterVariant& v = item.variants[index];
                const bool several = item.variants.size() > 1, isRock = RockAsset::IsRockFile(v.model);
                bool removed = false;
                if (several)
                {
                    PropertyGrid::Label("Variant");
                    ImGui::AlignTextToFramePadding();
                    ImGui::Text("%zu", index + 1);
                    ImGui::SameLine();
                    removed = ImGui::SmallButton("Remove");
                }
                int shape = 0;
                for (int i = 0; i < static_cast<int>(std::size(FoliageTypes::kShapes)); ++i) if (v.shape == FoliageTypes::kShapes[i]) shape = i;
                if (v.model.empty() && PropertyGrid::Combo("Shape", shape, FoliageTypes::kShapes, static_cast<int>(std::size(FoliageTypes::kShapes)))) v.shape = FoliageTypes::kShapes[shape];

                std::string path = isRock ? std::string() : v.model;
                AssetPicker::Options options;
                options.kind = AssetPicker::Kind::Model;
                options.allowClear = !path.empty();
                options.emptyText = isRock ? "None: the rock file below" : "Built in";
                options.tooltip = "Any model the engine imports. Clear it for the built-in shape.";
                if (AssetPicker::Row("Model", path, options)) Use(ctx, v, path);

                std::string rock = isRock ? v.model : std::string();
                AssetPicker::Options rocks;
                rocks.kind = AssetPicker::Kind::Rock;
                rocks.importFolder = "rocks";
                rocks.allowClear = isRock;
                rocks.tooltip = "A rock made in Rock mode and saved as a rock file. Editing that rock changes these too.";
                if (AssetPicker::Row("Rock", rock, rocks)) Use(ctx, v, rock);

                if (several) PropertyGrid::Float("Chance", v.weight, 0.01f, 0.0f, 1000.0f, "%.2f", "How often it is this one, against the others.");
                return removed;
            }

            void Use(EditorContext& ctx, ScatterVariant& v, const std::string& path)
            {
                std::shared_ptr<const FoliageModel> model;
                m_Problem = nullptr;
                if (RockAsset::IsRockFile(path))
                {
                    if (!ctx.makeBridge) return;
                    const RockAsset::Read read = RockAsset::Load(*ctx.makeBridge(), path);
                    for (const std::string& w : read.warnings) Log::Warning("Scatter", w);
                    if (read.ok) model = RockAsset::FoliageModelOf(read.rock, ctx.device);
                    else Log::Warning("Scatter", read.error);
                    if (!model) { m_Problem = "That rock file could not be used (the Console says why)."; return; }
                }
                else if (!path.empty())
                {
                    const std::shared_ptr<ModelAsset> asset = ctx.loadModel ? ctx.loadModel(path) : nullptr;
                    if (!asset) { m_Problem = "That file could not be imported (the Console says why)."; return; }
                    model = FoliageModelFrom(*asset, v.shape);
                    if (!model) { m_Problem = "That model has nothing to scatter: it needs a mesh that is not animated."; return; }
                }
                v.model = path;
                v.loaded = std::move(model);
                ctx.MarkEdited();
            }

            void Rules(EditorContext& ctx, Entity self, ScatterItem& item)
            {
                if (item.rules.empty()) PropertyGrid::Note("No rules: it stands anywhere.");
                for (size_t i = 0; i < item.rules.size(); ++i)
                {
                    ScatterRule& rule = item.rules[i];
                    if (!rule.type) continue;
                    ImGui::PushID(static_cast<int>(i));
                    if (ImGui::Checkbox(rule.type->name, &rule.on)) ctx.MarkEdited();
                    if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", rule.type->tooltip);
                    const float width = ImGui::CalcTextSize("Remove").x + ImGui::GetStyle().FramePadding.x * 2.0f;
                    ImGui::SameLine(std::max(ImGui::GetContentRegionMax().x - width, 0.0f));
                    const bool removed = ImGui::SmallButton("Remove");
                    ImGui::BeginDisabled(!rule.on);
                    if (PropertyGrid::Begin("rule"))
                    {
                        for (size_t f = 0; f < rule.type->fields.size() && f < rule.values.size(); ++f)
                        {
                            const ScatterRuleField& field = rule.type->fields[f];
                            float& value = rule.values[f];
                            const char* tip = field.tooltip && *field.tooltip ? field.tooltip : nullptr;
                            ImGui::BeginDisabled(field.onlyWith >= 0 && static_cast<size_t>(field.onlyWith) < rule.values.size() && rule.values[static_cast<size_t>(field.onlyWith)] <= 0.5f);
                            if (field.kind == ScatterRuleField::Kind::Check)
                            {
                                bool on = value > 0.5f;
                                if (PropertyGrid::Checkbox(field.label, on, tip)) value = on ? 1.0f : 0.0f;
                            }
                            else if (field.kind == ScatterRuleField::Kind::Layer) LayerRow(ctx, field, value);
                            else PropertyGrid::Float(field.label, value, field.speed, field.lowest, field.highest, field.format, tip);
                            ImGui::EndDisabled();
                        }
                        PropertyGrid::End();
                    }
                    if (rule.type->readsObjects)
                        Objects(ctx, self, rule.objects, { "Choose the objects to measure from.", "Measure from it no more.", "Add object...", false, ScatterRule::kMaxObjects });
                    ImGui::EndDisabled();
                    ImGui::PopID();
                    if (removed) { item.rules.erase(item.rules.begin() + static_cast<ptrdiff_t>(i)); ctx.MarkEdited(); break; }
                }
                ImGui::BeginDisabled(item.rules.size() >= ScatterComponent::kMaxRules);
                if (ImGui::Button("Add rule...", ImVec2(-FLT_MIN, 0))) ImGui::OpenPopup("addrule");
                ImGui::EndDisabled();
                if (ImGui::BeginPopup("addrule"))
                {
                    for (const ScatterRuleType* type : ScatterRules::All())
                    {
                        if (ImGui::MenuItem(type->name)) { item.rules.emplace_back(*type); ctx.MarkEdited(); }
                        if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", type->tooltip);
                    }
                    ImGui::EndPopup();
                }
            }

            // A texture layer, by the names of the first terrain that has layers.
            void LayerRow(EditorContext& ctx, const ScatterRuleField& field, float& value)
            {
                const std::vector<TerrainLayer>* layers = nullptr;
                for (auto [id, terrain] : ctx.scene->Registry().view<TerrainComponent>().each())
                    if (!layers && !terrain.layers.empty()) layers = &terrain.layers;
                const auto name = [&](int i)
                {
                    return layers && static_cast<size_t>(i) < layers->size() ? std::to_string(i + 1) + "  " + (*layers)[static_cast<size_t>(i)].name : "Layer " + std::to_string(i + 1);
                };
                const int current = static_cast<int>(value + 0.5f);
                PropertyGrid::Label(field.label, field.tooltip);
                ImGui::SetNextItemWidth(-FLT_MIN);
                if (!ImGui::BeginCombo("##layer", name(current).c_str())) return;
                const int count = layers ? static_cast<int>(layers->size()) : static_cast<int>(field.highest) + 1;
                for (int i = 0; i < count; ++i)
                {
                    ImGui::PushID(i);
                    if (ImGui::Selectable(name(i).c_str(), i == current) && i != current) { value = static_cast<float>(i); ctx.MarkEdited(); }
                    ImGui::PopID();
                }
                ImGui::EndCombo();
            }

            size_t m_Item = 0;                          // the item whose settings are shown
            ScatterThing m_Chosen;                      // the thing shown last
            TransformEditing::EulerCache m_Euler;       // of the chosen thing (so that a drag past 90 degrees does not flip)
            const char* m_Problem = nullptr;            // why the last model chosen was not taken
            char m_Search[64] = {};
        };
    }

    std::unique_ptr<IComponentEditor> MakeScatterEditor() { return std::make_unique<ScatterEditor>(); }
}
