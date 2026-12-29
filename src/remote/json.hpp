#pragma once

#include "core/outcome.hpp"

#include <array>
#include <cstdint>
#include <memory>
#include <string>
#include <string_view>

namespace mote {

class JsonMembers;

struct JsonValue {
    std::intptr_t handle = 0;

    bool valid() const {
        return handle != 0;
    }
    bool isObject() const;
    bool isArray() const;
    bool isString() const;
    bool isInt() const;
    bool isBool() const;

    std::string stringValue() const;
    JsonMembers members() const;
    int64_t intValue() const;
    bool boolValue() const;
    JsonValue member(std::string_view key) const;
    size_t arraySize() const;
    JsonValue arrayAt(size_t index) const;
};

class JsonMembers {
  public:
    JsonMembers() = default;
    bool next(JsonValue& value);
    bool nextMember(JsonValue& key, JsonValue& value);

  private:
    friend struct JsonValue;

    std::intptr_t object = 0;
    std::array<std::uint64_t, 4> storage{};
    bool started = false;
};

class JsonDocument {
  public:
    static JsonDocument parse(std::string_view text);

    JsonDocument() = default;
    ~JsonDocument();
    JsonDocument(const JsonDocument&) = delete;
    JsonDocument& operator=(const JsonDocument&) = delete;
    JsonDocument(JsonDocument&& other) noexcept;
    JsonDocument& operator=(JsonDocument&& other) = delete;

    bool valid() const {
        return doc != 0;
    }
    JsonValue root() const;

  private:
    std::intptr_t doc = 0;
};

struct JsonNode {
    std::intptr_t handle = 0;
};

class JsonWriter {
  public:
    JsonWriter();
    ~JsonWriter();
    JsonWriter(const JsonWriter&) = delete;
    JsonWriter& operator=(const JsonWriter&) = delete;

    JsonNode newObject();
    JsonNode newArray();
    void setRoot(JsonNode node);
    bool addString(JsonNode object, std::string_view key, std::string_view value);
    bool addInt(JsonNode object, std::string_view key, int64_t value);
    bool addBool(JsonNode object, std::string_view key, bool value);
    bool addNode(JsonNode object, std::string_view key, JsonNode value);
    bool addArrayItem(JsonNode array, JsonNode value);
    bool addStringItem(JsonNode array, std::string_view value);
    Outcome<std::string> finish();

  private:
    std::intptr_t doc = 0;
    bool finished = false;
};

}
