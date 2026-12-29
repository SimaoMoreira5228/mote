#ifndef _WIN32

#include "local_http_server.hpp"
#include "remote/account_service.hpp"
#include "remote/oauth.hpp"
#include "test_framework.hpp"
#include <sqlite3.h>

#include <atomic>
#include <filesystem>
#include <map>
#include <memory>
#include <string>
#include <string_view>

using namespace mote;
using mote::test::LocalHttpServer;

namespace {

__unsafe std::string oauthTempDir() {
    const auto path = std::filesystem::temp_directory_path() / "mote-oauth-test";
    std::error_code error;
    std::filesystem::remove_all(path, error);
    std::filesystem::create_directories(path, error);
    return path.string();
}

class OAuthMemoryStore final : public CredentialStore {
  public:
    Outcome<void> store(
        const std::string& service,
        const std::string& account,
        std::string_view secret
    ) override {
        values[service + "/" + account] = std::string(secret);
        return {};
    }

    Outcome<std::optional<std::string>>
    load(const std::string& service, const std::string& account) override {
        const auto key = service + "/" + account;
        if (values.count(key) == 0) {
            return std::optional<std::string>();
        }
        return std::optional<std::string>(values.at(key));
    }

    Outcome<void> erase(const std::string& service, const std::string& account) override {
        values.erase(service + "/" + account);
        return {};
    }

    std::map<std::string, std::string> values;
};

__unsafe std::string headerValue(const LocalHttpServer::Request& request, const char* name) {
    for (const auto& [key, value] : request.headers) {
        if (key == name) {
            return value;
        }
    }
    return {};
}

}

MOTE_TEST(oauth_device_flow_pending_slow_down_refresh_and_errors) {
    std::atomic<int> tokenAttempts{0};
    LocalHttpServer server;
    MOTE_REQUIRE(server.start([&tokenAttempts](const LocalHttpServer::Request& request) {
        LocalHttpServer::Response response;
        if (request.target == "/device") {
            response.body =
                R"({"device_code":"dev1","user_code":"ABCD-EFGH","verification_url":"https://www.google.com/device","expires_in":1800,"interval":5})";
        } else if (request.target == "/token") {
            if (request.body.find("grant_type=refresh_token") != std::string::npos) {
                response.body =
                    R"({"access_token":"acc2","expires_in":3600,"token_type":"Bearer"})";
            } else {
                const int attempt = ++tokenAttempts;
                if (attempt == 1) {
                    response.status = 400;
                    response.body = R"({"error":"authorization_pending"})";
                } else if (attempt == 2) {
                    response.status = 400;
                    response.body = R"({"error":"slow_down"})";
                } else if (attempt == 3) {
                    response.body =
                        R"({"access_token":"acc1","expires_in":3600,"refresh_token":"ref1","scope":"https://www.googleapis.com/auth/youtube","token_type":"Bearer"})";
                } else {
                    response.status = 400;
                    response.body =
                        R"({"error":"access_denied","error_description":"denied by user"})";
                }
            }
        } else {
            response.status = 404;
        }
        return response;
    }));

    HttpClient http(true);
    OAuthConfig config;
    config.deviceCodeUrl = server.baseUrl() + "/device";
    config.tokenUrl = server.baseUrl() + "/token";
    config.scope = "https://www.googleapis.com/auth/youtube";
    OAuthClient oauth(http, config);

    auto code = oauth.requestDeviceCode("client id/+");
    MOTE_REQUIRE(code.has_value());
    MOTE_CHECK_EQ(code->deviceCode, std::string("dev1"));
    MOTE_CHECK_EQ(code->userCode, std::string("ABCD-EFGH"));
    MOTE_CHECK_EQ(code->verificationUrl, std::string("https://www.google.com/device"));
    MOTE_CHECK_EQ(code->expiresInSeconds, 1800);
    MOTE_CHECK_EQ(code->intervalSeconds, 5);

    auto pending = oauth.pollToken("client id/+", "secret", "dev1");
    MOTE_REQUIRE(pending.has_value());
    MOTE_CHECK(pending->state == OAuthPollState::Pending);

    auto slow = oauth.pollToken("client id/+", "secret", "dev1");
    MOTE_REQUIRE(slow.has_value());
    MOTE_CHECK(slow->state == OAuthPollState::SlowDown);

    auto authorized = oauth.pollToken("client id/+", "secret", "dev1");
    MOTE_REQUIRE(authorized.has_value());
    MOTE_REQUIRE(authorized->state == OAuthPollState::Authorized);
    MOTE_CHECK_EQ(authorized->token.accessToken, std::string("acc1"));
    MOTE_CHECK_EQ(authorized->token.refreshToken, std::string("ref1"));
    MOTE_CHECK(authorized->token.expiresAtMs > 0);

    auto refreshed = oauth.refreshAccessToken("client id/+", "secret", "ref1");
    MOTE_REQUIRE(refreshed.has_value());
    MOTE_CHECK_EQ(refreshed->accessToken, std::string("acc2"));
    MOTE_CHECK_EQ(refreshed->refreshToken, std::string("ref1"));

    auto denied = oauth.pollToken("client id/+", "secret", "dev1");
    MOTE_REQUIRE(!denied.has_value());
    MOTE_CHECK(denied.error().message.find("denied by user") != std::string::npos);

    const auto requests = server.requests();
    MOTE_REQUIRE(requests.size() >= 5);
    MOTE_CHECK(requests[0].body.find("client_id=client%20id%2F%2B") != std::string::npos);
    MOTE_CHECK(
        requests[0].body.find("scope=https%3A%2F%2Fwww.googleapis.com%2Fauth%2Fyoutube") !=
        std::string::npos
    );
    MOTE_CHECK(
        requests[1].body.find("grant_type=http%3A%2F%2Foauth.net%2Fgrant_type%2Fdevice%2F1.0") !=
        std::string::npos
    );
    MOTE_CHECK(headerValue(requests[1], "content-type") == "application/x-www-form-urlencoded");
    server.stop();
}

