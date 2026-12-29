#include "core/environment.hpp"

#include <cstdlib>

namespace mote {

std::optional<std::string> environmentValue(std::string_view name) {
    const std::string key(name);
    if (const char* value = std::getenv(key.c_str())) {
        return std::string(value);
    }
    return std::nullopt;
}

}
