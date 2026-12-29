#pragma once

#include <atomic>
#include <cstdint>
#include <span>
#include <vector>

namespace mote {

class StereoPcmRing {
  public:
    explicit StereoPcmRing(uint32_t frameCapacity) :
        capacityFrames(frameCapacity), samples(static_cast<size_t>(frameCapacity) * 2, int16_t(0)) {
    }

    StereoPcmRing(const StereoPcmRing&) = delete;
    StereoPcmRing& operator=(const StereoPcmRing&) = delete;

    uint32_t capacity() const {
        return capacityFrames;
    }

    uint32_t occupiedFrames() const {
        const auto write = writeFrame.load(std::memory_order_acquire);
        const auto read = readFrame.load(std::memory_order_acquire);
        if (write < read) {
            return 0;
        }

        const auto used = write - read;
        if (used > capacityFrames) {
            return capacityFrames;
        }

        return static_cast<uint32_t>(used);
    }

    uint32_t freeFrames() const {
        return capacityFrames - occupiedFrames();
    }

    uint32_t write(std::span<const int16_t> interleaved) {
        if (interleaved.size() < 2) {
            return 0;
        }
        const auto frames = static_cast<uint32_t>(interleaved.size() / 2);
        const auto writePos = writeFrame.load(std::memory_order_relaxed);
        const auto readPos = readFrame.load(std::memory_order_acquire);
        const auto used = writePos - readPos;
        const auto free =
            used >= capacityFrames ? 0u : capacityFrames - static_cast<uint32_t>(used);
        const auto count = frames < free ? frames : free;
        if (count == 0) {
            return 0;
        }

        const auto start = static_cast<uint32_t>(writePos % capacityFrames);
        const auto first = capacityFrames - start < count ? capacityFrames - start : count;
        copyInto(start, interleaved, 0, first);
        if (count > first) {
            copyInto(0, interleaved, first, count - first);
        }

        writeFrame.store(writePos + count, std::memory_order_release);
        return count;
    }

    void discardPending() {
        readFrame.store(writeFrame.load(std::memory_order_acquire), std::memory_order_release);
    }

    uint64_t beginEpoch() {
        return epoch.fetch_add(1, std::memory_order_acq_rel) + 1;
    }

    uint64_t currentEpoch() const {
        return epoch.load(std::memory_order_acquire);
    }

    bool epochAcknowledged(uint64_t target) const {
        return acknowledgedEpoch.load(std::memory_order_acquire) >= target;
    }

    uint64_t consumed() const {
        return consumedFrames.load(std::memory_order_acquire);
    }

    class Consumer {
      public:
        Consumer() = default;

        uint32_t underrunFrames() const {
            return underruns;
        }

        uint32_t render(StereoPcmRing& ring, std::span<int16_t> out, int32_t gainMilli) {
            if (out.size() < 2) {
                return 0;
            }
            const auto frames = static_cast<uint32_t>(out.size() / 2);
            const auto current = ring.epoch.load(std::memory_order_acquire);
            if (current != seenEpoch) {
                ring.readFrame.store(
                    ring.writeFrame.load(std::memory_order_acquire),
                    std::memory_order_release
                );
                seenEpoch = current;
                ring.acknowledgedEpoch.store(current, std::memory_order_release);
            }

            const auto writePos = ring.writeFrame.load(std::memory_order_acquire);
            auto readPos = ring.readFrame.load(std::memory_order_relaxed);
            uint64_t available = writePos > readPos ? writePos - readPos : 0;
            if (available > ring.capacityFrames) {
                available = ring.capacityFrames;
            }

            const auto take = static_cast<uint32_t>(available < frames ? available : frames);
            if (take > 0) {
                const auto start = static_cast<uint32_t>(readPos % ring.capacityFrames);
                const auto first =
                    ring.capacityFrames - start < take ? ring.capacityFrames - start : take;
                if (gainMilli <= 0) {
                    zeroFrames(out, 0, take);
                } else {
                    copyOut(ring, start, out, 0, first, gainMilli);
                    if (take > first) {
                        copyOut(ring, 0, out, first, take - first, gainMilli);
                    }
                }

                readPos += take;
                ring.readFrame.store(readPos, std::memory_order_release);
                totalConsumed += take;
                ring.consumedFrames.store(totalConsumed, std::memory_order_release);
            }

            const auto missing = frames - take;
            if (missing > 0) {
                zeroFrames(out, take, missing);
                underruns += missing;
            }

            return take;
        }

      private:
        static void zeroFrames(std::span<int16_t> out, uint32_t frameOffset, uint32_t frames) {
            const auto start = static_cast<size_t>(frameOffset) * 2;
            for (uint32_t index = 0; index < frames * 2; ++index) {
                out[start + index] = 0;
            }
        }

        static void copyOut(
            const StereoPcmRing& ring,
            uint32_t ringOffset,
            std::span<int16_t> out,
            uint32_t outOffset,
            uint32_t frames,
            int32_t gainMilli
        ) {
            const auto sourceStart = static_cast<size_t>(ringOffset) * 2;
            const auto destinationStart = static_cast<size_t>(outOffset) * 2;
            const auto sampleCount = static_cast<size_t>(frames) * 2;
            if (gainMilli == 1000) {
                for (size_t index = 0; index < sampleCount; ++index) {
                    out[destinationStart + index] = ring.samples[sourceStart + index];
                }
            } else {
                for (size_t index = 0; index < sampleCount; ++index) {
                    const int32_t value =
                        static_cast<int32_t>(ring.samples[sourceStart + index]) * gainMilli;
                    out[destinationStart + index] = static_cast<int16_t>(value / 1000);
                }
            }
        }

        uint64_t seenEpoch = 0;
        uint64_t totalConsumed = 0;
        uint32_t underruns = 0;
    };

  private:
    void copyInto(
        uint32_t ringOffset,
        std::span<const int16_t> source,
        uint32_t sourceOffset,
        uint32_t frames
    ) {
        const auto destinationStart = static_cast<size_t>(ringOffset) * 2;
        const auto sourceStart = static_cast<size_t>(sourceOffset) * 2;
        const auto sampleCount = static_cast<size_t>(frames) * 2;
        for (size_t index = 0; index < sampleCount; ++index) {
            samples[destinationStart + index] = source[sourceStart + index];
        }
    }

    uint32_t capacityFrames = 0;
    std::vector<int16_t> samples;
    std::atomic<uint64_t> writeFrame{0};
    std::atomic<uint64_t> readFrame{0};
    std::atomic<uint64_t> epoch{0};
    std::atomic<uint64_t> acknowledgedEpoch{0};
    std::atomic<uint64_t> consumedFrames{0};
};

}
