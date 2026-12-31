#pragma once
// ============================================================================
// ShaderMaking: one shader program made from what it is made of, on whatever thread.
//
// Compiling a shader takes up to seconds, and even reading a compiled one takes milliseconds: much too long for the middle of a frame. So
// making one is a job that touches nothing of the ShaderCache that asked for it: it reads the files, compiles, and leaves in itself the program,
// the files it came from and what the compiler said. The cache takes all that over between two frames (ShaderCache::Update).
// ============================================================================
#include "RHI/GraphicsTypes.h"
#include <atomic>
#include <deque>
#include <mutex>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace DXEngine
{
    class ShaderProgram;
    namespace RHI { class IGraphicsDevice; class IShader; }

    // What a program is made of. Kept by the cache: a changed file means the same recipe once more.
    struct ShaderRecipe
    {
        std::string vertexShader, pixelShader;          // files, with their folder. No pixel shader: it writes depth alone
        std::string defines;                            // "#define ..." lines, for both
        bool depthOnly = false;                         // (one with a pixel shader too: what leaves out the holes of a cut-out)
        std::string standInVertexShader, standInPixelShader;       // when one of the two files is not there: these. Empty: there is nothing instead
        std::string graph;                              // the text of a material graph, before the pixel shader's
        std::shared_ptr<RHI::IShader> ready;            // the vertex shader, when there is one already

        bool Empty() const { return vertexShader.empty(); }
    };

    struct ShaderMaking
    {
        // ---- the order
        ShaderRecipe recipe;
        bool debug = false, optimize = true;            // ShaderCacheConfig
        bool again = false;                             // because a file changed
        std::atomic<bool> canWait{ false };                        // nothing that is shown is missing without it (ShaderCache::Finish does not wait for it)

        // ---- what came of it, once 'done' is true
        struct File { std::string path; uint64_t time = 0; };          // when it was last written as it was read (0: it is not there)
        struct Said { std::string file, defines, message; bool ok = false, compiled = true; };      // 'compiled': the compiler said it (else: a file could not be read)
        std::shared_ptr<ShaderProgram> program;         // null: it does not compile
        std::shared_ptr<RHI::IShader> vertexShader;
        std::vector<File> files;                        // both shader files and everything they #include (normalized paths)
        std::vector<Said> said;                         // one for each shader

        std::atomic<bool> done{ false };
        void Wait() const { done.wait(false); }

        // Never throws, and 'done' is true afterwards whatever happened.
        void Make(RHI::IGraphicsDevice& device);

    private:
        std::shared_ptr<RHI::IShader> Compile(RHI::IGraphicsDevice& device, const std::string& path, RHI::ShaderStage stage);
        void Collect(const std::string& path, const std::string& source, int depth);
    };

    // What the workers have to do: those that somebody waits for come before those that can wait, however late they are asked for. Thread-safe.
    class ShaderQueue
    {
    public:
        void Add(std::shared_ptr<ShaderMaking> job);
        std::shared_ptr<ShaderMaking> Next();          // null: there is none
        void Clear();                                  // those that nobody has begun: 'done', with nothing made

    private:
        std::mutex m_Mutex;
        std::deque<std::shared_ptr<ShaderMaking>> m_Jobs;
    };

    namespace ShaderFiles
    {
        std::string Normalize(const std::string& path);
        std::string Load(const std::string& path);      // empty: it cannot be read
        uint64_t TimeOf(const std::string& path);       // when it was last written, in milliseconds. 0: it is not there
    }
}
