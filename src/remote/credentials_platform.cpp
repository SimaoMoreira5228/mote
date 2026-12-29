#include "remote/credentials.hpp"

#include <algorithm>
#include <memory>
#include <string>
#include <vector>

#ifdef MOTE_HAVE_DBUS
#include <dbus/dbus.h>
#endif

#ifdef _WIN32
#include <wincred.h>
#include <windows.h>
#endif

namespace mote {

namespace {

bool validCredentialPart(const std::string& value) {
    if (value.empty() || value.size() > 1024) {
        return false;
    }
    for (const auto raw : value) {
        const auto character = static_cast<unsigned char>(raw);
        if (character < 0x20 || character == 0x7F) {
            return false;
        }
    }
    return true;
}

class PlatformCredentialStore final : public CredentialStore {
  public:
    __unsafe Outcome<void>
    store(const std::string& service, const std::string& account, std::string_view secret) override;
    __unsafe Outcome<std::optional<std::string>>
    load(const std::string& service, const std::string& account) override;
    __unsafe Outcome<void> erase(const std::string& service, const std::string& account) override;
};

}

std::unique_ptr<CredentialStore> createPlatformCredentialStore() {
    return std::make_unique<PlatformCredentialStore>();
}

#ifdef MOTE_HAVE_DBUS

namespace {

constexpr const char* kSecretService = "org.freedesktop.secrets";
constexpr const char* kSecretRoot = "/org/freedesktop/secrets";
constexpr const char* kSecretServiceInterface = "org.freedesktop.Secret.Service";
constexpr int kSecretTimeoutMs = 5000;

struct __unsafe ConnectionHandle {
    DBusConnection* connection = nullptr;

    ConnectionHandle() = default;
    ConnectionHandle(const ConnectionHandle&) = delete;
    ConnectionHandle& operator=(const ConnectionHandle&) = delete;
    ConnectionHandle(ConnectionHandle&&) = delete;
    ConnectionHandle& operator=(ConnectionHandle&&) = delete;

    __unsafe ~ConnectionHandle() {
        if (connection != nullptr) {
            dbus_connection_close(connection);
            dbus_connection_unref(connection);
        }
    }
};

struct __unsafe MessageHandle {
    DBusMessage* message = nullptr;

    MessageHandle() = default;
    MessageHandle(const MessageHandle&) = delete;
    MessageHandle& operator=(const MessageHandle&) = delete;
    MessageHandle(MessageHandle&&) = delete;
    MessageHandle& operator=(MessageHandle&&) = delete;

