#include "dxpch.h"
#include "ComponentEditor.h"
#include "assets/AssetReferences.h"
#include "editor/EditorTheme.h"
#include "scene/ComponentRegistry.h"
#include "scene/ComponentSerialization.h"
#include "scene/foliage/FoliageAsset.h"

#include "imgui.h"
#include <algorithm>

namespace DXEngine
{
    namespace
    {
        // What the entity should have and has not, because a file is missing (UnloadedComponent): which, and where the file is now. And the
        // components that this build does not have.
        class UnloadedEditor : public IComponentEditor
        {
        public:
            const char* Name() const override { return "Not loaded"; }
            ComponentCategory Category() const override { return ComponentCategory::General; }
            bool Has(Entity e) const override
            {
                const UnloadedComponent* unloaded = e.TryGet<UnloadedComponent>();
                return unloaded && std::any_of(unloaded->parts.begin(), unloaded->parts.end(), [&](const UnloadedComponent::Part& p) { return p.key != "riverBeds" && IsStillMeant(e, p); });
            }
            bool Removable(Entity) const override { return true; }
            void Remove(EditorContext&, Entity e) override { e.Remove<UnloadedComponent>(); }

            void Draw(EditorContext& ctx, Entity e) override
            {
                const EditorTheme::Palette& c = EditorTheme::Colors();
                Read(e);
                ImGui::PushTextWrapPos();
                for (size_t i = 0; i < m_Files.size(); ++i)
                {
                    const File& file = m_Files[i];
                    const SceneAsset* known = ctx.sceneAssets.Find(file.stored);
                    const bool there = known && !known->missing;
                    ImGui::PushID(static_cast<int>(i));
                    if (file.unknown)
                    {
                        ImGui::TextColored(c.warning, "%s: this editor has no such component. It is a newer version's, or a game's own.", file.what.c_str());
                        ImGui::PopID();
                        continue;
                    }
                    if (file.stored.empty())
                    {
                        ImGui::TextColored(c.danger, "What it is below is part of a prefab that is missing: find the prefab.");
                        ImGui::PopID();
                        continue;
                    }
                    ImGui::TextColored(there ? c.warning : c.danger, "%s: %s", file.what.c_str(), !there ? "its file is missing"
                                       : file.lacks ? "its file is there, but has no such part. It is not quite the file it was"
                                       : known->unreadable ? "its file is there, but could not be read (the Content Browser's log says why)" : "its file is there, but was not when the scene was opened");
                    ImGui::TextUnformatted(file.stored.c_str());
                    if (there && ImGui::Button("Load again")) ctx.sceneAssets.LoadAgain();
                    if (!file.ground && (!there || file.lacks || known->unreadable))
                    {
                        if (there) ImGui::SameLine();
                        if (ImGui::Button("Find file...")) ctx.sceneAssets.AskWhereIs(std::string(file.stored));
                    }
                    ImGui::PopID();
                    ImGui::Spacing();
                }
                ImGui::TextColored(c.textDim, "The scene keeps all of these settings until they can be loaded. Removing this forgets them.");
                ImGui::PopTextWrapPos();
            }

        private:
            struct File { std::string what, stored; bool ground = false, lacks = false, unknown = false; };       // stored "": the parent it waits for, or a component that is unknown here

            void Read(Entity e)
            {
                const UnloadedComponent& unloaded = e.Get<UnloadedComponent>();
                std::vector<const UnloadedComponent::Part*> parts;
                std::string text;
                for (const UnloadedComponent::Part& part : unloaded.parts)
                    if (part.key != "riverBeds" && IsStillMeant(e, part)) { parts.push_back(&part); text += part.key + (part.lacks ? "-" : "+") + part.text; }
                if (text == m_Text) return;
                m_Text = std::move(text);
                m_Files.clear();
                for (const UnloadedComponent::Part* which : parts)
                {
                    const UnloadedComponent::Part& part = *which;
                    if (part.key == "parent") { m_Files.push_back({}); continue; }
                    if (IsUnknownComponent(part.key)) { m_Files.push_back({ part.key, {}, false, false, true }); continue; }
                    if (part.key == "foliage")                   // (an older terrain's plants: the files that describe them)
                    {
                        if (!unloaded.Find("terrain"))
                            for (const std::string& file : part.files) if (file.ends_with(FoliageAsset::kExtension)) m_Files.push_back({ "Foliage", file });
                        continue;
                    }
                    const ComponentType* type = ComponentRegistry::Get().FindByKey(part.key);
                    bool first = true;                           // (the part's own file: its materials may name others)
                    AssetReferences::ForEach(Json::Parse(part.text).value, [&](const AssetReferences::Reference& r)
                    {
                        if (!first || !AssetReferences::IsFile(r)) return;
                        m_Files.push_back({ type ? type->name : part.key, r.file, r.ground, part.lacks });
                        first = false;
                    });
                }
            }

            std::string m_Text;                                  // what m_Files was read from
            std::vector<File> m_Files;
        };
    }

    std::unique_ptr<IComponentEditor> MakeUnloadedEditor() { return std::make_unique<UnloadedEditor>(); }
}
