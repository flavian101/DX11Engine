#include "dxpch.h"
#include "TextureCache.h"
#include "core/Log.h"
#include <d3d11.h>                 // before DirectXTex.h: it then declares the GPU encoder
#include <dxgi.h>
#include <wrl/client.h>
#include "DirectXTex.h"
#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <mutex>

namespace DXEngine
{
    namespace TextureCache
    {
        namespace
        {
            namespace fs = std::filesystem;

            std::mutex  g_Mutex;
            std::string g_Directory;
            bool        g_Compression = true;
            Stats       g_Stats;

            void Fail(std::string* error, const std::string& message) { if (error) *error = message; }

            // The GPU encoder's own device. DirectXTex works on the immediate context of the device it is given: on the renderer's that
            // would be a second thread in the middle of a frame.
            struct Encoder
            {
                std::mutex mutex;                          // held for a whole image (before g_Mutex, never the other way round)
                Microsoft::WRL::ComPtr<ID3D11Device> device;
                Microsoft::WRL::ComPtr<ID3D11DeviceContext> context;
                LUID gpu{};                                // the one it was made on, or could not be made on ('refused')
                bool refused = false;

                void Release()
                {
                    context.Reset();
                    device.Reset();
                    refused = false;
                }

                // On the GPU 'other' runs on. Null when it cannot be had (said once: it is not tried again for every image).
                ID3D11Device* On(ID3D11Device* other)
                {
                    Microsoft::WRL::ComPtr<IDXGIDevice> dxgi;
                    Microsoft::WRL::ComPtr<IDXGIAdapter> adapter;
                    DXGI_ADAPTER_DESC desc{};
                    if (FAILED(other->QueryInterface(IID_PPV_ARGS(&dxgi))) || FAILED(dxgi->GetAdapter(&adapter)) || FAILED(adapter->GetDesc(&desc))) return nullptr;
                    const bool same = desc.AdapterLuid.LowPart == gpu.LowPart && desc.AdapterLuid.HighPart == gpu.HighPart;
                    if (same && (device || refused)) return device.Get();
                    Release();
                    gpu = desc.AdapterLuid;
                    const HRESULT hr = D3D11CreateDevice(adapter.Get(), D3D_DRIVER_TYPE_UNKNOWN, nullptr, 0, nullptr, 0, D3D11_SDK_VERSION, &device, nullptr, &context);
                    if (FAILED(hr))
                    {
                        Release();
                        refused = true;
                        Log::Warning("Texture", "no second graphics device for compressing textures: the CPU does it, which is much slower");
                        return nullptr;
                    }
                    if (SUCCEEDED(device.As(&dxgi))) dxgi->SetGPUThreadPriority(-7);      // the frame goes first
                    return device.Get();
                }

                // After each image: its buffers (hundreds of megabytes for a big one) go now, not when the next image comes. A device
                // that was lost is made again for the next one.
                void Done()
                {
                    if (!device) return;
                    context->ClearState();
                    context->Flush();
                    if (device->GetDeviceRemovedReason() != S_OK) Release();
                }
            };
            Encoder& TheEncoder()
            {
                static Encoder& encoder = *new Encoder;    // (ReleaseEncoder lets go of the device; a static's destructor would be too late for that)
                return encoder;
            }

            uint64_t Fnv1a(const std::string& text)
            {
                uint64_t hash = 1469598103934665603ull;
                for (unsigned char c : text) { hash ^= c; hash *= 1099511628211ull; }
                return hash;
            }

            // a file-name-safe stem: letters, digits, '-' and '_' only, at most 48 characters
            std::string SafeStem(const fs::path& source)
            {
                std::string stem = source.stem().string(), out;
                for (char c : stem)
                {
                    if (out.size() >= 48) break;
                    const bool plain = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-' || c == '_';
                    out += plain ? c : '_';
                }
                return out.empty() ? std::string("texture") : out;
            }

