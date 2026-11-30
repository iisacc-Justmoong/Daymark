#include "ChunkedCredentialStore.h"
#include <algorithm>
#include <map>
#include <stdexcept>

// This fixture represents OS-protected entries; it never touches a real vault.
class KeyedFixture final : public daymark::KeyedCredentialStore {
public:
    std::map<std::string, std::string> entries;
    bool failManifest = false;
    std::optional<std::string> load(std::string_view name) override {
        const auto it = entries.find(std::string(name));
        return it == entries.end() ? std::nullopt : std::optional(it->second);
    }
    void save(std::string_view name, std::string_view value) override {
        if (failManifest && name == "com.iisacc.daymark.oauth.v2.manifest") throw std::runtime_error("fixture failure");
        if (value.size() > 2048) throw std::runtime_error("oversized protected entry");
        entries.insert_or_assign(std::string(name), std::string(value));
    }
    void erase(std::string_view name) override { entries.erase(std::string(name)); }
    std::vector<std::string> list(std::string_view prefix) override {
        std::vector<std::string> result;
        for (const auto& [name, value] : entries) { (void)value; if (name.starts_with(prefix)) result.push_back(name); }
        return result;
    }
};
void require(bool value) { if (!value) throw std::runtime_error("Chunked credential assertion failed"); }
int main() {
    auto keyed = std::make_shared<KeyedFixture>();
    keyed->entries["com.iisacc.daymark.oauth.v1"] = "legacy";
    daymark::ChunkedCredentialStore store(keyed);
    require(store.load() == "legacy");
    const std::string large(9000, 'a');
    store.save(large);
    require(store.load() == large && !keyed->entries.contains("com.iisacc.daymark.oauth.v1"));
    require(keyed->list("com.iisacc.daymark.oauth.v2/").size() == 5);
    keyed->failManifest = true;
    try { store.save(std::string(5000, 'b')); throw std::runtime_error("Expected a failed commit"); }
    catch (const std::runtime_error& error) { require(std::string_view(error.what()) == "fixture failure"); }
    keyed->failManifest = false;
    require(store.load() == large);
    keyed->entries["com.iisacc.daymark.oauth.v2/orphan/0"] = "orphan";
    store.clear();
    require(!store.load() && keyed->entries.empty());
    keyed->entries["com.iisacc.daymark.oauth.v2.manifest"] = "malformed";
    try { (void)store.load(); throw std::runtime_error("Malformed manifest was accepted"); }
    catch (const std::invalid_argument&) {}
}
