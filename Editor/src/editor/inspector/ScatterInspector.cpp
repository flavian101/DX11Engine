#include "dxpch.h"
#include "editor/inspector/ComponentEditor.h"
#include "editor/inspector/LayerField.h"
#include "editor/inspector/MaterialEditor.h"
#include "editor/AssetPicker.h"
#include "editor/ColliderTools.h"
#include "editor/PropertyGrid.h"
#include "editor/ScatterPresets.h"
#include "editor/TransformEditing.h"
#include "editor/modes/EditorModes.h"
#include "editor/modes/ScatterMode.h"
#include "core/Log.h"
#include "assets/model/ModelAsset.h"
#include "resources/material/Material.h"
#include "RHI/GraphicsDevice.h"
#include "physics/ScatterSolids.h"
#include "scene/foliage/FoliageAsset.h"
#include "scene/foliage/FoliageModels.h"
#include "scene/rock/RockAsset.h"
#include "scene/LinkedCopies.h"
#include "scene/prefab/Prefab.h"
#include "scene/rock/RockComponent.h"
#include "scene/scatter/ScatterFromFoliage.h"
#include "scene/scatter/ScatterGenerator.h"
#include "scene/scatter/ScatterObjectModel.h"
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
            void Remove(EditorContext&, Entity e) override
            {
                if (Scene* scene = e.GetScene()) std::erase_if(m_Picks, [id = scene->GetUuid(e)](const Pick& p) { return p.entity == id; });
                e.Remove<ScatterComponent>();
            }
            void OnSelect(Entity) override { m_Item = 0; m_Problem = nullptr; m_Chosen = {}; m_Euler.Reset(); m_Presets.ClearMessage(); }

            bool CanAdd(const EditorContext&, Entity e) const override { return !e.Has<ScatterComponent>(); }
            bool AddMenu(EditorContext& ctx, Entity e) override
            {
                if (!ImGui::MenuItem(Name())) return false;
                ScatterComponent s;
                // on a thing that has a surface: scattered over that
                if (e.GetScene() && ScatterSystem::HasSurface(*e.GetScene(), e)) s.surfaces.push_back(e.GetScene()->GetUuid(e));
                s.AddItem(ScatterComponent::ItemOf("rock"));
                ColliderTools::Placed(ctx, s.items[0]);
                e.Add<ScatterComponent>(std::move(s));
                return true;
            }

            void Draw(EditorContext& ctx, Entity e) override
            {
                ScatterComponent& s = e.Get<ScatterComponent>();
                if (!ctx.scene) return;
                m_Shown = ctx.scene->GetUuid(e);
                m_ShownGroup = LinkedCopies::GroupOf(e);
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

                Items(ctx, e, s);
                if (m_Item < s.items.size()) Item(ctx, e, s, s.items[m_Item]);
            }

        protected:
            void KeepOnReset(ScatterComponent& fresh, const ScatterComponent& current) const override
            {
                fresh.surfaces = current.surfaces;       // where it scatters stays; what it scatters starts again
                fresh.nextItem = current.nextItem;       // (its items are other ones: a model that is still loading for an old one is not theirs)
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
                            names.push_back(std::to_string(v + 1) + "  " + LookOf(*ctx.scene, item.variants[v]));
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
                if (ImGui::IsItemHovered()) ImGui::SetTooltip("Scatter mode, with the brush for this item.  (Shift+3 in the viewport)");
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
                Objects(ctx, self, s.surfaces, { "Nothing to stand on yet: add a terrain, a rock or a model.", "Scatter nothing on it any more.", "Add surface...", For::Surface, ScatterComponent::kMaxItems * 1000 });
            }

            // A list of objects of the scene: a row each, a button to choose more, and a place to drop them on.
            enum class For { Surface, Measure, Model };  // what things can stand on; any object but a terrain; what can be scattered itself
            struct ListLook
            {
                const char* none; const char* remove; const char* add;
                For what;
                size_t most;
            };
            static bool Fits(Scene& scene, For what, Entity e)
            {
                if (what == For::Model) return ScatterObjectModel::Possible(scene, e);
                if (what == For::Surface) return ScatterSystem::IsSurface(e) || (!e.Has<TerrainComponent>() && ScatterSystem::HasSurface(scene, e));
                return !e.Has<TerrainComponent>() && !e.Has<SkyboxComponent>();
            }

            // An object dragged here from the Hierarchy onto the last item drawn, when it is one of those. Invalid: none.
            static Entity Dropped(Scene& scene, For what, Entity self)
            {
                Entity out;
                if (!ImGui::BeginDragDropTarget()) return out;
                if (const ImGuiPayload* p = ImGui::AcceptDragDropPayload("DX_ENTITY"); p && p->DataSize == sizeof(uint32_t))      // (HierarchyPanel's)
                    if (const entt::entity id = static_cast<entt::entity>(*static_cast<const uint32_t*>(p->Data)); scene.Registry().valid(id))
                        if (Entity e = scene.Wrap(id); e != self && (Fits(scene, what, e) || (what == For::Surface && ScatterSystem::HasSurface(scene, e)))) out = e;
                ImGui::EndDragDropTarget();
                return out;
            }

            // Inside an open popup: the objects of the scene that fit, with a search. Invalid: none chosen in this frame.
            Entity ChooseObject(Scene& scene, For what, Entity self, const std::vector<Uuid>& leaveOut = {})
            {
                if (ImGui::IsWindowAppearing()) { m_Search[0] = 0; ImGui::SetKeyboardFocusHere(); }
                ImGui::SetNextItemWidth(ImGui::GetFontSize() * 16.0f);
                ImGui::InputTextWithHint("##search", "Search", m_Search, sizeof m_Search);
                size_t shown = 0;
                Entity chosen;
                for (const bool terrains : { true, false })          // the ground first
                    for (Entity root = scene.FirstRoot(); root && shown < 200; root = scene.NextRoot(root))
                        Offer(scene, what, self, leaveOut, root, terrains, shown, chosen);
                if (shown == 0) ImGui::TextDisabled("Nothing found.");
                return chosen;
            }

            // One object of the Hierarchy and those below it, as choices.
            void Offer(Scene& scene, For what, Entity self, const std::vector<Uuid>& leaveOut, Entity e, bool terrains, size_t& shown, Entity& chosen)
            {
                if (e == self || shown >= 200) return;
                const std::string& name = e.Get<NameComponent>().name;
                if (e.Has<TerrainComponent>() == terrains && Contains(name, m_Search) && std::find(leaveOut.begin(), leaveOut.end(), scene.GetUuid(e)) == leaveOut.end()
                    && Fits(scene, what, e))
                {
                    ImGui::PushID(static_cast<int>(static_cast<uint32_t>(e.Id())));
                    if (ImGui::Selectable(name.empty() ? "(no name)" : name.c_str())) chosen = e;
                    ImGui::PopID();
                    ++shown;
                }
                for (Entity c = scene.FirstChild(e); c; c = scene.NextSibling(c)) Offer(scene, what, self, leaveOut, c, terrains, shown, chosen);
            }

            // What a variant is drawn as, in a word or two.
            static std::string LookOf(Scene& scene, const ScatterVariant& v)
            {
                if (v.object) { Entity e = scene.FindByUuid(v.object); return e ? e.Get<NameComponent>().name : std::string("(no longer in the scene)"); }
                return v.model.empty() ? v.shape : std::string(FileName(v.model));
            }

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
                    else if (look.what == For::Surface && !ScatterSystem::HasSurface(scene, e)) ImGui::TextDisabled("%s  (has no surface)", e.Get<NameComponent>().name.c_str());
                    else ImGui::TextUnformatted(e.Get<NameComponent>().name.c_str());
                    ImGui::PopID();
                    if (take) { list.erase(list.begin() + static_cast<ptrdiff_t>(i)); ctx.MarkEdited(); break; }
                }
                if (ImGui::Button(look.add, ImVec2(-FLT_MIN, 0))) ImGui::OpenPopup("addobject");
                if (ImGui::IsItemHovered()) ImGui::SetTooltip("Or drag objects here from the Hierarchy. An object stands for everything below it.");
                if (ImGui::BeginPopup("addobject"))
                {
                    if (Entity e = ChooseObject(scene, look.what, self, list)) AddTo(ctx, list, look, e);
                    ImGui::EndPopup();
                }
                ImGui::EndGroup();
                if (Entity e = Dropped(scene, look.what, self)) AddTo(ctx, list, look, e);
            }

            // A file that was chosen for one variant of one item and is still being read. It follows its variant when others are removed or added
            // here; when 'variants' does not count any more (an undo), nobody can tell which one it was for.
            struct Pick
            {
                uint64_t number = 0;
                Uuid entity, group;                     // the Scatter, and the group of its linked copies: they are one, whichever it was chosen in
                uint32_t item = 0;
                size_t variant = 0, variants = 0;
                std::string path, before;               // before: the model it takes the place of
                Uuid object;                            // or the object
                size_t renames = 0;                     // AssetFileTools::Renames when it was chosen: the two names may have changed since
            };
            bool IsOfShown(const Pick& p, uint32_t item) const { return p.item == item && (p.entity == m_Shown || (p.group == m_ShownGroup && !(p.group == Uuid{}))); }
            Pick* PickFor(uint32_t item, size_t variant)
            {
                for (Pick& p : m_Picks) if (IsOfShown(p, item) && p.variant == variant) return &p;
                return nullptr;
            }
            bool IsPicked(uint64_t number) const { return std::any_of(m_Picks.begin(), m_Picks.end(), [&](const Pick& p) { return p.number == number; }); }
            void Unpick(uint32_t item, size_t variant) { std::erase_if(m_Picks, [&](const Pick& p) { return IsOfShown(p, item) && p.variant == variant; }); }
            void VariantRemoved(uint32_t item, size_t variant)
            {
                Unpick(item, variant);
                for (Pick& p : m_Picks)
                    if (IsOfShown(p, item)) { --p.variants; if (p.variant > variant) --p.variant; }
            }
            void VariantAdded(uint32_t item) { for (Pick& p : m_Picks) if (IsOfShown(p, item)) ++p.variants; }

            // An item that places an object of the scene.
            void AddObjectItem(EditorContext& ctx, ScatterComponent& s, Entity object)
            {
                ScatterItem item = ScatterObjectModel::ItemOf(*ctx.scene, object);
                if (ctx.solidWhenPlaced && object.Has<RockComponent>()) item.solid = ScatterItem::Solid::Hull;       // (of anything else nobody can tell)
                if (!s.AddItem(std::move(item))) return;
                m_Item = s.items.size() - 1;
                m_Problem = nullptr;
                ctx.MarkEdited();
            }

            // An item drawn with a file of the project. A foliage asset (.dxfoliage) is read as it is now: its shape or model, materials and rules.
            void AddFileItem(EditorContext& ctx, ScatterComponent& s, const std::string& path, bool foliage)
            {
                ScatterItem item = ScatterComponent::ItemOf(RockAsset::IsRockFile(path) ? "rock" : "bush");
                item.name = path.substr(path.find_last_of("/\\") + 1);
                item.name = item.name.substr(0, item.name.find_last_of('.'));
                std::string model = path;
                std::vector<std::shared_ptr<Material>> materials;
                if (foliage)
                {
                    m_Problem = "That foliage asset could not be used (the Console says why).";
                    if (!ctx.makeBridge) return;
                    const std::unique_ptr<IAssetBridge> bridge = ctx.makeBridge();
                    std::string text;
                    if (!bridge->ReadProjectFile(path, text)) { Log::Warning("Scatter", "the foliage asset '" + path + "' could not be read"); return; }
                    const FoliageAsset::Read read = FoliageAsset::FromText(text, *bridge, path);
                    for (const std::string& w : read.warnings) Log::Warning("Scatter", w);
                    if (!read.ok) { Log::Warning("Scatter", read.error); return; }
                    DirectX::XMFLOAT4X4 plain;
                    DirectX::XMStoreFloat4x4(&plain, DirectX::XMMatrixIdentity());
                    item = ScatterFromFoliage::ItemOf(read.type, plain, 1.0f);
                    item.on = ScatterItem::On::Anything;
                    model = read.type.model;
                    materials = std::move(item.variants[0].materials);
                    item.variants[0].model.clear();
                    item.variants[0].materials.clear();
                }
                m_Problem = nullptr;
                if (IsRead(ctx, model))                       // it takes a while: the item is there once its model is
                {
                    ctx.whenLoaded(model, [this, item = std::move(item), materials = std::move(materials), model, foliage, self = m_Shown, renames = ctx.files.Renames()]
                                          (EditorContext& then, const std::shared_ptr<ModelAsset>& asset, bool failed) mutable
                    {
                        Entity e = then.scene ? then.scene->FindByUuid(self) : Entity();
                        if ((!asset && !failed) || !e.IsValid() || !e.Has<ScatterComponent>()) return;
                        const char* problem = Fit(item.variants[0], then.files.NameSince(model, renames), asset);
                        if (!problem || foliage)
                        {
                            for (const auto& material : materials)          // (files may have got other names meanwhile)
                                if (material) for (const auto& texture : material->GetTextures())
                                    if (texture) if (const std::string name = then.files.NameSince(texture->GetDebugName(), renames); name != texture->GetDebugName()) texture->SetDebugName(name);
                            AddItem(then, e.Get<ScatterComponent>(), std::move(item), std::move(materials));
                            LinkedCopies::Sync(*then.scene, e);             // (the editor does that for what is selected: this may not be)
                        }
                        if (self == m_Shown) m_Problem = problem;
                    }, {});
                    return;
                }
                const bool fits = model.empty() || Use(ctx, item.variants[0], model);
                const char* problem = m_Problem;
                if (fits || foliage) AddItem(ctx, s, std::move(item), std::move(materials));           // (an asset without its model: the built-in shape)
                m_Problem = problem;
            }

            void AddItem(EditorContext& ctx, ScatterComponent& s, ScatterItem item, std::vector<std::shared_ptr<Material>> materials)
            {
                item.variants[0].materials = std::move(materials);
                ColliderTools::Placed(ctx, item);
                if (!s.AddItem(std::move(item))) return;
                if (&s == ShownOf(ctx)) m_Item = s.items.size() - 1;
                ctx.MarkEdited();
            }

            // The Scatter the Inspector shows (what arrives late may be for another).
            ScatterComponent* ShownOf(EditorContext& ctx) const
            {
                Entity e = ctx.scene ? ctx.scene->FindByUuid(m_Shown) : Entity();
                return e.IsValid() ? e.TryGet<ScatterComponent>() : nullptr;
            }

            // A model file that is read in the background (a rock file is made at once).
            static bool IsRead(const EditorContext& ctx, const std::string& path) { return ctx.whenLoaded && !path.empty() && !RockAsset::IsRockFile(path); }

            void Items(EditorContext& ctx, Entity self, ScatterComponent& s)
            {
                ImGui::SeparatorText("Items");
                if (m_Item >= s.items.size()) m_Item = s.items.empty() ? 0 : s.items.size() - 1;
                ImGui::BeginGroup();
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
                        ImGui::Text("%zu", self.Runtime<ScatterComponent>().Count(item.id));
                        ImGui::PopID();
                    }
                    ImGui::EndTable();
                }
                ImGui::BeginDisabled(s.items.size() >= ScatterComponent::kMaxItems);
                if (ImGui::Button("Add item...")) ImGui::OpenPopup("additem");
                ImGui::EndDisabled();
                if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) ImGui::SetTooltip("Or drag an object here from the Hierarchy to scatter copies of it.");
                if (ImGui::BeginPopup("additem"))
                {
                    for (const char* shape : FoliageTypes::kShapes)
                    {
                        ScatterItem item = ScatterComponent::ItemOf(shape);
                        if (ImGui::MenuItem(item.name.c_str())) { ColliderTools::Placed(ctx, item); s.AddItem(item); m_Item = s.items.size() - 1; ctx.MarkEdited(); }
                    }
                    ImGui::Separator();
                    if (ImGui::BeginMenu("An object of the scene"))
                    {
                        if (Entity e = ChooseObject(*ctx.scene, For::Model, self)) AddObjectItem(ctx, s, e);
                        ImGui::EndMenu();
                    }
                    for (const auto& [label, kind, folder] : { std::tuple{ "A model", AssetPicker::Kind::Model, "" }, { "A rock file", AssetPicker::Kind::Rock, "rocks" }, { "A foliage asset", AssetPicker::Kind::Foliage, "foliage" } })
                        if (ImGui::BeginMenu(label))
                        {
                            AssetPicker::Options options;
                            options.kind = kind;
                            if (*folder) options.importFolder = folder;
                            std::string path;
                            if (AssetPicker::MenuItems(options, path)) AddFileItem(ctx, s, path, kind == AssetPicker::Kind::Foliage);
                            ImGui::EndMenu();
                        }
                    ImGui::EndPopup();
                }
                if (m_Problem && s.items.empty()) PropertyGrid::Note("%s", m_Problem);       // (else with the item that is shown)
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
                PropertyGrid::SameLineIfFits("Presets...");
                if (ImGui::Button("Presets...")) ImGui::OpenPopup("presets");
                if (ImGui::IsItemHovered()) ImGui::SetTooltip("The items and their rules as a file of the project, for other terrains and other scenes.");
                bool save = false;
                if (ImGui::BeginPopup("presets"))
                {
                    save = ImGui::MenuItem("Save these items...", nullptr, false, !s.items.empty());
                    if (ImGui::BeginMenu("Add the items of"))
                    {
                        const size_t had = s.items.size();
                        if (m_Presets.Menu(ctx, s, false)) m_Item = had;
                        ImGui::EndMenu();
                    }
                    if (ImGui::BeginMenu("Replace the items with"))
                    {
                        if (m_Presets.Menu(ctx, s, true)) m_Item = 0;
                        ImGui::EndMenu();
                    }
                    ImGui::EndPopup();
                }
                if (save) ImGui::OpenPopup("savepreset");
                if (ImGui::BeginPopup("savepreset"))
                {
                    m_Presets.SaveForm(ctx, s, self.Get<NameComponent>().name);
                    ImGui::EndPopup();
                }
                ImGui::EndGroup();
                if (Entity e = Dropped(*ctx.scene, For::Model, self)) AddObjectItem(ctx, s, e);
                if (!m_Presets.Message().empty()) PropertyGrid::Note("%s", m_Presets.Message().c_str());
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
                        const bool removed = Variant(ctx, self, item, v);
                        ImGui::PopID();
                        if (removed) { VariantRemoved(item.id, v); s.RemoveVariant(item, v); ctx.MarkEdited(); break; }
                    }
                    PropertyGrid::Label("");
                    ImGui::BeginDisabled(item.variants.size() >= ScatterComponent::kMaxVariants);
                    if (ImGui::Button("Add variant", ImVec2(-FLT_MIN, 0)))
                    {
                        item.variants.push_back(ScatterVariant{ item.variants.back().shape });
                        VariantAdded(item.id);
                        ctx.MarkEdited();
                    }
                    ImGui::EndDisabled();
                    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Another model for the same item: each thing is one of them.");
                    PropertyGrid::Float("View distance", item.viewDistance, 1.0f, 1.0f, 10000.0f, "%.0f m", "Further away it is not drawn.");
                    PropertyGrid::Checkbox("Casts shadows", item.castsShadows);
                    PropertyGrid::Checkbox("Pictures far away", item.impostor,
                                           "Far away each is drawn as a picture of itself, taken from all sides: much quicker than its triangles.\n"
                                           "Not for glass, for what glows, or for a material made of nodes: those stay as they are.");
                    if (item.impostor)
                        PropertyGrid::Float("Pictures from", item.impostorFrom, 1.0f, 0.0f, 10000.0f, item.impostorFrom > 0.0f ? "%.0f m" : "By itself",
                                            "0: from where the picture is as sharp as the screen, and only if it is quicker.");
                    PropertyGrid::End();
                }
                if (m_Problem) PropertyGrid::Note("%s", m_Problem);
                Materials(ctx, self, item);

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
                const ScatterRuntime& now = self.Runtime<ScatterComponent>();
                if (now.placed)
                    for (const ScatterPatch& p : now.placed->patches)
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

                if (PropertyGrid::Section("Collision") && PropertyGrid::Begin("collision")) { Collision(ctx, self, item); PropertyGrid::End(); }
                if (item.solid == ScatterItem::Solid::Exact)
                    PropertyGrid::Note("As it is drawn, within a centimetre, leaves too. Its trunk or its hull is quicker.");
                if (PropertyGrid::Section("Rules")) Rules(ctx, self, s, item);
                Painted(ctx, self, s, item);
                ByHand(ctx, s, item);
                ImGui::PopID();
            }

            // What it is to somebody who walks into it.
            void Collision(EditorContext& ctx, Entity self, ScatterItem& item)
            {
                int solid = static_cast<int>(item.solid);
                const char* const kinds[] = { "No", "Its trunk", "Its hull", "Exactly as it looks" };
                if (PropertyGrid::Combo("Solid", solid, kinds, 4)) { item.solid = static_cast<ScatterItem::Solid>(solid); ctx.MarkEdited(); }
                if (item.solid != ScatterItem::Solid::No) LayerField::One(ctx, "Layer", item.layer, "world", "Who meets it. The project says which layers meet.");
                if (item.solid != ScatterItem::Solid::Trunk) return;
                // the model's own size until another is given
                const FoliageModel* model = item.ModelOf(0, self.Runtime<ScatterComponent>().shapes.get());
                const ScatterSolids::Trunk own = model ? ScatterSolids::TrunkOf(*model) : ScatterSolids::Trunk{};
                float width = item.trunkWidth > 0.0f ? item.trunkWidth : own.radius * 2.0f, height = item.trunkHeight > 0.0f ? item.trunkHeight : own.height;
                if (PropertyGrid::Float("Width", width, 0.005f, 0.01f, 100.0f, "%.2f m", "Of a thing of size 1. View > Collision shows it.")) item.trunkWidth = width;
                if (PropertyGrid::Float("Height", height, 0.02f, 0.01f, 1000.0f, "%.2f m", "Of a thing of size 1.")) item.trunkHeight = height;
                PropertyGrid::Label("");
                ImGui::BeginDisabled(item.trunkWidth <= 0.0f && item.trunkHeight <= 0.0f);
                if (ImGui::Button("As the model is", ImVec2(-FLT_MIN, 0))) { item.trunkWidth = item.trunkHeight = 0.0f; ctx.MarkEdited(); }
                ImGui::EndDisabled();
            }

            // What each variant's model is painted with: the model's own materials until one is edited.
            void Materials(EditorContext& ctx, Entity self, ScatterItem& item)
            {
                if (!PropertyGrid::Section("Materials", false)) return;
                bool any = false;
                for (size_t v = 0; v < item.variants.size(); ++v)
                {
                    const FoliageModel* model = item.ModelOf(v, self.Runtime<ScatterComponent>().shapes.get());
                    if (!model || model->materials.empty()) continue;
                    ImGui::PushID(static_cast<int>(v));
                    if (item.variants.size() > 1) ImGui::TextDisabled("Variant %zu", v + 1);
                    if (item.variants[v].object) PropertyGrid::Note("It looks like the object: edit that one's materials.");
                    else if (MaterialEditor::Slots(ctx, item.variants[v].materials, model->materials.size(), [&](size_t i) { return model->materials[i]; }, true, static_cast<int>(1000 + v * 100),
                             ctx.scene && Prefabs::CopyOf(*ctx.scene, self).IsValid() ? MaterialEditor::OwnOf([&](const std::shared_ptr<Material>& m) { return Prefabs::OwnMaterial(*ctx.scene, self, m); }) : MaterialEditor::OwnOf()).changed)
                        ctx.MarkEdited();
                    ImGui::PopID();
                    any = true;
                }
                if (!any) PropertyGrid::Note("Its model has no materials.");
            }

            // One model of the item. True when it is to be removed.
            bool Variant(EditorContext& ctx, Entity self, ScatterItem& item, size_t index)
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
                if (v.model.empty() && !v.object && PropertyGrid::Combo("Shape", shape, FoliageTypes::kShapes, static_cast<int>(std::size(FoliageTypes::kShapes))))
                {
                    v.shape = FoliageTypes::kShapes[shape];
                    v.materials.clear();                 // (they were for the other shape's parts)
                }

                // a model that is being read shows as the chosen one: choosing the old one again takes that back
                const Pick* const pick = PickFor(item.id, index);
                const std::string loading = pick ? pick->path : std::string();
                std::string path = pick ? loading : isRock ? std::string() : v.model;
                AssetPicker::Options options;
                options.kind = AssetPicker::Kind::Model;
                options.allowClear = !path.empty();
                options.emptyText = v.object ? "None: the object below" : isRock ? "None: the rock file below" : "Built in";
                options.tooltip = "Any model the engine imports. Clear it for the built-in shape.";
                if (AssetPicker::Row("Model", path, options)) Choose(ctx, item, index, path, isRock ? std::string() : v.model);
                if (!loading.empty()) PropertyGrid::Note("Loading %s ...", loading.substr(loading.find_last_of("/\\") + 1).c_str());

                std::string rock = isRock ? v.model : std::string();
                AssetPicker::Options rocks;
                rocks.kind = AssetPicker::Kind::Rock;
                rocks.importFolder = "rocks";
                rocks.allowClear = isRock;
                rocks.tooltip = "A rock made in Rock mode and saved as a rock file. Editing that rock changes these too.";
                if (AssetPicker::Row("Rock", rock, rocks)) Choose(ctx, item, index, rock, v.model);

                PropertyGrid::Label("Object", "An object of this scene with everything below it, as it looks now: editing it changes these too. Hide the original if only these are to be seen.");
                const float clear = v.object ? ImGui::GetFrameHeight() + ImGui::GetStyle().ItemInnerSpacing.x : 0.0f;
                if (ImGui::Button((v.object ? LookOf(*ctx.scene, v) + "###object" : std::string("None###object")).c_str(), ImVec2(-(clear + FLT_MIN), 0))) ImGui::OpenPopup("object");
                Entity object = Dropped(*ctx.scene, For::Model, self);
                if (v.object)
                {
                    ImGui::SameLine(0.0f, ImGui::GetStyle().ItemInnerSpacing.x);
                    if (ImGui::Button("x##object", ImVec2(ImGui::GetFrameHeight(), 0))) { v.object = {}; v.loaded = nullptr; v.materials.clear(); ctx.MarkEdited(); }
                    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Back to the built-in shape.");
                }
                if (ImGui::BeginPopup("object"))
                {
                    if (Entity e = ChooseObject(*ctx.scene, For::Model, self)) object = e;
                    ImGui::EndPopup();
                }
                if (object)
                {
                    Unpick(item.id, index);
                    v.object = ctx.scene->GetUuid(object);
                    v.model.clear();
                    v.materials.clear();
                    v.loaded = ScatterObjectModel::Of(*ctx.scene, object);
                    m_Problem = nullptr;
                    ctx.MarkEdited();
                }

                if (several) PropertyGrid::Float("Chance", v.weight, 0.01f, 0.0f, 1000.0f, "%.2f", "How often it is this one, against the others.");
                return removed;
            }

            // The file was chosen for that variant: used now, or once it is there. Until then the variant keeps its look, and the last file that was
            // chosen for it counts, whichever arrives first. 'has': what the row it was chosen in stands for now.
            void Choose(EditorContext& ctx, ScatterItem& item, size_t index, const std::string& path, const std::string& has)
            {
                ScatterVariant& v = item.variants[index];
                m_Problem = nullptr;
                const bool pending = PickFor(item.id, index) != nullptr;
                Unpick(item.id, index);
                if (pending && path == has) return;      // back to what it has
                if (!IsRead(ctx, path)) { Use(ctx, v, path); return; }
                const uint64_t number = ++m_Numbers;
                m_Picks.push_back({ number, m_Shown, m_ShownGroup, item.id, index, item.variants.size(), path, v.model, v.object, ctx.files.Renames() });
                ctx.whenLoaded(path, [this, number](EditorContext& then, const std::shared_ptr<ModelAsset>& asset, bool failed)
                {
                    const auto it = std::find_if(m_Picks.begin(), m_Picks.end(), [&](const Pick& p) { return p.number == number; });
                    if (it == m_Picks.end()) return;
                    const Pick pick = std::move(*it);
                    m_Picks.erase(it);
                    if (!asset && !failed) return;
                    const char* problem = "The item was changed meanwhile: choose the model again.";
                    if (Entity e = then.scene ? then.scene->FindByUuid(pick.entity) : Entity(); e.IsValid() && e.Has<ScatterComponent>())
                        for (ScatterItem& item : e.Get<ScatterComponent>().items)
                        {
                            if (item.id != pick.item || pick.variants != item.variants.size() || pick.variant >= item.variants.size()) continue;
                            ScatterVariant& now = item.variants[pick.variant];
                            if (now.model != then.files.NameSince(pick.before, pick.renames) || !(now.object == pick.object)) break;       // something else was made of it
                            problem = Fit(now, then.files.NameSince(pick.path, pick.renames), asset);
                            if (problem) break;
                            then.MarkEdited();
                            LinkedCopies::Sync(*then.scene, e);             // (the editor does that for what is selected: this may not be)
                            break;
                        }
                    if (pick.entity == m_Shown) m_Problem = problem;
                }, [this, number] { return IsPicked(number); });
            }

            // The model takes the variant's place. Null, or why not.
            static const char* Fit(ScatterVariant& v, const std::string& path, const std::shared_ptr<ModelAsset>& asset)
            {
                if (!asset) return "That file could not be imported (the Console says why).";
                std::shared_ptr<const FoliageModel> model = FoliageModelFrom(*asset, v.shape);
                if (!model) return "That model has nothing to scatter: it needs a mesh that is not animated.";
                v.model = path;
                v.object = {};
                v.loaded = std::move(model);
                v.materials.clear();
                return nullptr;
            }

            // The variant is drawn with that file from now on (empty: its shape). False when it cannot be: m_Problem says why.
            bool Use(EditorContext& ctx, ScatterVariant& v, const std::string& path)
            {
                std::shared_ptr<const FoliageModel> model;
                m_Problem = nullptr;
                if (RockAsset::IsRockFile(path))
                {
                    if (!ctx.makeBridge) return false;
                    const RockAsset::Read read = RockAsset::Load(*ctx.makeBridge(), path);
                    for (const std::string& w : read.warnings) Log::Warning("Scatter", w);
                    if (read.ok) model = RockAsset::FoliageModelOf(read.rock, ctx.device);
                    else Log::Warning("Scatter", read.error);
                    if (!model) { m_Problem = "That rock file could not be used (the Console says why)."; return false; }
                }
                else if (!path.empty())
                {
                    m_Problem = Fit(v, path, ctx.loadModel ? ctx.loadModel(path) : nullptr);
                    if (m_Problem) return false;
                    ctx.MarkEdited();
                    return true;
                }
                v.model = path;
                v.object = {};
                v.loaded = std::move(model);
                v.materials.clear();
                ctx.MarkEdited();
                return true;
            }

            // The other items of the Scatter that a rule is about.
            void Others(EditorContext& ctx, const ScatterComponent& s, const ScatterItem& item, ScatterRule& rule)
            {
                if (s.items.size() < 2) { PropertyGrid::Note("There is no other item in this Scatter yet."); return; }
                if (rule.items.empty()) PropertyGrid::Note("Choose the items it is about:");
                bool circle = false;
                for (const ScatterItem& other : s.items)
                {
                    if (other.id == item.id) continue;
                    const auto at = std::find(rule.items.begin(), rule.items.end(), other.id);
                    bool on = at != rule.items.end();
                    const bool waits = s.Follows(other.id, item.id);       // it is placed after this one: this one cannot also be placed after it
                    circle |= on && waits;
                    ImGui::PushID(static_cast<int>(other.id));
                    ImGui::BeginDisabled(waits && !on);
                    if (ImGui::Checkbox(((other.name.empty() ? std::string("(no name)") : other.name) + "###other").c_str(), &on))
                    {
                        if (on) rule.items.insert(std::lower_bound(rule.items.begin(), rule.items.end(), other.id), other.id);
                        else rule.items.erase(at);
                        ctx.MarkEdited();
                    }
                    ImGui::EndDisabled();
                    if (waits && ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) ImGui::SetTooltip("It has a rule about this item: the two cannot wait for each other.");
                    ImGui::PopID();
                }
                if (circle) PropertyGrid::Note("Items wait for each other in a circle: one of their rules is not listened to.");
            }

            void Rules(EditorContext& ctx, Entity self, const ScatterComponent& s, ScatterItem& item)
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
                        Objects(ctx, self, rule.objects, { "Choose the objects to measure from.", "Measure from it no more.", "Add object...", For::Measure, ScatterRule::kMaxObjects });
                    if (rule.type->readsItems) Others(ctx, s, item, rule);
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

            ScatterPresets m_Presets;
            size_t m_Item = 0;                          // the item whose settings are shown
            ScatterThing m_Chosen;                      // the thing shown last
            TransformEditing::EulerCache m_Euler;       // of the chosen thing (so that a drag past 90 degrees does not flip)
            const char* m_Problem = nullptr;            // why the last model chosen was not taken
            Uuid m_Shown{}, m_ShownGroup{};             // the Scatter that is shown, and the group of its linked copies
            // the files that were chosen and are still being read
            std::vector<Pick> m_Picks;
            uint64_t m_Numbers = 0;
            char m_Search[64] = {};
        };
    }

    std::unique_ptr<IComponentEditor> MakeScatterEditor() { return std::make_unique<ScatterEditor>(); }
}
