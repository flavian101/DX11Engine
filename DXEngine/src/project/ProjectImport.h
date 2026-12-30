#pragma once
// ============================================================================
// ProjectImport: brings a file from anywhere on the disk into the project, with everything it needs, so that the project's folder is the whole game:
// nothing it uses lies in Downloads, or on one person's machine.
//
//   * One file goes where it was asked to:  D:/downloads/oak.glb -> assets/models/oak.glb
//   * A model that needs others gets a folder of its own, and they lie in it as they lay around it (ModelFiles), since that is how it finds them:
//     D:/downloads/horse/source/Horse.fbx -> assets/models/Horse/source/Horse.fbx, assets/models/Horse/textures/...
//     Its import settings (Horse.fbx.import) come along. The six pictures of a cube map come together, in a folder.
//   * What is there already is not copied twice: the same files are used as they are. A different file of that name stays, and this one is called
//     "oak 2.glb". (A prefab whose copy was made to name the copies of its files is the same one.) Two threads never fill the same place.
//   * All or nothing: the copy is made beside its place, in a folder nobody looks into, and moved there when it is whole. Stopped, or no room left:
//     nothing is there. The original is only read.
//   * The time of change comes along: what was made ready of the file (ModelCache, TextureCache) is still good.
//
// Bring does it on the calling thread. ProjectImporter does it on one of its own, for the editor, which goes on drawing.
// Files and folders only; names are UTF-8.
// ============================================================================
#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace DXEngine
{
    namespace BusyWork { class Task; }

    namespace ProjectImport
    {
        // In 'folder' (the project's) or below it.
        bool IsInside(const std::string& file, const std::string& folder);

        // Where a file of that kind usually goes, seen from the assets folder: "models", "textures", "skies", "prefabs", "rocks" ...
        std::string UsualFolder(const std::string& file);

        struct Result
        {
            bool ok = false;
            std::string error;                   // why not, for the user
            std::string file;                    // the file in the project: 'folder' and its place there
            bool wasThere = false;               // it had been copied before: nothing was
            size_t files = 0;                    // copied, with what it needs
            uint64_t bytes = 0;
        };

        using Progress = std::function<void(uint64_t done, uint64_t total)>;
        // Into 'folder' (made when it is missing). 'stop': look at it now and then, and give up.
        Result Bring(const std::string& file, const std::string& folder, const Progress& progress = {}, const std::atomic<bool>* stop = nullptr);

        // "Copied oak.gltf and 3 files it needs to assets/models/oak (12.5 MB)"
        std::string Describe(const std::string& source, const Result& result);
    }

    class ProjectImporter
    {
    public:
        ProjectImporter();
        ~ProjectImporter();                      // what is being copied is stopped (and leaves nothing)
        ProjectImporter(const ProjectImporter&) = delete;
        ProjectImporter& operator=(const ProjectImporter&) = delete;

        // One after the other. 'tag' comes back with the result; the loading bar shows it (BusyWork).
        void Ask(const std::string& file, const std::string& folder, uint64_t tag);
        struct Done { uint64_t tag = 0; std::string source; ProjectImport::Result result; };
        bool Take(Done& out);                    // the next one that is finished; false: none
        size_t Pending() const;                  // asked for and not taken yet

    private:
        struct Job { std::string file, folder; uint64_t tag; std::shared_ptr<BusyWork::Task> shown; };
        void Run();

        mutable std::mutex m_Mutex;
        std::condition_variable m_Wake;
        std::deque<Job> m_Waiting;
        std::deque<Done> m_Done;
        size_t m_Pending = 0;
        std::atomic<bool> m_Stop{ false };
        std::thread m_Thread;                    // started with the first file
    };
}
