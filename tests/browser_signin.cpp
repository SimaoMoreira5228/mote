#ifndef _WIN32

#include <mbedtls/aes.h>
#include <mbedtls/md.h>
#include <mbedtls/pkcs5.h>
#include <mbedtls/sha256.h>
#include <sqlite3.h>

#include "remote/browser_signin.hpp"
#include "remote/http/client.hpp"
#include "remote/ytmusic/mod.hpp"
#include "support/http_server.hpp"
#include "support/mod.hpp"

#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

using namespace mote;
using mote::test::LocalHttpServer;

namespace {

__unsafe std::vector<unsigned char> encryptChromiumCookie(
    const std::string& host,
    const std::string& value,
    std::string_view password = "peanuts",
    char version = '0'
) {
    std::array<unsigned char, 16> key{};
    mbedtls_pkcs5_pbkdf2_hmac_ext(
        MBEDTLS_MD_SHA1,
        reinterpret_cast<const unsigned char*>(password.data()),
        password.size(),
        reinterpret_cast<const unsigned char*>("saltysalt"),
        9,
        1,
        16,
        key.data()
    );
    unsigned char hostDigest[32] = {};
    mbedtls_sha256(reinterpret_cast<const unsigned char*>(host.data()), host.size(), hostDigest, 0);
    std::vector<unsigned char> plain;
    plain.insert(plain.end(), hostDigest, hostDigest + 32);
    plain.insert(plain.end(), value.begin(), value.end());
    const auto padding = static_cast<unsigned char>(16 - (plain.size() % 16));
    plain.insert(plain.end(), padding, padding);

    std::vector<unsigned char> encrypted(3 + plain.size());
    encrypted[0] = 'v';
    encrypted[1] = '1';
    encrypted[2] = static_cast<unsigned char>(version);
    std::array<unsigned char, 16> iv{};
    iv.fill(' ');
    mbedtls_aes_context aes;
    mbedtls_aes_init(&aes);
    mbedtls_aes_setkey_enc(&aes, key.data(), 128);
    mbedtls_aes_crypt_cbc(
        &aes,
        MBEDTLS_AES_ENCRYPT,
        plain.size(),
        iv.data(),
        plain.data(),
        encrypted.data() + 3
    );
    mbedtls_aes_free(&aes);
    return encrypted;
}

}

MOTE_TEST(browser_profile_import_decrypts_chromium_cookies) {
    const auto base = std::filesystem::temp_directory_path() / "mote-browser-profile-test";
    std::error_code error;
    std::filesystem::remove_all(base, error);
    const auto profile = base / "Default";
    std::filesystem::create_directories(profile / "Network", error);
    const auto cookiePath = profile / "Network" / "Cookies";

    sqlite3* database = nullptr;
    MOTE_REQUIRE(sqlite3_open(cookiePath.c_str(), &database) == SQLITE_OK);
    MOTE_CHECK_EQ(
        sqlite3_exec(
            database,
            "CREATE TABLE cookies (host_key TEXT, name TEXT, value TEXT, encrypted_value BLOB);",
            nullptr,
            nullptr,
            nullptr
        ),
        SQLITE_OK
    );
    const auto insert = [&database](
                            const std::string& host,
                            const std::string& name,
                            const std::string& plaintext,
                            const std::vector<unsigned char>* encrypted
                        ) {
        sqlite3_stmt* statement = nullptr;
        MOTE_REQUIRE(
            sqlite3_prepare_v2(
                database,
                "INSERT INTO cookies VALUES (?, ?, ?, ?);",
                -1,
                &statement,
                nullptr
            ) == SQLITE_OK
        );
        sqlite3_bind_text(statement, 1, host.c_str(), -1, SQLITE_TRANSIENT);
        sqlite3_bind_text(statement, 2, name.c_str(), -1, SQLITE_TRANSIENT);
        sqlite3_bind_text(statement, 3, plaintext.c_str(), -1, SQLITE_TRANSIENT);
        if (encrypted != nullptr) {
            sqlite3_bind_blob(
                statement,
                4,
                encrypted->data(),
                static_cast<int>(encrypted->size()),
                SQLITE_TRANSIENT
            );
        } else {
            sqlite3_bind_null(statement, 4);
        }
        MOTE_CHECK_EQ(sqlite3_step(statement), SQLITE_DONE);
        sqlite3_finalize(statement);
    };
    const auto sid = encryptChromiumCookie(".youtube.com", "test-sid");
    const auto sapisid = encryptChromiumCookie(".youtube.com", "test-sapisid");
    const auto sessionValue = encryptChromiumCookie(".youtube.com", "test-v11", "", '1');
    insert(".youtube.com", "SID", "", &sid);
    insert(".youtube.com", "SAPISID", "", &sapisid);
    insert(".youtube.com", "LOGIN_INFO", "", &sessionValue);
    insert(".youtube.com", "OTHER", "plain-value", nullptr);
    insert("www.youtube.com", "EXCLUDED", "no", nullptr);
    sqlite3_close(database);

    auto header = importBrowserProfile("chromium:" + profile.string());
    MOTE_REQUIRE(header.has_value());
    MOTE_CHECK(header->find("SID=test-sid") != std::string::npos);
    MOTE_CHECK(header->find("SAPISID=test-sapisid") != std::string::npos);
    MOTE_CHECK(header->find("LOGIN_INFO=test-v11") != std::string::npos);
    MOTE_CHECK(header->find("OTHER=plain-value") != std::string::npos);
    MOTE_CHECK(header->find("EXCLUDED") == std::string::npos);
    std::filesystem::remove_all(base, error);
}

MOTE_TEST(browser_signin_live_lists_and_imports_profile_when_requested) {
    const char* enabled = std::getenv("MOTE_LIVE_PROFILE_TEST");
    if (enabled == nullptr || std::string(enabled) != "1") {
        return;
    }
    const auto profiles = listBrowserProfiles();
    MOTE_REQUIRE(!profiles.empty());
    bool imported = false;
    std::string header;
    for (const auto& profile : profiles) {
        auto importedHeader = importBrowserProfile(profile.id);
        if (importedHeader.has_value()) {
            header = std::move(*importedHeader);
            imported = true;
            break;
        }
    }
    MOTE_REQUIRE(imported);
    MOTE_CHECK(header.find("SID=") != std::string::npos);
    MOTE_CHECK(header.find("SAPISID=") != std::string::npos);

    const char* accountCheck = std::getenv("MOTE_LIVE_PROFILE_ACCOUNT");
    if (accountCheck != nullptr && std::string(accountCheck) == "1") {
        HttpClient http(false);
        YouTubeMusicConfig config;
        YouTubeMusicClient client(http, config, YouTubeMusicAuth{"", header});
        auto account = client.account();
        if (!account.has_value()) {
            std::printf("live account error: %s\n", account.error().message.c_str());
        }
        MOTE_REQUIRE(account.has_value());
        MOTE_CHECK(!account->name.empty());
        std::printf("live account name: %s\n", account->name.c_str());
    }
}

#endif
