#include "OAuthCredentialStore.h"
#include "ChunkedCredentialStore.h"
#include <algorithm>
#include <limits>
#include <stdexcept>
#ifdef __APPLE__
#include <CoreFoundation/CoreFoundation.h>
#include <Security/Security.h>
#elif defined(_WIN32)
#include <windows.h>
#include <wincred.h>
#endif

namespace daymark {
namespace {
[[noreturn]] void unavailable() { throw std::runtime_error("The operating system credential store is unavailable"); }
#ifdef __APPLE__
// Own a Core Foundation object while keeping all security errors sanitized.
template<class T> class Owned final {
public:
    explicit Owned(T value) : value_(value) { if (!value_) unavailable(); }
    ~Owned() { CFRelease(value_); }
    Owned(const Owned&) = delete;
    Owned& operator=(const Owned&) = delete;
    T get() const { return value_; }
private:
    T value_;
};
// A generic-password item belongs to the current user's login keychain.
class NativeStore final : public SecureCredentialStore {
    static CFMutableDictionaryRef query() {
        auto result = CFDictionaryCreateMutable(nullptr, 0, &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks);
        if (!result) unavailable();
        CFDictionarySetValue(result, kSecClass, kSecClassGenericPassword);
        CFDictionarySetValue(result, kSecAttrService, CFSTR("com.iisacc.daymark.oauth.v1"));
        CFDictionarySetValue(result, kSecAttrAccount, CFSTR("workspace"));
        return result;
    }
public:
    std::optional<std::string> load() override {
        Owned request(query());
        CFDictionarySetValue(request.get(), kSecReturnData, kCFBooleanTrue);
        CFTypeRef raw = nullptr;
        const auto status = SecItemCopyMatching(request.get(), &raw);
        if (status == errSecItemNotFound) return {};
        if (status != errSecSuccess || !raw) unavailable();
        Owned value(raw);
        if (CFGetTypeID(value.get()) != CFDataGetTypeID()) unavailable();
        auto data = static_cast<CFDataRef>(value.get());
        const auto size = CFDataGetLength(data);
        if (size < 0 || size > 1024 * 1024) unavailable();
        if (size == 0) return std::string{};
        return std::string(reinterpret_cast<const char*>(CFDataGetBytePtr(data)), static_cast<std::size_t>(size));
    }
    void save(std::string_view value) override {
        if (value.size() > 1024 * 1024) unavailable();
        Owned request(query());
        Owned data(CFDataCreate(nullptr, reinterpret_cast<const UInt8*>(value.data()), static_cast<CFIndex>(value.size())));
        Owned update(CFDictionaryCreateMutable(nullptr, 0, &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks));
        CFDictionarySetValue(update.get(), kSecValueData, data.get());
        const auto status = SecItemUpdate(request.get(), update.get());
        if (status == errSecSuccess) return;
        if (status != errSecItemNotFound) unavailable();
        CFDictionarySetValue(request.get(), kSecValueData, data.get());
        if (SecItemAdd(request.get(), nullptr) != errSecSuccess) unavailable();
    }
    void clear() override {
        Owned request(query());
        const auto status = SecItemDelete(request.get());
        if (status != errSecSuccess && status != errSecItemNotFound) unavailable();
    }
};
#elif defined(_WIN32)
// Each Windows Credential Manager entry is independently protected and bound
// to the current user. Names are ASCII application metadata, never secrets.
class WindowsKeyedStore final : public KeyedCredentialStore {
    static std::wstring target(std::string_view value) {
        if (value.empty() || value.size() > 200 || std::any_of(value.begin(), value.end(), [](unsigned char c) { return c < 0x21 || c > 0x7e; })) unavailable();
        return std::wstring(value.begin(), value.end());
    }
public:
    std::optional<std::string> load(std::string_view name) override {
        const auto key = target(name);
        PCREDENTIALW raw = nullptr;
        if (!CredReadW(key.c_str(), CRED_TYPE_GENERIC, 0, &raw)) {
            if (GetLastError() == ERROR_NOT_FOUND) return {};
            unavailable();
        }
        std::unique_ptr<CREDENTIALW, decltype(&CredFree)> credential(raw, &CredFree);
        if (credential->CredentialBlobSize > CRED_MAX_CREDENTIAL_BLOB_SIZE) unavailable();
        return std::string(reinterpret_cast<const char*>(credential->CredentialBlob), credential->CredentialBlobSize);
    }
    void save(std::string_view name, std::string_view value) override {
        if (value.size() > CRED_MAX_CREDENTIAL_BLOB_SIZE) unavailable();
        auto key = target(name);
        CREDENTIALW credential{}; credential.Type = CRED_TYPE_GENERIC;
        credential.TargetName = key.data();
        credential.CredentialBlobSize = static_cast<DWORD>(value.size());
        credential.CredentialBlob = reinterpret_cast<LPBYTE>(const_cast<char*>(value.data()));
        credential.Persist = CRED_PERSIST_LOCAL_MACHINE;
        if (!CredWriteW(&credential, 0)) unavailable();
    }
    void erase(std::string_view name) override {
        const auto key = target(name);
        if (!CredDeleteW(key.c_str(), CRED_TYPE_GENERIC, 0) && GetLastError() != ERROR_NOT_FOUND) unavailable();
    }
    std::vector<std::string> list(std::string_view prefix) override {
        const auto filter = target(prefix) + L"*";
        DWORD count = 0; PCREDENTIALW* raw = nullptr;
        if (!CredEnumerateW(filter.c_str(), 0, &count, &raw)) {
            if (GetLastError() == ERROR_NOT_FOUND) return {};
            unavailable();
        }
        std::unique_ptr<void, decltype(&CredFree)> memory(raw, &CredFree);
        std::vector<std::string> result;
        for (DWORD index = 0; index < count; ++index) {
            const auto credential = raw[index];
            if (!credential || credential->Type != CRED_TYPE_GENERIC || !credential->TargetName) continue;
            std::wstring_view name(credential->TargetName);
            if (name.size() > 200 || std::any_of(name.begin(), name.end(), [](wchar_t c) { return c < 0x21 || c > 0x7e; })) unavailable();
            std::string narrowed(name.begin(), name.end());
            if (narrowed.starts_with(prefix)) result.push_back(std::move(narrowed));
        }
        return result;
    }
};
class NativeStore final : public SecureCredentialStore {
    ChunkedCredentialStore store_{std::make_shared<WindowsKeyedStore>()};
public:
    std::optional<std::string> load() override { return store_.load(); }
    void save(std::string_view value) override { store_.save(value); }
    void clear() override { store_.clear(); }
};
#else
// Do not silently downgrade to a file when no secure platform store is available.
class NativeStore final : public SecureCredentialStore {
public:
    std::optional<std::string> load() override { unavailable(); }
    void save(std::string_view) override { unavailable(); }
    void clear() override { unavailable(); }
};
#endif
}
std::shared_ptr<SecureCredentialStore> nativeCredentialStore() { return std::make_shared<NativeStore>(); }
} // namespace daymark
