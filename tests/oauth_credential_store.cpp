#include "OAuthCredentialStore.h"
#include <memory>
#include <stdexcept>

using namespace daymark;
namespace {
void check(bool value) { if (!value) throw std::runtime_error("credential store assertion failed"); }
template<class F> void rejects(F f) { try { f(); } catch (...) { return; } throw std::runtime_error("invalid credential store operation accepted"); }
// The test backend keeps fixture values in memory and never opens a real keychain.
class MemoryStore final : public SecureCredentialStore {
public:
    std::optional<std::string> value;
    bool failWrite = false;
    std::optional<std::string> load() override { return value; }
    void save(std::string_view input) override { if (failWrite) throw std::runtime_error("fixture failure"); value = std::string(input); }
    void clear() override { value.reset(); }
};
}
int main() {
    auto backend = std::make_shared<MemoryStore>();
    OAuthCredentialStore store(backend);
    check(!store.load());
    OAuthStoredWorkspace workspace{"com.iisacc.daymark", "owner", "device", {}};
    OAuthStoredAccount google{OAuthProvider::Google, "subject", "client", "refresh-a"};
    store.upsert(workspace, google);
    check(store.load()->accounts.size() == 1 && store.load()->accounts[0].refreshToken == "refresh-a");
    google.refreshToken = "refresh-b";
    store.upsert(workspace, google);
    OAuthStoredAccount outlook{OAuthProvider::Microsoft, "subject", "client2", "refresh-c"};
    store.upsert(workspace, outlook);
    check(store.load()->accounts.size() == 2 && store.load()->accounts[0].refreshToken == "refresh-b");
    OAuthStoredAccount cloud{OAuthProvider::ICloudCalDAV, "principal", "user@example.test", "app-specific-fixture"};
    store.upsert(workspace, cloud);
    check(store.load()->accounts.size() == 3 && store.load()->accounts[2].provider == OAuthProvider::ICloudCalDAV &&
          store.load()->accounts[2].refreshToken == "app-specific-fixture");
    rejects([&] { (void)authorizationUrl({OAuthProvider::ICloudCalDAV, "user", {}}, "http://localhost", "state", "challenge"); });
    store.erase(OAuthProvider::ICloudCalDAV, "principal");
    rejects([&] { store.upsert(workspace, {static_cast<OAuthProvider>(999), "wrong", "client", "refresh"}); });
    rejects([&] { store.upsert({"other", "owner", "device", {}}, google); });
    backend->failWrite = true;
    google.refreshToken = "not-saved";
    rejects([&] { store.upsert(workspace, google); });
    check(store.load()->accounts[0].refreshToken == "refresh-b");
    backend->failWrite = false;
    // A token callback retained by a retired authorization must not recreate
    // credentials after the user has signed out.
    const auto oldGeneration = store.generation();
    store.invalidate();
    store.clear();
    rejects([&] { store.upsertIfCurrent(oldGeneration, workspace, google); });
    check(!store.load());
    store.upsertIfCurrent(store.generation(), workspace, outlook);
    check(store.load()->accounts.size() == 1);
    store.upsert(workspace, google);
    store.erase(OAuthProvider::Google, "subject");
    check(store.load()->accounts.size() == 1 && store.load()->accounts[0].provider == OAuthProvider::Microsoft);
    backend->value = "{bad";
    rejects([&] { (void)store.load(); });
    store.clear();
    check(!store.load());
}
