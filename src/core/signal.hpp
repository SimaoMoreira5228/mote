#pragma once

#include <atomic>
#include <cstdint>

namespace mote {

class Signal {
  public:
    Signal() = default;
    Signal(const Signal&) = delete;
    Signal& operator=(const Signal&) = delete;

    uint64_t current() const {
        return generation.load(std::memory_order_acquire);
    }

    void notify() {
        // Standard atomic wait/notify are not annotated for Safe C++.
        __unsafe {
            generation.fetch_add(1, std::memory_order_release);
            generation.notify_all();
        }
    }

    void wait(uint64_t seen) {
        // Standard atomic wait/notify are not annotated for Safe C++.
        __unsafe { generation.wait(seen, std::memory_order_acquire); }
    }

  private:
    std::atomic<uint64_t> generation{0};
};

}
