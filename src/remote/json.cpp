#include "remote/json.hpp"

#include <yyjson.h>

#include <array>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <string>
#include <string_view>

namespace mote {

namespace {

constexpr size_t kIterStorageWords = 4;
static_assert(sizeof(yyjson_obj_iter) <= sizeof(std::uint64_t) * kIterStorageWords);

struct JsonNextResult {
    bool hasValue = false;
    std::intptr_t key = 0;
    std::intptr_t value = 0;
    std::array<std::uint64_t, kIterStorageWords> storage{};
    bool started = false;
};

// yyjson is an external C library boundary not annotated for Safe C++.
__unsafe std::intptr_t jsonParseDocument(std::string_view text) {
    auto* document = yyjson_read(text.data(), text.size(), 0);
    return reinterpret_cast<std::intptr_t>(document);
}

__unsafe void jsonFreeDocument(std::intptr_t handle) {
    if (handle != 0) {
        yyjson_doc_free(reinterpret_cast<yyjson_doc*>(handle));
    }
}

__unsafe std::intptr_t jsonDocumentRoot(std::intptr_t handle) {
    auto* document = reinterpret_cast<yyjson_doc*>(handle);
    return document != nullptr ? reinterpret_cast<std::intptr_t>(yyjson_doc_get_root(document)) : 0;
}

__unsafe bool jsonValueIsObject(std::intptr_t handle) {
    return yyjson_is_obj(reinterpret_cast<yyjson_val*>(handle));
}

__unsafe bool jsonValueIsArray(std::intptr_t handle) {
    return yyjson_is_arr(reinterpret_cast<yyjson_val*>(handle));
}

__unsafe bool jsonValueIsString(std::intptr_t handle) {
    return yyjson_is_str(reinterpret_cast<yyjson_val*>(handle));
}

__unsafe bool jsonValueIsInt(std::intptr_t handle) {
    return yyjson_is_int(reinterpret_cast<yyjson_val*>(handle));
}

__unsafe bool jsonValueIsBool(std::intptr_t handle) {
    return yyjson_is_bool(reinterpret_cast<yyjson_val*>(handle));
}

__unsafe std::string jsonValueString(std::intptr_t handle) {
    auto* value = reinterpret_cast<yyjson_val*>(handle);
    if (value == nullptr || !yyjson_is_str(value)) {
        return {};
    }
    const auto* text = yyjson_get_str(value);
    const auto length = yyjson_get_len(value);
    if (text == nullptr || length == 0) {
        return {};
    }
    return std::string(text, length);
}

__unsafe int64_t jsonValueInt(std::intptr_t handle) {
    auto* value = reinterpret_cast<yyjson_val*>(handle);
    if (value == nullptr || !yyjson_is_int(value)) {
        return 0;
    }
    return yyjson_get_sint(value);
}

__unsafe bool jsonValueBool(std::intptr_t handle) {
    auto* value = reinterpret_cast<yyjson_val*>(handle);
    if (value == nullptr || !yyjson_is_bool(value)) {
        return false;
    }
    return yyjson_get_bool(value);
}

__unsafe std::intptr_t jsonValueMember(std::intptr_t handle, std::string_view key) {
    auto* value = reinterpret_cast<yyjson_val*>(handle);
    if (value == nullptr || !yyjson_is_obj(value)) {
        return 0;
    }
    return reinterpret_cast<std::intptr_t>(yyjson_obj_getn(value, key.data(), key.size()));
}

__unsafe size_t jsonArraySize(std::intptr_t handle) {
    auto* value = reinterpret_cast<yyjson_val*>(handle);
    return value != nullptr && yyjson_is_arr(value) ? yyjson_arr_size(value) : 0;
}

__unsafe std::intptr_t jsonArrayAt(std::intptr_t handle, size_t index) {
    auto* value = reinterpret_cast<yyjson_val*>(handle);
    if (value == nullptr || !yyjson_is_arr(value)) {
        return 0;
    }
    return reinterpret_cast<std::intptr_t>(yyjson_arr_get(value, index));
}

__unsafe JsonNextResult
jsonNextMember(std::intptr_t objectHandle, std::array<std::uint64_t, 4> storage, bool started) {
    JsonNextResult result;
    result.storage = storage;
    result.started = started;
    auto* value = reinterpret_cast<yyjson_val*>(objectHandle);
    if (value == nullptr || !yyjson_is_obj(value)) {
        return result;
    }
    yyjson_obj_iter iterator{};
    if (!started) {
        iterator = yyjson_obj_iter_with(value);
        result.started = true;
    } else {
        static_assert(sizeof(iterator) <= sizeof(result.storage));
        std::memcpy(&iterator, result.storage.data(), sizeof(iterator));
    }
    auto* key = yyjson_obj_iter_next(&iterator);
    if (key != nullptr) {
        result.hasValue = true;
        result.key = reinterpret_cast<std::intptr_t>(key);
        result.value = reinterpret_cast<std::intptr_t>(yyjson_obj_iter_get_val(key));
    }
    std::memcpy(result.storage.data(), &iterator, sizeof(iterator));
    return result;
}

__unsafe std::intptr_t jsonMutDocNew() {
    return reinterpret_cast<std::intptr_t>(yyjson_mut_doc_new(nullptr));
}

__unsafe void jsonMutDocFree(std::intptr_t document) {
    if (document != 0) {
        yyjson_mut_doc_free(reinterpret_cast<yyjson_mut_doc*>(document));
    }
}

__unsafe std::intptr_t jsonMutObject(std::intptr_t document) {
    return reinterpret_cast<std::intptr_t>(
        yyjson_mut_obj(reinterpret_cast<yyjson_mut_doc*>(document))
    );
}

__unsafe std::intptr_t jsonMutArray(std::intptr_t document) {
    return reinterpret_cast<std::intptr_t>(
        yyjson_mut_arr(reinterpret_cast<yyjson_mut_doc*>(document))
    );
}

__unsafe void jsonMutSetRoot(std::intptr_t document, std::intptr_t root) {
    yyjson_mut_doc_set_root(
        reinterpret_cast<yyjson_mut_doc*>(document),
        reinterpret_cast<yyjson_mut_val*>(root)
    );
}

__unsafe bool jsonMutAddString(
    std::intptr_t document,
    std::intptr_t object,
    std::string_view key,
    std::string_view value
) {
    return yyjson_mut_obj_add_strn(
        reinterpret_cast<yyjson_mut_doc*>(document),
        reinterpret_cast<yyjson_mut_val*>(object),
        key.data(),
        value.data(),
        value.size()
    );
}

__unsafe bool
jsonMutAddInt(std::intptr_t document, std::intptr_t object, std::string_view key, int64_t value) {
    return yyjson_mut_obj_add_int(
        reinterpret_cast<yyjson_mut_doc*>(document),
        reinterpret_cast<yyjson_mut_val*>(object),
        key.data(),
        value
    );
}

__unsafe bool
jsonMutAddBool(std::intptr_t document, std::intptr_t object, std::string_view key, bool value) {
    return yyjson_mut_obj_add_bool(
        reinterpret_cast<yyjson_mut_doc*>(document),
        reinterpret_cast<yyjson_mut_val*>(object),
        key.data(),
        value
    );
}

__unsafe bool jsonMutAddNode(
    std::intptr_t document,
    std::intptr_t object,
    std::string_view key,
    std::intptr_t value
) {
    return yyjson_mut_obj_add_val(
        reinterpret_cast<yyjson_mut_doc*>(document),
        reinterpret_cast<yyjson_mut_val*>(object),
        key.data(),
        reinterpret_cast<yyjson_mut_val*>(value)
    );
}

__unsafe bool jsonMutAddArrayItem(std::intptr_t array, std::intptr_t value) {
    return yyjson_mut_arr_add_val(
        reinterpret_cast<yyjson_mut_val*>(array),
        reinterpret_cast<yyjson_mut_val*>(value)
    );
}

__unsafe bool
jsonMutAddStringItem(std::intptr_t document, std::intptr_t array, std::string_view value) {
    return yyjson_mut_arr_add_strn(
        reinterpret_cast<yyjson_mut_doc*>(document),
        reinterpret_cast<yyjson_mut_val*>(array),
        value.data(),
        value.size()
    );
}

__unsafe std::string jsonMutWriteDocument(std::intptr_t document) {
    size_t length = 0;
    char* json = yyjson_mut_write(reinterpret_cast<yyjson_mut_doc*>(document), 0, &length);
    if (json == nullptr) {
        return {};
    }
    std::string result(json, length);
    std::free(json);
    return result;
}

}

bool JsonValue::isObject() const {
    return valid() && jsonValueIsObject(handle);
}

bool JsonValue::isArray() const {
    return valid() && jsonValueIsArray(handle);
}

bool JsonValue::isString() const {
    return valid() && jsonValueIsString(handle);
}

bool JsonValue::isInt() const {
    return valid() && jsonValueIsInt(handle);
}

bool JsonValue::isBool() const {
    return valid() && jsonValueIsBool(handle);
}

std::string JsonValue::stringValue() const {
    return valid() ? jsonValueString(handle) : std::string();
}

int64_t JsonValue::intValue() const {
    return valid() ? jsonValueInt(handle) : 0;
}

bool JsonValue::boolValue() const {
    return valid() && jsonValueBool(handle);
}

JsonValue JsonValue::member(std::string_view key) const {
    return JsonValue{valid() ? jsonValueMember(handle, key) : 0};
}

size_t JsonValue::arraySize() const {
    return valid() ? jsonArraySize(handle) : 0;
}

JsonValue JsonValue::arrayAt(size_t index) const {
    return JsonValue{valid() ? jsonArrayAt(handle, index) : 0};
}

JsonMembers JsonValue::members() const {
    JsonMembers result;
    result.object = valid() ? handle : 0;
    return result;
}

bool JsonMembers::next(JsonValue& value) {
    if (object == 0) {
        return false;
    }
    const auto result = jsonNextMember(object, storage, started);
    storage = result.storage;
    started = result.started;
    if (!result.hasValue) {
        return false;
    }
    value = JsonValue{result.value};
    return true;
}

bool JsonMembers::nextMember(JsonValue& key, JsonValue& value) {
    if (object == 0) {
        return false;
    }
    const auto result = jsonNextMember(object, storage, started);
    storage = result.storage;
    started = result.started;
    if (!result.hasValue) {
        return false;
    }
    key = JsonValue{result.key};
    value = JsonValue{result.value};
    return true;
}

JsonDocument JsonDocument::parse(std::string_view text) {
    JsonDocument result;
    result.doc = jsonParseDocument(text);
    return result;
}

JsonDocument::~JsonDocument() {
    jsonFreeDocument(doc);
}

JsonDocument::JsonDocument(JsonDocument&& other) noexcept : doc(other.doc) {
    other.doc = 0;
}

JsonValue JsonDocument::root() const {
    return JsonValue{valid() ? jsonDocumentRoot(doc) : 0};
}

JsonWriter::JsonWriter() : doc(jsonMutDocNew()) {
}

JsonWriter::~JsonWriter() {
    if (!finished) {
        jsonMutDocFree(doc);
    }
}

JsonNode JsonWriter::newObject() {
    return JsonNode{doc != 0 ? jsonMutObject(doc) : 0};
}

JsonNode JsonWriter::newArray() {
    return JsonNode{doc != 0 ? jsonMutArray(doc) : 0};
}

void JsonWriter::setRoot(JsonNode node) {
    if (doc != 0) {
        jsonMutSetRoot(doc, node.handle);
    }
}

bool JsonWriter::addString(JsonNode object, std::string_view key, std::string_view value) {
    return doc != 0 && jsonMutAddString(doc, object.handle, key, value);
}

bool JsonWriter::addInt(JsonNode object, std::string_view key, int64_t value) {
    return doc != 0 && jsonMutAddInt(doc, object.handle, key, value);
}

bool JsonWriter::addBool(JsonNode object, std::string_view key, bool value) {
    return doc != 0 && jsonMutAddBool(doc, object.handle, key, value);
}

bool JsonWriter::addNode(JsonNode object, std::string_view key, JsonNode value) {
    return doc != 0 && jsonMutAddNode(doc, object.handle, key, value.handle);
}

bool JsonWriter::addArrayItem(JsonNode array, JsonNode value) {
    return doc != 0 && jsonMutAddArrayItem(array.handle, value.handle);
}

bool JsonWriter::addStringItem(JsonNode array, std::string_view value) {
    return doc != 0 && jsonMutAddStringItem(doc, array.handle, value);
}

Outcome<std::string> JsonWriter::finish() {
    if (doc == 0 || finished) {
        return failure("json document is not writable");
    }
    auto serialized = jsonMutWriteDocument(doc);
    jsonMutDocFree(doc);
    doc = 0;
    finished = true;
    if (serialized.empty()) {
        return failure("failed to serialize json");
    }
    return serialized;
}

}
