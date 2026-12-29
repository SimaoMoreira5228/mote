#pragma once

#include "core/outcome.hpp"

#include <string>
#include <string_view>
#include <vector>

namespace mote {

struct BrowserProfile {
    std::string id;
    std::string browser;
    std::string name;
    std::string account;
};

std::vector<BrowserProfile> listBrowserProfiles();
Outcome<std::string>
importBrowserProfile(const std::string& profileId, std::string_view cookieDomain = "youtube.com");

}
