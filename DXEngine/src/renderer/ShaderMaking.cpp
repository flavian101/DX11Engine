#include "dxpch.h"
#include "ShaderMaking.h"
#include "ShaderCache.h"
#include "RHI/GraphicsDevice.h"
#include "resources/material/MaterialSlots.h"
#include "resources/shader/ShaderProgram.h"
#include <algorithm>
#include <filesystem>
#include <fstream>
#include <sstream>

namespace DXEngine
{
    namespace ShaderFiles
    {
        std::string Normalize(const std::string& path) { return std::filesystem::path(path).lexically_normal().generic_string(); }

        std::string Load(const std::string& path)
        {
            std::ifstream file(path);
            if (!file.is_open()) return {};
            std::stringstream buffer;
            buffer << file.rdbuf();
            return buffer.str();
        }

        uint64_t TimeOf(const std::string& path)
        {
            std::error_code none;
            const auto time = std::filesystem::last_write_time(path, none);
            return none ? 0 : std::chrono::duration_cast<std::chrono::milliseconds>(time.time_since_epoch()).count();
        }
    }

    void ShaderQueue::Add(std::shared_ptr<ShaderMaking> job)
    {
        const std::lock_guard<std::mutex> lock(m_Mutex);
        m_Jobs.push_back(std::move(job));
    }

    std::shared_ptr<ShaderMaking> ShaderQueue::Next()
    {
        const std::lock_guard<std::mutex> lock(m_Mutex);
        if (m_Jobs.empty()) return nullptr;
        auto it = std::find_if(m_Jobs.begin(), m_Jobs.end(), [](const auto& job) { return !job->canWait; });
        if (it == m_Jobs.end()) it = m_Jobs.begin();
        std::shared_ptr<ShaderMaking> job = std::move(*it);
        m_Jobs.erase(it);
        return job;
    }

    void ShaderQueue::Clear()
    {
        const std::lock_guard<std::mutex> lock(m_Mutex);
        for (const auto& job : m_Jobs)
        {
            job->done = true;
            job->done.notify_all();
        }
        m_Jobs.clear();
    }

    void ShaderMaking::Make(RHI::IGraphicsDevice& device)
    {
        try
        {
            std::string vertex = recipe.vertexShader, pixel = recipe.pixelShader;
            if (!recipe.standInVertexShader.empty())
            {
                // One that is not there is an error the user can see; the file appearing makes this program again.
                bool all = true;
                for (const std::string* path : { &vertex, &pixel })
                {
                    const bool there = std::filesystem::exists(*path);
                    said.push_back({ *path, "missing", there ? std::string() : "the shader file does not exist: the fallback shader is used instead", there, false });
                    if (!there) files.push_back({ ShaderFiles::Normalize(*path), 0 });
                    all = all && there;
                }
                if (!all) { vertex = recipe.standInVertexShader; pixel = recipe.standInPixelShader; }
            }
            if (recipe.ready)
            {
                vertexShader = recipe.ready;
                Collect(vertex, ShaderFiles::Load(vertex), 0);
            }
            else vertexShader = Compile(device, vertex, RHI::ShaderStage::Vertex);
            // (both are compiled even when the first fails: both errors are reported)
            const std::shared_ptr<RHI::IShader> ps = pixel.empty() ? nullptr : Compile(device, pixel, RHI::ShaderStage::Pixel);
            if (vertexShader && (ps || pixel.empty()))
            {
                program = recipe.depthOnly ? ShaderProgram::CreateDepthOnly(vertexShader, ps) : std::make_shared<ShaderProgram>(vertexShader, ps);
                if (!program->IsValid()) program.reset();
            }
        }
        catch (const std::exception& e)
        {
            program.reset();
            said.push_back({ recipe.vertexShader, recipe.defines, e.what(), false });
        }
        done = true;
        done.notify_all();
    }

    std::shared_ptr<RHI::IShader> ShaderMaking::Compile(RHI::IGraphicsDevice& device, const std::string& path, RHI::ShaderStage stage)
    {
        const std::string source = ShaderFiles::Load(path);
        if (source.empty())
        {
            files.push_back({ ShaderFiles::Normalize(path), ShaderFiles::TimeOf(path) });
            said.push_back({ path, recipe.defines, "cannot read the shader file (missing or empty)", false, false });
            return nullptr;
        }
        Collect(path, source, 0);           // watched even when this does not compile: fixing the file must make it again

        // Before it: the texture declarations (made from the slot table, so no shader declares a texture register by hand), then the #defines.
        // "#line 1" makes compiler messages count from the shader file's own first line again instead of from the top of this text. A graph's
        // lines have a file name of their own: after them the shader's gets its back.
        std::string text = MaterialSlots::GenerateHlslDeclarations() + recipe.defines;
        if (stage == RHI::ShaderStage::Pixel && !recipe.graph.empty())
        {
            Collect(path, recipe.graph, 0);                       // (what the graph includes)
            text += recipe.graph + "\n#line 1 \"" + path + "\"\n" + source;
        }
        else text += "\n#line 1\n" + source;

        RHI::ShaderDesc desc;
        desc.debugName = path;
        desc.sourceCode = std::move(text);
        desc.stage = stage;
        desc.entryPoint = "main";
        desc.enableDebug = debug;
        desc.optimizationLevel = debug ? RHI::OptimizationLevel::None : optimize ? RHI::OptimizationLevel::Level3 : RHI::OptimizationLevel::Level1;

        Said result{ path, recipe.defines, {}, false };
        desc.errorOutput = &result.message;
        std::shared_ptr<RHI::IShader> shader;
        try { shader = device.CreateShader(desc); }               // (milliseconds when it was compiled before: ShaderBytecodeCache; else up to seconds)
        catch (const std::exception& e) { if (result.message.empty()) result.message = e.what(); }      // (the device throws when it does not compile)
        result.ok = shader != nullptr;
        if (result.ok) result.message.clear();
        else if (result.message.empty()) result.message = "the shader could not be compiled";
        said.push_back(std::move(result));
        return shader;
    }

    void ShaderMaking::Collect(const std::string& path, const std::string& source, int depth)
    {
        const auto known = [&](const std::string& file) { return std::any_of(files.begin(), files.end(), [&](const File& f) { return f.path == file; }); };
        const std::string self = ShaderFiles::Normalize(path);
        if (!known(self)) files.push_back({ self, ShaderFiles::TimeOf(path) });
        if (depth >= 8) return;                                   // a file that includes itself, or an absurd chain: stop

        const std::string directory = std::filesystem::path(path).parent_path().generic_string();
        for (const std::string& include : ShaderUtils::FindIncludes(source, directory))
            if (!known(ShaderFiles::Normalize(include)))
                Collect(include, ShaderFiles::Load(include), depth + 1);       // (one that is missing is still watched: when it appears, this is made again)
    }
}
