#pragma once

#include "core/outcome.hpp"

#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace mote {

class CredentialStore {
  public:
    virtual ~CredentialStore() = default;

    virtual Outcome<void>
    store(const std::string& service, const std::string& account, std::string_view secret) = 0;
    virtual Outcome<std::optional<std::string>>
    load(const std::string& service, const std::string& account) = 0;
    virtual Outcome<void> erase(const std::string& service, const std::string& account) = 0;
};

std::unique_ptr<CredentialStore> createPlatformCredentialStore();
std::vector<std::string> loadBrowserKeyringPasswords(const std::string& keyName);

}
