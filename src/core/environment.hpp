#pragma once

#include <optional>
#include <string>
#include <string_view>

namespace mote {

std::optional<std::string> environmentValue(std::string_view name);

}
