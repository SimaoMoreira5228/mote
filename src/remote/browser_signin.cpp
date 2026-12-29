#include "remote/browser_signin.hpp"

#include "core/bytes.hpp"
#include "core/environment.hpp"
#include "core/file_stream.hpp"
#include "core/path.hpp"
#include "remote/credentials.hpp"
#include "remote/json.hpp"

#include <mbedtls/aes.h>
#include <mbedtls/md.h>
#include <mbedtls/pkcs5.h>
#include <mbedtls/sha256.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

#ifndef _WIN32
#include <fcntl.h>
#include <sqlite3.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

namespace mote {

namespace {

#ifndef _WIN32

constexpr std::string_view kYoutubeDomain = "youtube.com";

struct BrowserCookie {
    std::string domain;
    std::string name;
    std::string value;
};

struct ChromiumCookieRow {
    std::string host;
    std::string name;
    std::string value;
    std::vector<uint8_t> encrypted;
};

struct ChromiumCookieDatabase {
    bool hashPrefix = false;
    std::vector<ChromiumCookieRow> rows;
};

struct FirefoxCookieRow {
    std::string host;
    std::string name;
    std::string value;
    int64_t expiry = 0;
};

bool cookieSentToMusic(const std::string& host, std::string_view domain) {
    const auto normalized = host.rfind('.', 0) == 0 ? host.substr(1) : host;
    if (domain == kYoutubeDomain) {
        return normalized == "youtube.com" || normalized == "music.youtube.com";
    }
    return normalized == domain;
}

bool headerSafe(const std::string& value) {
    if (value.empty()) {
        return false;
    }
    for (const auto raw : value) {
        const auto character = static_cast<unsigned char>(raw);
        if (character < 0x20 || character >= 0x7F || character == ';' || character == ',') {
            return false;
        }
    }
    return true;
}

bool hasCookie(const std::string& header, std::string_view name) {
    size_t offset = 0;
    while (offset < header.size()) {
        const auto end = header.find(';', offset);
        auto entry = header.substr(offset, end == std::string::npos ? end : end - offset);
        while (!entry.empty() && (entry.front() == ' ' || entry.front() == '\t')) {
            entry.erase(0, 1);
        }
        if (entry.size() > name.size() && entry.compare(0, name.size(), name) == 0 &&
            entry[name.size()] == '=') {
            return true;
        }
        if (end == std::string::npos) {
            break;
        }
        offset = end + 1;
    }
    return false;
}

std::string buildCookieHeader(const std::vector<BrowserCookie>& cookies, std::string_view domain) {
    std::vector<BrowserCookie> ordered;
    for (const auto& cookie : cookies) {
        if (!cookieSentToMusic(cookie.domain, domain) || !headerSafe(cookie.name) ||
            !headerSafe(cookie.value)) {
            continue;
        }
        bool found = false;
        for (size_t index = 0; index < ordered.size(); ++index) {
            if (ordered[index].name == cookie.name) {
                if (cookie.domain == ".youtube.com" && ordered[index].domain != ".youtube.com") {
                    ordered[index] = cookie;
                }
                found = true;
                break;
            }
        }
        if (!found) {
            ordered.push_back(cookie);
        }
    }
    std::string header;
    for (const auto& cookie : ordered) {
        if (!header.empty()) {
            header += "; ";
        }
        header += cookie.name;
        header += '=';
        header += cookie.value;
    }
    if (!hasCookie(header, "SID") ||
        (!hasCookie(header, "SAPISID") && !hasCookie(header, "__Secure-3PAPISID"))) {
        return {};
    }
    return header;
}

__unsafe uint64_t currentProcessId() {
    return static_cast<uint64_t>(::getpid());
}

__unsafe void setPrivatePermissions(const std::filesystem::path& path, unsigned int mode) {
    ::chmod(path.c_str(), static_cast<mode_t>(mode));
}

std::filesystem::path runtimeBaseDir() {
    if (const auto runtime = environmentValue("XDG_RUNTIME_DIR");
        runtime.has_value() && !runtime->empty()) {
        return pathFromUtf8(*runtime);
    }
    return std::filesystem::temp_directory_path();
}

std::filesystem::path createScratchDirectory(std::string_view prefix) {
    static std::atomic<uint64_t> counter{0};
    const auto base = runtimeBaseDir();
    const auto path = base /
        pathFromUtf8(std::string(prefix) + "-" + std::to_string(currentProcessId()) + "-" +
                     std::to_string(counter.fetch_add(1, std::memory_order_relaxed)));
    std::error_code error;
    std::filesystem::remove_all(path, error);
    std::filesystem::create_directories(path, error);
    setPrivatePermissions(path, 0700);
    return path;
}

bool copySqliteSnapshot(
    const std::filesystem::path& source,
    const std::filesystem::path& destination
) {
    std::error_code error;
    std::filesystem::copy_file(
        source,
        destination,
        std::filesystem::copy_options::overwrite_existing,
        error
    );
    if (error) {
        return false;
    }
    setPrivatePermissions(destination, 0600);
    static constexpr std::array<std::string_view, 2> kSuffixes = {"-wal", "-journal"};
    for (const auto suffix : kSuffixes) {
        const auto from = pathFromUtf8(utf8FromPath(source) + std::string(suffix));
        if (!std::filesystem::is_regular_file(from)) {
            continue;
        }
        const auto to = pathFromUtf8(utf8FromPath(destination) + std::string(suffix));
        std::filesystem::copy_file(
            from,
            to,
            std::filesystem::copy_options::overwrite_existing,
            error
        );
        if (error) {
            return false;
        }
        setPrivatePermissions(to, 0600);
    }
    return true;
}

std::string keyringNameForPath(const std::filesystem::path& path) {
    const auto text = utf8FromPath(path);
    if (text.find("Brave") != std::string::npos) {
        return "Brave";
    }
    if (text.find("vivaldi") != std::string::npos) {
        return "Chrome";
    }
    if (text.find("google-chrome") != std::string::npos) {
        return "Chrome";
    }
    if (text.find("microsoft-edge") != std::string::npos ||
        text.find("chromium") != std::string::npos) {
        return "Chromium";
    }
    return "Chrome";
}

// mbedTLS is an external C library boundary not annotated for Safe C++.
__unsafe bool deriveChromiumKey(std::string_view password, std::array<unsigned char, 16>& key) {
    return mbedtls_pkcs5_pbkdf2_hmac_ext(
               MBEDTLS_MD_SHA1,
               reinterpret_cast<const unsigned char*>(password.data()),
               password.size(),
               reinterpret_cast<const unsigned char*>("saltysalt"),
               9,
               1,
               16,
               key.data()
           ) == 0;
}

// mbedTLS is an external C library boundary not annotated for Safe C++.
__unsafe bool tryDecryptChromiumCookie(
    const std::string& host,
    const std::vector<uint8_t>& encrypted,
    const std::array<unsigned char, 16>& key,
    bool hashPrefix,
    std::string& value
) {
    if (encrypted.size() < 3) {
        return false;
    }
    const size_t cipherLength = encrypted.size() - 3;
    if (cipherLength == 0 || cipherLength % 16 != 0) {
        return false;
    }

    std::vector<unsigned char> plain(cipherLength);
    std::array<unsigned char, 16> iv{};
    iv.fill(' ');
    mbedtls_aes_context aes;
    mbedtls_aes_init(&aes);
    const int keyResult = mbedtls_aes_setkey_dec(&aes, key.data(), 128);
    const int decryptResult = keyResult == 0 ? mbedtls_aes_crypt_cbc(
                                                   &aes,
                                                   MBEDTLS_AES_DECRYPT,
                                                   cipherLength,
                                                   iv.data(),
                                                   encrypted.data() + 3,
                                                   plain.data()
                                               )
                                             : keyResult;
    mbedtls_aes_free(&aes);
    if (decryptResult != 0) {
        return false;
    }

    const unsigned char padding = plain.back();
    if (padding == 0 || padding > 16 || padding > plain.size()) {
        return false;
    }
    for (size_t index = plain.size() - padding; index < plain.size(); ++index) {
        if (plain[index] != padding) {
            return false;
        }
    }
    const size_t bodyLength = plain.size() - padding;
    size_t start = 0;
    if (hashPrefix) {
        if (bodyLength < 32) {
            return false;
        }
        unsigned char hostDigest[32] = {};
        if (mbedtls_sha256(
                reinterpret_cast<const unsigned char*>(host.data()),
                host.size(),
                hostDigest,
                0
            ) != 0 ||
            std::memcmp(hostDigest, plain.data(), 32) != 0) {
            return false;
        }
        start = 32;
    }
    const auto* text = reinterpret_cast<const char*>(plain.data() + start);
    const size_t length = bodyLength - start;
    for (size_t index = 0; index < length; ++index) {
        const auto character = static_cast<unsigned char>(text[index]);
        if (character < 0x20 || character >= 0x7F) {
            return false;
        }
    }
    value.assign(text, length);
    return true;
}

bool decryptChromiumCookie(
    const std::string& host,
    const std::vector<uint8_t>& encrypted,
    const std::array<unsigned char, 16>& peanutKey,
    const std::array<unsigned char, 16>& emptyKey,
    const std::vector<std::array<unsigned char, 16>>& keyringKeys,
    bool hashPrefix,
    std::string& value
) {
    if (encrypted.size() < 3 || encrypted[0] != 'v' || encrypted[1] != '1') {
        return false;
    }
    const bool isV11 = encrypted[2] == '1';
    if (!isV11 && encrypted[2] != '0') {
        return false;
    }
    if (isV11) {
        for (const auto& key : keyringKeys) {
            if (tryDecryptChromiumCookie(host, encrypted, key, hashPrefix, value)) {
                return true;
            }
        }
        return tryDecryptChromiumCookie(host, encrypted, emptyKey, hashPrefix, value);
    }
    if (tryDecryptChromiumCookie(host, encrypted, peanutKey, hashPrefix, value)) {
        return true;
    }
    return tryDecryptChromiumCookie(host, encrypted, emptyKey, hashPrefix, value);
}

// SQLite is an external C library boundary not annotated for Safe C++.
__unsafe ChromiumCookieDatabase readChromiumCookieDatabase(const std::filesystem::path& snapshot) {
    ChromiumCookieDatabase result;
    const auto snapshotText = snapshot.string();
    sqlite3* database = nullptr;
    if (sqlite3_open_v2(snapshotText.c_str(), &database, SQLITE_OPEN_READWRITE, nullptr) !=
        SQLITE_OK) {
        if (database != nullptr) {
            sqlite3_close(database);
        }
        return result;
    }

    int metaVersion = 24;
    sqlite3_stmt* meta = nullptr;
    if (sqlite3_prepare_v2(
            database,
            "SELECT value FROM meta WHERE key = 'version';",
            -1,
            &meta,
            nullptr
        ) == SQLITE_OK) {
        if (sqlite3_step(meta) == SQLITE_ROW) {
            const int version = sqlite3_column_int(meta, 0);
            if (version > 0) {
                metaVersion = version;
            }
        }
        sqlite3_finalize(meta);
    }
    result.hashPrefix = metaVersion >= 24;

    sqlite3_stmt* statement = nullptr;
    const char* sql = "SELECT host_key, name, value, encrypted_value FROM cookies;";
    if (sqlite3_prepare_v2(database, sql, -1, &statement, nullptr) == SQLITE_OK) {
        while (sqlite3_step(statement) == SQLITE_ROW) {
            const auto* hostText = sqlite3_column_text(statement, 0);
            const auto* nameText = sqlite3_column_text(statement, 1);
            const auto* valueText = sqlite3_column_text(statement, 2);
            const auto* encryptedBytes =
                static_cast<const uint8_t*>(sqlite3_column_blob(statement, 3));
            const int encryptedSize = sqlite3_column_bytes(statement, 3);
            if (hostText == nullptr || nameText == nullptr) {
                continue;
            }
            ChromiumCookieRow row;
            row.host = reinterpret_cast<const char*>(hostText);
            row.name = reinterpret_cast<const char*>(nameText);
            if (encryptedBytes != nullptr && encryptedSize > 0) {
                row.encrypted.assign(encryptedBytes, encryptedBytes + encryptedSize);
            } else if (valueText != nullptr) {
                row.value = reinterpret_cast<const char*>(valueText);
            }
            result.rows.push_back(std::move(row));
        }
        sqlite3_finalize(statement);
    }
    sqlite3_close(database);
    return result;
}

Outcome<std::vector<BrowserCookie>>
readChromiumCookies(const std::filesystem::path& root, std::string_view domain) {
    std::filesystem::path source;
    const std::array<std::filesystem::path, 4> candidates = {
        root / "Default" / "Network" / "Cookies",
        root / "Default" / "Cookies",
        root / "Network" / "Cookies",
        root / "Cookies",
    };
    for (const auto& candidate : candidates) {
        if (std::filesystem::is_regular_file(candidate)) {
            source = candidate;
            break;
        }
    }
    if (source.empty()) {
        return std::vector<BrowserCookie>();
    }

    const auto scratch = createScratchDirectory("mote-cookies");
    struct Cleanup {
        std::filesystem::path path;
        ~Cleanup() {
            std::error_code error;
            std::filesystem::remove_all(path, error);
        }
    } cleanup{scratch};
    const auto snapshot = scratch / "Cookies.sqlite";
    if (!copySqliteSnapshot(source, snapshot)) {
        return std::vector<BrowserCookie>();
    }

    std::array<unsigned char, 16> peanutKey{};
    std::array<unsigned char, 16> emptyKey{};
    if (!deriveChromiumKey("peanuts", peanutKey) || !deriveChromiumKey("", emptyKey)) {
        return failure("failed to derive cookie decryption key");
    }
    std::vector<std::array<unsigned char, 16>> keyringKeys;
    auto passwords = loadBrowserKeyringPasswords(keyringNameForPath(root));
    for (auto& password : passwords) {
        if (!password.empty()) {
            std::array<unsigned char, 16> derived{};
            if (deriveChromiumKey(password, derived)) {
                keyringKeys.push_back(derived);
            }
            std::fill(password.begin(), password.end(), '\0');
        }
    }
    passwords.clear();

    const auto database = readChromiumCookieDatabase(snapshot);
    std::vector<BrowserCookie> cookies;
    for (const auto& row : database.rows) {
        if (!cookieSentToMusic(row.host, domain)) {
            continue;
        }
        BrowserCookie cookie;
        cookie.domain = row.host;
        cookie.name = row.name;
        if (!row.encrypted.empty()) {
            if (!decryptChromiumCookie(
                    row.host,
                    row.encrypted,
                    peanutKey,
                    emptyKey,
                    keyringKeys,
                    database.hashPrefix,
                    cookie.value
                )) {
                continue;
            }
        } else {
            cookie.value = row.value;
        }
        if (cookie.value.empty()) {
            continue;
        }
        cookies.push_back(std::move(cookie));
    }
    return cookies;
}

// SQLite is an external C library boundary not annotated for Safe C++.
__unsafe std::vector<FirefoxCookieRow>
readFirefoxCookieDatabase(const std::filesystem::path& snapshot) {
    std::vector<FirefoxCookieRow> rows;
    const auto snapshotText = snapshot.string();
    sqlite3* database = nullptr;
    if (sqlite3_open_v2(snapshotText.c_str(), &database, SQLITE_OPEN_READWRITE, nullptr) !=
        SQLITE_OK) {
        if (database != nullptr) {
            sqlite3_close(database);
        }
        return rows;
    }
    sqlite3_stmt* statement = nullptr;
    const char* sql =
        "SELECT host, name, value, expiry FROM moz_cookies WHERE originAttributes = '';";
    if (sqlite3_prepare_v2(database, sql, -1, &statement, nullptr) == SQLITE_OK) {
        while (sqlite3_step(statement) == SQLITE_ROW) {
            const auto* hostText = sqlite3_column_text(statement, 0);
            const auto* nameText = sqlite3_column_text(statement, 1);
            const auto* valueText = sqlite3_column_text(statement, 2);
            const auto expiry = sqlite3_column_int64(statement, 3);
            if (hostText == nullptr || nameText == nullptr || valueText == nullptr) {
                continue;
            }
            FirefoxCookieRow row;
            row.host = reinterpret_cast<const char*>(hostText);
            row.name = reinterpret_cast<const char*>(nameText);
            row.value = reinterpret_cast<const char*>(valueText);
            row.expiry = expiry;
            rows.push_back(std::move(row));
        }
        sqlite3_finalize(statement);
    }
    sqlite3_close(database);
    return rows;
}

Outcome<std::vector<BrowserCookie>>
readFirefoxCookies(const std::filesystem::path& profile, std::string_view domain) {
    std::filesystem::path source = profile / "cookies.sqlite";
    if (!std::filesystem::is_regular_file(source)) {
        std::error_code error;
        const std::filesystem::directory_iterator iterator(profile, error);
        if (!error) {
            for (const auto& entry : iterator) {
                if (entry.is_directory()) {
                    const auto candidate = entry.path() / "cookies.sqlite";
                    if (std::filesystem::is_regular_file(candidate)) {
                        source = candidate;
                        break;
                    }
                }
            }
        }
    }
    if (!std::filesystem::is_regular_file(source)) {
        return std::vector<BrowserCookie>();
    }

    const auto scratch = createScratchDirectory("mote-cookies");
    struct Cleanup {
        std::filesystem::path path;
        ~Cleanup() {
            std::error_code error;
            std::filesystem::remove_all(path, error);
        }
    } cleanup{scratch};
    const auto snapshot = scratch / "cookies.sqlite";
    if (!copySqliteSnapshot(source, snapshot)) {
        return std::vector<BrowserCookie>();
    }

    const auto now = std::chrono::duration_cast<std::chrono::seconds>(
                         std::chrono::system_clock::now().time_since_epoch()
    )
                         .count();
    const auto rows = readFirefoxCookieDatabase(snapshot);
    std::vector<BrowserCookie> cookies;
    for (const auto& row : rows) {
        if (!cookieSentToMusic(row.host, domain)) {
            continue;
        }
        int64_t normalizedExpiry = row.expiry;
        if (normalizedExpiry > 100000000000LL) {
            normalizedExpiry /= 1000;
        }
        if (normalizedExpiry != 0 && normalizedExpiry <= now) {
            continue;
        }
        BrowserCookie cookie;
        cookie.domain = row.host;
        cookie.name = row.name;
        cookie.value = row.value;
        cookies.push_back(std::move(cookie));
    }
    return cookies;
}

void collectChromiumProfiles(
    const std::filesystem::path& root,
    const std::string& browser,
    std::vector<BrowserProfile>& output
) {
    const auto localState = root / "Local State";
    if (!std::filesystem::is_regular_file(localState)) {
        return;
    }
    auto streamResult = FileStream::openRead(utf8FromPath(localState));
    if (!streamResult.has_value()) {
        return;
    }
    auto stream = std::move(*streamResult);
    if (stream.size() == 0 || stream.size() > 4 * 1024 * 1024) {
        return;
    }
    auto dataResult = stream.readSpan(0, static_cast<size_t>(stream.size()));
    if (!dataResult.has_value()) {
        return;
    }
    const auto text = bytesToText(*dataResult);
    auto document = JsonDocument::parse(text);
    if (!document.valid()) {
        return;
    }
    const auto rootValue = document.root();
    const auto profile = rootValue.member("profile");
    const auto cache = profile.member("info_cache");
    if (!cache.isObject()) {
        return;
    }

    std::vector<std::string> orderedKeys;
    const auto order = profile.member("profiles_order");
    if (order.isArray()) {
        for (size_t index = 0; index < order.arraySize(); ++index) {
            const auto item = order.arrayAt(index);
            if (item.isString()) {
                orderedKeys.push_back(item.stringValue());
            }
        }
    }
    JsonMembers members = cache.members();
    JsonValue keyValue;
    JsonValue value;
    while (members.nextMember(keyValue, value)) {
        if (!keyValue.isString()) {
            continue;
        }
        const auto cacheKey = keyValue.stringValue();
        bool present = false;
        for (const auto& existing : orderedKeys) {
            if (existing == cacheKey) {
                present = true;
                break;
            }
        }
        if (!present) {
            orderedKeys.push_back(cacheKey);
        }
    }

    for (const auto& cacheKey : orderedKeys) {
        const auto info = cache.member(cacheKey);
        if (!info.isObject()) {
            continue;
        }
        const auto directory = root / pathFromUtf8(cacheKey);
        if (!std::filesystem::is_regular_file(directory / "Network" / "Cookies") &&
            !std::filesystem::is_regular_file(directory / "Cookies")) {
            continue;
        }
        BrowserProfile result;
        result.id = "chromium:" + utf8FromPath(directory);
        result.browser = browser;
        const auto nameValue = info.member("name");
        result.name = nameValue.isString() ? nameValue.stringValue() : cacheKey;
        const auto accountValue = info.member("user_name");
        if (accountValue.isString()) {
            result.account = accountValue.stringValue();
        }
        output.push_back(std::move(result));
    }
}

void collectGeckoProfiles(
    const std::filesystem::path& root,
    const std::string& browser,
    std::vector<BrowserProfile>& output
) {
    const auto ini = root / "profiles.ini";
    if (!std::filesystem::is_regular_file(ini)) {
        return;
    }
    auto streamResult = FileStream::openRead(utf8FromPath(ini));
    if (!streamResult.has_value()) {
        return;
    }
    auto stream = std::move(*streamResult);
    auto dataResult = stream.readSpan(0, static_cast<size_t>(stream.size()));
    if (!dataResult.has_value()) {
        return;
    }
    const auto content = bytesToText(*dataResult);
    struct Section {
        std::string name;
        std::string path;
        bool relative = true;
        bool isDefault = false;
        bool active = false;
    };
    std::vector<Section> sections;
    Section current;
    size_t offset = 0;
    while (offset <= content.size()) {
        const auto lineEnd = content.find('\n', offset);
        const auto endIndex = lineEnd == std::string::npos ? content.size() : lineEnd;
        std::string line = content.substr(offset, endIndex - offset);
        while (!line.empty() && (line.back() == '\r' || line.back() == '\n')) {
            line.pop_back();
        }
        if (!line.empty() && line.front() == '[') {
            if (current.active) {
                sections.push_back(current);
            }
            current = Section{};
            current.active = line.rfind("[Profile", 0) == 0;
        } else if (current.active) {
            const auto equal = line.find('=');
            if (equal != std::string::npos) {
                const auto key = line.substr(0, equal);
                const auto value = line.substr(equal + 1);
                if (key == "Name") {
                    current.name = value;
                } else if (key == "Path") {
                    current.path = value;
                } else if (key == "IsRelative") {
                    current.relative = value != "0";
                } else if (key == "Default") {
                    current.isDefault = value == "1";
                }
            }
        }
        if (lineEnd == std::string::npos) {
            break;
        }
        offset = endIndex + 1;
    }
    if (current.active) {
        sections.push_back(current);
    }
    std::sort(sections.begin(), sections.end(), [](const Section& left, const Section& right) {
        return left.isDefault && !right.isDefault;
    });
    for (const auto& section : sections) {
        if (section.path.empty()) {
            continue;
        }
        const auto directory =
            section.relative ? root / pathFromUtf8(section.path) : pathFromUtf8(section.path);
        if (!std::filesystem::is_regular_file(directory / "cookies.sqlite")) {
            continue;
        }
        BrowserProfile result;
        result.id = "gecko:" + utf8FromPath(directory);
        result.browser = browser;
        result.name = section.name.empty() ? section.path : section.name;
        output.push_back(std::move(result));
    }
}

#endif

}

std::vector<BrowserProfile> listBrowserProfiles() {
#ifndef _WIN32
    std::vector<BrowserProfile> profiles;
    const auto home = environmentValue("HOME");
    if (!home.has_value() || home->empty()) {
        return profiles;
    }
    const auto homePath = pathFromUtf8(*home);
    static constexpr std::array<std::pair<std::string_view, std::string_view>, 7> kChromiumRoots = {
        {
            {std::string_view(".config/BraveSoftware/Brave-Browser"), std::string_view("Brave")},
            {std::string_view(".config/google-chrome"), std::string_view("Chrome")},
            {std::string_view(".config/chromium"), std::string_view("Chromium")},
            {std::string_view(".config/microsoft-edge"), std::string_view("Edge")},
            {std::string_view(".config/vivaldi"), std::string_view("Vivaldi")},
            {std::string_view(".var/app/com.brave.Browser/config/BraveSoftware/Brave-Browser"),
             std::string_view("Brave")},
            {std::string_view(".var/app/org.chromium.Chromium/config/chromium"),
             std::string_view("Chromium")},
        },
    };
    for (const auto& root : kChromiumRoots) {
        collectChromiumProfiles(
            homePath / pathFromUtf8(root.first),
            std::string(root.second),
            profiles
        );
    }
    static constexpr std::array<std::pair<std::string_view, std::string_view>, 5> kGeckoRoots = {
        {
            {std::string_view(".mozilla/firefox"), std::string_view("Firefox")},
            {std::string_view(".librewolf"), std::string_view("LibreWolf")},
            {std::string_view(".zen"), std::string_view("Zen")},
            {std::string_view(".floorp"), std::string_view("Floorp")},
            {std::string_view(".var/app/org.mozilla.firefox/.mozilla/firefox"),
             std::string_view("Firefox")},
        },
    };
    for (const auto& root : kGeckoRoots) {
        collectGeckoProfiles(
            homePath / pathFromUtf8(root.first),
            std::string(root.second),
            profiles
        );
    }
    return profiles;
#else
    return {};
#endif
}

Outcome<std::string>
importBrowserProfile(const std::string& profileId, std::string_view cookieDomain) {
#ifndef _WIN32
    if (profileId.rfind("chromium:", 0) == 0) {
        const auto directory = pathFromUtf8(std::string_view(profileId).substr(9));
        auto cookies = readChromiumCookies(directory, cookieDomain);
        if (!cookies.has_value()) {
            return std::unexpected(cookies.error());
        }
        auto header = buildCookieHeader(*cookies, cookieDomain);
        if (header.empty()) {
            return failure(
                "No YouTube Music session was found in that browser profile. "
                "Sign in to music.youtube.com there first."
            );
        }
        return header;
    }
    if (profileId.rfind("gecko:", 0) == 0) {
        const auto directory = pathFromUtf8(std::string_view(profileId).substr(6));
        auto cookies = readFirefoxCookies(directory, cookieDomain);
        if (!cookies.has_value()) {
            return std::unexpected(cookies.error());
        }
        auto header = buildCookieHeader(*cookies, cookieDomain);
        if (header.empty()) {
            return failure(
                "No YouTube Music session was found in that browser profile. "
                "Sign in to music.youtube.com there first."
            );
        }
        return header;
    }
    return failure("unknown browser profile");
#else
    (void)profileId;
    (void)cookieDomain;
    return failure("browser profile import is not implemented on Windows");
#endif
}

}
