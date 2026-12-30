#include "dxpch.h"
#include "editor/PrefabTools.h"
#include "editor/EditorContext.h"
#include "editor/EditorTheme.h"
#include "editor/RowPlacement.h"
#include "scene/ComponentFields.h"
#include "scene/ComponentRegistry.h"
#include "scene/SceneSerializer.h"
#include "scene/SceneSnapshot.h"

#include "imgui.h"
#include <algorithm>
#include <cctype>
#include <chrono>
#include <cstring>

namespace DXEngine
{
    namespace
    {
        // "castsShadows" -> "casts shadows"
        std::string Spoken(const std::string& key)
        {
            std::string out;
            for (const char c : key)
            {
                if (std::isupper(static_cast<unsigned char>(c)) && !out.empty()) out += ' ';
                out += static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
            }
            return out;
        }

        // "Casts shadows" -> "casts shadows", as it stands within a sentence
        std::string Within(std::string name)
        {
            if (!name.empty()) name[0] = static_cast<char>(std::tolower(static_cast<unsigned char>(name[0])));
            return name;
        }

        std::string Count(size_t n, const char* one) { return std::to_string(n) + " " + one + (n == 1 ? "" : "s"); }

        void Hint(const char* text)
        {
            if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) ImGui::SetTooltip("%s", text);
        }
    }

    // ---------------------------------------------------------------- names
    std::string PrefabTools::PathOf(const std::string& name)
    {
        std::string base = name;
        for (char& c : base) if (std::strchr("<>:\"/\\|?*", c) || static_cast<unsigned char>(c) < 32) c = '_';
        while (!base.empty() && (base.back() == ' ' || base.back() == '.')) base.pop_back();       // (Windows drops these from a file's name)
        return Prefabs::kFolder + (base.empty() ? std::string("Prefab") : base) + Prefabs::kExtension;
    }

    std::string PrefabTools::NameOfFile(const std::string& file)
    {
        const size_t slash = file.find_last_of("/\\");
        const std::string name = slash == std::string::npos ? file : file.substr(slash + 1);
        return name.substr(0, name.rfind('.'));
    }

    std::string PrefabTools::Describe(const Prefabs::Change& change)
    {
        using Kind = Prefabs::Change::Kind;
        switch (change.kind)
        {
        case Kind::Renamed: return change.name + ": another name";
        case Kind::Moved:   return change.name + ": below another part";
        case Kind::Order:   return change.name + ": the order of what is below it";
        case Kind::Removed: return change.name + ": deleted";
        case Kind::Added:   return change.name + ": added";
        case Kind::Value:
        case Kind::Gone:    break;
        }
        const std::vector<std::string> steps = PrefabText::Split(change.path);
        const ComponentType* type = ComponentRegistry::Get().FindByKey(steps.front());
        std::string what = type ? type->name : Spoken(steps.front());
        for (size_t i = 1; i < steps.size(); ++i)
        {
            const std::string& step = steps[i];
            // a setting that is described has a name for people: "castsShadows" is "Casts shadows"
            if (const ComponentField* field = i == 1 && type && type->description ? type->description->Find(step) : nullptr) { what += ", " + Within(field->name); continue; }
            if (step == "materials" || step == "material") { if (i + 1 == steps.size()) what += ", " + step; continue; }     // ("material 1" says it)
            if (!step.empty() && step.find_first_not_of("0123456789") == std::string::npos)
                what += (steps[i - 1] == "materials" ? ", material " : ", ") + std::to_string(std::stoul(step.substr(0, 6)) + 1);
            else what += ", " + Spoken(step);
        }
        if (steps.size() == 1) what += change.kind == Kind::Gone ? " removed" : " added";
        else if (change.kind == Kind::Gone) what += " (not set)";
        return change.name + ": " + what;
    }

    // ---------------------------------------------------------------- asking
    void PrefabTools::AskName(EditorContext& ctx, Entity root)
    {
        if (!ctx.scene || !root.IsValid()) return;
        m_Naming = ctx.scene->GetUuid(root);
        std::snprintf(m_Name, sizeof m_Name, "%s", root.Get<NameComponent>().name.c_str());
        m_OpenDialog = true;
    }

    void PrefabTools::Make(EditorContext& ctx, Entity root, const std::string& file) { if (ctx.scene && root.IsValid()) m_Asked.push_back({ What::Make, ctx.scene->GetUuid(root), file, {} }); }
    void PrefabTools::Place(const std::string& file, Uuid parent, std::shared_ptr<RowPlacement> row, bool select) { m_Asked.push_back({ What::Place, parent, file, {}, std::move(row), select }); }
    void PrefabTools::Update(EditorContext& ctx, Entity copy)                        { if (ctx.scene && copy.IsValid()) m_Asked.push_back({ What::Update, ctx.scene->GetUuid(copy), {}, {} }); }
    void PrefabTools::Revert(EditorContext& ctx, Entity copy)                        { if (ctx.scene && copy.IsValid()) m_Asked.push_back({ What::Revert, ctx.scene->GetUuid(copy), {}, {} }); }
    void PrefabTools::Unpack(EditorContext& ctx, Entity copy)                        { if (ctx.scene && copy.IsValid()) m_Asked.push_back({ What::Unpack, ctx.scene->GetUuid(copy), {}, {} }); }
    void PrefabTools::RevertChange(EditorContext& ctx, Entity copy, const Prefabs::Change& change)
    {
        if (ctx.scene && copy.IsValid()) m_Asked.push_back({ What::RevertChange, ctx.scene->GetUuid(copy), {}, change });
    }

    // ---------------------------------------------------------------- doing
    PrefabTools::Outcome PrefabTools::Apply(EditorContext& ctx, const std::vector<Entity>& keep)
    {
        Outcome out;
        out.kept = keep;
        std::vector<Request> asked;
        asked.swap(m_Asked);
        m_ShowAgain = 0.0;
        if (asked.empty() || !ctx.scene || !ctx.makeBridge) return out;
        Scene& scene = *ctx.scene;
        const std::unique_ptr<IAssetBridge> bridge = ctx.makeBridge();

        // Update and Revert make every entity anew: what is held by handle is found again by its id
        SceneSnapshot pins;
        const std::vector<Entity> selected = ctx.selection.All();
        for (const Entity& e : selected) pins.Pin(scene, e);
        for (const Entity& e : keep) pins.Pin(scene, e);
        std::vector<Uuid> placed;
        RowPlacement together(ctx);
        size_t count = 0;

        for (const Request& request : asked)
        {
            const Entity e = scene.FindByUuid(request.entity);
            const std::string name = e.IsValid() ? scene.Wrap(e.Id()).Get<NameComponent>().name : std::string();
            Prefabs::Outcome r;
            switch (request.what)
            {
            case What::Make:
                r = Prefabs::Make(scene, e, request.file, *bridge);
                out.newFile = out.newFile || r.ok;
                out.message = r.ok ? "Made the prefab " + request.file : "No prefab was made: " + r.error;
                break;
            case What::Place:
            {
                Entity copy = Prefabs::Place(scene, request.file, *bridge, e, &r);
                if (copy.IsValid())
                {
                    if (!e.IsValid())
                    {
                        copy.Get<TransformComponent>().position = ctx.SpawnPoint();
                        (request.row ? *request.row : together).Put(scene, copy);
                    }
                    if (request.select && request.row) for (const Uuid id : request.row->All()) if (std::find(placed.begin(), placed.end(), id) == placed.end()) placed.push_back(id);     // (all of the row is chosen)
                    if (const Uuid id = scene.GetUuid(copy); request.select && std::find(placed.begin(), placed.end(), id) == placed.end()) placed.push_back(id);
                    ++count;
                }
                out.message = r.ok ? "Placed " + (count > 1 ? Count(count, "prefab") : NameOfFile(request.file)) : "The prefab could not be placed: " + r.error;
                break;
            }
            case What::Update:
            {
                const std::string file = Prefabs::IsCopy(e) ? scene.Wrap(e.Id()).Get<PrefabComponent>().file : std::string();
                const size_t copies = Prefabs::Copies(scene, file).size();
                r = Prefabs::Update(scene, e, *bridge);
                out.message = r.ok ? "Updated " + file + (copies > 1 ? ": " + Count(copies - 1, "other") + " in this scene followed" : "")
                                   : "The prefab was not updated: " + r.error;
                break;
            }
            case What::Revert:
                r = Prefabs::Revert(scene, e, *bridge);
                out.message = r.ok ? "'" + name + "' is as its prefab says" : "Nothing was reverted: " + r.error;
                break;
            case What::RevertChange:
                r = Prefabs::RevertChange(scene, e, request.change, *bridge);
                out.message = r.ok ? "Reverted " + Describe(request.change) : "Nothing was reverted: " + r.error;
                break;
            case What::Unpack:
                r.ok = Prefabs::Unpack(scene, e, &r.error);
                out.message = r.ok ? "'" + name + "' is an ordinary object now" : "Nothing was unpacked: " + r.error;
                break;
            }
            out.ok = out.ok && r.ok;
            out.warnings.insert(out.warnings.end(), r.warnings.begin(), r.warnings.end());
            if (r.ok) ctx.MarkEdited();
        }

        std::vector<Entity> stillThere;
        for (size_t i = 0; i < selected.size(); ++i)
            if (const Entity e = pins.Pinned(scene, i); e.IsValid()) stillThere.push_back(e);
        if (!placed.empty())
        {
            stillThere.clear();
            for (const Uuid id : placed) if (const Entity e = scene.FindByUuid(id); e.IsValid()) stillThere.push_back(e);
            ctx.revealSelection = true;
        }
        ctx.selection.SetMany(stillThere);
        for (size_t i = 0; i < keep.size(); ++i) out.kept[i] = pins.Pinned(scene, selected.size() + i);
        return out;
    }

    // ---------------------------------------------------------------- drawing
    void PrefabTools::DrawMenuItems(EditorContext& ctx, const std::vector<Entity>& chosen)
    {
        if (!ctx.scene || chosen.empty()) return;
        Scene& scene = *ctx.scene;
        const Entity e = chosen.back();
        const Entity copy = Prefabs::CopyOf(scene, e);

        std::string why;
        const bool can = chosen.size() == 1 ? Prefabs::CanMake(scene, e, &why) : (why = "One object at a time: put the others below one, and make that a prefab", false);
        if (ImGui::MenuItem(Prefabs::IsCopy(e) ? "Make a new prefab of this..." : "Make prefab...", nullptr, false, can)) AskName(ctx, e);
        Hint(can ? "Keep this object, with everything below it, as a file you can place many times.\nA change to the file reaches every copy" : why.c_str());
        if (!copy.IsValid()) return;

        const std::string file = scene.Wrap(copy.Id()).Get<PrefabComponent>().file;
        if (!ImGui::BeginMenu(("Prefab " + NameOfFile(file)).c_str())) return;
        if (ImGui::MenuItem("Select the whole copy", nullptr, false, copy != e)) { ctx.selection.Set(copy); ctx.revealSelection = true; }
        if (ImGui::MenuItem("Select every copy")) ctx.selection.SetMany(Prefabs::Copies(scene, file));
        ImGui::Separator();
        if (ImGui::MenuItem("Update prefab")) Update(ctx, copy);
        Hint("The file becomes what this copy is now, and every copy follows.\nWhat was changed on another copy stays as it is there");
        if (ImGui::MenuItem("Revert to prefab")) Revert(ctx, copy);
        Hint("Take back everything that was changed on this copy. Its name and place stay");
        if (ImGui::MenuItem("Unpack")) Unpack(ctx, copy);
        Hint("Make it an ordinary object: it no longer follows the file");
        ImGui::EndMenu();
    }

    const std::vector<Prefabs::Change>& PrefabTools::ChangesOf(EditorContext& ctx, Entity copy)
    {
        using namespace std::chrono;
        const double now = duration<double>(steady_clock::now().time_since_epoch()).count();
        const Uuid id = ctx.scene->GetUuid(copy);
        if (id == m_ShownCopy && now < m_ShowAgain) return m_Shown;
        m_ShownCopy = id;
        m_Shown = ctx.makeBridge ? Prefabs::Changes(*ctx.scene, copy, *ctx.makeBridge()) : std::vector<Prefabs::Change>{};
        const double took = duration<double>(steady_clock::now().time_since_epoch()).count() - now;
        m_ShowAgain = now + std::max(0.25, took * 30.0);               // (a big one less often: never more than a few percent of the time)
        return m_Shown;
    }

    void PrefabTools::DrawStrip(EditorContext& ctx, Entity entity)
    {
        if (!ctx.scene || !entity.IsValid()) return;
        Scene& scene = *ctx.scene;
        Entity copy = Prefabs::CopyOf(scene, entity);
        if (!copy.IsValid()) return;
        const EditorTheme::Palette& pal = EditorTheme::Colors();
        const PrefabComponent mark = copy.Get<PrefabComponent>();
        const std::string name = NameOfFile(mark.file);

        ImGui::PushID("prefab");
        ImGui::PushStyleColor(ImGuiCol_Text, mark.missing.empty() ? pal.accent : pal.danger);
        if (!mark.missing.empty()) ImGui::Text("Prefab %s: the file could not be read", name.c_str());
        else if (copy == entity)   ImGui::Text("A copy of the prefab %s", name.c_str());
        else                       ImGui::Text("In '%s', a copy of the prefab %s", copy.Get<NameComponent>().name.c_str(), name.c_str());
        ImGui::PopStyleColor();
        Hint(mark.file.c_str());
        if (copy != entity)
        {
            ImGui::SameLine();
            if (ImGui::SmallButton("Select it")) { ctx.selection.Set(copy); ctx.revealSelection = true; }
        }

        if (mark.missing.empty())
        {
            const std::vector<Prefabs::Change>& changes = ChangesOf(ctx, copy);
            ImGui::BeginDisabled(changes.empty());
            if (ImGui::SmallButton("Update prefab")) Update(ctx, copy);
            Hint(changes.empty() ? "This copy is as its prefab says" : "The file becomes what this copy is now, and every copy follows.\nWhat was changed on another copy stays as it is there");
            ImGui::SameLine();
            if (ImGui::SmallButton("Revert")) Revert(ctx, copy);
            Hint(changes.empty() ? "This copy is as its prefab says" : "Take back everything that was changed on this copy. Its name and place stay");
            ImGui::EndDisabled();
            if (!changes.empty() && ImGui::TreeNodeEx("##changes", ImGuiTreeNodeFlags_SpanAvailWidth, "%s of its own", Count(changes.size(), "change").c_str()))
            {
                constexpr size_t kMost = 100;
                for (size_t i = 0; i < std::min(changes.size(), kMost); ++i)
                {
                    ImGui::PushID(static_cast<int>(i));
                    if (ImGui::SmallButton("Revert")) RevertChange(ctx, copy, changes[i]);
                    Hint("Take back this change only");
                    ImGui::SameLine();
                    ImGui::PushTextWrapPos();
                    ImGui::TextUnformatted(Describe(changes[i]).c_str());
                    ImGui::PopTextWrapPos();
                    ImGui::PopID();
                }
                if (changes.size() > kMost) ImGui::TextDisabled("and %zu more", changes.size() - kMost);
                ImGui::TreePop();
            }
        }
        ImGui::PopID();
    }

    void PrefabTools::DrawDialog(EditorContext& ctx)
    {
        constexpr const char* kTitle = "Make a prefab";
        const bool appearing = m_OpenDialog;
        if (m_OpenDialog) { ImGui::OpenPopup(kTitle); m_OpenDialog = false; }
        const ImGuiViewport* viewport = ImGui::GetMainViewport();
        ImGui::SetNextWindowPos(viewport->GetCenter(), ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
        if (!ImGui::BeginPopupModal(kTitle, nullptr, ImGuiWindowFlags_AlwaysAutoResize)) return;

        const Entity root = ctx.scene ? ctx.scene->FindByUuid(m_Naming) : Entity();
        if (!root.IsValid()) ImGui::CloseCurrentPopup();
        if (appearing) ImGui::SetKeyboardFocusHere();
        ImGui::SetNextItemWidth(ImGui::GetFontSize() * 20.0f);
        const bool enter = ImGui::InputTextWithHint("##name", "Name", m_Name, sizeof m_Name, ImGuiInputTextFlags_EnterReturnsTrue | ImGuiInputTextFlags_AutoSelectAll);
        const std::string file = PathOf(m_Name);
        std::string bytes;
        const bool there = ctx.makeBridge && ctx.makeBridge()->ReadProjectFile(file, bytes);
        ImGui::TextDisabled("%s%s", file.c_str(), there ? "\nThere is one of that name already: choose another." : "\nThe object becomes the first copy of it.");
        const bool can = root.IsValid() && !there && m_Name[0] != 0;
        ImGui::BeginDisabled(!can);
        const bool make = ImGui::Button("Make prefab") || (enter && can);
        ImGui::EndDisabled();
        ImGui::SameLine();
        if (make) Make(ctx, root, file);
        if (ImGui::Button("Cancel") || make) ImGui::CloseCurrentPopup();
        ImGui::EndPopup();
    }
}
