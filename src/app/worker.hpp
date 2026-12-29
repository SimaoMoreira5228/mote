#pragma once

#include "core/signal.hpp"

#include <safe/guarded.hpp>

#include <deque>
#include <functional>
#include <thread>

namespace mote {

class BackgroundWorker {
  public:
    BackgroundWorker();
    ~BackgroundWorker();

    BackgroundWorker(const BackgroundWorker&) = delete;
    BackgroundWorker& operator=(const BackgroundWorker&) = delete;

    void post(std::function<void()> task);
    void shutdown();

  private:
    struct State {
        std::deque<std::function<void()>> tasks;
        bool stopping = false;
    };

    void run();

    safe::guarded<State> state;
    Signal signal;
    std::jthread thread;
};

}
