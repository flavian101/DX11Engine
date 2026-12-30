#include "dxpch.h"
#include "BusyWork.h"
#include <mutex>

namespace DXEngine
{
    namespace BusyWork
    {
        namespace
        {
            using Clock = std::chrono::steady_clock;
            struct Entry
            {
                uint64_t id;
                std::string label;
                size_t done = 0, total = 0;
                Clock::time_point start;
                std::function<void()> stop;
            };
            struct Registry
            {
                std::mutex mutex;
                std::vector<Entry> entries;
                uint64_t next = 1;
            };
            Registry& TheRegistry()
            {
                static Registry& registry = *new Registry;      // never destroyed: a worker may still hold a Task while the program ends
                return registry;
            }
        }

        Task::Task(std::string label, std::function<void()> stop)
        {
            Registry& r = TheRegistry();
            std::lock_guard<std::mutex> lock(r.mutex);
            m_Id = r.next++;
            r.entries.push_back({ m_Id, std::move(label), 0, 0, Clock::now(), std::move(stop) });
        }

        Task::~Task()
        {
            Registry& r = TheRegistry();
            std::lock_guard<std::mutex> lock(r.mutex);
            for (auto it = r.entries.begin(); it != r.entries.end(); ++it)
                if (it->id == m_Id) { r.entries.erase(it); break; }
        }

        void Task::Progress(size_t done, size_t total)
        {
            Registry& r = TheRegistry();
            std::lock_guard<std::mutex> lock(r.mutex);
            for (Entry& e : r.entries)
                if (e.id == m_Id) { e.done = done; e.total = total; break; }
        }

        void Task::Say(const std::string& label, size_t done, size_t total)
        {
            Registry& r = TheRegistry();
            std::lock_guard<std::mutex> lock(r.mutex);
            for (Entry& e : r.entries)
                if (e.id == m_Id) { e.label = label; e.done = done; e.total = total; break; }
        }

        std::shared_ptr<Task> Start(std::string label, std::function<void()> stop)
        {
            return std::make_shared<Task>(std::move(label), std::move(stop));
        }

        std::vector<Item> Now()
        {
            Registry& r = TheRegistry();
            std::lock_guard<std::mutex> lock(r.mutex);
            std::vector<Item> items;
            items.reserve(r.entries.size());
            const Clock::time_point now = Clock::now();
            for (const Entry& e : r.entries)
                items.push_back({ e.label, e.done, e.total, std::chrono::duration<double>(now - e.start).count(), e.id, static_cast<bool>(e.stop) });
            return items;
        }

        void Stop(uint64_t id)
        {
            Registry& r = TheRegistry();
            std::lock_guard<std::mutex> lock(r.mutex);           // (held: the task, and with it whoever is asked, cannot go meanwhile)
            for (const Entry& e : r.entries)
                if (e.id == id && e.stop) { e.stop(); break; }
        }
    }
}
