#include "app/worker.hpp"

namespace mote {

BackgroundWorker::BackgroundWorker() {
    // Thread bootstrap is a runtime boundary that cannot capture this in checked code.
    __unsafe { thread = std::jthread(&BackgroundWorker::run, this); }
}

BackgroundWorker::~BackgroundWorker() {
    shutdown();
}

void BackgroundWorker::post(std::function<void()> task) {
    bool queued = false;
    {
        auto guard = state.lock();
        auto& shared = guard.get();
        if (!shared.stopping) {
            shared.tasks.push_back(std::move(task));
            queued = true;
        }
    }
    if (queued) {
        signal.notify();
    }
}

void BackgroundWorker::shutdown() {
    bool changed = false;
    {
        auto guard = state.lock();
        auto& shared = guard.get();
        if (!shared.stopping) {
            shared.stopping = true;
            shared.tasks.clear();
            changed = true;
        }
    }
    if (changed) {
        signal.notify();
    }
    if (thread.joinable()) {
        thread.join();
    }
}

void BackgroundWorker::run() {
    for (;;) {
        std::function<void()> task;
        bool stopping = false;
        for (;;) {
            {
                auto guard = state.lock();
                auto& shared = guard.get();
                if (shared.stopping) {
                    stopping = true;
                    break;
                }
                if (!shared.tasks.empty()) {
                    task = std::move(shared.tasks.front());
                    shared.tasks.pop_front();
                    break;
                }
            }
            const auto seen = signal.current();
            {
                auto guard = state.lock();
                const auto& shared = guard.get();
                if (shared.stopping || !shared.tasks.empty()) {
                    continue;
                }
            }
            signal.wait(seen);
        }
        if (stopping) {
            return;
        }
        if (task) {
            task();
        }
    }
}

}
