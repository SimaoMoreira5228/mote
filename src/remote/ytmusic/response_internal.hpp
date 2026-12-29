#pragma once

#include "core/outcome.hpp"
#include "remote/http/client.hpp"
#include "remote/json.hpp"

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace mote::ytmusic_response_detail {

constexpr int kMaxJsonDepth = 32;

struct SubtitleParts {
    std::string artist;
    std::string album;
    int64_t durationMs = 0;
};

Outcome<JsonDocument> parseJsonDocument(const HttpResponse& response);
std::string textFromRuns(const JsonValue& textObject);
void collectRunTexts(const JsonValue& runs, std::vector<std::string>& output);
std::string columnText(const JsonValue& column);
void collectColumnRuns(const JsonValue& column, std::vector<std::string>& output);
std::string findStringValue(const JsonValue& value, std::string_view key, int depth);
std::string findTextValue(const JsonValue& value, std::string_view key, int depth);
int64_t parseClockDuration(std::string_view text);
std::string trimSubtitlePart(std::string value);
bool isSubtitleSeparator(const std::string& part);
SubtitleParts parseSubtitleParts(const std::vector<std::string>& runs);

}
