// ModelCache: an imported model kept ready to load, without a GPU. Everything comes back as it was put in; a model, one of its files or
// an option that changed finds nothing old; a picture that was missing and is there now is noticed; a damaged file is not used and
// does no harm.
#include "assets/model/ModelCache.h"
#include "resources/mesh/MeshResource.h"
#include "scene/animation/AnimationClip.h"
#include <chrono>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>

using namespace DXEngine;
using namespace DirectX;
namespace fs = std::filesystem;

static int g_failures = 0;
#define CHECK(c) do { if (!(c)) { std::printf("FAIL line %d: %s\n", __LINE__, #c); ++g_failures; } } while (0)

static void Put(const fs::path& file, const std::string& text) { fs::create_directories(file.parent_path()); std::ofstream(file, std::ios::binary | std::ios::trunc) << text; }

static CookedModel MakeModel(const fs::path& folder)
{
    CookedModel m;
    CookedModel::MaterialData paint;
    paint.name = "paint";
    paint.properties.roughness = 0.37f;
    paint.textures.push_back({ TextureSlot::Diffuse, (folder / "tex" / "hull.png").generic_string(), "" });
    paint.textures.push_back({ TextureSlot::Normal, "*0", "embedded-0123.dds" });
    m.materials.push_back(paint);
    CookedModel::MaterialData glass;
    glass.name = "glass";
    m.materials.push_back(glass);

    auto resource = std::make_shared<MeshResource>("hull");
    VertexLayout layout;
    layout.Position().Normal();
    layout.Finalize();
    auto vertices = std::make_unique<VertexData>(layout);
    vertices->Resize(4);
    const XMFLOAT3 at[4] = { { 0, 0, 0 }, { 2, 0, 0 }, { 2, 3, 0 }, { 0, 3, 1 } };
    for (size_t i = 0; i < 4; ++i)
    {
        vertices->SetAttribute(i, RHI::VertexAttributeType::Position, at[i]);
        vertices->SetAttribute(i, RHI::VertexAttributeType::Normal, XMFLOAT3{ 0, 0, 1 });
    }
    auto indices = std::make_unique<IndexData>(IndexType::UInt16);
    for (const uint32_t i : { 0u, 1u, 2u, 0u, 2u, 3u, 0u, 1u, 3u }) indices->AddIndex(i);      // two triangles, and one coarser
    resource->SetVertexData(std::move(vertices));
    resource->SetIndexData(std::move(indices));
    SubMesh part;
    part.name = "side"; part.indexStart = 0; part.indexCount = 6; part.vertexCount = 4;
    resource->AddSubMesh(part);
    MeshLod coarse;
    coarse.error = 0.25f; coarse.ranges = { IndexRange{ 6, 3 } }; coarse.triangles = 1;
    resource->SetLods({ coarse }, 6);
    m.meshes.push_back({ "hull", resource, { 1 } });

    ModelNode root, child;
    root.name = "root";
    child.name = "child"; child.parent = 0; child.position = { 1, 2, 3 }; child.meshes = { 0 };
    child.solid = ModelSolid::Wrap; child.seen = false;
    m.nodes = { root, child };
    ModelEffect fire;
    fire.name = "fire"; fire.node = 1; fire.settings.spawnRate = 3.5f; fire.settings.alphaOverLife.keys = { { 0.0f, 0.0f }, { 1.0f, 0.5f } };
    fire.settings.render.texture = (folder / "tex" / "fire.png").generic_string(); fire.settings.render.flipbook.columns = 8;
    m.effects = { fire };
    ModelLight lamp;
    lamp.name = "lamp"; lamp.node = 1; lamp.kind = ModelLight::Kind::Spot; lamp.color = { 1.0f, 0.5f, 0.25f }; lamp.intensity = 7.0f; lamp.range = 12.0f;
    lamp.outerConeDegrees = 44.0f; lamp.inverseSquare = true; lamp.position = { 0, 1, 0 }; lamp.direction = { 0, -1, 0 };
    m.lights = { lamp };

    m.skeleton = std::make_shared<Skeleton>();
    Bone hip, knee;
    hip.Name = "hip"; hip.RootParentTransform._41 = 5.0f;
    knee.Name = "knee"; knee.ParentIndex = 0; knee.OffsetMatrix._42 = -1.0f;
    m.skeleton->AddBone(hip);
    m.skeleton->AddBone(knee);
    auto walk = std::make_shared<AnimationClip>("walk", 48.0f);
    walk->SetTicksPerSecond(24.0f);
    Keyframe a, b;
    b.TimeStamp = 48.0f; b.Translation = { 0, 1, 0 };
    walk->AddBoneAnimation("knee", { a, b });
    m.clips.push_back(walk);
    m.warnings = { "one mesh has no UVs" };
    m.lodMeshes = 1;
    m.files = { (folder / "ship.bin").generic_string() };
    return m;
}

