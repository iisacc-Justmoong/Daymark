#pragma once
#include <filesystem>
#include <functional>
#include <string>
#include <string_view>

namespace daymark {
// Public-client registration data only; authorization tokens are never stored here.
struct OAuthClientSettings final {
    std::string googleClientId, googleClientSecret, microsoftClientId;
};
using OAuthEnvironment = std::function<std::string(const char*)>;

// Public application registrations embedded by the distributor at build time.
[[nodiscard]] OAuthClientSettings bundledOAuthClientSettings();

// Parse a bounded provider configuration; reject malformed or invalid fields.
[[nodiscard]] OAuthClientSettings parseOAuthClientSettings(std::string_view document);
// A missing optional file is an empty configuration; unreadable/invalid files fail.
[[nodiscard]] OAuthClientSettings loadOAuthClientSettings(const std::filesystem::path& path);
// An explicit path wins; otherwise choose the platform's per-user config directory.
[[nodiscard]] std::filesystem::path oauthClientSettingsPath(const OAuthEnvironment& environment);
// An environment client ID selects the same environment's complete provider config.
[[nodiscard]] std::string oauthClientSetting(const OAuthClientSettings&, std::string_view key,
                                             const OAuthEnvironment& environment);
} // namespace daymark