MOTE_TEST(account_oauth_sign_in_refresh_and_sign_out) {
    const auto directory = oauthTempDir();
    auto libraryResult = Library::open(directory + "/library.db");
    MOTE_REQUIRE(libraryResult.has_value());
    auto library = std::move(*libraryResult);

    std::atomic<int> tokenAttempts{0};
    std::atomic<bool> matchBearer2{false};
    LocalHttpServer server;
    MOTE_REQUIRE(server.start([&tokenAttempts,
                               &matchBearer2](const LocalHttpServer::Request& request) {
        LocalHttpServer::Response response;
        if (request.target == "/device") {
            response.body =
                R"({"device_code":"dev1","user_code":"ABCD-EFGH","verification_url":"https://www.google.com/device","expires_in":1800,"interval":5})";
        } else if (request.target == "/token") {
            if (request.body.find("grant_type=refresh_token") != std::string::npos) {
                response.body =
                    R"({"access_token":"acc2","expires_in":3600,"token_type":"Bearer"})";
            } else {
                const int attempt = ++tokenAttempts;
                if (attempt == 1) {
                    response.status = 400;
                    response.body = R"({"error":"authorization_pending"})";
                } else {
                    response.body =
                        R"({"access_token":"acc1","expires_in":3600,"refresh_token":"ref1","scope":"https://www.googleapis.com/auth/youtube","token_type":"Bearer"})";
                }
            }
        } else if (request.target.rfind("/youtubei/v1/account/account_menu", 0) == 0) {
            const auto authorization = headerValue(request, "authorization");
            if (authorization == "Bearer acc2") {
                matchBearer2.store(true);
            }
            response.body =
                R"({"actions":[{"openPopupAction":{"popup":{"multiPageMenuRenderer":{"header":{"activeAccountHeaderRenderer":{"accountName":{"runs":[{"text":"Test Listener"}]},"channelHandle":{"runs":[{"text":"@test"}]},"accountPhoto":{"url":"https://example/photo.jpg"}}}}}}}]})";
        } else {
            response.status = 404;
        }
        return response;
    }));

    HttpClient http(true);
    YouTubeMusicConfig config;
    config.baseUrl = server.baseUrl();
    config.apiKey = "test-key";
    config.clientVersion = "1.20260101.00.00";
    OAuthConfig oauthConfig;
    oauthConfig.deviceCodeUrl = server.baseUrl() + "/device";
    oauthConfig.tokenUrl = server.baseUrl() + "/token";
    auto store = std::make_unique<OAuthMemoryStore>();
    auto* storePtr = store.get();
    RemoteAccountService service(library, http, config, *store, oauthConfig);

    auto code = service.beginOAuth("client-id", "client-secret");
    MOTE_REQUIRE(code.has_value());
    MOTE_CHECK_EQ(code->userCode, std::string("ABCD-EFGH"));

    auto pending = service.pollOAuth(
        RemoteAccountDeps{library, *store},
        "client-id",
        "client-secret",
        code->deviceCode
    );
    MOTE_REQUIRE(pending.has_value());
    MOTE_CHECK(pending->state == OAuthPollState::Pending);

    auto authorized = service.pollOAuth(
        RemoteAccountDeps{library, *store},
        "client-id",
        "client-secret",
        code->deviceCode
    );
    MOTE_REQUIRE(authorized.has_value());
    MOTE_CHECK(authorized->state == OAuthPollState::Authorized);
    auto session = service.session();
    MOTE_REQUIRE(session.has_value());
    MOTE_CHECK_EQ(session->displayName, std::string("Test Listener"));
    MOTE_CHECK(!storePtr->values.empty());
    const std::string stored = storePtr->values.begin()->second;
    auto credential = parseOAuthCredential(stored);
    MOTE_REQUIRE(credential.has_value());
    MOTE_CHECK_EQ(credential->clientId, std::string("client-id"));
    MOTE_CHECK_EQ(credential->clientSecret, std::string("client-secret"));
    MOTE_CHECK_EQ(credential->refreshToken, std::string("ref1"));
    MOTE_CHECK_EQ(credential->accessToken, std::string("acc1"));

    auto fetched = service.fetchAccount(RemoteAccountDeps{library, *store});
    MOTE_REQUIRE(fetched.has_value());
    MOTE_CHECK_EQ(fetched->name, std::string("Test Listener"));

    MOTE_REQUIRE(service.refreshAccount(RemoteAccountDeps{library, *store}).has_value());

    OAuthCredential expired = *credential;
    expired.expiresAtMs = 1;
    auto serialized = serializeOAuthCredential(expired);
    MOTE_REQUIRE(serialized.has_value());
    MOTE_REQUIRE(storePtr->store("ytmusic", session->accountId, *serialized).has_value());
    RemoteAccountService restarted(library, http, config, *store, oauthConfig);
    auto refreshedAccount = restarted.fetchAccount(RemoteAccountDeps{library, *store});
    MOTE_REQUIRE(refreshedAccount.has_value());
    MOTE_CHECK(matchBearer2.load());
    const auto afterRefresh = restarted.session();
    MOTE_REQUIRE(afterRefresh.has_value());
    MOTE_CHECK_EQ(afterRefresh->displayName, std::string("Test Listener"));

    MOTE_REQUIRE(restarted.signOut(RemoteAccountDeps{library, *store}).has_value());
    MOTE_CHECK(storePtr->values.empty());
    MOTE_CHECK(!restarted.session().has_value());

    server.stop();
    std::filesystem::remove_all(directory);
}

