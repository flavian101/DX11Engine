#include "dxpch.h"
#include "ModelCache.h"
#include "TextureSearch.h"
#include "assets/AssetCatalog.h"
#include "core/JobSystem.h"
#include "core/Log.h"
#include "resources/mesh/MeshResource.h"
#include "particles/ParticleSerialization.h"
#include <condition_variable>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <type_traits>

namespace DXEngine
{
    namespace ModelCache
    {
        namespace
        {
            namespace fs = std::filesystem;

            constexpr char kMagic[8] = { 'D', 'X', 'M', 'O', 'D', 'E', 'L', '\n' };

            std::mutex g_Mutex;
            std::condition_variable g_WritesDone;
            std::string g_Directory;
            Stats g_Stats;
            int g_Writing = 0;

            uint64_t Fnv1a(const std::string& text)
            {
                uint64_t hash = 1469598103934665603ull;
                for (unsigned char c : text) { hash ^= c; hash *= 1099511628211ull; }
                return hash;
            }

            struct Stamp
            {
                uint64_t size = 0;
                int64_t  time = 0;
                bool operator==(const Stamp&) const = default;
            };
            bool StampOf(const std::string& file, Stamp& out)
            {
                std::error_code ec;
                const fs::path path(file);
                if (file.empty() || !fs::is_regular_file(path, ec)) return false;
                out.size = fs::file_size(path, ec);
                if (ec) return false;
                out.time = fs::last_write_time(path, ec).time_since_epoch().count();
                return !ec;
            }

            // A path is stored without the model's folder when it is under it ("|textures/wood.png"), so a model that moved with its files
            // still finds them. The importer says a texture it searched for with the folder's whole path, also when the model's own is a short one:
            // "&" is that folder, whole. Under the folder above it ("^/textures/wood.png", a texture folder beside the model's) likewise. The text is kept
            // exactly: scene files name textures by it.
            std::string FolderOf(const std::string& model) { return fs::path(model).parent_path().string(); }
            // The folder, and the one above, as TextureSearch says them.
            fs::path HomeOf(const std::string& folder) { std::error_code ec; return folder.empty() ? fs::path() : fs::absolute(folder, ec).lexically_normal(); }
            std::string Above(const std::string& folder)
            {
                const fs::path home = HomeOf(folder);
                return home.has_relative_path() ? home.parent_path().string() : std::string();
            }
            std::string Shorten(const std::string& path, const std::string& folder)
            {
                // (one may be written with '/', the other with '\\', and Windows does not tell capitals apart)
                const auto plain = [](char c) { return c == '\\' ? '/' : c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c; };
                if (!folder.empty() && path.size() > folder.size() + 1 && plain(path[folder.size()]) == '/' &&
                    std::equal(folder.begin(), folder.end(), path.begin(), [&](char a, char b) { return plain(a) == plain(b); }))
                    return (path.compare(0, folder.size(), folder) == 0 ? "|" : "?") + path.substr(folder.size());      // ?: with '/' in the folder
                const auto below = [&](const std::string& whole) { return whole.size() > 3 && path.size() > whole.size() + 1 && plain(path[whole.size()]) == '/' && path.compare(0, whole.size(), whole) == 0; };
                if (const std::string home = HomeOf(folder).string(); below(home)) return "&" + path.substr(home.size());
                if (const std::string above = Above(folder); below(above)) return "^" + path.substr(above.size());
                return path;
            }
            // It says where the file was on this disk, not where it is seen from the model.
            bool IsFarAway(const std::string& stored) { return !stored.empty() && stored[0] != '|' && stored[0] != '?' && stored[0] != '&' && stored[0] != '^' && stored[0] != '*'; }
            std::string Lengthen(const std::string& stored, const std::string& folder)
            {
                if (!stored.empty() && stored[0] == '&') return HomeOf(folder).string() + stored.substr(1);
                if (!stored.empty() && stored[0] == '^') return Above(folder) + stored.substr(1);
                if (stored.empty() || (stored[0] != '|' && stored[0] != '?')) return stored;
                std::string path = folder;
                if (stored[0] == '?') std::replace(path.begin(), path.end(), '\\', '/');
                return path + stored.substr(1);
            }

