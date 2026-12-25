#pragma once
// ============================================================================
// ModelImporter: imports a model file into a ModelLibrary and says what happened. The file reading is a function it is
// given (the editor gives it the engine's ModelLoader: assets/ModelLoaderAdapter.h), so the flow around it (already
// imported? reload? a file that fails? what is logged) is tested without a GPU or assimp.
//
// Two ways to import:
//   Import               reads the file here and now: a scene that is opened, an undo step, the game. The caller goes on with the model.
//   Ask ... NextArrival  reads it on a thread of its own (LoadInBackground says with what) while the program goes on. Whoever asked looks
//                        once a frame at what has arrived, and brings it into the library with Finish.
// They go together: Import of a file that is on its way waits for that one instead of reading it twice, and it still arrives for whoever
// asked. The library and the log are only ever touched on the calling thread (the main thread), at a moment it chooses.
// ============================================================================
#include "assets/ImportLog.h"
#include "ModelLibrary.h"
#include "ModelLoadQueue.h"
#include <deque>
#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace DXEngine
{
    class ModelImporter
    {
    public:
        // Reads 'path' and returns the asset, or null with 'error' filled in. 'reload': skip any cache the loader keeps.
        using LoadFunction = std::function<std::shared_ptr<ModelAsset>(const std::string& path, bool reload, std::string& error)>;

        // The file reader. Without one every import fails with a message saying so.
        void SetLoadFunction(LoadFunction load) { m_Load = std::move(load); }
        bool HasLoadFunction() const { return static_cast<bool>(m_Load); }

        struct Result
        {
            const ImportedModel* model = nullptr;      // null when the import failed
            bool   wasAlreadyImported = false;         // no file was read: the library had it
            std::string message;                       // one line for the status bar
        };

        // Brings 'path' into 'library'. A model that is already there is not read again unless 'reload'. Everything that
        // happened (the summary, each import warning, a failure) is added to 'log'.
        Result Import(ModelLibrary& library, Assets::ImportLog& log, const std::string& path, bool reload = false);

        // ---- in the background
        // One thread for each reader (a reader is only ever called on its own; MakeModelLoaderFunction makes one). Empty: stops. That waits for
        // what is being read right now, asking it to stop: before the device goes, for one.
        void LoadInBackground(std::vector<LoadFunction> readers);
        bool LoadsInBackground() const { return m_Queue != nullptr; }
        // Reads 'path' while the program goes on. Asked for twice, it is read once (see ModelLoadQueue). 'whenIdle': after everything else.
        void Ask(const std::string& path, bool reload = false, bool whenIdle = false);
        // It was asked for and has not come out of NextArrival yet.
        bool IsOnItsWay(const std::string& path) const;
        // Anything is on its way, also what nobody wants any more: files are being read.
        bool IsBusy() const { return !m_Arrived.empty() || (m_Queue && !m_Queue->IsIdle()); }

        // A file that was asked for and has been read, or could not be. Nothing has happened with it yet, unless Import needed it meanwhile.
        struct Arrival
        {
            ModelLoadQueue::Loaded      loaded;
            bool                        finished = false;    // the library and the log have it
            std::shared_ptr<ModelAsset> before;              // finished: what the library held for this file until then (a reimport)
            std::string                 message;             // finished: one line for the status bar
        };
        bool NextArrival(Arrival& out);
        // Reads the file here and now, without bringing it anywhere: Finish does that.
        Arrival ReadNow(const std::string& path, bool reload = false);
        // Brings it into the library, and says what happened in the log (also when it could not be read). Finished already: nothing.
        void Finish(ModelLibrary& library, Assets::ImportLog& log, Arrival& arrival);

        // "12.4 x 3.10 x 40.0 m" (width x height x depth); under a metre in centimetres. The import line ends with the model's size.
        static std::string FormatSize(float x, float y, float z);

    private:
        void Collect();                                      // what the queue has done -> m_Arrived

        LoadFunction m_Load;
        std::unique_ptr<ModelLoadQueue> m_Queue;
        std::deque<Arrival> m_Arrived;
    };
}
