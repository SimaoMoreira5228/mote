#pragma once

#include "core/outcome.hpp"

#include <string>

namespace mote {

std::string defaultDataDirectory();
Outcome<void> ensureDirectory(const std::string& path);
std::string expandUserPath(const std::string& path);

}
