#pragma once
// ============================================================================
// ShaderBytecodeCache: compiled shaders kept on disk, so the HLSL compiler (about half a second a shader) runs once per shader and
// not at every start.
//
// A file is named by a hash of everything the result depends on: the source AFTER the preprocessor (so every included file and every
// define is in it, but not the folders the files are in), the entry point, the profile, the compile flags and the compiler's version. A changed shader therefore simply
// finds nothing and is compiled; nothing is ever read stale. A file that is damaged is not used either (see Read).
//
// The folder is the engine's, not a project's: every project uses the same shaders. (Application sets it.) Any thread.
// ============================================================================
#include <cstdint>
#include <string>
#include <vector>

namespace DXEngine::RHI
{
    namespace ShaderBytecodeCache
    {
        // "" turns it off (the default). The folder is made when the first shader is written.
        void SetDirectory(const std::string& directory);
        std::string Directory();

        // The file for this shader ("" when the cache is off).
        std::string FileFor(const void* preprocessed, size_t size, const std::string& entryPoint, const char* profile, uint32_t flags);

        // The compiled shader. False when there is none, or the file is not a whole one. The file's time becomes now: one that was used after the last
        // change of any shader is one of the shaders as they are (Build Game takes those along).
        bool Read(const std::string& file, std::vector<uint8_t>& bytecode);
        // To a temporary name first, so a half-written file is never read. False when it cannot be written (a read-only folder): the
        // shader works all the same, it is only compiled again next time.
        bool Write(const std::string& file, const void* bytecode, size_t size);
        void Forget(const std::string& file);

        // While one of these lives, no other thread gets one for the same file: many shaders that are made side by side are the same text once
        // the preprocessor is through (a vertex shader does not care how many textures there are), and one of them is enough. Whoever had to wait
        // looks once more whether it is there now. "": nothing to wait for.
        class Compiling
        {
        public:
            explicit Compiling(const std::string& file);
            ~Compiling();
            Compiling(const Compiling&) = delete;
            Compiling& operator=(const Compiling&) = delete;
            bool Waited() const { return m_Waited; }

        private:
            std::string m_File;
            bool m_Waited = false;
        };

        struct Stats { uint32_t read = 0, compiled = 0; };
        Stats GetStats();
        void CountCompile();
        void ResetStats();
    }
}
