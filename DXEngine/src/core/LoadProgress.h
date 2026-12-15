#pragma once
// ============================================================================
// LoadProgress: how far a long load has got, for whoever shows it. Loaders report ("loading the textures of ship.gltf", 5 of 21); the app
// sets one listener (the editor writes it in the window's title and keeps the window answering Windows, so a first load that
// cooks textures for a minute is not marked "Not responding"). With no listener a report costs nothing.
//
// Reports come from the thread that loads (the main thread): a listener runs there, in the middle of the load, and must not
// draw a frame or touch the scene.
// ============================================================================
#include <cstddef>
#include <functional>
#include <string>

namespace DXEngine
{
    namespace LoadProgress
    {
        using Listener = std::function<void(const std::string& what, size_t done, size_t total)>;

        void SetListener(Listener listener);              // an empty one: nobody listens
        void Report(const std::string& what, size_t done, size_t total);
        void Finished();                                  // the load is over (done == total == 0 for the listener)
    }
}
