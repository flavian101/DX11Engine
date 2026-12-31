#pragma once
// ============================================================================
// LoadProgress: how far a long load has got, for whoever shows it. Loaders report ("loading the textures of ship.gltf", 5 of 21); the app
// sets one listener (it shows the loading bar over the window, painted while the load runs, and keeps the window answering Windows, so a
// first load that cooks textures for a minute is not marked "Not responding"). With no listener a report costs nothing.
//
// A load is a Scope: it may hold others (a scene that loads a model that loads its textures); the listener hears "finished" only
// when the outermost one ends.
//
// A part of a load that ends hands the bar back to what was going on around it.
//
// Every thread has its own: its listener, its open Scopes. A load on the main thread reports to the application's bar; one on a loading
// thread (ModelLoadThread) to the listener that thread set, and never to the main thread's. A thread without a listener is silent.
// A listener runs on the thread that loads, in the middle of the load, and must not draw a frame or touch the scene.
//
// A load that is no longer wanted can be asked to stop: whoever runs loads on a thread gives that thread a flag (StopWhen), and the loader
// looks at it between its steps (Stopping).
// ============================================================================
#include <atomic>
#include <cstddef>
#include <functional>
#include <string>

namespace DXEngine
{
    namespace LoadProgress
    {
        using Listener = std::function<void(const std::string& what, size_t done, size_t total)>;

        void SetListener(Listener listener);              // of the calling thread; an empty one: nobody listens
        void Report(const std::string& what, size_t done, size_t total);
        void Finished();                                  // the load is over (done == total == 0 for the listener); inside a Scope: nothing

        class Scope
        {
        public:
            explicit Scope(const std::string& what);      // reports 'what', 0 of 0
            ~Scope();                                     // the outermost one: Finished
            Scope(const Scope&) = delete;
            Scope& operator=(const Scope&) = delete;

        private:
            std::string m_What;                           // what was going on around it: said again when this part is over
            size_t m_Done = 0, m_Total = 0;
        };

        // The bar stays up until a frame has been drawn: a scene that was just opened (or an editor that just started) still makes its
        // shaders, plants and textures ready when it is drawn the first time. The application says when a frame is done (FrameDone).
        // (Of the main thread, like the frames.)
        void HoldUntilDrawn(const std::string& what);
        void FrameDone();
        bool Holding();                                   // is the bar kept up for a frame that is not drawn yet? Then that one may take its time

        // The calling thread's loads are to stop once 'flag' is true (null: they never are). It must outlive them.
        void StopWhen(const std::atomic<bool>* flag);
        bool Stopping();
        // The flag itself, for the jobs a load hands to other threads (which have none of their own).
        const std::atomic<bool>* StopFlag();
    }
}
