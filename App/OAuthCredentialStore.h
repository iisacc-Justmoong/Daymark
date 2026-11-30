#pragma once
#include "BrowserOAuth.h"
#include <atomic>
#include <cstdint>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace daymark {
// The platform adapter stores one opaque value in the OS credential vault.
// Implementations must not log values or fall back to ordinary files.
class SecureCredentialStore {
public:
    virtual ~SecureCredentialStore() = default;
    // Return the protected item, or no value when no account has been saved.
    [[nodiscard]] virtual std::optional<std::string> load() = 0;
    // Atomically replace the protected item or throw without a plaintext fallback.
    virtual void save(std::string_view value) = 0;
    // Remove only Daymark's protected item; an absent item is already cleared.
    virtual void clear() = 0;
};

// One protected provider identity scoped to a workspace. For iCloud, clientId
// is the entered Apple account and refreshToken is its app-specific password;
// the authenticated principal is the subject. None belongs in calendar data.
struct OAuthStoredAccount final {
    OAuthProvider provider;
    std::string subject, clientId, refreshToken;
};
// Stable host identity is kept together with credentials to preserve account IDs.
struct OAuthStoredWorkspace final {
    std::string nameSpace, ownerId, deviceId;
    std::vector<OAuthStoredAccount> accounts;
};

// Serializes updates and validates all fields before replacing the secure item.
class OAuthCredentialStore final {
public:
    // Share one backend across every token supplier belonging to this process.
    explicit OAuthCredentialStore(std::shared_ptr<SecureCredentialStore> backend);
    // Read and validate the complete bounded workspace and account document.
    [[nodiscard]] std::optional<OAuthStoredWorkspace> load();
    // Insert or replace only the matching provider and subject in this workspace.
    void upsert(const OAuthStoredWorkspace& workspace, const OAuthStoredAccount& account);
    // Capture and invalidate authorization generations without accessing the OS vault.
    [[nodiscard]] std::uint64_t generation() const noexcept { return generation_.load(); }
    void invalidate() noexcept { generation_.fetch_add(1); }
    // Reject writes from a session retired by sign-out, including delayed refreshes.
    void upsertIfCurrent(std::uint64_t generation, const OAuthStoredWorkspace& workspace, const OAuthStoredAccount& account);
    // Remove one matching account, preserving all other provider credentials.
    void erase(OAuthProvider provider, std::string_view subject);
    // Remove every saved provider credential after an explicit sign-out.
    void clear();
private:
    std::shared_ptr<SecureCredentialStore> backend_;
    std::mutex mutex_;
    std::atomic_uint64_t generation_{0};
    // Caller holds the store mutex while validating and replacing the item.
    void upsertLocked(const OAuthStoredWorkspace& workspace, const OAuthStoredAccount& account);
};

// Returns an OS vault adapter; unsupported hosts fail rather than using plaintext.
[[nodiscard]] std::shared_ptr<SecureCredentialStore> nativeCredentialStore();
} // namespace daymark