            // ---- bytes
            class Writer
            {
            public:
                std::vector<uint8_t> bytes;
                void Raw(const void* data, size_t size)
                {
                    if (size == 0) return;
                    const size_t at = bytes.size();
                    bytes.resize(at + size);
                    std::memcpy(bytes.data() + at, data, size);
                }
                template <typename T> void Pod(const T& value)
                {
                    static_assert(std::is_trivially_copyable_v<T> && !std::is_pointer_v<T>);
                    Raw(&value, sizeof(T));
                }
                void Count(size_t n) { Pod(static_cast<uint64_t>(n)); }
                void Text(const std::string& s) { Count(s.size()); Raw(s.data(), s.size()); }
                template <typename T> void Array(const std::vector<T>& v)
                {
                    static_assert(std::is_trivially_copyable_v<T>);
                    Count(v.size());
                    Raw(v.data(), v.size() * sizeof(T));
                }
            };

            // Every read is checked against what is left: a damaged file ends in ok == false, never past the end.
            class Reader
            {
            public:
                Reader(const uint8_t* data, size_t size) : m_Data(data), m_Size(size) {}
                bool ok = true;

                const uint8_t* Raw(size_t size)
                {
                    if (!ok || size > m_Size - m_At) { ok = false; return nullptr; }
                    const uint8_t* at = m_Data + m_At;
                    m_At += size;
                    return at;
                }
                template <typename T> T Pod()
                {
                    T value{};
                    if (const uint8_t* at = Raw(sizeof(T))) std::memcpy(&value, at, sizeof(T));
                    return value;
                }
                // a number of things that take at least 'each' bytes: more than fit is a damaged file
                size_t Count(size_t each = 1)
                {
                    const uint64_t n = Pod<uint64_t>();
                    if (!ok || n > (m_Size - m_At) / each) { ok = false; return 0; }
                    return static_cast<size_t>(n);
                }
                std::string Text()
                {
                    const size_t n = Count();
                    const uint8_t* at = Raw(n);
                    return at ? std::string(reinterpret_cast<const char*>(at), n) : std::string();
                }
                template <typename T> std::vector<T> Array()
                {
                    const size_t n = Count(sizeof(T));
                    std::vector<T> v(n);
                    if (const uint8_t* at = Raw(n * sizeof(T)); at && n > 0) std::memcpy(v.data(), at, n * sizeof(T));
                    return v;
                }
                bool AtEnd() const { return m_At == m_Size; }

            private:
                const uint8_t* m_Data;
                size_t m_Size;
                size_t m_At = 0;
            };

