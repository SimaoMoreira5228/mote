#pragma once

#include <cstdint>
#include <span>
#include <string>

namespace mote {

std::string contentHashHex(std::span<const uint8_t> data);

}