            DXGI_FORMAT ToDxgi(RHI::TextureFormat format)
            {
                switch (format)
                {
                case RHI::TextureFormat::RGBA8_UNORM: return DXGI_FORMAT_R8G8B8A8_UNORM;
                case RHI::TextureFormat::RGBA8_SRGB:  return DXGI_FORMAT_R8G8B8A8_UNORM_SRGB;
                case RHI::TextureFormat::BC7_UNORM:   return DXGI_FORMAT_BC7_UNORM;
                case RHI::TextureFormat::BC7_SRGB:    return DXGI_FORMAT_BC7_UNORM_SRGB;
                default:                              return DXGI_FORMAT_UNKNOWN;
                }
            }

            bool FromDxgi(DXGI_FORMAT format, RHI::TextureFormat& out)
            {
                switch (format)
                {
                case DXGI_FORMAT_R8G8B8A8_UNORM:      out = RHI::TextureFormat::RGBA8_UNORM; return true;
                case DXGI_FORMAT_R8G8B8A8_UNORM_SRGB: out = RHI::TextureFormat::RGBA8_SRGB;  return true;
                case DXGI_FORMAT_BC7_UNORM:           out = RHI::TextureFormat::BC7_UNORM;   return true;
                case DXGI_FORMAT_BC7_UNORM_SRGB:      out = RHI::TextureFormat::BC7_SRGB;    return true;
                default:                              return false;
                }
            }

            // the bytes of one level, as the RHI and DirectXTex both lay them out (rows of pixels, or rows of 4x4 blocks)
            void LevelLayout(RHI::TextureFormat format, uint32_t width, uint32_t height, size_t& rowPitch, size_t& rows)
            {
                const bool blocks = format == RHI::TextureFormat::BC7_UNORM || format == RHI::TextureFormat::BC7_SRGB;
                rowPitch = blocks ? static_cast<size_t>((std::max)(1u, (width + 3) / 4)) * 16 : static_cast<size_t>(width) * 4;
                rows = blocks ? (std::max)(1u, (height + 3) / 4) : height;
            }

            // DirectXTex images pointing into 'image.data', one per level
            std::vector<DirectX::Image> Levels(const PreparedImage& image)
            {
                std::vector<DirectX::Image> levels;
                const DXGI_FORMAT format = ToDxgi(image.format);
                uint32_t w = image.width, h = image.height;
                size_t offset = 0;
                for (uint32_t mip = 0; mip < image.mipLevels; ++mip)
                {
                    size_t pitch = 0, rows = 0;
                    LevelLayout(image.format, w, h, pitch, rows);
                    if (offset + pitch * rows > image.data.size()) return {};
                    DirectX::Image level{};
                    level.width = w;
                    level.height = h;
                    level.format = format;
                    level.rowPitch = pitch;
                    level.slicePitch = pitch * rows;
                    level.pixels = const_cast<uint8_t*>(image.data.data() + offset);
                    levels.push_back(level);
                    offset += pitch * rows;
                    w = (std::max)(1u, w / 2);
                    h = (std::max)(1u, h / 2);
                }
                return levels;
            }

            DirectX::TexMetadata Metadata(const PreparedImage& image)
            {
                DirectX::TexMetadata meta{};
                meta.width = image.width;
                meta.height = image.height;
                meta.depth = 1;
                meta.arraySize = 1;
                meta.mipLevels = image.mipLevels;
                meta.format = ToDxgi(image.format);
                meta.dimension = DirectX::TEX_DIMENSION_TEXTURE2D;
                switch (image.alpha)
                {
                case RHI::TextureAlpha::Opaque: meta.SetAlphaMode(DirectX::TEX_ALPHA_MODE_OPAQUE);   break;
                case RHI::TextureAlpha::Cutout: meta.SetAlphaMode(DirectX::TEX_ALPHA_MODE_CUSTOM);   break;
                case RHI::TextureAlpha::Soft:   meta.SetAlphaMode(DirectX::TEX_ALPHA_MODE_STRAIGHT); break;
                default: break;
                }
                return meta;
            }

