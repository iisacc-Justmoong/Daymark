#include "OAuthCredentialStore.h"
#include <iiJson>
#include <algorithm>
#include <set>
#include <stdexcept>

namespace daymark {
namespace {
using Value = ii::json::Value;
using Object = Value::Object;
using Array = Value::Array;
constexpr std::size_t maximumBytes = 1024 * 1024;

// Reject empty, oversized or control-bearing identifiers and credentials.
void validateText(std::string_view value, std::size_t maximum) {
    if (value.empty() || value.size() > maximum ||
        std::any_of(value.begin(), value.end(), [](unsigned char c) { return c < 0x20 || c == 0x7f; }))
        throw std::invalid_argument("Invalid saved calendar authorization");
}
std::string field(const Object& object, std::string_view key, std::size_t maximum) {
    const auto found = object.find(key);
    if (found == object.end()) throw std::invalid_argument("Invalid saved calendar authorization");
    const auto value = found->second.get<std::string>();
    if (!value) throw std::invalid_argument("Invalid saved calendar authorization");
    validateText(value->get(), maximum);
    return value->get();
}
// Decode the entire item before returning anything; malformed records fail closed.
std::optional<OAuthStoredWorkspace> decode(const std::optional<std::string>& bytes) {
    if (!bytes) return {};
    if (bytes->size() > maximumBytes) throw std::invalid_argument("Invalid saved calendar authorization");
    const auto parsed = ii::json::parse(*bytes);
    if (!parsed) throw std::invalid_argument("Invalid saved calendar authorization");
    const auto root = parsed->get<Object>();
    if (!root) throw std::invalid_argument("Invalid saved calendar authorization");
    const auto& object = root->get();
    if (field(object, "version", 8) != "1") throw std::invalid_argument("Invalid saved calendar authorization");
    OAuthStoredWorkspace result{field(object, "namespace", 4096), field(object, "owner", 4096), field(object, "device", 4096), {}};
    const auto list = object.find("accounts");
    if (list == object.end()) throw std::invalid_argument("Invalid saved calendar authorization");
    const auto accounts = list->second.get<Array>();
    if (!accounts || accounts->get().size() > 64) throw std::invalid_argument("Invalid saved calendar authorization");
    std::set<std::pair<std::string, std::string>> identities;
    for (const auto& item : accounts->get()) {
        const auto entry = item.get<Object>();
        if (!entry) throw std::invalid_argument("Invalid saved calendar authorization");
        const auto provider = field(entry->get(), "provider", 16);
        if (provider != "google" && provider != "microsoft" && provider != "icloud-caldav") throw std::invalid_argument("Invalid saved calendar authorization");
        OAuthStoredAccount account{provider == "google" ? OAuthProvider::Google : provider == "microsoft" ? OAuthProvider::Microsoft : OAuthProvider::ICloudCalDAV,
            field(entry->get(), "subject", 4096), field(entry->get(), "client", 4096), field(entry->get(), "refresh", 16384)};
        if (!identities.emplace(provider, account.subject).second) throw std::invalid_argument("Invalid saved calendar authorization");
        result.accounts.push_back(std::move(account));
    }
    return result;
}
// Encode all workspace and account metadata into the same protected item.
std::string encode(const OAuthStoredWorkspace& workspace) {
    validateText(workspace.nameSpace, 4096); validateText(workspace.ownerId, 4096); validateText(workspace.deviceId, 4096);
    if (workspace.accounts.size() > 64) throw std::invalid_argument("Too many calendar accounts");
    Array accounts;
    for (const auto& account : workspace.accounts) {
        if (account.provider != OAuthProvider::Google && account.provider != OAuthProvider::Microsoft && account.provider != OAuthProvider::ICloudCalDAV)
            throw std::invalid_argument("Invalid saved calendar authorization");
        validateText(account.subject, 4096); validateText(account.clientId, 4096); validateText(account.refreshToken, 16384);
        accounts.emplace_back(Object{{"provider", Value(account.provider == OAuthProvider::Google ? "google" : account.provider == OAuthProvider::Microsoft ? "microsoft" : "icloud-caldav")},
            {"subject", Value(account.subject)}, {"client", Value(account.clientId)}, {"refresh", Value(account.refreshToken)}});
    }
    auto bytes = ii::json::stringify(Value(Object{{"version", Value("1")}, {"namespace", Value(workspace.nameSpace)},
        {"owner", Value(workspace.ownerId)}, {"device", Value(workspace.deviceId)}, {"accounts", Value(std::move(accounts))}}));
    if (!bytes || bytes->size() > maximumBytes) throw std::invalid_argument("Invalid saved calendar authorization");
    return std::move(*bytes);
}
}
OAuthCredentialStore::OAuthCredentialStore(std::shared_ptr<SecureCredentialStore> backend) : backend_(std::move(backend)) {
    if (!backend_) throw std::invalid_argument("Secure calendar credential store is required");
}
std::optional<OAuthStoredWorkspace> OAuthCredentialStore::load() {
    std::lock_guard lock(mutex_);
    return decode(backend_->load());
}
void OAuthCredentialStore::upsert(const OAuthStoredWorkspace& workspace, const OAuthStoredAccount& account) {
    std::lock_guard lock(mutex_);
    upsertLocked(workspace, account);
}
void OAuthCredentialStore::upsertIfCurrent(std::uint64_t generation, const OAuthStoredWorkspace& workspace, const OAuthStoredAccount& account) {
    std::lock_guard lock(mutex_);
    if (generation != generation_.load()) throw std::runtime_error("Calendar authorization was retired");
    upsertLocked(workspace, account);
}
void OAuthCredentialStore::upsertLocked(const OAuthStoredWorkspace& workspace, const OAuthStoredAccount& account) {
    auto current = decode(backend_->load()).value_or(OAuthStoredWorkspace{workspace.nameSpace, workspace.ownerId, workspace.deviceId, {}});
    if (current.nameSpace != workspace.nameSpace || current.ownerId != workspace.ownerId || current.deviceId != workspace.deviceId)
        throw std::invalid_argument("Calendar workspace does not match saved authorization");
    const auto found = std::find_if(current.accounts.begin(), current.accounts.end(), [&](const auto& item) {
        return item.provider == account.provider && item.subject == account.subject;
    });
    if (found == current.accounts.end()) current.accounts.push_back(account); else *found = account;
    backend_->save(encode(current));
}
void OAuthCredentialStore::erase(OAuthProvider provider, std::string_view subject) {
    std::lock_guard lock(mutex_);
    auto current = decode(backend_->load());
    if (!current) return;
    std::erase_if(current->accounts, [&](const auto& item) { return item.provider == provider && item.subject == subject; });
    if (current->accounts.empty()) backend_->clear(); else backend_->save(encode(*current));
}
void OAuthCredentialStore::clear() { std::lock_guard lock(mutex_); backend_->clear(); }
} // namespace daymark