MOTE_TEST(account_cookie_sign_in_sends_browser_auth_and_survives_restart) {
    const auto directory = oauthTempDir();
    auto libraryResult = Library::open(directory + "/library.db");
    MOTE_REQUIRE(libraryResult.has_value());
    auto library = std::move(*libraryResult);

    std::atomic<bool> sawCookieAuth{false};
    std::atomic<bool> sawHashAuth{false};
    LocalHttpServer server;
    MOTE_REQUIRE(server.start([&sawCookieAuth,
                               &sawHashAuth](const LocalHttpServer::Request& request) {
        LocalHttpServer::Response response;
        if (request.target.rfind("/youtubei/v1/account/account_menu", 0) == 0) {
            const auto cookie = headerValue(request, "cookie");
            const auto authorization = headerValue(request, "authorization");
            if (cookie.find("SID=abc") != std::string::npos &&
                cookie.find("SAPISID=def") != std::string::npos) {
                sawCookieAuth.store(true);
            }
            if (authorization.rfind("SAPISIDHASH ", 0) == 0) {
                sawHashAuth.store(true);
            }
            response.body =
                R"({"actions":[{"openPopupAction":{"popup":{"multiPageMenuRenderer":{"header":{"activeAccountHeaderRenderer":{"accountName":{"runs":[{"text":"Cookie Listener"}]},"channelHandle":{"runs":[{"text":"@cookie"}]}}}}}}}]})";
        } else {
            response.status = 404;
        }
        return response;
    }));

    HttpClient http(true);
    YouTubeMusicConfig config;
    config.baseUrl = server.baseUrl();
    config.apiKey = "test-key";
    config.clientVersion = "1.20260101.00.00";
    auto store = std::make_unique<OAuthMemoryStore>();
    auto* storePtr = store.get();
    RemoteAccountService service(library, http, config, *store);

    MOTE_REQUIRE(
        service
            .signInWithCookies(RemoteAccountDeps{library, *store}, "SID=abc; SAPISID=def; PREF=1")
            .has_value()
    );
    MOTE_CHECK(sawCookieAuth.load());
    MOTE_CHECK(sawHashAuth.load());
    auto session = service.session();
    MOTE_REQUIRE(session.has_value());
    MOTE_CHECK_EQ(session->displayName, std::string("Cookie Listener"));
    MOTE_REQUIRE(!storePtr->values.empty());
    MOTE_CHECK(storePtr->values.begin()->second.rfind("cookie:", 0) == 0);

    RemoteAccountService restarted(library, http, config, *store);
    auto fetched = restarted.fetchAccount(RemoteAccountDeps{library, *store});
    MOTE_REQUIRE(fetched.has_value());
    MOTE_CHECK_EQ(fetched->name, std::string("Cookie Listener"));
    MOTE_REQUIRE(restarted.signOut(RemoteAccountDeps{library, *store}).has_value());
    MOTE_CHECK(storePtr->values.empty());

    MOTE_CHECK(
        !service.signInWithCookies(RemoteAccountDeps{library, *store}, "SAPISID=def").has_value()
    );
    server.stop();
    std::filesystem::remove_all(directory);
}

#endif