    __unsafe ~MessageHandle() {
        if (message != nullptr) {
            dbus_message_unref(message);
        }
    }
};

__unsafe bool connectSessionBus(ConnectionHandle& holder, std::string& errorText) {
    DBusError error;
    dbus_error_init(&error);
    DBusConnection* connection = dbus_bus_get_private(DBUS_BUS_SESSION, &error);
    if (connection == nullptr) {
        const std::string detail = error.message != nullptr ? error.message : "no session bus";
        dbus_error_free(&error);
        errorText = "credential service unavailable: " + detail;
        return false;
    }
    dbus_connection_set_exit_on_disconnect(connection, FALSE);
    holder.connection = connection;
    return true;
}

__unsafe bool sendBlockingCall(
    DBusConnection* connection,
    DBusMessage* request,
    MessageHandle& reply,
    std::string& errorText
) {
    DBusError error;
    dbus_error_init(&error);
    reply.message =
        dbus_connection_send_with_reply_and_block(connection, request, kSecretTimeoutMs, &error);
    if (reply.message == nullptr) {
        const std::string detail = error.message != nullptr ? error.message : "no reply";
        dbus_error_free(&error);
        errorText = "credential service unavailable: " + detail;
        return false;
    }
    return true;
}

__unsafe bool callMethod(
    DBusConnection* connection,
    const char* path,
    const char* interfaceName,
    const char* method,
    MessageHandle& reply,
    std::string& errorText
) {
    MessageHandle request;
    request.message = dbus_message_new_method_call(kSecretService, path, interfaceName, method);
    if (request.message == nullptr) {
        errorText = "credential service request failed";
        return false;
    }
    return sendBlockingCall(connection, request.message, reply, errorText);
}

__unsafe void
appendAttributes(void* parentRaw, const std::string& service, const std::string& account) {
    auto* parent = static_cast<DBusMessageIter*>(parentRaw);
    DBusMessageIter array;
    dbus_message_iter_open_container(parent, DBUS_TYPE_ARRAY, "{ss}", &array);
    const auto appendPair = [&array](const char* key, const std::string& value) {
        DBusMessageIter entry;
        dbus_message_iter_open_container(&array, DBUS_TYPE_DICT_ENTRY, nullptr, &entry);
        const char* keyPointer = key;
        const char* valuePointer = value.c_str();
        dbus_message_iter_append_basic(&entry, DBUS_TYPE_STRING, &keyPointer);
        dbus_message_iter_append_basic(&entry, DBUS_TYPE_STRING, &valuePointer);
        dbus_message_iter_close_container(&array, &entry);
    };
    appendPair("service", service);
    appendPair("account", account);
    dbus_message_iter_close_container(parent, &array);
}

__unsafe void appendEmptyParameters(void* parentRaw) {
    auto* parent = static_cast<DBusMessageIter*>(parentRaw);
    DBusMessageIter bytes;
    dbus_message_iter_open_container(parent, DBUS_TYPE_ARRAY, "y", &bytes);
    dbus_message_iter_close_container(parent, &bytes);
}

__unsafe bool
openSession(DBusConnection* connection, std::string& sessionPath, std::string& errorText) {
    MessageHandle request;
    request.message = dbus_message_new_method_call(
        kSecretService,
        kSecretRoot,
        kSecretServiceInterface,
        "OpenSession"
    );
    if (request.message == nullptr) {
        errorText = "credential service request failed";
        return false;
    }
    DBusMessageIter args;
    dbus_message_iter_init_append(request.message, &args);
    const char* algorithm = "plain";
    dbus_message_iter_append_basic(&args, DBUS_TYPE_STRING, &algorithm);
    DBusMessageIter input;
    dbus_message_iter_open_container(&args, DBUS_TYPE_VARIANT, "s", &input);
    const char* empty = "";
    dbus_message_iter_append_basic(&input, DBUS_TYPE_STRING, &empty);
    dbus_message_iter_close_container(&args, &input);

    MessageHandle reply;
    if (!sendBlockingCall(connection, request.message, reply, errorText)) {
        return false;
    }
    DBusMessageIter response;
    if (!dbus_message_iter_init(reply.message, &response) ||
        dbus_message_iter_get_arg_type(&response) != DBUS_TYPE_VARIANT) {
        errorText = "credential service returned an invalid session";
        return false;
    }
    if (!dbus_message_iter_next(&response) ||
        dbus_message_iter_get_arg_type(&response) != DBUS_TYPE_OBJECT_PATH) {
        errorText = "credential service returned an invalid session path";
        return false;
    }
    const char* path = nullptr;
    dbus_message_iter_get_basic(&response, &path);
    if (path == nullptr || path[0] == '\0') {
        errorText = "credential service returned an empty session path";
        return false;
    }
    sessionPath = path;
    return true;
}

__unsafe bool
defaultCollection(DBusConnection* connection, std::string& collectionPath, std::string& errorText) {
    MessageHandle request;
    request.message = dbus_message_new_method_call(
        kSecretService,
        kSecretRoot,
        kSecretServiceInterface,
        "ReadAlias"
    );
    if (request.message == nullptr) {
        errorText = "credential service request failed";
        return false;
    }
    DBusMessageIter args;
    dbus_message_iter_init_append(request.message, &args);
    const char* alias = "default";
    dbus_message_iter_append_basic(&args, DBUS_TYPE_STRING, &alias);

    MessageHandle reply;
    if (!sendBlockingCall(connection, request.message, reply, errorText)) {
        return false;
    }
    DBusMessageIter response;
    if (!dbus_message_iter_init(reply.message, &response) ||
        dbus_message_iter_get_arg_type(&response) != DBUS_TYPE_OBJECT_PATH) {
        errorText = "credential service returned an invalid collection";
        return false;
    }
    const char* path = nullptr;
    dbus_message_iter_get_basic(&response, &path);
    if (path == nullptr || path[0] == '\0' || std::string(path) == "/") {
        errorText = "no default credential collection is available";
        return false;
    }
    collectionPath = path;
    return true;
}

struct SecretItemPaths {
    std::vector<std::string> unlocked;
    std::vector<std::string> locked;
};

__unsafe void readObjectPathArray(void* arrayRaw, std::vector<std::string>& output) {
    auto* array = static_cast<DBusMessageIter*>(arrayRaw);
    if (dbus_message_iter_get_arg_type(array) != DBUS_TYPE_ARRAY) {
        return;
    }
    DBusMessageIter element;
    dbus_message_iter_recurse(array, &element);
    while (dbus_message_iter_get_arg_type(&element) == DBUS_TYPE_OBJECT_PATH) {
        const char* path = nullptr;
        dbus_message_iter_get_basic(&element, &path);
        if (path != nullptr) {
            output.emplace_back(path);
        }
        dbus_message_iter_next(&element);
    }
}

__unsafe bool getProperty(
    DBusConnection* connection,
    const std::string& path,
    const char* interfaceName,
    const char* propertyName,
    MessageHandle& reply,
    std::string& errorText
) {
    MessageHandle request;
    request.message = dbus_message_new_method_call(
        kSecretService,
        path.c_str(),
        "org.freedesktop.DBus.Properties",
        "Get"
    );
    if (request.message == nullptr) {
        errorText = "credential service request failed";
        return false;
    }
    DBusMessageIter args;
    dbus_message_iter_init_append(request.message, &args);
    const char* interfacePointer = interfaceName;
    const char* propertyPointer = propertyName;
    dbus_message_iter_append_basic(&args, DBUS_TYPE_STRING, &interfacePointer);
    dbus_message_iter_append_basic(&args, DBUS_TYPE_STRING, &propertyPointer);
    return sendBlockingCall(connection, request.message, reply, errorText);
}

__unsafe Outcome<std::optional<std::string>> secretByLabelDbus(const std::string& label) {
    ConnectionHandle connectionHolder;
    std::string errorText;
    if (!connectSessionBus(connectionHolder, errorText)) {
        return std::unexpected(Error{errorText});
    }
    DBusConnection* connection = connectionHolder.connection;
    std::string collectionPath;
    if (!defaultCollection(connection, collectionPath, errorText)) {
        return failure(errorText);
    }

    MessageHandle itemsReply;
    if (!getProperty(
            connection,
            collectionPath,
            "org.freedesktop.Secret.Collection",
            "Items",
            itemsReply,
            errorText
        )) {
        return failure(errorText);
    }
    DBusMessageIter response;
    if (!dbus_message_iter_init(itemsReply.message, &response) ||
        dbus_message_iter_get_arg_type(&response) != DBUS_TYPE_VARIANT) {
        return failure("credential service returned invalid collection items");
    }
    DBusMessageIter variant;
    dbus_message_iter_recurse(&response, &variant);
    std::vector<std::string> itemPaths;
    readObjectPathArray(&variant, itemPaths);

    std::string matchingPath;
    for (const auto& itemPath : itemPaths) {
        MessageHandle labelReply;
        if (!getProperty(
                connection,
                itemPath,
                "org.freedesktop.Secret.Item",
                "Label",
                labelReply,
                errorText
            )) {
            continue;
        }
        DBusMessageIter labelResponse;
        if (!dbus_message_iter_init(labelReply.message, &labelResponse) ||
            dbus_message_iter_get_arg_type(&labelResponse) != DBUS_TYPE_VARIANT) {
            continue;
        }
        DBusMessageIter labelVariant;
        dbus_message_iter_recurse(&labelResponse, &labelVariant);
        if (dbus_message_iter_get_arg_type(&labelVariant) != DBUS_TYPE_STRING) {
            continue;
        }
        const char* itemLabel = nullptr;
        dbus_message_iter_get_basic(&labelVariant, &itemLabel);
        if (itemLabel != nullptr && label == itemLabel) {
            matchingPath = itemPath;
            break;
        }
    }
    if (matchingPath.empty()) {
        return std::optional<std::string>();
    }

    std::string sessionPath;
    if (!openSession(connection, sessionPath, errorText)) {
        return failure(errorText);
    }
    MessageHandle request;
    request.message = dbus_message_new_method_call(
        kSecretService,
        matchingPath.c_str(),
        "org.freedesktop.Secret.Item",
        "GetSecret"
    );
    if (request.message == nullptr) {
        return failure("credential service request failed");
    }
    DBusMessageIter args;
    dbus_message_iter_init_append(request.message, &args);
    const char* sessionPointer = sessionPath.c_str();
    dbus_message_iter_append_basic(&args, DBUS_TYPE_OBJECT_PATH, &sessionPointer);
    MessageHandle reply;
    if (!sendBlockingCall(connection, request.message, reply, errorText)) {
        return failure(errorText);
    }
    DBusMessageIter secretResponse;
    if (!dbus_message_iter_init(reply.message, &secretResponse) ||
        dbus_message_iter_get_arg_type(&secretResponse) != DBUS_TYPE_STRUCT) {
        return failure("credential service returned an invalid secret");
    }
    DBusMessageIter secretStruct;
    dbus_message_iter_recurse(&secretResponse, &secretStruct);
    if (!dbus_message_iter_next(&secretStruct) || !dbus_message_iter_next(&secretStruct) ||
        dbus_message_iter_get_arg_type(&secretStruct) != DBUS_TYPE_ARRAY) {
        return failure("credential service returned an invalid secret");
    }
    DBusMessageIter byteArray;
    dbus_message_iter_recurse(&secretStruct, &byteArray);
    std::string secret;
    while (dbus_message_iter_get_arg_type(&byteArray) == DBUS_TYPE_BYTE) {
        unsigned char byte = 0;
        dbus_message_iter_get_basic(&byteArray, &byte);
        secret.push_back(static_cast<char>(byte));
        dbus_message_iter_next(&byteArray);
    }
    return std::optional<std::string>(std::move(secret));
}

__unsafe bool searchItems(
    DBusConnection* connection,
    const std::string& service,
    const std::string& account,
    SecretItemPaths& paths,
    std::string& errorText
) {
    MessageHandle request;
    request.message = dbus_message_new_method_call(
        kSecretService,
        kSecretRoot,
        kSecretServiceInterface,
        "SearchItems"
    );
    if (request.message == nullptr) {
        errorText = "credential service request failed";
        return false;
    }
    DBusMessageIter args;
    dbus_message_iter_init_append(request.message, &args);
    appendAttributes(&args, service, account);

    MessageHandle reply;
    if (!sendBlockingCall(connection, request.message, reply, errorText)) {
        return false;
    }
    DBusMessageIter response;
    if (!dbus_message_iter_init(reply.message, &response) ||
        dbus_message_iter_get_arg_type(&response) != DBUS_TYPE_ARRAY) {
        errorText = "credential service returned invalid search results";
        return false;
    }
    readObjectPathArray(&response, paths.unlocked);
    if (dbus_message_iter_next(&response)) {
        readObjectPathArray(&response, paths.locked);
    }
    return true;
}

}

__unsafe Outcome<void> PlatformCredentialStore::store(
    const std::string& service,
    const std::string& account,
    std::string_view secret
) {
    if (!validCredentialPart(service) || !validCredentialPart(account) || secret.empty() ||
        secret.size() > 65536) {
        return failure("invalid credential input");
    }

    ConnectionHandle connectionHolder;
    std::string errorText;
    if (!connectSessionBus(connectionHolder, errorText)) {
        return failure(errorText);
    }
    DBusConnection* connection = connectionHolder.connection;

    std::string sessionPath;
    if (!openSession(connection, sessionPath, errorText)) {
        return failure(errorText);
    }
    std::string collectionPath;
    if (!defaultCollection(connection, collectionPath, errorText)) {
        return failure(errorText);
    }

    MessageHandle request;
    request.message = dbus_message_new_method_call(
        kSecretService,
        collectionPath.c_str(),
        "org.freedesktop.Secret.Collection",
        "CreateItem"
    );
    if (request.message == nullptr) {
        return failure("credential service request failed");
    }
    DBusMessageIter args;
    dbus_message_iter_init_append(request.message, &args);

    DBusMessageIter properties;
    dbus_message_iter_open_container(&args, DBUS_TYPE_ARRAY, "{sv}", &properties);
    {
        DBusMessageIter entry;
        dbus_message_iter_open_container(&properties, DBUS_TYPE_DICT_ENTRY, nullptr, &entry);
        const char* labelKey = "org.freedesktop.Secret.Item.Label";
        dbus_message_iter_append_basic(&entry, DBUS_TYPE_STRING, &labelKey);
        DBusMessageIter variant;
        dbus_message_iter_open_container(&entry, DBUS_TYPE_VARIANT, "s", &variant);
        const char* labelValue = "Mote account credentials";
        dbus_message_iter_append_basic(&variant, DBUS_TYPE_STRING, &labelValue);
        dbus_message_iter_close_container(&entry, &variant);
        dbus_message_iter_close_container(&properties, &entry);
    }
    {
        DBusMessageIter entry;
        dbus_message_iter_open_container(&properties, DBUS_TYPE_DICT_ENTRY, nullptr, &entry);
        const char* attributesKey = "org.freedesktop.Secret.Item.Attributes";
        dbus_message_iter_append_basic(&entry, DBUS_TYPE_STRING, &attributesKey);
        DBusMessageIter variant;
        dbus_message_iter_open_container(&entry, DBUS_TYPE_VARIANT, "a{ss}", &variant);
        appendAttributes(&variant, service, account);
        dbus_message_iter_close_container(&entry, &variant);
        dbus_message_iter_close_container(&properties, &entry);
    }
    dbus_message_iter_close_container(&args, &properties);

    DBusMessageIter secretStruct;
    dbus_message_iter_open_container(&args, DBUS_TYPE_STRUCT, nullptr, &secretStruct);
    const char* sessionPointer = sessionPath.c_str();
    dbus_message_iter_append_basic(&secretStruct, DBUS_TYPE_OBJECT_PATH, &sessionPointer);
    appendEmptyParameters(&secretStruct);
    DBusMessageIter bytes;
    dbus_message_iter_open_container(&secretStruct, DBUS_TYPE_ARRAY, "y", &bytes);
    for (const auto raw : secret) {
        const auto byte = static_cast<unsigned char>(raw);
        dbus_message_iter_append_basic(&bytes, DBUS_TYPE_BYTE, &byte);
    }
    dbus_message_iter_close_container(&secretStruct, &bytes);
    const char* contentType = "text/plain";
    dbus_message_iter_append_basic(&secretStruct, DBUS_TYPE_STRING, &contentType);
    dbus_message_iter_close_container(&args, &secretStruct);

    const dbus_bool_t replace = TRUE;
    dbus_message_iter_append_basic(&args, DBUS_TYPE_BOOLEAN, &replace);

    MessageHandle reply;
    if (!sendBlockingCall(connection, request.message, reply, errorText)) {
        return failure(errorText);
    }
    DBusMessageIter response;
    if (!dbus_message_iter_init(reply.message, &response) ||
        dbus_message_iter_get_arg_type(&response) != DBUS_TYPE_OBJECT_PATH) {
        return failure("credential service returned an invalid item");
    }
    const char* itemPath = nullptr;
    dbus_message_iter_get_basic(&response, &itemPath);
    if (!dbus_message_iter_next(&response) ||
        dbus_message_iter_get_arg_type(&response) != DBUS_TYPE_OBJECT_PATH) {
        return failure("credential service returned an invalid prompt");
    }
    const char* promptPath = nullptr;
    dbus_message_iter_get_basic(&response, &promptPath);
    if (promptPath == nullptr || std::string(promptPath) != "/") {
        return failure("credential storage requires interactive unlock");
    }
    if (itemPath == nullptr || std::string(itemPath) == "/") {
        return failure("credential storage did not create an item");
    }
    return {};
}

__unsafe Outcome<std::optional<std::string>>
PlatformCredentialStore::load(const std::string& service, const std::string& account) {
    if (!validCredentialPart(service) || !validCredentialPart(account)) {
        return failure("invalid credential lookup");
    }

    ConnectionHandle connectionHolder;
    std::string errorText;
    if (!connectSessionBus(connectionHolder, errorText)) {
        return failure(errorText);
    }
    DBusConnection* connection = connectionHolder.connection;
    SecretItemPaths items;
    if (!searchItems(connection, service, account, items, errorText)) {
        return failure(errorText);
    }
    if (items.unlocked.empty()) {
        if (!items.locked.empty()) {
            return failure("credential storage is locked");
        }
        return std::optional<std::string>();
    }

    std::string sessionPath;
    if (!openSession(connection, sessionPath, errorText)) {
        return failure(errorText);
    }

    MessageHandle request;
    request.message = dbus_message_new_method_call(
        kSecretService,
        items.unlocked.front().c_str(),
        "org.freedesktop.Secret.Item",
        "GetSecret"
    );
    if (request.message == nullptr) {
        return failure("credential service request failed");
    }
    DBusMessageIter args;
    dbus_message_iter_init_append(request.message, &args);
    const char* sessionPointer = sessionPath.c_str();
    dbus_message_iter_append_basic(&args, DBUS_TYPE_OBJECT_PATH, &sessionPointer);

    MessageHandle reply;
    if (!sendBlockingCall(connection, request.message, reply, errorText)) {
        return failure(errorText);
    }
    DBusMessageIter response;
    if (!dbus_message_iter_init(reply.message, &response) ||
        dbus_message_iter_get_arg_type(&response) != DBUS_TYPE_STRUCT) {
        return failure("credential service returned an invalid secret");
    }
    DBusMessageIter secretStruct;
    dbus_message_iter_recurse(&response, &secretStruct);
    if (!dbus_message_iter_next(&secretStruct) || !dbus_message_iter_next(&secretStruct) ||
        dbus_message_iter_get_arg_type(&secretStruct) != DBUS_TYPE_ARRAY) {
        return failure("credential service returned an invalid secret");
    }
    DBusMessageIter byteArray;
    dbus_message_iter_recurse(&secretStruct, &byteArray);
    std::string secret;
    while (dbus_message_iter_get_arg_type(&byteArray) == DBUS_TYPE_BYTE) {
        unsigned char byte = 0;
        dbus_message_iter_get_basic(&byteArray, &byte);
        secret.push_back(static_cast<char>(byte));
        dbus_message_iter_next(&byteArray);
    }
    return std::optional<std::string>(std::move(secret));
}

__unsafe Outcome<void>
PlatformCredentialStore::erase(const std::string& service, const std::string& account) {
    if (!validCredentialPart(service) || !validCredentialPart(account)) {
        return failure("invalid credential lookup");
    }

    ConnectionHandle connectionHolder;
    std::string errorText;
    if (!connectSessionBus(connectionHolder, errorText)) {
        return failure(errorText);
    }
    DBusConnection* connection = connectionHolder.connection;
    SecretItemPaths items;
    if (!searchItems(connection, service, account, items, errorText)) {
        return failure(errorText);
    }
    if (!items.locked.empty()) {
        return failure("credential storage is locked");
    }
    for (const auto& path : items.unlocked) {
        MessageHandle reply;
        if (!callMethod(
                connection,
                path.c_str(),
                "org.freedesktop.Secret.Item",
                "Delete",
                reply,
                errorText
            )) {
            return failure(errorText);
        }
        DBusMessageIter response;
        if (!dbus_message_iter_init(reply.message, &response) ||
            dbus_message_iter_get_arg_type(&response) != DBUS_TYPE_OBJECT_PATH) {
            return failure("credential service returned an invalid prompt");
        }
        const char* promptPath = nullptr;
        dbus_message_iter_get_basic(&response, &promptPath);
        if (promptPath == nullptr || std::string(promptPath) != "/") {
            return failure("credential storage requires interactive unlock");
        }
    }
    return {};
}

__unsafe std::string readDbusString(DBusMessage* message) {
    DBusMessageIter iterator;
    if (!dbus_message_iter_init(message, &iterator) ||
        dbus_message_iter_get_arg_type(&iterator) != DBUS_TYPE_STRING) {
        return {};
    }
    const char* value = nullptr;
    dbus_message_iter_get_basic(&iterator, &value);
    return value != nullptr ? value : "";
}

__unsafe std::optional<int32_t> readDbusInt32(DBusMessage* message) {
    DBusMessageIter iterator;
    if (!dbus_message_iter_init(message, &iterator) ||
        dbus_message_iter_get_arg_type(&iterator) != DBUS_TYPE_INT32) {
        return std::nullopt;
    }
    dbus_int32_t value = 0;
    dbus_message_iter_get_basic(&iterator, &value);
    return static_cast<int32_t>(value);
}

__unsafe std::optional<std::string> readKWalletPassword(const std::string& keyName) {
    ConnectionHandle connectionHolder;
    std::string errorText;
    if (!connectSessionBus(connectionHolder, errorText)) {
        return std::nullopt;
    }
    DBusConnection* connection = connectionHolder.connection;
    static constexpr struct {
        const char* service;
        const char* path;
    } targets[] = {
        {"org.kde.kwalletd6", "/modules/kwalletd6"},
        {"org.kde.kwalletd5", "/modules/kwalletd5"},
        {"org.kde.kwalletd", "/modules/kwalletd"},
    };
    for (const auto& target : targets) {
        MessageHandle networkRequest;
        networkRequest.message = dbus_message_new_method_call(
            target.service,
            target.path,
            "org.kde.KWallet",
            "networkWallet"
        );
        if (networkRequest.message == nullptr) {
            continue;
        }
        MessageHandle networkReply;
        if (!sendBlockingCall(connection, networkRequest.message, networkReply, errorText)) {
            continue;
        }
        const auto wallet = readDbusString(networkReply.message);
        if (wallet.empty()) {
            continue;
        }

        MessageHandle openRequest;
        openRequest.message =
            dbus_message_new_method_call(target.service, target.path, "org.kde.KWallet", "open");
        if (openRequest.message == nullptr) {
            continue;
        }
        DBusMessageIter args;
        dbus_message_iter_init_append(openRequest.message, &args);
        const char* walletPointer = wallet.c_str();
        const dbus_int64_t windowId = 0;
        const char* appId = "mote";
        dbus_message_iter_append_basic(&args, DBUS_TYPE_STRING, &walletPointer);
        dbus_message_iter_append_basic(&args, DBUS_TYPE_INT64, &windowId);
        dbus_message_iter_append_basic(&args, DBUS_TYPE_STRING, &appId);
        MessageHandle openReply;
        if (!sendBlockingCall(connection, openRequest.message, openReply, errorText)) {
            continue;
        }
        const auto handle = readDbusInt32(openReply.message);
        if (!handle.has_value()) {
            continue;
        }

        const std::string folder = keyName + " Keys";
        const std::string key = keyName + " Safe Storage";
        MessageHandle readRequest;
        readRequest.message = dbus_message_new_method_call(
            target.service,
            target.path,
            "org.kde.KWallet",
            "readPassword"
        );
        if (readRequest.message == nullptr) {
            continue;
        }
        DBusMessageIter readArgs;
        dbus_message_iter_init_append(readRequest.message, &readArgs);
        const dbus_int32_t walletHandle = *handle;
        const char* folderPointer = folder.c_str();
        const char* keyPointer = key.c_str();
        dbus_message_iter_append_basic(&readArgs, DBUS_TYPE_INT32, &walletHandle);
        dbus_message_iter_append_basic(&readArgs, DBUS_TYPE_STRING, &folderPointer);
        dbus_message_iter_append_basic(&readArgs, DBUS_TYPE_STRING, &keyPointer);
        dbus_message_iter_append_basic(&readArgs, DBUS_TYPE_STRING, &appId);
        MessageHandle readReply;
        if (!sendBlockingCall(connection, readRequest.message, readReply, errorText)) {
            continue;
        }
        const auto password = readDbusString(readReply.message);

        MessageHandle closeRequest;
        closeRequest.message =
            dbus_message_new_method_call(target.service, target.path, "org.kde.KWallet", "close");
        if (closeRequest.message != nullptr) {
            DBusMessageIter closeArgs;
            dbus_message_iter_init_append(closeRequest.message, &closeArgs);
            const dbus_bool_t force = FALSE;
            dbus_message_iter_append_basic(&closeArgs, DBUS_TYPE_STRING, &walletPointer);
            dbus_message_iter_append_basic(&closeArgs, DBUS_TYPE_BOOLEAN, &force);
            MessageHandle closeReply;
            std::string closeError;
            (void)sendBlockingCall(connection, closeRequest.message, closeReply, closeError);
        }
        if (!password.empty()) {
            return password;
        }
    }
    return std::nullopt;
}

__unsafe std::vector<std::string> loadBrowserKeyringPasswordsDbus(const std::string& keyName) {
    std::vector<std::string> passwords;
    const auto label = keyName + " Safe Storage";
    auto libsecret = secretByLabelDbus(label);
    if (libsecret.has_value() && libsecret->has_value() && !(*libsecret)->empty()) {
        passwords.push_back(**libsecret);
    }
    const auto wallet = readKWalletPassword(keyName);
    if (wallet.has_value() && !wallet->empty()) {
        passwords.push_back(*wallet);
    }
    return passwords;
}

std::vector<std::string> loadBrowserKeyringPasswords(const std::string& keyName) {
    if (keyName.empty() || keyName.size() > 64) {
        return {};
    }
    return loadBrowserKeyringPasswordsDbus(keyName);
}

#elif defined(_WIN32)

namespace {

std::wstring utf16FromUtf8(const std::string& value) {
    if (value.empty()) {
        return {};
    }
    const int length =
        MultiByteToWideChar(CP_UTF8, 0, value.c_str(), static_cast<int>(value.size()), nullptr, 0);
    if (length <= 0) {
        return {};
    }
    std::wstring result(static_cast<size_t>(length), L'\0');
    MultiByteToWideChar(
        CP_UTF8,
        0,
        value.c_str(),
        static_cast<int>(value.size()),
        result.data(),
        length
    );
    return result;
}

std::wstring credentialTarget(const std::string& service, const std::string& account) {
    return L"Mote/" + utf16FromUtf8(service) + L"/" + utf16FromUtf8(account);
}

}

__unsafe Outcome<void> PlatformCredentialStore::store(
    const std::string& service,
    const std::string& account,
    std::string_view secret
) {
    if (!validCredentialPart(service) || !validCredentialPart(account) || secret.empty() ||
        secret.size() > 65536) {
        return failure("invalid credential input");
    }
    const auto target = credentialTarget(service, account);
    if (target.empty()) {
        return failure("invalid credential target");
    }
    CREDENTIALW credential{};
    credential.Type = CRED_TYPE_GENERIC;
    credential.TargetName = const_cast<wchar_t*>(target.c_str());
    credential.CredentialBlobSize = static_cast<DWORD>(secret.size());
    credential.CredentialBlob = reinterpret_cast<LPBYTE>(const_cast<char*>(secret.data()));
    credential.Persist = CRED_PERSIST_LOCAL_MACHINE;
    if (!CredWriteW(&credential, 0)) {
        return failure("system credential storage rejected the credential");
    }
    return {};
}

__unsafe Outcome<std::optional<std::string>>
PlatformCredentialStore::load(const std::string& service, const std::string& account) {
    if (!validCredentialPart(service) || !validCredentialPart(account)) {
        return failure("invalid credential lookup");
    }
    const auto target = credentialTarget(service, account);
    PCREDENTIALW credential = nullptr;
    if (!CredReadW(target.c_str(), CRED_TYPE_GENERIC, 0, &credential)) {
        const auto error = GetLastError();
        if (error == ERROR_NOT_FOUND) {
            return std::optional<std::string>();
        }
        return failure("system credential storage is unavailable");
    }
    std::string result(
        reinterpret_cast<const char*>(credential->CredentialBlob),
        credential->CredentialBlobSize
    );
    SecureZeroMemory(credential->CredentialBlob, credential->CredentialBlobSize);
    CredFree(credential);
    return std::optional<std::string>(std::move(result));
}

__unsafe Outcome<void>
PlatformCredentialStore::erase(const std::string& service, const std::string& account) {
    if (!validCredentialPart(service) || !validCredentialPart(account)) {
        return failure("invalid credential lookup");
    }
    const auto target = credentialTarget(service, account);
    if (!CredDeleteW(target.c_str(), CRED_TYPE_GENERIC, 0)) {
        const auto error = GetLastError();
        if (error != ERROR_NOT_FOUND) {
            return failure("system credential storage is unavailable");
        }
    }
    return {};
}

__unsafe std::vector<std::string> loadBrowserKeyringPasswords(const std::string&) {
    return {};
}

#else

__unsafe std::vector<std::string> loadBrowserKeyringPasswords(const std::string&) {
    return {};
}

__unsafe Outcome<void>
PlatformCredentialStore::store(const std::string&, const std::string&, std::string_view) {
    return failure("system credential storage is not available on this platform");
}

__unsafe Outcome<std::optional<std::string>>
PlatformCredentialStore::load(const std::string&, const std::string&) {
    return failure("system credential storage is not available on this platform");
}

__unsafe Outcome<void> PlatformCredentialStore::erase(const std::string&, const std::string&) {
    return failure("system credential storage is not available on this platform");
}

#endif

}
