#pragma once

#include "core/outcome.hpp"
#include "remote/http/client.hpp"

#include <cstdint>
#include <string>

namespace mote {

struct OAuthConfig {
    std::string deviceCodeUrl = "https://www.youtube.com/o/oauth2/device/code";
    std::string tokenUrl = "https://oauth2.googleapis.com/token";
    std::string scope = "https://www.googleapis.com/auth/youtube";
};

struct OAuthDeviceCode {
    std::string deviceCode;
    std::string userCode;
    std::string verificationUrl;
    int expiresInSeconds = 0;
    int intervalSeconds = 5;
};

struct OAuthToken {
    std::string accessToken;
    std::string refreshToken;
    int64_t expiresAtMs = 0;
};

enum class OAuthPollState {
    Pending,
    SlowDown,
    Authorized,
};

struct OAuthPollResult {
    OAuthPollState state = OAuthPollState::Pending;
    OAuthToken token;
};

struct OAuthCredential {
    std::string clientId;
    std::string clientSecret;
    std::string refreshToken;
    std::string accessToken;
    int64_t expiresAtMs = 0;
};

class OAuthClient {
  public:
    OAuthClient(HttpClient& httpClient, OAuthConfig oauthConfig = OAuthConfig{});

    Outcome<OAuthDeviceCode> requestDeviceCode(const std::string& clientId);
    Outcome<OAuthPollResult> pollToken(
        const std::string& clientId,
        const std::string& clientSecret,
        const std::string& deviceCode
    );
    Outcome<OAuthToken> refreshAccessToken(
        const std::string& clientId,
        const std::string& clientSecret,
        const std::string& refreshToken
    );

  private:
    Outcome<HttpResponse>
    postForm(const std::string& url, const std::string& body, size_t maxResponseBytes) const;

    HttpClient http;
    OAuthConfig config;
};

Outcome<std::string> serializeOAuthCredential(const OAuthCredential& credential);
Outcome<OAuthCredential> parseOAuthCredential(const std::string& text);

}
