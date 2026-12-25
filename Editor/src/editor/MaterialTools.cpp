#include "dxpch.h"
#include "MaterialTools.h"
#include "EditorContext.h"
#include "MaterialGraphPanel.h"
#include "assets/AssetIndex.h"
#include "assets/AssetNames.h"
#include "resources/material/Material.h"
#include "resources/material/MaterialSetup.h"
#include "resources/material/TextureNames.h"
#include "resources/mesh/Mesh.h"
#include "resources/texture/ImageLoader.h"
#include "scene/Components.h"
#include "scene/ScenePicking.h"
#include "scene/SceneSerializer.h"
#include "scene/LinkedCopies.h"
#include "scene/material/MaterialLibrary.h"
#include <algorithm>
#include <filesystem>

namespace DXEngine::MaterialTools
{
    namespace
    {
        std::string InFolder(const std::string& folder)
        {
            if (folder.empty() || folder == "assets" || folder == "assets/") return MaterialLibrary::kFolder;
            return folder.back() == '/' ? folder : folder + "/";
        }

        std::string Root(const EditorContext& ctx)
        {
            std::error_code ec;
            return ctx.projectRoot.empty() ? std::filesystem::current_path(ec).generic_string() : ctx.projectRoot;
        }

        // Grounds, water and skies draw with materials of their own kind.
        bool TakesMaterials(Entity e)
        {
            const MeshRendererComponent* renderer = e.TryGet<MeshRendererComponent>();
            if (!renderer || e.Has<TerrainComponent>() || e.Has<WaterComponent>()) return false;
            for (const std::shared_ptr<Material>& m : renderer->materials) if (m && !MaterialSetup::CanChange(m->GetShadingModel())) return false;
            return true;
        }

        void Collect(Scene& scene, Entity e, std::vector<Entity>& out)
        {
            if (std::find(out.begin(), out.end(), e) != out.end()) return;
            if (e.Has<MeshRendererComponent>()) { if (TakesMaterials(e)) out.push_back(e); return; }
            for (Entity c = scene.FirstChild(e); c.IsValid(); c = scene.NextSibling(c)) Collect(scene, c, out);
        }

        std::shared_ptr<Material> Make(EditorContext& ctx, const std::shared_ptr<Material>& from, const std::string& name, const std::string& folder)
        {
            const std::unique_ptr<IAssetBridge> bridge = ctx.makeBridge ? ctx.makeBridge() : nullptr;
            if (!bridge || !from) return nullptr;
            std::vector<std::string> warnings;
            std::string why;
            const std::string file = MaterialLibrary::FreeName(name, *bridge, InFolder(folder));
            const std::shared_ptr<Material> made = bridge->Materials().Make(file, from, *bridge, &warnings, &why);
            if (!made) { ctx.notice = "The material could not be saved: " + why; return nullptr; }
            ctx.filesAdded = true;
            ctx.notice = warnings.empty() ? "Made " + file : "Made " + file + ", but " + warnings.front();
            return made;
        }
    }

    std::shared_ptr<Material> Load(EditorContext& ctx, const std::string& file)
    {
        const std::unique_ptr<IAssetBridge> bridge = ctx.makeBridge ? ctx.makeBridge() : nullptr;
        if (!bridge) return nullptr;
        std::vector<std::string> warnings;
        std::string why;
        const std::shared_ptr<Material> material = bridge->Materials().Get(AssetNames::ToStoredPath(file, Root(ctx)), *bridge, &warnings, &why);
        if (!material) ctx.notice = "The material could not be used: " + why;
        else if (!warnings.empty()) ctx.notice = MaterialLibrary::NameOf(file) + ": " + warnings.front();
        return material;
    }

    std::shared_ptr<Material> MakeFile(EditorContext& ctx, const std::shared_ptr<Material>& from, const std::string& folder)
    {
        return from ? Make(ctx, from, from->GetName(), folder) : nullptr;
    }

    std::shared_ptr<Material> MakeNew(EditorContext& ctx, const std::string& folder)
    {
        const std::shared_ptr<Material> plain = MaterialFactory::CreateLitMaterial("New material");
        plain->SetDiffuseColor({ 0.80f, 0.80f, 0.82f, 1.0f });
        plain->SetRoughness(0.6f);
        return Make(ctx, plain, plain->GetName(), folder);
    }

    std::shared_ptr<Material> MakeOf(EditorContext& ctx, const std::vector<std::string>& images, const std::string& folder)
    {
        if (images.empty() || !ctx.device) return nullptr;
        // one whose name says nothing is the colour
        std::string colour;
        for (const std::string& image : images) if (colour.empty() && TextureNames::Of(image).slot == TextureSlot::Count) colour = image;
        const auto sorted = TextureNames::Sort(images, colour);
        if (sorted.empty()) { ctx.notice = "Nothing says what these pictures are for"; return nullptr; }

        const TextureNames::Meaning first = TextureNames::Of(sorted.front().second);
        std::string name = first.perhaps && sorted.front().first == TextureSlot::Diffuse ? first.whole : first.subject;
        if (name.empty()) name = "New material";
        const std::shared_ptr<Material> material = MaterialFactory::CreateLitMaterial(name);
        material->SetDiffuseColor({ 1.0f, 1.0f, 1.0f, 1.0f });
        material->SetRoughness(0.6f);
        size_t unread = 0;
        for (const auto& [slot, image] : sorted)
        {
            if (std::shared_ptr<RHI::ITexture> texture = ImageLoader::LoadForSlot(*ctx.device, AssetNames::FromStoredPath(image, Root(ctx)), slot)) MaterialSetup::UseTexture(*material, slot, std::move(texture), image);
            else ++unread;
        }
        const std::shared_ptr<Material> made = Make(ctx, material, name, folder);
        if (made && unread) ctx.notice += " (" + std::to_string(unread) + (unread == 1 ? " picture" : " pictures") + " could not be read)";
        return made;
    }