            // ---- one mesh
            void PackMesh(Writer& w, const CookedModel::MeshData& mesh)
            {
                w.Text(mesh.name);
                w.Array(mesh.materials);
                const MeshResource& r = *mesh.resource;
                w.Text(r.GetName());
                w.Pod(static_cast<int32_t>(r.GetTopology()));

                const VertexData& vertices = *r.GetVertexData();
                const std::vector<RHI::VertexAttribute>& attributes = vertices.GetLayout().GetAttributes();
                w.Count(attributes.size());
                std::vector<uint32_t> slots;
                for (const RHI::VertexAttribute& a : attributes)
                {
                    w.Pod(static_cast<int32_t>(a.Type));
                    w.Pod(static_cast<int32_t>(a.Format));
                    w.Text(a.SemanticName);
                    w.Pod(a.SemanticIndex);
                    w.Pod(a.Slot);
                    w.Pod(static_cast<uint8_t>(a.PerInstance));
                    if (std::find(slots.begin(), slots.end(), a.Slot) == slots.end()) slots.push_back(a.Slot);
                }
                w.Count(vertices.GetVertexCount());
                for (uint32_t slot : slots)
                {
                    w.Count(vertices.GetDataSize(slot));
                    w.Raw(vertices.GetVertexData(slot), vertices.GetDataSize(slot));
                }

                const IndexData* indices = r.GetIndexData();
                w.Pod(static_cast<uint8_t>(!indices ? 0 : indices->GetIndexType() == IndexType::UInt16 ? 2 : 4));
                if (indices)
                {
                    w.Count(indices->GetIndexCount());
                    w.Raw(indices->GetData(), indices->GetDataSize());
                }
                w.Count(r.GetSubMeshCount());
                for (const SubMesh& s : r.GetSubMeshes())
                {
                    w.Text(s.name);
                    w.Pod(s.indexStart); w.Pod(s.indexCount); w.Pod(s.vertexStart); w.Pod(s.vertexCount); w.Pod(s.materialIndex);
                    w.Pod(s.bounds.min); w.Pod(s.bounds.max);
                }
                w.Count(r.GetBaseIndexCount());
                w.Count(r.GetLods().size());
                for (const MeshLod& lod : r.GetLods())
                {
                    w.Pod(lod.error);
                    w.Array(lod.ranges);
                    w.Count(lod.triangles);
                }
                w.Pod(r.GetBoundingBox().min); w.Pod(r.GetBoundingBox().max);
                w.Pod(r.GetBoundingSphere().center); w.Pod(r.GetBoundingSphere().radius);
            }

            bool UnpackMesh(Reader& in, CookedModel::MeshData& mesh)
            {
                mesh.name = in.Text();
                mesh.materials = in.Array<int32_t>();
                auto resource = std::make_shared<MeshResource>(in.Text());
                resource->SetTopology(static_cast<RHI::PrimitiveTopology>(in.Pod<int32_t>()));

                VertexLayout layout;
                std::vector<uint32_t> slots;
                const size_t attributeCount = in.Count();
                for (size_t i = 0; i < attributeCount && in.ok; ++i)
                {
                    const auto type = static_cast<RHI::VertexAttributeType>(in.Pod<int32_t>());
                    const auto format = static_cast<RHI::DataFormat>(in.Pod<int32_t>());
                    const std::string semantic = in.Text();
                    const uint32_t index = in.Pod<uint32_t>(), slot = in.Pod<uint32_t>();
                    layout.AddAttribute(RHI::VertexAttribute(type, format, semantic, index, slot, in.Pod<uint8_t>() != 0));
                    if (std::find(slots.begin(), slots.end(), slot) == slots.end()) slots.push_back(slot);
                }
                if (!in.ok) return false;
                layout.Finalize();
                const size_t vertexCount = in.Count();
                if (!in.ok) return false;
                auto vertices = std::make_unique<VertexData>(layout);
                vertices->Resize(vertexCount);
                for (uint32_t slot : slots)
                {
                    const size_t size = in.Count();
                    const uint8_t* data = in.Raw(size);
                    if (!data || size != vertices->GetDataSize(slot)) return false;
                    if (size) std::memcpy(vertices->GetVertexData(slot), data, size);
                }

                std::unique_ptr<IndexData> indices;
                if (const uint8_t width = in.Pod<uint8_t>(); width == 2)
                {
                    indices = std::make_unique<IndexData>(IndexType::UInt16);
                    indices->SetIndices(in.Array<uint16_t>());
                }
                else if (width == 4)
                {
                    indices = std::make_unique<IndexData>(IndexType::UInt32);
                    indices->SetIndices(in.Array<uint32_t>());
                }
                const size_t indexCount = indices ? indices->GetIndexCount() : 0;

                std::vector<SubMesh> submeshes(in.Count(44));
                for (SubMesh& s : submeshes)
                {
                    s.name = in.Text();
                    s.indexStart = in.Pod<uint32_t>(); s.indexCount = in.Pod<uint32_t>();
                    s.vertexStart = in.Pod<uint32_t>(); s.vertexCount = in.Pod<uint32_t>(); s.materialIndex = in.Pod<uint32_t>();
                    s.bounds.min = in.Pod<DirectX::XMFLOAT3>(); s.bounds.max = in.Pod<DirectX::XMFLOAT3>();
                    if (static_cast<uint64_t>(s.indexStart) + s.indexCount > indexCount) return false;
                }
                const uint64_t baseIndexCount = in.Pod<uint64_t>();
                std::vector<MeshLod> lods(in.Count(20));
                for (MeshLod& lod : lods)
                {
                    lod.error = in.Pod<float>();
                    lod.ranges = in.Array<IndexRange>();
                    lod.triangles = static_cast<size_t>(in.Pod<uint64_t>());
                    for (const IndexRange& range : lod.ranges)
                        if (static_cast<uint64_t>(range.start) + range.count > indexCount) return false;
                }
                BoundingBox box;
                BoundingSphere sphere;
                box.min = in.Pod<DirectX::XMFLOAT3>(); box.max = in.Pod<DirectX::XMFLOAT3>();
                sphere.center = in.Pod<DirectX::XMFLOAT3>(); sphere.radius = in.Pod<float>();
                if (!in.ok || baseIndexCount > indexCount) return false;

                resource->SetVertexData(std::move(vertices), box, sphere);
                if (indices) resource->SetIndexData(std::move(indices));
                for (const SubMesh& s : submeshes) resource->AddSubMesh(s);
                resource->SetLods(std::move(lods), static_cast<size_t>(baseIndexCount));
                mesh.resource = std::move(resource);
                return true;
            }

