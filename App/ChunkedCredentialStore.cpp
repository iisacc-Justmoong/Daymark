#include "ChunkedCredentialStore.h"
#include <openssl/rand.h>
#include <algorithm>
#include <array>
#include <charconv>
#include <stdexcept>

namespace daymark {
namespace {
constexpr std::string_view manifestKey = "com.iisacc.daymark.oauth.v2.manifest";
constexpr std::string_view legacyKey = "com.iisacc.daymark.oauth.v1";
constexpr std::string_view chunkPrefix = "com.iisacc.daymark.oauth.v2/";
constexpr std::size_t chunkSize = 2048, maximumSize = 1024 * 1024;

// A manifest identifies one complete bounded generation of protected chunks.
struct Manifest final { std::string generation; std::size_t count, size; };
// Keep validation errors independent of credential values and provider text.
[[noreturn]] void invalid() { throw std::invalid_argument("Invalid protected calendar credential document"); }
// Parse the full decimal field without accepting overflow or trailing bytes.
std::size_t parseSize(std::string_view value) {
    std::size_t result = 0;
    const auto [end, error] = std::from_chars(value.data(), value.data() + value.size(), result);
    if (value.empty() || error != std::errc{} || end != value.data() + value.size()) invalid();
    return result;
}
// A bounded manifest prevents missing, oversized or malformed chunks from loading.
Manifest parseManifest(std::string_view value) {
    if (!value.starts_with("DM2:") || value.size() > 100) invalid();
    value.remove_prefix(4);
    const auto first = value.find(':');
    if (first != 32) invalid();
    const auto generation = value.substr(0, first);
    if (!std::all_of(generation.begin(), generation.end(), [](char c) { return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'); })) invalid();
    value.remove_prefix(first + 1);
    const auto second = value.find(':');
    if (second == value.npos) invalid();
    const auto count = parseSize(value.substr(0, second));
    const auto size = parseSize(value.substr(second + 1));
    if (!size || size > maximumSize || count != (size + chunkSize - 1) / chunkSize) invalid();
    return {std::string(generation), count, size};
}
// Construct an application-owned key from non-secret generation metadata.
std::string chunkKey(std::string_view generation, std::size_t index) {
    return std::string(chunkPrefix) + std::string(generation) + "/" + std::to_string(index);
}
// Cryptographic randomness makes independently staged generations distinct.
std::string freshGeneration() {
    std::array<unsigned char, 16> bytes{};
    if (RAND_bytes(bytes.data(), static_cast<int>(bytes.size())) != 1) throw std::runtime_error("Cannot prepare protected calendar credentials");
    constexpr char hex[] = "0123456789abcdef";
    std::string result; result.reserve(bytes.size() * 2);
    for (const auto byte : bytes) { result += hex[byte >> 4]; result += hex[byte & 15]; }
    return result;
}
}

// Refuse to instantiate a store that cannot protect its data.
ChunkedCredentialStore::ChunkedCredentialStore(std::shared_ptr<KeyedCredentialStore> backend) : backend_(std::move(backend)) {
    if (!backend_) throw std::invalid_argument("A protected credential backend is required");
}
// Fall back to the legacy item only before the first successful migration.
std::optional<std::string> ChunkedCredentialStore::load() {
    const auto encoded = backend_->load(manifestKey);
    if (!encoded) return backend_->load(legacyKey);
    const auto manifest = parseManifest(*encoded);
    std::string result; result.reserve(manifest.size);
    for (std::size_t index = 0; index < manifest.count; ++index) {
        const auto part = backend_->load(chunkKey(manifest.generation, index));
        const auto expected = std::min(chunkSize, manifest.size - result.size());
        if (!part || part->size() != expected) invalid();
        result += *part;
    }
    return result;
}
// A failed stage or manifest write leaves the prior published generation intact.
void ChunkedCredentialStore::save(std::string_view value) {
    if (value.empty() || value.size() > maximumSize) invalid();
    std::optional<Manifest> previous;
    if (const auto existing = backend_->load(manifestKey)) previous = parseManifest(*existing);
    const auto generation = freshGeneration();
    const auto count = (value.size() + chunkSize - 1) / chunkSize;
    std::size_t written = 0;
    try {
        for (; written < count; ++written) {
            const auto offset = written * chunkSize;
            backend_->save(chunkKey(generation, written), value.substr(offset, chunkSize));
        }
        backend_->save(manifestKey, "DM2:" + generation + ":" + std::to_string(count) + ":" + std::to_string(value.size()));
    } catch (...) {
        for (std::size_t index = 0; index < written; ++index) {
            try { backend_->erase(chunkKey(generation, index)); } catch (...) {}
        }
        throw;
    }
    // Publication already succeeded. Cleanup is best effort; clear enumerates
    // all leftovers, including chunks left by an interrupted earlier process.
    if (previous) for (std::size_t index = 0; index < previous->count; ++index) {
        try { backend_->erase(chunkKey(previous->generation, index)); } catch (...) {}
    }
    try { backend_->erase(legacyKey); } catch (...) {}
}
// Attempt every deletion even if one entry fails, then report incomplete removal.
void ChunkedCredentialStore::clear() {
    bool failed = false;
    std::vector<std::string> chunks;
    try { chunks = backend_->list(chunkPrefix); } catch (...) { failed = true; }
    for (const auto& key : chunks) {
        if (!key.starts_with(chunkPrefix)) { failed = true; continue; }
        try { backend_->erase(key); } catch (...) { failed = true; }
    }
    try { backend_->erase(manifestKey); } catch (...) { failed = true; }
    try { backend_->erase(legacyKey); } catch (...) { failed = true; }
    if (failed) throw std::runtime_error("Could not remove all protected calendar credentials");
}
} // namespace daymark