    std::vector<std::string> SetOf(const Assets::AssetEntry& image, const std::vector<Assets::AssetEntry>& entries)
    {
        std::vector<std::string> set{ image.path };
        const TextureNames::Meaning its = TextureNames::Of(image.path);
        for (const Assets::AssetEntry& e : entries)
        {
            if (e.path == image.path || e.folder != image.folder || e.kind != Assets::AssetKind::Texture) continue;
            if (TextureNames::SameSubject(its, TextureNames::Of(e.path))) set.push_back(e.path);
        }
        return set;
    }

    size_t PutOn(EditorContext& ctx, const std::vector<Entity>& entities, const std::string& file)
    {
        if (!ctx.scene) return 0;
        std::vector<Entity> targets;
        for (const Entity& e : entities) if (e.IsValid()) Collect(*ctx.scene, e, targets);
        if (targets.empty()) { ctx.notice = "Select an object to put the material on"; return 0; }
        const std::shared_ptr<Material> material = Load(ctx, file);
        if (!material) return 0;
        for (Entity e : targets)
        {
            MeshRendererComponent& renderer = e.Get<MeshRendererComponent>();
            const size_t slots = renderer.mesh ? renderer.mesh->GetDrawnSubmeshCount() : 1;
            renderer.materials.assign(std::max({ slots, renderer.materials.size(), size_t{ 1 } }), material);
            LinkedCopies::Sync(*ctx.scene, e);                          // (it need not be what is selected)
        }
        ctx.MarkEdited();
        return targets.size();
    }

    bool PutOnHit(EditorContext& ctx, const PickResult& hit, const std::string& file)
    {
        if (!hit || !ctx.scene) { ctx.notice = "Drop a material on an object"; return false; }
        if (hit.thing) { ctx.notice = "Scattered things share their materials: drop it on one in the Inspector, under Materials"; return false; }
        if (!TakesMaterials(hit.entity)) { ctx.notice = "This object has materials of another kind"; return false; }
        Entity entity = hit.entity;
        MeshRendererComponent& renderer = entity.Get<MeshRendererComponent>();
        if (!hit.part && renderer.mesh && renderer.mesh->GetDrawnSubmeshCount() > 1)
        {   // (a box was hit: an animated model's, or a big one's whose triangles are still being sorted)
            ctx.notice = hit.exact ? "Which part of this model is meant cannot be told: choose the material in the Inspector, under Materials" : "This model is still being prepared: drop it again in a moment";
            return false;
        }
        const std::shared_ptr<Material> material = Load(ctx, file);
        if (!material) return false;
        std::vector<std::shared_ptr<Material>>& slots = renderer.materials;
        if (slots.size() <= hit.submesh) slots.resize(hit.submesh + 1);
        slots[hit.submesh] = material;
        LinkedCopies::Sync(*ctx.scene, entity);
        ctx.MarkEdited();
        return true;
    }

    // ---------------------------------------------------------------- graphs
    std::shared_ptr<MaterialGraphAsset> LoadGraph(EditorContext& ctx, const std::string& file)
    {
        const std::unique_ptr<IAssetBridge> bridge = ctx.makeBridge ? ctx.makeBridge() : nullptr;
        if (!bridge) return nullptr;
        std::vector<std::string> warnings;
        std::string why;
        std::shared_ptr<MaterialGraphAsset> graph = bridge->Materials().Graphs().Get(AssetNames::ToStoredPath(file, Root(ctx)), *bridge, &warnings, &why);
        if (!graph) ctx.notice = "The graph could not be used: " + why;
        else if (!warnings.empty()) ctx.notice = warnings.front();
        return graph;
    }

    std::shared_ptr<MaterialGraphAsset> MakeGraph(EditorContext& ctx, const MaterialGraph& graph, const std::string& name, const std::string& folder)
    {
        const std::unique_ptr<IAssetBridge> bridge = ctx.makeBridge ? ctx.makeBridge() : nullptr;
        if (!bridge) return nullptr;
        std::string why;
        const std::string file = MaterialLibrary::FreeName(name, *bridge, InFolder(folder), MaterialGraphLibrary::kExtension);
        std::shared_ptr<MaterialGraphAsset> made = bridge->Materials().Graphs().Make(file, graph, *bridge, &why);
        if (!made) { ctx.notice = "The graph could not be saved: " + why; return nullptr; }
        ctx.filesAdded = true;
        ctx.notice = "Made " + file;
        return made;
    }

    void OpenGraph(EditorContext& ctx, const std::string& file)
    {
        if (std::shared_ptr<MaterialGraphAsset> graph = LoadGraph(ctx, file)) MaterialGraphPanel::Show(std::move(graph));
    }

    void MakeCutout(EditorContext& ctx, const std::shared_ptr<Material>& material)
    {
        if (!material) return;
        RenderState state = material->GetRenderState();
        state.alphaTest = true;
        const bool file = !material->GetFile().empty() && ctx.scene;
        if (file) ctx.materialGesture.Begin(*ctx.scene, material);
        material->SetRenderState(state);
        if (file) ctx.materialGesture.Follow();
        ctx.MarkEdited();
    }

    std::shared_ptr<Material> Detached(const std::shared_ptr<Material>& material)
    {
        std::shared_ptr<Material> root = material;
        while (root && root->GetParent()) root = root->GetParent();
        if (!root || !root->GetFile().empty() || root == material) return material ? MaterialLibrary::CopyOf(*material) : nullptr;
        std::shared_ptr<Material> own = MaterialFactory::CreateOverride(root);
        own->TakeOver(*material);
        return own;
    }
}