            bool ReadBytes(const std::string& file, std::vector<uint8_t>& bytes)
            {
                std::ifstream in(fs::path(file), std::ios::binary | std::ios::ate);
                if (!in) return false;
                const std::streamoff size = in.tellg();
                if (size <= 0) return false;
                bytes.resize(static_cast<size_t>(size));
                in.seekg(0);
                in.read(reinterpret_cast<char*>(bytes.data()), size);
                return static_cast<bool>(in);
            }

            bool Unpack(Reader& in, const std::string& model, CookedModel& out, std::string& why)
            {
                const std::string folder = FolderOf(model);
                const uint8_t* magic = in.Raw(sizeof(kMagic));
                if (!magic || std::memcmp(magic, kMagic, sizeof(kMagic)) != 0 || in.Pod<uint32_t>() != kVersion ||
                    in.Pod<uint32_t>() != sizeof(MaterialProperties) || in.Pod<uint32_t>() != sizeof(RenderState))
                {
                    why = "it was made by another version";
                    return false;
                }

                // A copy of the model somewhere else has its own copies of the files: what names them where they were is not about it.
                const std::string madeIn = in.Text();
                const bool moved = madeIn != Assets::NormalizePath(folder);
                const auto elsewhere = [&](const std::string& stored) { if (!moved || !IsFarAway(stored)) return false; why = "it was made of files in another place"; return true; };

                // ---- is it still what the files on the disk say?
                for (size_t i = 0, n = in.Count(24); i < n && in.ok; ++i)
                {
                    const std::string stored = in.Text(), file = Lengthen(stored, folder);
                    if (elsewhere(stored)) return false;
                    const Stamp then = in.Pod<Stamp>();
                    Stamp now;
                    if (!StampOf(file, now) || !(now == then)) { why = "'" + file + "' has changed"; return false; }
                    out.files.push_back(file);
                }
                for (size_t i = 0, n = in.Count(32); i < n && in.ok; ++i)
                {
                    CookedModel::Missing m;
                    m.name = in.Text();
                    m.file = Lengthen(in.Text(), folder);
                    const Stamp then = in.Pod<Stamp>();
                    Stamp now;
                    StampOf(m.file, now);
                    if (TextureSearch::Resolve(m.name, folder) != m.file || !(now == then)) { why = "the picture '" + m.name + "' is there now"; return false; }
                    out.missing.push_back(std::move(m));
                }

                // ---- the model
                for (size_t i = 0, n = in.Count(24); i < n && in.ok; ++i)
                {
                    CookedModel::MaterialData m;
                    m.name = in.Text();
                    m.model = static_cast<ShadingModel>(in.Pod<int32_t>());
                    m.state = in.Pod<RenderState>();
                    m.state.fades = false;             // (no model says so; in an older file it is a byte nobody wrote)
                    m.properties = in.Pod<MaterialProperties>();
                    for (size_t t = 0, count = in.Count(20); t < count && in.ok; ++t)
                    {
                        CookedModel::Texture texture;
                        texture.slot = static_cast<TextureSlot>(in.Pod<int32_t>());
                        const std::string stored = in.Text();
                        if (elsewhere(stored)) return false;
                        texture.name = Lengthen(stored, folder);
                        texture.cooked = in.Text();
                        if (!MaterialSlots::IsValid(texture.slot)) { in.ok = false; break; }
                        m.textures.push_back(std::move(texture));
                    }
                    out.materials.push_back(std::move(m));
                }
                for (size_t i = 0, n = in.Count(24); i < n && in.ok; ++i)
                {
                    CookedModel::MeshData mesh;
                    if (!UnpackMesh(in, mesh)) { why = "it is damaged"; return false; }
                    for (int32_t material : mesh.materials)
                        if (material < -1 || material >= static_cast<int32_t>(out.materials.size())) { why = "it is damaged"; return false; }
                    out.meshes.push_back(std::move(mesh));
                }
                for (size_t i = 0, n = in.Count(24); i < n && in.ok; ++i)
                {
                    ModelNode node;
                    node.name = in.Text();
                    node.parent = in.Pod<int32_t>();
                    node.position = in.Pod<DirectX::XMFLOAT3>();
                    node.rotation = in.Pod<DirectX::XMFLOAT4>();
                    node.scale = in.Pod<DirectX::XMFLOAT3>();
                    node.meshes = in.Array<uint32_t>();
                    node.solid = static_cast<ModelSolid>(in.Pod<uint32_t>());
                    node.seen = in.Pod<uint32_t>() != 0;
                    if (node.solid > ModelSolid::Wrap) in.ok = false;
                    for (uint32_t mesh : node.meshes)
                        if (mesh >= out.meshes.size()) in.ok = false;
                    if (node.parent >= static_cast<int>(i)) in.ok = false;
                    out.nodes.push_back(std::move(node));
                }
                for (size_t i = 0, n = in.Count(80); i < n && in.ok; ++i)
                {
                    ModelLight light;
                    light.name = in.Text();
                    light.node = in.Pod<uint32_t>();
                    light.kind = static_cast<ModelLight::Kind>(in.Pod<uint32_t>());
                    light.color = in.Pod<DirectX::XMFLOAT3>();
                    light.intensity = in.Pod<float>(); light.range = in.Pod<float>();
                    light.innerConeDegrees = in.Pod<float>(); light.outerConeDegrees = in.Pod<float>();
                    light.inverseSquare = in.Pod<uint32_t>() != 0;
                    light.position = in.Pod<DirectX::XMFLOAT3>(); light.direction = in.Pod<DirectX::XMFLOAT3>();
                    if (light.node >= out.nodes.size() || light.kind > ModelLight::Kind::Spot) in.ok = false;
                    out.lights.push_back(std::move(light));
                }
                for (size_t i = 0, n = in.Count(28); i < n && in.ok; ++i)
                {
                    ModelEffect effect;
                    effect.name = in.Text();
                    effect.node = in.Pod<uint32_t>();
                    ParticleEmitterComponent emitter;
                    std::vector<std::string> problems;
                    const Json::ParseResult settings = Json::Parse(in.Text());
                    if (settings.ok) ParticleSerialization::FromJson(settings.value, emitter, problems, effect.name);
                    effect.settings = std::move(emitter.settings);
                    const std::string picture = in.Text();
                    if (elsewhere(picture)) return false;
                    effect.settings.render.texture = Lengthen(picture, folder);
                    if (effect.node >= out.nodes.size() || !settings.ok || !problems.empty()) in.ok = false;
                    out.effects.push_back(std::move(effect));
                }
                if (in.Pod<uint8_t>() != 0)
                {
                    out.skeleton = std::make_shared<Skeleton>();
                    for (size_t i = 0, n = in.Count(200); i < n && in.ok; ++i)
                    {
                        Bone bone;
                        bone.Name = in.Text();
                        bone.ParentIndex = in.Pod<int32_t>();
                        bone.OffsetMatrix = in.Pod<DirectX::XMFLOAT4X4>();
                        bone.LocalTransform = in.Pod<DirectX::XMFLOAT4X4>();
                        bone.RootParentTransform = in.Pod<DirectX::XMFLOAT4X4>();
                        out.skeleton->AddBone(bone);
                    }
                }
                for (size_t i = 0, n = in.Count(16); i < n && in.ok; ++i)
                {
                    const std::string name = in.Text();
                    const float duration = in.Pod<float>(), ticks = in.Pod<float>();
                    auto clip = std::make_shared<AnimationClip>(name, duration);
                    clip->SetTicksPerSecond(ticks);
                    for (size_t b = 0, bones = in.Count(16); b < bones && in.ok; ++b)
                    {
                        const std::string bone = in.Text();
                        clip->AddBoneAnimation(bone, in.Array<Keyframe>());
                    }
                    out.clips.push_back(std::move(clip));
                }
                for (size_t i = 0, n = in.Count(8); i < n && in.ok; ++i) out.warnings.push_back(in.Text());
                out.lodMeshes = in.Pod<uint32_t>();
                if (!in.ok || !in.AtEnd()) { why = "it is damaged"; return false; }
                return true;
            }
        }

