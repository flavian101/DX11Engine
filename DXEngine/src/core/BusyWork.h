#pragma once
// ============================================================================
// BusyWork: what the engine is doing in the background that takes a while (the sky being baked, a big model being prepared for
// picking), for ONE place to show it: the editor's loading bar. Whoever starts such work takes a Task and holds it while the work runs
// (a job captures it, so it ends when the job does); the bar lists the tasks that are under way.
//
// Loads that hold the main thread are reported through LoadProgress instead (the frame cannot be drawn while they run); the app shows
// those in the same place, in the same way.
//
// Safe from any thread.
// ============================================================================
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace DXEngine
{
    namespace BusyWork
    {
        class Task
        {
        public:
            explicit Task(std::string label);
            ~Task();
            Task(const Task&) = delete;
            Task& operator=(const Task&) = delete;

            // How far it got (total 0: unknown, the bar just moves).
            void Progress(size_t done, size_t total);
            // The same, with other words: work that goes through several steps ("reading ship.gltf", "loading its textures").
            void Say(const std::string& label, size_t done, size_t total);

        private:
            uint64_t m_Id;
        };

        // Shown while the returned pointer (or a copy of it) is alive.
        std::shared_ptr<Task> Start(std::string label);

        struct Item
        {
            std::string label;
            size_t done = 0, total = 0;
            double seconds = 0.0;           // since it started
        };
        // The work under way now, the oldest first.
        std::vector<Item> Now();
    }
}