int main()
{
    const fs::path root = fs::temp_directory_path() / "dxengine_model_cache_tests";
    std::error_code ec;
    fs::remove_all(root, ec);
    const fs::path folder = root / "models", model = folder / "ship.gltf";
    Put(model, "a model");
    Put(folder / "ship.bin", "its data");
    Put(folder / "tex" / "hull.png", "a picture");

    // off
    CHECK(ModelCache::FileFor(model.string(), "a").empty());
    ModelCache::SetDirectory((root / "cache").generic_string());

    // the name: the options and the model are in it, its folder is not
    const std::string file = ModelCache::FileFor(model.string(), "a");
    CHECK(!file.empty() && file.find("ship-") != std::string::npos && file != ModelCache::FileFor(model.string(), "b"));
    CHECK(ModelCache::FileFor((folder / "none.gltf").string(), "a").empty());
    const fs::path moved = root / "game" / "ship.gltf";
    fs::create_directories(moved.parent_path());
    fs::copy_file(model, moved);
    fs::last_write_time(moved, fs::last_write_time(model));
    CHECK(ModelCache::NameFor(moved.string(), "a") == ModelCache::NameFor(model.string(), "a"));

    CookedModel out;
    CHECK(!ModelCache::Read(file, model.string(), out));             // nothing yet

    // there and back
    const CookedModel in = MakeModel(folder);
    const std::vector<uint8_t> bytes = ModelCache::Pack(model.string(), in);
    CHECK(!bytes.empty());
    ModelCache::ResetStats();
    ModelCache::WriteLater(file, bytes);
    ModelCache::WaitForWrites();
    std::string why;
    CHECK(fs::is_regular_file(file) && !fs::exists(file + ".tmp"));
    const bool read = ModelCache::Read(file, model.string(), out, &why);
    CHECK(read);
    if (!read) { std::printf("  why: %s\n", why.c_str()); return 1; }
    CHECK(ModelCache::GetStats().written == 1 && ModelCache::GetStats().read == 1);
    CHECK(out.nodes.size() == 2 && out.nodes[1].name == "child" && out.nodes[1].parent == 0 && out.nodes[1].position.z == 3.0f && out.nodes[1].meshes == std::vector<uint32_t>{ 0 });
    CHECK(out.lights.size() == 1 && out.lights[0].name == "lamp" && out.lights[0].node == 1 && out.lights[0].kind == ModelLight::Kind::Spot && out.lights[0].color.z == 0.25f &&
          out.lights[0].intensity == 7.0f && out.lights[0].range == 12.0f && out.lights[0].outerConeDegrees == 44.0f && out.lights[0].inverseSquare &&
          out.lights[0].position.y == 1.0f && out.lights[0].direction.y == -1.0f);
    CHECK(out.nodes[1].solid == ModelSolid::Wrap && !out.nodes[1].seen && out.nodes[0].solid == ModelSolid::No && out.nodes[0].seen);
    CHECK(out.effects.size() == 1 && out.effects[0].name == "fire" && out.effects[0].node == 1 && out.effects[0].settings.spawnRate == 3.5f &&
          out.effects[0].settings.alphaOverLife.keys.size() == 2 && out.effects[0].settings.render.texture == in.effects[0].settings.render.texture &&
          out.effects[0].settings.render.flipbook.columns == 8);
    CHECK(out.materials.size() == 2 && out.materials[0].name == "paint" && out.materials[0].properties.roughness == 0.37f && out.materials[0].textures.size() == 2);
    CHECK(out.materials[0].textures[0].name == in.materials[0].textures[0].name && out.materials[0].textures[0].slot == TextureSlot::Diffuse);
    CHECK(out.materials[0].textures[1].name == "*0" && out.materials[0].textures[1].cooked == "embedded-0123.dds");
    CHECK(out.meshes.size() == 1 && out.meshes[0].materials == std::vector<int32_t>{ 1 });
    {
        const MeshResource &x = *in.meshes[0].resource, &y = *out.meshes[0].resource;
        CHECK(y.GetVertexData()->GetVertexCount() == 4 && y.GetVertexData()->GetDataSize(0) == x.GetVertexData()->GetDataSize(0));
        CHECK(std::memcmp(y.GetVertexData()->GetVertexData(0), x.GetVertexData()->GetVertexData(0), x.GetVertexData()->GetDataSize(0)) == 0);
        CHECK(y.GetIndexData()->GetIndexCount() == 9 && y.GetIndexData()->GetIndex(8) == 3 && y.GetBaseIndexCount() == 6);
        CHECK(y.GetLodCount() == 2 && y.GetLods()[0].error == 0.25f && y.GetLodTriangleCount(1) == 1 && y.GetSubMeshes().size() == 1 && y.GetSubMeshes()[0].name == "side");
        CHECK(y.GetBoundingBox().max.y == 3.0f && y.GetBoundingBox().max.z == 1.0f);
    }
    CHECK(out.skeleton && out.skeleton->GetBoneCount() == 2 && out.skeleton->GetBone(1).ParentIndex == 0 && out.skeleton->GetBone(1).OffsetMatrix._42 == -1.0f
          && out.skeleton->GetBone(0).RootParentTransform._41 == 5.0f && out.skeleton->GetBoneIndex("knee") == 1);
    CHECK(out.clips.size() == 1 && out.clips[0]->GetDurationSeconds() == 2.0f && out.clips[0]->GetBoneAnimation("knee") && out.clips[0]->GetBoneAnimation("knee")->Keyframes[1].Translation.y == 1.0f);
    CHECK(out.warnings == in.warnings && out.lodMeshes == 1 && out.files == in.files);
    CHECK(ModelCache::CookedPictures(file, model.string()) == std::vector<std::string>{ "embedded-0123.dds" });

    // moved with its folder (a built game): what it names is beside it there
    fs::copy_file(folder / "ship.bin", moved.parent_path() / "ship.bin");
    fs::last_write_time(moved.parent_path() / "ship.bin", fs::last_write_time(folder / "ship.bin"));
    CookedModel there;
    CHECK(ModelCache::Read(file, moved.string(), there));
    if (!there.materials.empty()) CHECK(fs::path(there.materials[0].textures[0].name).lexically_normal() == (moved.parent_path() / "tex" / "hull.png").lexically_normal());

    // Pictures beside the model's folder are found beside the copy's; one named by where it was on this disk is not the copy's: read the long way.
    {
        const fs::path horse = root / "horse" / "source" / "horse.fbx", copy = root / "project" / "horse" / "source" / "horse.fbx";
        for (const fs::path& at : { horse, copy }) { Put(at, "a horse"); Put(at.parent_path().parent_path() / "textures" / "skin.png", "skin"); }
        CookedModel beside;
        beside.nodes = in.nodes;
        for (ModelNode& node : beside.nodes) node.meshes.clear();
        CookedModel::MaterialData skin;
        skin.name = "skin";
        skin.textures.push_back({ TextureSlot::Diffuse, (horse.parent_path().parent_path() / "textures" / "skin.png").string(), "" });
        beside.materials = { skin };
        const std::string cooked = (root / "horse.cooked").string();
        CookedModel got;
        CHECK(ModelCache::Write(cooked, ModelCache::Pack(horse.string(), beside)));
        CHECK(ModelCache::Read(cooked, horse.string(), got) && got.materials[0].textures[0].name == skin.textures[0].name);
        CHECK(ModelCache::Read(cooked, copy.string(), got) && fs::path(got.materials[0].textures[0].name) == copy.parent_path().parent_path() / "textures" / "skin.png");
        // the model named by a short path, its texture by the whole one (searched for): it is in the model's own folder, whatever that is called
        const fs::path was = fs::current_path();
        fs::current_path(root);
        Put(root / "assets" / "ship" / "ship.obj", "a ship"); Put(root / "assets" / "ship 2" / "ship.obj", "a ship");
        for (const char* at : { "ship", "ship 2" }) Put(root / "assets" / at / "textures" / "sail.png", at);
        beside.materials[0].textures[0].name = (root / "assets" / "ship" / "textures" / "sail.png").string();
        CHECK(ModelCache::Write(cooked, ModelCache::Pack("assets/ship/ship.obj", beside)));
        CHECK(ModelCache::Read(cooked, "assets/ship/ship.obj", got) && got.materials[0].textures[0].name == beside.materials[0].textures[0].name);
        CHECK(ModelCache::Read(cooked, "assets/ship 2/ship.obj", got) && fs::path(got.materials[0].textures[0].name) == root / "assets" / "ship 2" / "textures" / "sail.png");
        fs::current_path(was);
        beside.materials[0].textures[0].name = (root / "far" / "skin.png").string();
        CHECK(ModelCache::Write(cooked, ModelCache::Pack(horse.string(), beside)));
        CHECK(ModelCache::Read(cooked, horse.string(), got) && !ModelCache::Read(cooked, copy.string(), got, &why) && why.find("another place") != std::string::npos);
    }

    // damaged: cut off anywhere, or a byte changed: never a crash, and a short one is never used
    for (size_t length = 0; length < bytes.size(); length += length < 400 ? 1 : 7)
    {
        std::ofstream(file, std::ios::binary | std::ios::trunc).write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(length));
        CookedModel bad;
        if (ModelCache::Read(file, model.string(), bad)) { CHECK(!"a cut off file was used"); break; }
    }
    for (size_t at = 0; at < bytes.size(); at += 3)
    {
        std::vector<uint8_t> changed = bytes;
        changed[at] ^= 0xFF;
        std::ofstream(file, std::ios::binary | std::ios::trunc).write(reinterpret_cast<const char*>(changed.data()), static_cast<std::streamsize>(changed.size()));
        CookedModel bad;
        ModelCache::Read(file, model.string(), bad);
    }
    CHECK(ModelCache::Write(file, bytes) && ModelCache::Read(file, model.string(), out));

    // a file it was read from is another now
    Put(folder / "ship.bin", "its data, longer");
    CHECK(!ModelCache::Read(file, model.string(), out, &why) && why.find("ship.bin") != std::string::npos);
    CookedModel lacking = MakeModel(folder);
    lacking.missing.push_back({ "sail.png", "" });                   // named by the model, found nowhere
    CHECK(ModelCache::Write(file, ModelCache::Pack(model.string(), lacking)) && ModelCache::Read(file, model.string(), out));
    Put(folder / "sail.png", "now it is there");
    CHECK(!ModelCache::Read(file, model.string(), out, &why) && why.find("sail.png") != std::string::npos);

    // the model itself: another name
    Put(model, "a changed model");
    CHECK(ModelCache::FileFor(model.string(), "a") != file);
    ModelCache::Forget(file);
    CHECK(!fs::exists(file));

    ModelCache::SetDirectory("");
    fs::remove_all(root, ec);
    if (g_failures) { std::printf("%d check(s) failed\n", g_failures); return 1; }
    std::printf("model_cache_tests: all passed\n");
    return 0;
}
