#include "BrowserOAuth.h"
#include <openssl/crypto.h>
#include <openssl/evp.h>
#include <openssl/rand.h>
#include <algorithm>
#include <array>
#include <cctype>
#include <map>
#include <stdexcept>
#include <vector>

namespace daymark {
namespace {
// Encode only RFC 3986 unreserved characters without depending on locale.
std::string encode(std::string_view value) {
    constexpr char hex[] = "0123456789ABCDEF"; std::string out;
    for (unsigned char c : value) {
        if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-' || c == '.' || c == '_' || c == '~') out += static_cast<char>(c);
        else { out += '%'; out += hex[c >> 4]; out += hex[c & 15]; }
    }
    return out;
}
std::string base64url(const unsigned char* data, std::size_t size) {
    std::string output(4 * ((size + 2) / 3), '\0');
    const auto count = EVP_EncodeBlock(reinterpret_cast<unsigned char*>(output.data()), data, static_cast<int>(size));
    if (count < 0) throw std::runtime_error("OAuth encoding failed");
    output.resize(static_cast<std::size_t>(count));
    std::replace(output.begin(), output.end(), '+', '-'); std::replace(output.begin(), output.end(), '/', '_');
    while (!output.empty() && output.back() == '=') output.pop_back();
    return output;
}
int unhex(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}
std::string decode(std::string_view value) {
    std::string out;
    for (std::size_t i = 0; i < value.size(); ++i) {
        unsigned char c = static_cast<unsigned char>(value[i]);
        if (c == '%') {
            if (i + 2 >= value.size() || unhex(value[i+1]) < 0 || unhex(value[i+2]) < 0) throw std::invalid_argument("Invalid callback encoding");
            c = static_cast<unsigned char>(unhex(value[i+1]) * 16 + unhex(value[i+2])); i += 2;
        } else if (c == '+') c = ' ';
        if (c < 0x20 || c == 0x7f) throw std::invalid_argument("Invalid callback character");
        out += static_cast<char>(c);
    }
    return out;
}
}
std::string oauthRandom() {
    std::array<unsigned char, 32> bytes{};
    if (RAND_bytes(bytes.data(), static_cast<int>(bytes.size())) != 1) throw std::runtime_error("Secure randomness unavailable");
    return base64url(bytes.data(), bytes.size());
}
std::string pkceChallenge(std::string_view verifier) {
    std::array<unsigned char, EVP_MAX_MD_SIZE> digest{}; unsigned length = 0;
    if (EVP_Digest(verifier.data(), verifier.size(), digest.data(), &length, EVP_sha256(), nullptr) != 1)
        throw std::runtime_error("PKCE digest failed");
    return base64url(digest.data(), length);
}

// Only a small allowlist of standardized error codes controls the displayed
// message. Unknown codes and descriptions are never echoed to the user.
OAuthProviderIssue classifyOAuthProviderIssue(std::string_view code) noexcept {
    if (code == "invalid_client" || code == "unauthorized_client" || code == "deleted_client") return OAuthProviderIssue::ClientRegistration;
    if (code == "redirect_uri_mismatch") return OAuthProviderIssue::RedirectUri;
    if (code == "invalid_scope") return OAuthProviderIssue::Scope;
    if (code == "invalid_grant" || code == "expired_token") return OAuthProviderIssue::ExpiredGrant;
    if (code == "admin_policy_enforced" || code == "org_internal" || code == "access_blocked") return OAuthProviderIssue::AccountPolicy;
    if (code == "temporarily_unavailable" || code == "server_error") return OAuthProviderIssue::Temporary;
    if (code == "invalid_request" || code == "unsupported_response_type" || code == "unsupported_grant_type") return OAuthProviderIssue::InvalidRequest;
    return OAuthProviderIssue::Unknown;
}
const char* oauthProviderIssueMessage(OAuthProviderIssue issue) noexcept {
    switch (issue) {
        case OAuthProviderIssue::ClientRegistration: return "The provider rejected the OAuth client registration. Check the client ID and application settings.";
        case OAuthProviderIssue::RedirectUri: return "The provider rejected the callback address. Check the registered redirect URI.";
        case OAuthProviderIssue::Scope: return "The provider rejected the requested calendar permissions. Check the app registration.";
        case OAuthProviderIssue::ExpiredGrant: return "The authorization expired or was already used. Start sign-in again.";
        case OAuthProviderIssue::AccountPolicy: return "The provider's account or organization policy blocked authorization.";
        case OAuthProviderIssue::Temporary: return "The authorization service is temporarily unavailable. Try again later.";
        case OAuthProviderIssue::InvalidRequest: return "The provider rejected the sign-in request. Check the app registration and redirect settings.";
        default: return "The provider rejected calendar authorization. Check its registration and try again.";
    }
}
OAuthProviderError::OAuthProviderError(OAuthProviderIssue issue) : std::runtime_error(oauthProviderIssueMessage(issue)), issue_(issue) {}

std::string authorizationUrl(const OAuthConfig& config, std::string_view redirect, std::string_view state, std::string_view challenge) {
    if ((config.provider != OAuthProvider::Google && config.provider != OAuthProvider::Microsoft) ||
        config.clientId.empty() || state.empty() || challenge.empty()) throw std::invalid_argument("OAuth client is not configured");
    const bool google = config.provider == OAuthProvider::Google;
    const std::string endpoint = google ? "https://accounts.google.com/o/oauth2/v2/auth" : "https://login.microsoftonline.com/common/oauth2/v2.0/authorize";
    const std::string scopes = google ? "openid email https://www.googleapis.com/auth/calendar.readonly https://www.googleapis.com/auth/calendar.events https://www.googleapis.com/auth/tasks"
                                      : "openid offline_access User.Read Calendars.ReadWrite Tasks.ReadWrite";
    return endpoint + "?response_type=code&client_id=" + encode(config.clientId) + "&redirect_uri=" + encode(redirect)
        + "&scope=" + encode(scopes) + "&state=" + encode(state) + "&code_challenge=" + encode(challenge)
        + "&code_challenge_method=S256" + (google ? "&access_type=offline&prompt=consent" : "&response_mode=query");
}
std::string callbackCode(std::string_view target, std::string_view expectedState) {
    if (target.size() > 8192 || !target.starts_with("/callback?")) throw std::invalid_argument("Invalid callback path");
    target.remove_prefix(10); std::map<std::string, std::string> parameters;
    while (!target.empty()) {
        const auto end = target.find('&'); const auto part = target.substr(0, end); const auto equal = part.find('=');
        if (equal == part.npos) throw std::invalid_argument("Invalid callback parameter");
        if (!parameters.emplace(decode(part.substr(0,equal)), decode(part.substr(equal+1))).second) throw std::invalid_argument("Duplicate callback parameter");
        if (end == target.npos) break; target.remove_prefix(end+1);
    }
    const auto state = parameters.find("state");
    if (state == parameters.end() || state->second.size() != expectedState.size() || CRYPTO_memcmp(state->second.data(), expectedState.data(), expectedState.size()) != 0)
        throw std::invalid_argument("OAuth state mismatch");
    if (const auto error = parameters.find("error"); error != parameters.end()) {
        if (error->second == "access_denied") throw OAuthDenied();
        throw OAuthProviderError(classifyOAuthProviderIssue(error->second));
    }
    const auto code = parameters.find("code");
    if (code == parameters.end() || code->second.empty()) throw std::invalid_argument("OAuth authorization was not granted");
    return code->second;
}
} // namespace daymark
