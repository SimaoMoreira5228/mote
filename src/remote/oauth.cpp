#include "remote/oauth.hpp"

#include "core/clock.hpp"

#include <yyjson.h>

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <string_view>
#include <utility>

namespace mote {

namespace {

struct OAuthJsonFields {
    std::string deviceCode;
    std::string userCode;
    std::string verificationUrl;
    std::string verificationUri;
    std::string error;
    std::string errorDescription;
    std::string accessToken;
    std::string refreshToken;
    std::string clientId;
    std::string clientSecret;
    int64_t expiresIn = 0;
    int64_t interval = 0;
    int64_t expiresAtMs = 0;
};

// yyjson is an external C library boundary not annotated for Safe C++.
__unsafe Outcome<OAuthJsonFields> parseOAuthJsonFields(const std::string& body) {
    OAuthJsonFields fields;
    auto* document = yyjson_read(body.data(), body.size(), 0);
    if (document == nullptr) {
        return failure("oauth response is not valid json");
    }
    auto* root = yyjson_doc_get_root(document);
    if (root == nullptr || !yyjson_is_obj(root)) {
        yyjson_doc_free(document);
        return failure("oauth response is not a json object");
    }
    const auto readString = [&](const char* key) -> std::string {
        auto* value = yyjson_obj_get(root, key);
        if (value == nullptr || !yyjson_is_str(value)) {
            return {};
        }
        const auto* text = yyjson_get_str(value);
        const auto length = yyjson_get_len(value);
        if (text == nullptr || length == 0) {
            return {};
        }
        return std::string(text, length);
    };
    const auto readInt = [&](const char* key) -> int64_t {
        auto* value = yyjson_obj_get(root, key);
        return value != nullptr && yyjson_is_int(value) ? yyjson_get_sint(value) : 0;
    };
    fields.deviceCode = readString("device_code");
    fields.userCode = readString("user_code");
    fields.verificationUrl = readString("verification_url");
    fields.verificationUri = readString("verification_uri");
    fields.error = readString("error");
    fields.errorDescription = readString("error_description");
    fields.accessToken = readString("access_token");
    fields.refreshToken = readString("refresh_token");
    fields.clientId = readString("client_id");
    fields.clientSecret = readString("client_secret");
    fields.expiresIn = readInt("expires_in");
    fields.interval = readInt("interval");
    fields.expiresAtMs = readInt("expires_at_ms");
    yyjson_doc_free(document);
    return fields;
}

__unsafe std::string serializeCredentialJson(const OAuthCredential& credential) {
    auto* document = yyjson_mut_doc_new(nullptr);
    if (document == nullptr) {
        return {};
    }
    auto* root = yyjson_mut_obj(document);
    yyjson_mut_doc_set_root(document, root);
    yyjson_mut_obj_add_strn(
        document,
        root,
        "client_id",
        credential.clientId.data(),
        credential.clientId.size()
    );
    yyjson_mut_obj_add_strn(
        document,
        root,
        "client_secret",
        credential.clientSecret.data(),
        credential.clientSecret.size()
    );
    yyjson_mut_obj_add_strn(
        document,
        root,
        "refresh_token",
        credential.refreshToken.data(),
        credential.refreshToken.size()
    );
    yyjson_mut_obj_add_strn(
        document,
        root,
        "access_token",
        credential.accessToken.data(),
        credential.accessToken.size()
    );
    yyjson_mut_obj_add_int(document, root, "expires_at_ms", credential.expiresAtMs);
    size_t length = 0;
    char* json = yyjson_mut_write(document, 0, &length);
    yyjson_mut_doc_free(document);
    if (json == nullptr) {
        return {};
    }
    std::string result(json, length);
    std::free(json);
    return result;
}

std::string errorDetail(const OAuthJsonFields& fields) {
    if (!fields.errorDescription.empty()) {
        return fields.errorDescription;
    }
    return fields.error;
}

std::string formEncode(std::string_view value) {
    static constexpr std::string_view kHex = "0123456789ABCDEF";
    std::string result;
    result.reserve(value.size() * 3);
    for (const auto raw : value) {
        const auto character = static_cast<unsigned char>(raw);
        if (std::isalnum(character) || character == '-' || character == '_' || character == '.' ||
            character == '~') {
            result.push_back(raw);
        } else {
            result.push_back('%');
            result.push_back(kHex[character >> 4]);
            result.push_back(kHex[character & 0x0F]);
        }
    }
    return result;
}

bool validField(const std::string& value) {
    if (value.empty() || value.size() > 4096) {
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

}

OAuthClient::OAuthClient(HttpClient& httpClient, OAuthConfig oauthConfig) :
    http(httpClient), config(std::move(oauthConfig)) {
}

Outcome<HttpResponse> OAuthClient::postForm(
    const std::string& url,
    const std::string& body,
    size_t maxResponseBytes
) const {
    HttpRequest request;
    request.method = "POST";
    request.url = url;
    request.headers.push_back("Content-Type: application/x-www-form-urlencoded");
    request.body = body;
    request.timeoutMs = 15000;
    request.connectTimeoutMs = 5000;
    request.maxResponseBytes = maxResponseBytes;
    return http.send(request);
}

Outcome<OAuthDeviceCode> OAuthClient::requestDeviceCode(const std::string& clientId) {
    if (!validField(clientId) || !validField(config.scope)) {
        return failure("invalid oauth client configuration");
    }
    const std::string body =
        "client_id=" + formEncode(clientId) + "&scope=" + formEncode(config.scope);
    auto response = postForm(config.deviceCodeUrl, body, 64 * 1024);
    if (!response.has_value()) {
        return std::unexpected(response.error());
    }
    auto fields = parseOAuthJsonFields(response->body);
    if (!fields.has_value()) {
        if (response->status < 200 || response->status >= 300) {
            return failure(
                "oauth device code request failed: HTTP " + std::to_string(response->status)
            );
        }
        return std::unexpected(fields.error());
    }
    if (response->status < 200 || response->status >= 300) {
        const auto detail = errorDetail(*fields);
        return failure(
            "oauth device code request failed: HTTP " + std::to_string(response->status) +
            (detail.empty() ? "" : " " + detail)
        );
    }

    OAuthDeviceCode code;
    code.deviceCode = fields->deviceCode;
    code.userCode = fields->userCode;
    code.verificationUrl =
        fields->verificationUrl.empty() ? fields->verificationUri : fields->verificationUrl;
    code.expiresInSeconds = static_cast<int>(
        std::clamp<int64_t>(fields->expiresIn == 0 ? 1800 : fields->expiresIn, 1, 86400)
    );
    code.intervalSeconds =
        static_cast<int>(std::clamp<int64_t>(fields->interval == 0 ? 5 : fields->interval, 1, 120));
    if (code.deviceCode.empty() || code.userCode.empty() || code.verificationUrl.empty()) {
        return failure("oauth device code response is incomplete");
    }
    return code;
}

Outcome<OAuthPollResult> OAuthClient::pollToken(
    const std::string& clientId,
    const std::string& clientSecret,
    const std::string& deviceCode
) {
    if (!validField(clientId) || !validField(clientSecret) || !validField(deviceCode)) {
        return failure("invalid oauth token request");
    }
    const std::string body = "client_id=" + formEncode(clientId) +
        "&client_secret=" + formEncode(clientSecret) +
        "&grant_type=" + formEncode("http://oauth.net/grant_type/device/1.0") +
        "&code=" + formEncode(deviceCode);
    auto response = postForm(config.tokenUrl, body, 64 * 1024);
    if (!response.has_value()) {
        return std::unexpected(response.error());
    }

    auto fields = parseOAuthJsonFields(response->body);
    if (!fields.has_value()) {
        if (response->status < 200 || response->status >= 300) {
            return failure("oauth token request failed: HTTP " + std::to_string(response->status));
        }
        return std::unexpected(fields.error());
    }

    if (response->status == 400) {
        if (fields->error == "authorization_pending") {
            return OAuthPollResult{OAuthPollState::Pending, {}};
        }
        if (fields->error == "slow_down") {
            return OAuthPollResult{OAuthPollState::SlowDown, {}};
        }
        const auto detail = errorDetail(*fields);
        return failure(
            "oauth token request failed: " + (detail.empty() ? std::string("HTTP 400") : detail)
        );
    }
    if (response->status < 200 || response->status >= 300) {
        const auto detail = errorDetail(*fields);
        return failure(
            "oauth token request failed: HTTP " + std::to_string(response->status) +
            (detail.empty() ? "" : " " + detail)
        );
    }

    OAuthToken token;
    token.accessToken = fields->accessToken;
    token.refreshToken = fields->refreshToken;
    const auto expiresIn =
        std::clamp<int64_t>(fields->expiresIn == 0 ? 3600 : fields->expiresIn, 1, 86400);
    token.expiresAtMs = unixMsNow() + expiresIn * 1000;
    if (token.accessToken.empty() || token.refreshToken.empty()) {
        return failure("oauth token response is incomplete");
    }
    return OAuthPollResult{OAuthPollState::Authorized, token};
}

Outcome<OAuthToken> OAuthClient::refreshAccessToken(
    const std::string& clientId,
    const std::string& clientSecret,
    const std::string& refreshToken
) {
    if (!validField(clientId) || !validField(clientSecret) || !validField(refreshToken)) {
        return failure("invalid oauth refresh request");
    }
    const std::string body = "client_id=" + formEncode(clientId) +
        "&client_secret=" + formEncode(clientSecret) +
        "&grant_type=refresh_token&refresh_token=" + formEncode(refreshToken);
    auto response = postForm(config.tokenUrl, body, 64 * 1024);
    if (!response.has_value()) {
        return std::unexpected(response.error());
    }
    auto fields = parseOAuthJsonFields(response->body);
    if (!fields.has_value()) {
        if (response->status < 200 || response->status >= 300) {
            return failure(
                "oauth refresh request failed: HTTP " + std::to_string(response->status)
            );
        }
        return std::unexpected(fields.error());
    }
    if (response->status < 200 || response->status >= 300) {
        const auto detail = errorDetail(*fields);
        return failure(
            "oauth refresh request failed: HTTP " + std::to_string(response->status) +
            (detail.empty() ? "" : " " + detail)
        );
    }
    OAuthToken token;
    token.accessToken = fields->accessToken;
    token.refreshToken = fields->refreshToken;
    if (token.refreshToken.empty()) {
        token.refreshToken = refreshToken;
    }
    const auto expiresIn =
        std::clamp<int64_t>(fields->expiresIn == 0 ? 3600 : fields->expiresIn, 1, 86400);
    token.expiresAtMs = unixMsNow() + expiresIn * 1000;
    if (token.accessToken.empty()) {
        return failure("oauth refresh response is incomplete");
    }
    return token;
}

Outcome<std::string> serializeOAuthCredential(const OAuthCredential& credential) {
    const auto serialized = serializeCredentialJson(credential);
    if (serialized.empty()) {
        return failure("failed to serialize oauth credential json");
    }
    return serialized;
}

Outcome<OAuthCredential> parseOAuthCredential(const std::string& text) {
    auto fields = parseOAuthJsonFields(text);
    if (!fields.has_value()) {
        return std::unexpected(fields.error());
    }
    OAuthCredential credential;
    credential.clientId = fields->clientId;
    credential.clientSecret = fields->clientSecret;
    credential.refreshToken = fields->refreshToken;
    credential.accessToken = fields->accessToken;
    credential.expiresAtMs = fields->expiresAtMs;
    if (credential.clientId.empty() || credential.clientSecret.empty() ||
        credential.refreshToken.empty()) {
        return failure("stored oauth credential is incomplete");
    }
    return credential;
}

}