        void SetDirectory(const std::string& directory)
        {
            std::lock_guard<std::mutex> lock(g_Mutex);
            g_Directory = directory;
        }

        std::string Directory()
        {
            std::lock_guard<std::mutex> lock(g_Mutex);
            return g_Directory;
        }

        std::string NameFor(const std::string& model, const std::string& optionsKey)
        {
            Stamp stamp;
            if (!StampOf(model, stamp)) return {};
            const fs::path path(model);
            const std::string key = path.filename().generic_string() + "|" + std::to_string(stamp.size) + "|" + std::to_string(stamp.time) + "|" + optionsKey +
                                    "|v" + std::to_string(kVersion);
            std::string stem;                              // for a person looking into the folder
            for (char c : path.stem().string())
            {
                if (stem.size() >= 48) break;
                stem += (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-' ? c : '_';
            }
            char hash[17];
            std::snprintf(hash, sizeof(hash), "%016llx", static_cast<unsigned long long>(Fnv1a(key)));
            return stem + "-" + hash + ".dxmodel";
        }

        std::string FileFor(const std::string& model, const std::string& optionsKey)
        {
            const std::string directory = Directory();
            if (directory.empty()) return {};
            const std::string name = NameFor(model, optionsKey);
            return name.empty() ? std::string() : (fs::path(directory) / name).generic_string();
        }

        bool Read(const std::string& file, const std::string& model, CookedModel& out, std::string* why)
        {
            std::string reason;
            std::vector<uint8_t> bytes;
            bool ok = false;
            try { ok = !file.empty() && ReadBytes(file, bytes); }
            catch (const std::exception&) {}                                                  // (no memory for it: the long way needs less at a time)
            if (!ok) reason = "there is none yet";
            else
            {
                CookedModel read;
                Reader in(bytes.data(), bytes.size());
                try { ok = Unpack(in, model, read, reason); }
                catch (const std::exception& e) { ok = false; reason = e.what(); }       // (a damaged count that asks for all the memory there is)
                if (ok) out = std::move(read);
            }
            if (!ok) { if (why) *why = reason; return false; }
            std::lock_guard<std::mutex> lock(g_Mutex);
            ++g_Stats.read;
            return true;
        }

        std::vector<uint8_t> Pack(const std::string& model, const CookedModel& cooked)
        {
            const std::string folder = FolderOf(model);
            Writer w;
            size_t expected = 4096;                                // room at once: the vertices are most of it
            for (const CookedModel::MeshData& mesh : cooked.meshes) if (mesh.resource) expected += mesh.resource->GetMemoryUsage() + 1024;
            w.bytes.reserve(expected);

            w.Raw(kMagic, sizeof(kMagic));
            w.Pod(kVersion);
            w.Pod(static_cast<uint32_t>(sizeof(MaterialProperties)));
            w.Pod(static_cast<uint32_t>(sizeof(RenderState)));
            w.Text(Assets::NormalizePath(folder));
            w.Count(cooked.files.size());
            for (const std::string& file : cooked.files)
            {
                Stamp stamp;
                StampOf(file, stamp);
                w.Text(Shorten(file, folder));
                w.Pod(stamp);
            }
            w.Count(cooked.missing.size());
            for (const CookedModel::Missing& m : cooked.missing)
            {
                Stamp stamp;
                StampOf(m.file, stamp);
                w.Text(m.name);
                w.Text(Shorten(m.file, folder));
                w.Pod(stamp);
            }
            w.Count(cooked.materials.size());
            for (const CookedModel::MaterialData& m : cooked.materials)
            {
                w.Text(m.name);
                w.Pod(static_cast<int32_t>(m.model));
                w.Pod(m.state);
                w.Pod(m.properties);
                w.Count(m.textures.size());
                for (const CookedModel::Texture& t : m.textures)
                {
                    w.Pod(static_cast<int32_t>(t.slot));
                    w.Text(Shorten(t.name, folder));
                    w.Text(t.cooked.empty() ? std::string() : fs::path(t.cooked).filename().generic_string());
                }
            }
            w.Count(cooked.meshes.size());
            for (const CookedModel::MeshData& mesh : cooked.meshes) PackMesh(w, mesh);
            w.Count(cooked.nodes.size());
            for (const ModelNode& node : cooked.nodes)
            {
                w.Text(node.name);
                w.Pod(static_cast<int32_t>(node.parent));
                w.Pod(node.position); w.Pod(node.rotation); w.Pod(node.scale);
                w.Array(node.meshes);
                w.Pod(static_cast<uint32_t>(node.solid)); w.Pod(static_cast<uint32_t>(node.seen ? 1 : 0));
            }
            w.Count(cooked.lights.size());
            for (const ModelLight& light : cooked.lights)
            {
                w.Text(light.name);
                w.Pod(light.node); w.Pod(static_cast<uint32_t>(light.kind));
                w.Pod(light.color); w.Pod(light.intensity); w.Pod(light.range);
                w.Pod(light.innerConeDegrees); w.Pod(light.outerConeDegrees);
                w.Pod(static_cast<uint32_t>(light.inverseSquare ? 1 : 0));
                w.Pod(light.position); w.Pod(light.direction);
            }
            w.Count(cooked.effects.size());
            for (const ModelEffect& effect : cooked.effects)
            {
                ParticleEmitterComponent emitter;
                emitter.settings = effect.settings;
                emitter.settings.render.texture.clear();
                w.Text(effect.name);
                w.Pod(effect.node);
                w.Text(ParticleSerialization::ToJson(emitter).Dump(0));
                w.Text(Shorten(effect.settings.render.texture, folder));
            }
            w.Pod(static_cast<uint8_t>(cooked.skeleton ? 1 : 0));
            if (cooked.skeleton)
            {
                w.Count(cooked.skeleton->GetBoneCount());
                for (const Bone& bone : cooked.skeleton->GetBones())
                {
                    w.Text(bone.Name);
                    w.Pod(static_cast<int32_t>(bone.ParentIndex));
                    w.Pod(bone.OffsetMatrix); w.Pod(bone.LocalTransform); w.Pod(bone.RootParentTransform);
                }
            }
            w.Count(cooked.clips.size());
            for (const std::shared_ptr<AnimationClip>& clip : cooked.clips)
            {
                w.Text(clip->GetName());
                w.Pod(clip->GetDuration());
                w.Pod(clip->GetTicksPerSecond());
                w.Count(clip->GetBoneAnimations().size());
                for (const auto& [bone, animation] : clip->GetBoneAnimations())
                {
                    w.Text(bone);
                    w.Array(animation.Keyframes);
                }
            }
            w.Count(cooked.warnings.size());
            for (const std::string& warning : cooked.warnings) w.Text(warning);
            w.Pod(cooked.lodMeshes);
            return std::move(w.bytes);
        }

        bool Write(const std::string& file, const std::vector<uint8_t>& bytes, std::string* error)
        {
            std::error_code ec;
            const fs::path target(file);
            fs::create_directories(target.parent_path(), ec);
            fs::path temporary = target;
            temporary += "." + std::to_string(GetCurrentProcessId()) + "-" + std::to_string(GetCurrentThreadId()) + ".tmp";
            bool ok = false;
            {
                std::ofstream out(temporary, std::ios::binary | std::ios::trunc);
                if (out) out.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
                out.close();
                ok = static_cast<bool>(out);
            }
            if (ok)
            {
                fs::rename(temporary, target, ec);
                ok = !ec;
            }
            if (!ok)
            {
                fs::remove(temporary, ec);
                if (error) *error = "the cooked model '" + file + "' could not be written";
                return false;
            }
            std::lock_guard<std::mutex> lock(g_Mutex);
            ++g_Stats.written;
            return true;
        }

        void WriteLater(const std::string& file, std::vector<uint8_t> bytes)
        {
            {
                std::lock_guard<std::mutex> lock(g_Mutex);
                ++g_Writing;
            }
            auto shared = std::make_shared<std::vector<uint8_t>>(std::move(bytes));
            JobSystem::Get().Submit([file, shared]
            {
                std::string error;
                if (!Write(file, *shared, &error)) Log::Warning("Import", error);
                std::lock_guard<std::mutex> lock(g_Mutex);
                --g_Writing;
                g_WritesDone.notify_all();
            });
        }

        void WaitForWrites()
        {
            std::unique_lock<std::mutex> lock(g_Mutex);
            g_WritesDone.wait(lock, [] { return g_Writing == 0; });
        }

        void Forget(const std::string& file)
        {
            if (file.empty()) return;
            WaitForWrites();                               // (it may be on its way to the disk right now)
            std::error_code ec;
            fs::remove(fs::path(file), ec);
        }

        std::vector<std::string> CookedPictures(const std::string& file, const std::string& model)
        {
            CookedModel cooked;
            std::vector<std::string> pictures;
            if (!Read(file, model, cooked)) return pictures;
            for (const CookedModel::MaterialData& m : cooked.materials)
                for (const CookedModel::Texture& t : m.textures)
                    if (!t.cooked.empty() && std::find(pictures.begin(), pictures.end(), t.cooked) == pictures.end()) pictures.push_back(t.cooked);
            return pictures;
        }

        Stats GetStats()
        {
            std::lock_guard<std::mutex> lock(g_Mutex);
            return g_Stats;
        }

        void ResetStats()
        {
            std::lock_guard<std::mutex> lock(g_Mutex);
            g_Stats = Stats();
        }
    }
}
