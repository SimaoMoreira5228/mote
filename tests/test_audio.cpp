#include "audio/decoder.hpp"
#include "audio/pcm_ring.hpp"
#include "test_framework.hpp"

#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <thread>
#include <vector>

using namespace mote;

MOTE_TEST(ring_wraps_and_preserves_samples) {
    StereoPcmRing ring(8);
    std::vector<int16_t> input(32);
    for (size_t i = 0; i < input.size(); ++i) {
        input[i] = static_cast<int16_t>(i + 1);
    }

    StereoPcmRing::Consumer consumer;
    std::vector<int16_t> out(16);

    MOTE_CHECK_EQ(ring.write(std::span<const int16_t>(input).first(10)), 5u);
    const auto first = consumer.render(ring, std::span<int16_t>(out).first(6), 1000);
    MOTE_CHECK_EQ(first, 3u);
    MOTE_CHECK_EQ(out[0], 1);
    MOTE_CHECK_EQ(out[5], 6);

    MOTE_CHECK_EQ(ring.write(std::span<const int16_t>(input).subspan(10, 12)), 6u);
    const auto second = consumer.render(ring, std::span<int16_t>(out).first(16), 1000);
    MOTE_CHECK_EQ(second, 8u);
    MOTE_CHECK_EQ(out[0], 7);
    MOTE_CHECK_EQ(out[14], 21);
    MOTE_CHECK_EQ(out[15], 22);
    MOTE_CHECK_EQ(consumer.underrunFrames(), 0u);
}

MOTE_TEST(ring_reports_underrun_and_zero_fills) {
    StereoPcmRing ring(4);
    StereoPcmRing::Consumer consumer;
    std::vector<int16_t> out(12, 123);
    const int16_t input[4] = {100, 200, 300, 400};

    MOTE_CHECK_EQ(ring.write(std::span<const int16_t>(input, 4)), 2u);
    const auto received = consumer.render(ring, std::span<int16_t>(out).first(12), 1000);
    MOTE_CHECK_EQ(received, 2u);
    MOTE_CHECK_EQ(out[0], 100);
    MOTE_CHECK_EQ(out[2], 300);
    for (size_t i = 4; i < 12; ++i) {
        MOTE_CHECK_EQ(out[i], 0);
    }
    MOTE_CHECK_EQ(consumer.underrunFrames(), 4u);
}

MOTE_TEST(ring_applies_gain_and_mute) {
    StereoPcmRing ring(8);
    StereoPcmRing::Consumer consumer;
    const int16_t input[4] = {1000, -2000, 3000, -4000};
    ring.write(std::span<const int16_t>(input, 4));

    std::vector<int16_t> out(4);
    MOTE_CHECK_EQ(consumer.render(ring, std::span<int16_t>(out).first(4), 500), 2u);
    MOTE_CHECK_EQ(out[0], 500);
    MOTE_CHECK_EQ(out[1], -1000);
    MOTE_CHECK_EQ(out[2], 1500);
    MOTE_CHECK_EQ(out[3], -2000);

    ring.write(std::span<const int16_t>(input, 4));
    MOTE_CHECK_EQ(consumer.render(ring, std::span<int16_t>(out).first(4), 0), 2u);
    MOTE_CHECK_EQ(out[0], 0);
    MOTE_CHECK_EQ(out[1], 0);
}

MOTE_TEST(ring_epoch_flushes_pending_audio) {
    StereoPcmRing ring(8);
    StereoPcmRing::Consumer consumer;
    const int16_t first[4] = {1, 2, 3, 4};
    const int16_t second[4] = {7, 8, 9, 10};
    ring.write(std::span<const int16_t>(first, 4));

    std::vector<int16_t> out(4);
    MOTE_CHECK_EQ(consumer.render(ring, std::span<int16_t>(out).first(2), 1000), 1u);
    MOTE_CHECK_EQ(out[0], 1);

    const auto epoch = ring.beginEpoch();
    MOTE_CHECK(!ring.epochAcknowledged(epoch));
    MOTE_CHECK_EQ(consumer.render(ring, std::span<int16_t>(out).first(4), 1000), 0u);
    MOTE_CHECK(ring.epochAcknowledged(epoch));
    MOTE_CHECK_EQ(ring.freeFrames(), 8u);

    ring.write(std::span<const int16_t>(second, 4));
    MOTE_CHECK_EQ(consumer.render(ring, std::span<int16_t>(out).first(4), 1000), 2u);
    MOTE_CHECK_EQ(out[0], 7);
    MOTE_CHECK_EQ(out[1], 8);
}

MOTE_TEST(ring_single_producer_single_consumer) {
    constexpr uint32_t kCapacity = 256;
    constexpr uint32_t kTotalFrames = 20000;
    StereoPcmRing ring(kCapacity);
    StereoPcmRing::Consumer consumer;
    std::atomic<bool> failed = false;

    std::thread producer([&]() {
        uint32_t frame = 0;
        while (frame < kTotalFrames) {
            const uint32_t chunk = kTotalFrames - frame < 7 ? kTotalFrames - frame : 7;
            int16_t data[14];
            for (uint32_t i = 0; i < chunk; ++i) {
                data[i * 2] = static_cast<int16_t>((frame + i) & 0x7FFF);
                data[i * 2 + 1] = static_cast<int16_t>(-static_cast<int>((frame + i) & 0x7FFF));
            }
            const auto written = ring.write(std::span<const int16_t>(data, chunk * 2));
            if (written == 0) {
                std::this_thread::yield();
            } else {
                frame += written;
            }
        }
    });

    uint32_t expected = 0;
    int16_t out[20];
    while (expected < kTotalFrames) {
        const uint32_t got = consumer.render(ring, std::span<int16_t>(out), 1000);
        for (uint32_t i = 0; i < got; ++i) {
            const auto left = out[i * 2];
            const auto right = out[i * 2 + 1];
            if (left != static_cast<int16_t>(expected & 0x7FFF) ||
                right != static_cast<int16_t>(-static_cast<int>(expected & 0x7FFF))) {
                failed.store(true);
            }
            ++expected;
        }
        if (got == 0) {
            std::this_thread::yield();
        }
    }

    producer.join();
    MOTE_CHECK(!failed.load());
    MOTE_CHECK_EQ(ring.consumed(), static_cast<uint64_t>(kTotalFrames));
}

MOTE_TEST(decoder_rejects_missing_and_garbage) {
    Decoder decoder;
    MOTE_CHECK(!decoder.isOpen());
    MOTE_CHECK(!decoder.openFile("/tmp/mote-missing-file.wav").has_value());
    const char* garbagePath = "/tmp/mote-test-garbage.wav";
    std::FILE* file = std::fopen(garbagePath, "wb");
    MOTE_REQUIRE(file != nullptr);
    const char data[] = "not audio data at all";
    std::fwrite(data, 1, sizeof(data), file);
    std::fclose(file);
    MOTE_CHECK(!decoder.openFile(garbagePath).has_value());
    std::remove(garbagePath);
}
