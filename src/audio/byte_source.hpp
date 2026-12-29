#pragma once

#include "core/outcome.hpp"

#include <cstddef>
#include <cstdint>
#include <span>

namespace mote {

class ByteSource {
  public:
    virtual ~ByteSource() = default;

    virtual Outcome<void> reset(uint64_t offset) = 0;
    virtual Outcome<size_t> read(std::span<uint8_t> output) = 0;
    virtual uint64_t size() const = 0;
};

}
