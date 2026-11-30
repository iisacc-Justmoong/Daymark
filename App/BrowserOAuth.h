#pragma once
#include <atomic>
#include <memory>
#include <functional>
#include <string>
#include <string_view>
#include <stdexcept>

namespace daymark {
// iCloudCalDAV is a protected-store record type, not an OAuth browser route.
enum class OAuthProvider { Google, Microsoft, ICloudCalDAV };
// Identifiers are supplied by the application distributor, never inferred from another app.
struct OAuthConfig { OAuthProvider provider; std::string clientId, clientSecret; };
// Computes the RFC 7636 S256 challenge without retaining the verifier.
[[nodiscard]] std::string pkceChallenge(std::string_view verifier);
// Generate cryptographically random, URL-safe values for PKCE and state.
[[nodiscard]] std::string oauthRandom();
// Construct a provider authorization request for the bound loopback address.
[[nodiscard]] std::string authorizationUrl(const OAuthConfig&, std::string_view redirect, std::string_view state, std::string_view challenge);
// A matching callback explicitly declined by the user or provider.
class OAuthDenied final : public std::runtime_error { public: OAuthDenied() : std::runtime_error("Calendar authorization was declined") {} };
// Stable, sanitized classes for provider errors. Raw descriptions and tokens
// never become UI text or logs; unknown provider codes stay generic.
enum class OAuthProviderIssue { ClientRegistration, RedirectUri, Scope, ExpiredGrant, AccountPolicy, Temporary, InvalidRequest, Unknown };
[[nodiscard]] OAuthProviderIssue classifyOAuthProviderIssue(std::string_view code) noexcept;
[[nodiscard]] const char* oauthProviderIssueMessage(OAuthProviderIssue issue) noexcept;
class OAuthProviderError final : public std::runtime_error {
public:
    explicit OAuthProviderError(OAuthProviderIssue issue);
    [[nodiscard]] OAuthProviderIssue issue() const noexcept { return issue_; }
private:
    OAuthProviderIssue issue_;
};
// Validate the exact callback path and single matching state before returning a code.
[[nodiscard]] std::string callbackCode(std::string_view target, std::string_view expectedState);

// Optional host transport for tests; production uses the fixed HTTPS endpoint.
using OAuthPost = std::function<std::string(const OAuthConfig&, const std::string&)>;
// The host injects secure persistence; the sink must never log its input.
using OAuthRefreshSink = std::function<void(std::string_view)>;
// Serializes token refresh and delegates refresh-token persistence to the host.
class OAuthTokens final {
public:
    ~OAuthTokens();
    OAuthTokens(const OAuthTokens&) = delete;
    OAuthTokens& operator=(const OAuthTokens&) = delete;
    // Persist the first refresh token before associating a sink with this session.
    void retainRefreshToken(OAuthRefreshSink sink);
    // Reconstruct a session without a browser; the first access refreshes on the worker.
    [[nodiscard]] static std::shared_ptr<OAuthTokens> restore(OAuthConfig, std::string refresh,
                                                              OAuthRefreshSink sink, OAuthPost post = {});
    [[nodiscard]] std::string accessToken();
private:
    struct Impl;
    explicit OAuthTokens(std::unique_ptr<Impl>);
    std::unique_ptr<Impl> impl_;
    friend class BrowserOAuth;
};

// One browser authorization attempt. Destruction or cancel retires its loopback listener.
class BrowserOAuth final {
public:
    explicit BrowserOAuth(OAuthConfig config, OAuthPost post = {});
    ~BrowserOAuth();
    BrowserOAuth(const BrowserOAuth&) = delete;
    BrowserOAuth& operator=(const BrowserOAuth&) = delete;
    // The listener is already bound when this URL is returned.
    [[nodiscard]] const std::string& url() const noexcept;
    [[nodiscard]] const std::string& redirectUri() const noexcept;
    // Wait and redeem on a worker. No credential or authorization code is logged.
    [[nodiscard]] std::shared_ptr<OAuthTokens> complete();
    void cancel() noexcept;
private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};
} // namespace daymark
