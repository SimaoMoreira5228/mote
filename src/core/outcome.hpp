#pragma once

#include <expected>
#include <string>
#include <utility>

namespace mote {

struct Error {
    std::string message;
};

template <typename T = void> using Outcome = std::expected<T, Error>;

inline std::unexpected<Error> failure(std::string message) {
    return std::unexpected(Error{std::move(message)});
}

} // namespace mote
