#include "OAuthConfiguration.h"
#include "OAuthBuildConfiguration.h"
#include <iiJson>
#include <cstdint>
#include <fstream>
#include <stdexcept>

namespace daymark {
OAuthClientSettings bundledOAuthClientSettings() {
    return {build_configuration::googleClientId, build_configuration::googleClientSecret, build_configuration::microsoftClientId};
}
namespace {
constexpr std::size_t maximumDocumentBytes = 65536;
using Object = ii::json::Value::Object;

// Read an optional string while rejecting malformed values and control bytes.
std::string field(const Object& object, std::string_view key) {
    const auto item = object.find(key);
    if (item == object.end()) return {};
    const auto value = item->second.get<std::string>();
    if (!value || value->get().size() > 4096) throw std::invalid_argument("Invalid OAuth client field");
    for (unsigned char c : value->get())
        if (c < 0x20 || c == 0x7f) throw std::invalid_argument("Invalid OAuth client field");
    return value->get();
}

// A missing provider section is permitted, but a present section must be an object.
const Object* provider(const Object& object, std::string_view key) {
    const auto item = object.find(key);
    if (item == object.end()) return nullptr;
    const auto value = item->second.get<Object>();
    if (!value) throw std::invalid_argument("Invalid OAuth provider configuration");
    return &value->get();
}
}

OAuthClientSettings parseOAuthClientSettings(std::string_view document) {
    if (document.size() > maximumDocumentBytes) throw std::invalid_argument("OAuth configuration is too large");
    const auto parsed = ii::json::parse(document);
    if (!parsed) throw std::invalid_argument("Invalid OAuth configuration");
    const auto root = parsed->get<Object>();
    if (!root) throw std::invalid_argument("Invalid OAuth configuration");
    OAuthClientSettings result;
    if (const auto google = provider(root->get(), "google")) {
        result.googleClientId = field(*google, "client_id");
        result.googleClientSecret = field(*google, "client_secret");
        if (result.googleClientId.empty() && !result.googleClientSecret.empty())
            throw std::invalid_argument("Google client secret has no client ID");
    }
    if (const auto microsoft = provider(root->get(), "microsoft"))
        result.microsoftClientId = field(*microsoft, "client_id");
    return result;
}

OAuthClientSettings loadOAuthClientSettings(const std::filesystem::path& path) {
    if (path.empty()) return {};
    std::error_code error;
    const auto present = std::filesystem::exists(path, error);
    if (error) throw std::invalid_argument("Cannot inspect OAuth configuration");
    if (!present) return {};
    std::ifstream stream(path, std::ios::binary | std::ios::ate);
    if (!stream) throw std::invalid_argument("Cannot open OAuth configuration");
    const auto size = stream.tellg();
    if (size < 0 || static_cast<std::uintmax_t>(size) > maximumDocumentBytes)
        throw std::invalid_argument("OAuth configuration is too large");
    std::string document(static_cast<std::size_t>(size), '\0');
    stream.seekg(0);
    if (!document.empty() && !stream.read(document.data(), static_cast<std::streamsize>(document.size())))
        throw std::invalid_argument("Cannot read OAuth configuration");
    return parseOAuthClientSettings(document);
}

std::filesystem::path oauthClientSettingsPath(const OAuthEnvironment& environment) {
    if (!environment) throw std::invalid_argument("OAuth environment is unavailable");
    if (auto explicitPath = environment("DAYMARK_OAUTH_CONFIG"); !explicitPath.empty()) return explicitPath;
#if defined(_WIN32)
    const auto base = environment("APPDATA");
    return base.empty() ? std::filesystem::path{} : std::filesystem::path(base) / "Daymark" / "oauth.json";
#elif defined(__APPLE__)
    const auto base = environment("HOME");
    return base.empty() ? std::filesystem::path{} : std::filesystem::path(base) / "Library" / "Application Support" / "Daymark" / "oauth.json";
#else
    if (auto base = environment("XDG_CONFIG_HOME"); !base.empty()) return std::filesystem::path(base) / "Daymark" / "oauth.json";
    const auto base = environment("HOME");
    return base.empty() ? std::filesystem::path{} : std::filesystem::path(base) / ".config" / "Daymark" / "oauth.json";
#endif
}

std::string oauthClientSetting(const OAuthClientSettings& settings, std::string_view key,
                               const OAuthEnvironment& environment) {
    if (!environment) throw std::invalid_argument("OAuth environment is unavailable");
    if (key == "DAYMARK_GOOGLE_CLIENT_ID" || key == "DAYMARK_GOOGLE_CLIENT_SECRET") {
        const auto id = environment("DAYMARK_GOOGLE_CLIENT_ID");
        if (!id.empty()) return key == "DAYMARK_GOOGLE_CLIENT_ID" ? id : environment("DAYMARK_GOOGLE_CLIENT_SECRET");
        return key == "DAYMARK_GOOGLE_CLIENT_ID" ? settings.googleClientId : settings.googleClientSecret;
    }
    if (key == "DAYMARK_MICROSOFT_CLIENT_ID") {
        const auto id = environment("DAYMARK_MICROSOFT_CLIENT_ID");
        return id.empty() ? settings.microsoftClientId : id;
    }
    return {};
}
} // namespace daymark
