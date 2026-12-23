#include "TaskScheduler.h"

#include "Log.h"

#include <Windows.h>

#include <condition_variable>
#include <mutex>
#include <new>
#include <thread>

namespace TrueAim::TaskScheduler
{
    namespace
    {
        struct Entry
        {
            F4SETaskInterface* tasks{};
            ITaskDelegate* task{};
            std::uint32_t delayMs{};
            Entry* next{};
        };

        struct State
        {
            std::mutex mutex;
            std::condition_variable work;
            Entry* head{};
            Entry* tail{};
            bool workerStarted{};
            bool workerFailed{};
        };

        State& GetState()
        {
            static auto* state = new State;
            return *state;
        }

        void DeleteQueued(State& state) noexcept
        {
            while (state.head) {
                auto* entry = state.head;
                state.head = entry->next;
                delete entry->task;
                delete entry;
            }
            state.tail = nullptr;
        }

        void Worker(State& state) noexcept
        {
            try {
                Log::Write("Delayed task scheduler worker started");
                for (;;) {
                    Entry* entry{};
                    {
                        std::unique_lock lock(state.mutex);
                        state.work.wait(lock, [&state] { return state.head || state.workerFailed; });
                        if (state.workerFailed) {
                            return;
                        }
                        entry = state.head;
                        state.head = entry->next;
                        if (!state.head) {
                            state.tail = nullptr;
                        }
                    }

                    Sleep(entry->delayMs);
                    try {
                        entry->tasks->AddTask(entry->task);
                    } catch (...) {
                        delete entry->task;
                    }
                    delete entry;
                }
            } catch (...) {
                try {
                    const std::lock_guard lock(state.mutex);
                    state.workerFailed = true;
                    DeleteQueued(state);
                    state.work.notify_all();
                } catch (...) {
                }
            }
        }
    }

    bool AddDelayedTask(F4SETaskInterface* tasks, ITaskDelegate* task, std::uint32_t delayMs) noexcept
    {
        if (!tasks || !task) {
            return false;
        }
        auto* entry = new (std::nothrow) Entry{ tasks, task, delayMs, nullptr };
        if (!entry) {
            return false;
        }

        try {
            auto& state = GetState();
            const std::lock_guard lock(state.mutex);
            if (state.workerFailed) {
                delete entry;
                return false;
            }
            if (!state.workerStarted) {
                std::thread worker(Worker, std::ref(state));
                worker.detach();
                state.workerStarted = true;
            }

            if (state.tail) {
                state.tail->next = entry;
            } else {
                state.head = entry;
            }
            state.tail = entry;
            state.work.notify_one();
            return true;
        } catch (...) {
            delete entry;
            return false;
        }
    }
}