            // a whole ScratchImage (2D, one slice) back into 'image'
            bool TakeLevels(const DirectX::ScratchImage& scratch, PreparedImage& image)
            {
                const DirectX::TexMetadata& meta = scratch.GetMetadata();
                RHI::TextureFormat format;
                if (meta.dimension != DirectX::TEX_DIMENSION_TEXTURE2D || meta.arraySize != 1 || meta.depth != 1 || meta.mipLevels == 0 ||
                    !FromDxgi(meta.format, format))
                    return false;
                std::vector<uint8_t> data;
                for (size_t mip = 0; mip < meta.mipLevels; ++mip)
                {
                    const DirectX::Image* level = scratch.GetImage(mip, 0, 0);
                    if (!level || !level->pixels) return false;
                    size_t pitch = 0, rows = 0;
                    LevelLayout(format, static_cast<uint32_t>(level->width), static_cast<uint32_t>(level->height), pitch, rows);
                    if (level->rowPitch != pitch) return false;                  // (never for these formats: the layouts agree)
                    data.insert(data.end(), level->pixels, level->pixels + pitch * rows);
                }
                image.format = format;
                image.width = static_cast<uint32_t>(meta.width);
                image.height = static_cast<uint32_t>(meta.height);
                image.mipLevels = static_cast<uint32_t>(meta.mipLevels);
                image.data = std::move(data);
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

        void SetCompression(bool enabled)
        {
            std::lock_guard<std::mutex> lock(g_Mutex);
            g_Compression = enabled;
        }

        bool Compression()
        {
            std::lock_guard<std::mutex> lock(g_Mutex);
            return g_Compression;
        }

        std::string CookedNameFor(const std::string& source, TextureColorSpace colorSpace, uint32_t maxSize, bool mips, bool compressed)
        {
            if (source.empty()) return {};
            std::error_code ec;
            const fs::path path(source);
            if (!fs::is_regular_file(path, ec)) return {};
            const uintmax_t size = fs::file_size(path, ec);
            if (ec) return {};
            const auto changed = fs::last_write_time(path, ec);
            if (ec) return {};

            // the file's name, not its folder: a moved copy with the same bytes and time finds the same cooked file
            const std::string key = path.filename().generic_string() + "|" + std::to_string(size) + "|" +
                                    std::to_string(changed.time_since_epoch().count()) + "|" +
                                    (colorSpace == TextureColorSpace::SRGB ? "srgb" : "linear") + "|" + std::to_string(maxSize) + "|" +
                                    (mips ? "mips" : "one") + "|" + (compressed ? "bc7" : "rgba8") + "|v" + std::to_string(kCookVersion);
            char hash[17];
            std::snprintf(hash, sizeof(hash), "%016llx", static_cast<unsigned long long>(Fnv1a(key)));
            return SafeStem(path) + "-" + hash + ".dds";
        }

        std::string CookedFileFor(const std::string& source, TextureColorSpace colorSpace, uint32_t maxSize, bool mips)
        {
            const std::string directory = Directory();
            if (directory.empty()) return {};
            const std::string name = CookedNameFor(source, colorSpace, maxSize, mips, Compression());
            return name.empty() ? std::string() : (fs::path(directory) / name).generic_string();
        }

        std::string CookedFileForBytes(const void* data, size_t size, TextureColorSpace colorSpace, uint32_t maxSize, bool mips)
        {
            const std::string directory = Directory();
            if (directory.empty() || !data || size == 0) return {};
            // eight bytes at a time (an image is megabytes), two sums with different steps: 128 bits
            const unsigned char* bytes = static_cast<const unsigned char*>(data);
            uint64_t a = 1469598103934665603ull, b = 0x9e3779b97f4a7c15ull;
            size_t at = 0;
            for (; at + 8 <= size; at += 8)
            {
                uint64_t word;
                std::memcpy(&word, bytes + at, 8);
                a = (a ^ word) * 0xff51afd7ed558ccdull;
                a ^= a >> 32;
                b = (b + word) * 0xc4ceb9fe1a85ec53ull;
                b ^= b >> 29;
            }
            for (; at < size; ++at) { a = (a ^ bytes[at]) * 1099511628211ull; b = (b + bytes[at]) * 0xc4ceb9fe1a85ec53ull; }
            const std::string settings = std::to_string(size) + "|" + (colorSpace == TextureColorSpace::SRGB ? "srgb" : "linear") + "|" + std::to_string(maxSize) +
                                         "|" + (mips ? "mips" : "one") + "|" + (Compression() ? "bc7" : "rgba8") + "|v" + std::to_string(kCookVersion);
            a ^= Fnv1a(settings);
            char name[64];
            std::snprintf(name, sizeof(name), "embedded-%016llx%016llx.dds", static_cast<unsigned long long>(a), static_cast<unsigned long long>(b));
            return (fs::path(directory) / name).generic_string();
        }

        std::vector<std::string> CookedNamesFor(const std::string& source, const std::vector<uint32_t>& sizeCaps)
        {
            std::vector<std::string> names;
            for (TextureColorSpace colorSpace : { TextureColorSpace::SRGB, TextureColorSpace::Linear })
                for (uint32_t cap : sizeCaps)
                    for (bool mips : { true, false })
                        for (bool compressed : { true, false })
                        {
                            std::string name = CookedNameFor(source, colorSpace, cap, mips, compressed);
                            if (name.empty()) return {};
                            names.push_back(std::move(name));
                        }
            return names;
        }

        bool Read(const std::string& file, PreparedImage& image, std::string* error)
        {
            if (file.empty()) { Fail(error, "no cooked file"); return false; }
            std::error_code ec;
            if (!fs::is_regular_file(fs::path(file), ec)) { Fail(error, "no cooked copy yet"); return false; }
            DirectX::TexMetadata meta{};
            DirectX::ScratchImage scratch;
            if (FAILED(DirectX::LoadFromDDSFile(fs::path(file).wstring().c_str(), DirectX::DDS_FLAGS_NONE, &meta, scratch)))
            {
                Fail(error, "the cooked copy '" + file + "' could not be read");
                return false;
            }
            PreparedImage read = image;
            switch (meta.GetAlphaMode())
            {
            case DirectX::TEX_ALPHA_MODE_OPAQUE:   read.alpha = RHI::TextureAlpha::Opaque;  break;
            case DirectX::TEX_ALPHA_MODE_CUSTOM:   read.alpha = RHI::TextureAlpha::Cutout;  break;
            case DirectX::TEX_ALPHA_MODE_STRAIGHT: read.alpha = RHI::TextureAlpha::Soft;    break;
            default:                               read.alpha = RHI::TextureAlpha::Unknown; break;
            }
            if (image.colorSpace == TextureColorSpace::SRGB && read.alpha == RHI::TextureAlpha::Unknown) { Fail(error, "the cooked copy '" + file + "' is an older one"); return false; }
            if (!TakeLevels(scratch, read)) { Fail(error, "the cooked copy '" + file + "' is not a texture this engine cooks"); return false; }
            image = std::move(read);
            image.fromCache = true;
            std::lock_guard<std::mutex> lock(g_Mutex);
            ++g_Stats.read;
            return true;
        }

        uint32_t StartFor(RHI::TextureFormat format, uint32_t width, uint32_t height, uint32_t mipLevels, uint32_t level)
        {
            level = (std::min)(level, mipLevels > 0 ? mipLevels - 1 : 0u);
            if (format != RHI::TextureFormat::BC7_UNORM && format != RHI::TextureFormat::BC7_SRGB) return level;
            while (level > 0 && ((width >> level) == 0 || (height >> level) == 0 || (width >> level) % 4 != 0 || (height >> level) % 4 != 0)) --level;
            return level;
        }

        uint32_t LevelWithin(uint32_t width, uint32_t height, uint32_t mipLevels, uint32_t largestSide)
        {
            uint32_t level = 0;
            while (level + 1 < mipLevels && ((std::max)(width, height) >> level) > largestSide) ++level;
            return level;
        }

        uint64_t BytesFrom(RHI::TextureFormat format, uint32_t width, uint32_t height, uint32_t mipLevels, uint32_t firstLevel)
        {
            uint64_t bytes = 0;
            for (uint32_t level = firstLevel; level < mipLevels; ++level)
            {
                size_t pitch = 0, rows = 0;
                LevelLayout(format, (std::max)(1u, width >> level), (std::max)(1u, height >> level), pitch, rows);
                bytes += static_cast<uint64_t>(pitch) * rows;
            }
            return bytes;
        }

        namespace
        {
            // The files Write makes: "DDS ", a header of 124 bytes, the DX10 one of 20, and the levels, largest first. Any other is not read.
            // 'choose' says from the whole picture's description which level to begin with.
            template <class Choose>
            bool ReadFrom(const std::string& file, PreparedImage& image, std::string* error, Choose&& choose)
            {
                constexpr size_t kHeader = 4 + 124 + 20;
                uint32_t head[kHeader / 4];
                std::ifstream in(fs::path(file), std::ios::binary);
                if (!in || !in.read(reinterpret_cast<char*>(head), kHeader)) { Fail(error, "no cooked copy yet"); return false; }
                PreparedImage read = image;
                read.height = head[3];
                read.width = head[4];
                read.mipLevels = (std::max)(1u, head[7]);
                const uint32_t format = head[32], dimension = head[33], misc = head[34], slices = head[35], alpha = head[36];
                constexpr uint32_t kLargest = 16384;
                if (head[0] != 0x20534444u || head[1] != 124 || head[21] != 0x30315844u /* DX10 */ || dimension != 3 || (misc & 4) != 0 || slices != 1
                    || !FromDxgi(static_cast<DXGI_FORMAT>(format), read.format) || read.width == 0 || read.height == 0 || read.width > kLargest || read.height > kLargest || read.mipLevels > 15)
                {
                    Fail(error, "the cooked copy '" + file + "' is not a texture this engine cooks");
                    return false;
                }
                switch (alpha & 7)                                 // (DDS_ALPHA_MODE, as Metadata writes it)
                {
                case 1:  read.alpha = RHI::TextureAlpha::Soft;    break;
                case 3:  read.alpha = RHI::TextureAlpha::Opaque;  break;
                case 4:  read.alpha = RHI::TextureAlpha::Cutout;  break;
                default: read.alpha = RHI::TextureAlpha::Unknown; break;
                }
                if (image.colorSpace == TextureColorSpace::SRGB && read.alpha == RHI::TextureAlpha::Unknown) { Fail(error, "the cooked copy '" + file + "' is an older one"); return false; }
                read.firstLevel = StartFor(read.format, read.width, read.height, read.mipLevels, choose(read));
                const uint64_t all = BytesFrom(read.format, read.width, read.height, read.mipLevels, 0);
                const uint64_t wanted = BytesFrom(read.format, read.width, read.height, read.mipLevels, read.firstLevel);
                in.seekg(0, std::ios::end);
                if (static_cast<uint64_t>(in.tellg()) != kHeader + all) { Fail(error, "the cooked copy '" + file + "' is not whole"); return false; }
                read.data.resize(static_cast<size_t>(wanted));
                in.seekg(static_cast<std::streamoff>(kHeader + all - wanted));
                if (!in.read(reinterpret_cast<char*>(read.data.data()), static_cast<std::streamsize>(wanted))) { Fail(error, "the cooked copy '" + file + "' could not be read"); return false; }
                image = std::move(read);
                image.fromCache = true;
                std::lock_guard<std::mutex> lock(g_Mutex);
                ++g_Stats.read;
                return true;
            }
        }

        bool ReadSmall(const std::string& file, uint32_t largestSide, PreparedImage& image, std::string* error)
        {
            return ReadFrom(file, image, error, [&](const PreparedImage& i) { return LevelWithin(i.width, i.height, i.mipLevels, largestSide); });
        }

        bool ReadLevels(const std::string& file, uint32_t firstLevel, PreparedImage& image, std::string* error)
        {
            return ReadFrom(file, image, error, [&](const PreparedImage&) { return firstLevel; });
        }

        bool Write(const std::string& file, const PreparedImage& image, std::string* error)
        {
            if (file.empty() || !image.ok()) { Fail(error, "nothing to write"); return false; }
            const std::vector<DirectX::Image> levels = Levels(image);
            if (levels.empty() || ToDxgi(image.format) == DXGI_FORMAT_UNKNOWN) { Fail(error, "the image cannot be stored as a cooked copy"); return false; }

            std::error_code ec;
            const fs::path target(file);
            fs::create_directories(target.parent_path(), ec);
            fs::path temporary = target;
            temporary += "." + std::to_string(GetCurrentProcessId()) + "-" + std::to_string(GetCurrentThreadId()) + ".tmp";      // (two loads may cook the same picture)
            // the name says what is in it, so one that somebody else put there meanwhile is this very picture
            const auto there = [&] { std::error_code ignored; return fs::is_regular_file(target, ignored); };
            if (FAILED(DirectX::SaveToDDSFile(levels.data(), levels.size(), Metadata(image), DirectX::DDS_FLAGS_FORCE_DX10_EXT_MISC2, temporary.wstring().c_str())))
            {
                fs::remove(temporary, ec);
                if (there()) return true;
                Fail(error, "the cooked copy '" + file + "' could not be written");
                return false;
            }
            fs::rename(temporary, target, ec);
            if (ec)
            {
                fs::remove(temporary, ec);
                if (there()) return true;
                Fail(error, "the cooked copy '" + file + "' could not be put in place");
                return false;
            }
            std::lock_guard<std::mutex> lock(g_Mutex);
            ++g_Stats.written;
            return true;
        }

        bool CompressBC7(PreparedImage& image, void* d3d11Device, std::string* error)
        {
            const bool srgb = image.format == RHI::TextureFormat::RGBA8_SRGB;
            if (!image.ok() || (image.format != RHI::TextureFormat::RGBA8_UNORM && !srgb)) { Fail(error, "only RGBA8 images are compressed"); return false; }
            if (image.width % 4 != 0 || image.height % 4 != 0) { Fail(error, "its sides are not multiples of 4"); return false; }
            const std::vector<DirectX::Image> levels = Levels(image);
            if (levels.empty()) { Fail(error, "the image's levels do not add up"); return false; }

            auto start = std::chrono::steady_clock::now();
            const DXGI_FORMAT target = srgb ? DXGI_FORMAT_BC7_UNORM_SRGB : DXGI_FORMAT_BC7_UNORM;
            DirectX::ScratchImage compressed;
            HRESULT hr = E_FAIL;
            bool onGpu = false;
            if (d3d11Device)
            {
                Encoder& encoder = TheEncoder();
                std::lock_guard<std::mutex> one(encoder.mutex);
                start = std::chrono::steady_clock::now();                 // (waiting for another image is not compressing)
                if (ID3D11Device* device = encoder.On(static_cast<ID3D11Device*>(d3d11Device)))
                    hr = DirectX::Compress(device, levels.data(), levels.size(), Metadata(image), target, DirectX::TEX_COMPRESS_BC7_QUICK, 1.0f, compressed);
                encoder.Done();
                onGpu = SUCCEEDED(hr);
                if (!onGpu) { std::lock_guard<std::mutex> lock(g_Mutex); g_Stats.gpuError = static_cast<long>(hr); }
            }
            if (FAILED(hr))                                           // no device, or its encoder failed: the CPU's
                hr = DirectX::Compress(levels.data(), levels.size(), Metadata(image), target, DirectX::TEX_COMPRESS_BC7_QUICK,
                                       DirectX::TEX_THRESHOLD_DEFAULT, compressed);
            if (FAILED(hr)) { Fail(error, "BC7 compression failed"); return false; }

            PreparedImage result = image;
            if (!TakeLevels(compressed, result)) { Fail(error, "the compressed levels are not what was asked for"); return false; }
            image = std::move(result);
            const double seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
            std::lock_guard<std::mutex> lock(g_Mutex);
            ++g_Stats.compressed;
            if (onGpu) ++g_Stats.onGpu;
            g_Stats.compressSeconds += seconds;
            return true;
        }

        void ReleaseEncoder()
        {
            Encoder& encoder = TheEncoder();
            std::lock_guard<std::mutex> one(encoder.mutex);
            encoder.Release();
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
