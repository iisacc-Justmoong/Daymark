#pragma once
#include "OAuthCredentialStore.h"
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace daymark {
// A keyed operating-system vault supplies atomic individual protected entries.
// Keys contain only application metadata, never user or credential values.
class KeyedCredentialStore {
public:
    // Release an adapter without changing any stored credential.
    virtual ~KeyedCredentialStore() = default;
    // Read one protected entry; return no value only when the key is absent.
    [[nodiscard]] virtual std::optional<std::string> load(std::string_view key) = 0;
    // Atomically replace one protected entry or report a storage error.
    virtual void save(std::string_view key, std::string_view value) = 0;
    // Remove an entry, treating an already absent key as success.
    virtual void erase(std::string_view key) = 0;
    // List owned key names without returning or exposing their secret values.
    [[nodiscard]] virtual std::vector<std::string> list(std::string_view prefix) = 0;
};

// Atomically selects a complete set of protected chunks using a small manifest.
// A failed replacement leaves the previous document readable; clear removes
// published chunks, abandoned chunks and the pre-chunking legacy entry.
class ChunkedCredentialStore final : public SecureCredentialStore {
public:
    // Share a native adapter that protects every chunk independently.
    explicit ChunkedCredentialStore(std::shared_ptr<KeyedCredentialStore> backend);
    // Validate the manifest and every chunk before returning a complete document.
    [[nodiscard]] std::optional<std::string> load() override;
    // Stage a fresh generation, then publish it by replacing one manifest entry.
    void save(std::string_view value) override;
    // Remove published, abandoned and legacy entries, reporting any failure.
    void clear() override;
private:
    // This adapter owns no plaintext file and does not outlive its host store.
    std::shared_ptr<KeyedCredentialStore> backend_;
};
} // namespace daymark
