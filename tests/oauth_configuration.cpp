#include "OAuthConfiguration.h"
#include <stdexcept>

namespace {
void require(bool value, const char* reason) { if (!value) throw std::runtime_error(reason); }
template<class F> void rejects(F operation) {
    try { operation(); } catch (const std::invalid_argument&) { return; }
    throw std::runtime_error("Invalid OAuth configuration was accepted");
}
}

int main(int argc, char** argv) {
    require(argc == 5, "Expected a configuration fixture path and embedded registration values");
    const auto bundled = daymark::bundledOAuthClientSettings();
    require(bundled.googleClientId == argv[2] && bundled.googleClientSecret == argv[3] && bundled.microsoftClientId == argv[4],
            "Built-in public client settings do not match the distributor configuration");
    const auto settings = daymark::parseOAuthClientSettings(
        R"({"google":{"client_id":"google-desktop","client_secret":"example-secret"},"microsoft":{"client_id":"microsoft-desktop"}})");
    require(settings.googleClientId == "google-desktop" && settings.googleClientSecret == "example-secret" &&
            settings.microsoftClientId == "microsoft-desktop", "OAuth client settings did not parse");
    const auto empty = daymark::parseOAuthClientSettings("{}");
    require(empty.googleClientId.empty() && empty.microsoftClientId.empty(), "Absent clients should remain unconfigured");
    const auto fromFile = daymark::loadOAuthClientSettings(argv[1]);
    require(fromFile.googleClientId == "fixture-google" && fromFile.microsoftClientId == "fixture-microsoft",
            "Installed-style OAuth client configuration did not load");
    require(daymark::loadOAuthClientSettings(std::string(argv[1]) + ".missing").googleClientId.empty(),
            "A missing optional configuration was not treated as empty");
    rejects([] { (void)daymark::parseOAuthClientSettings("not-json"); });
    rejects([] { (void)daymark::parseOAuthClientSettings(R"({"google":{"client_id":42}})"); });
    rejects([] { (void)daymark::parseOAuthClientSettings(R"({"microsoft":[]})"); });
    rejects([] { (void)daymark::parseOAuthClientSettings(std::string(65537, 'x')); });
    auto environment = [](const char* key) -> std::string {
        if (std::string_view(key) == "DAYMARK_GOOGLE_CLIENT_ID") return "environment-google";
        return {};
    };
    require(daymark::oauthClientSetting(settings, "DAYMARK_GOOGLE_CLIENT_ID", environment) == "environment-google" &&
            daymark::oauthClientSetting(settings, "DAYMARK_GOOGLE_CLIENT_SECRET", environment).empty() &&
            daymark::oauthClientSetting(settings, "DAYMARK_MICROSOFT_CLIENT_ID", environment) == "microsoft-desktop",
            "Environment and file client settings were mixed incorrectly");
    const auto customPath = daymark::oauthClientSettingsPath([](const char* key) -> std::string {
        return std::string_view(key) == "DAYMARK_OAUTH_CONFIG" ? "/fixture/oauth.json" : "";
    });
    require(customPath == std::filesystem::path("/fixture/oauth.json"), "Explicit OAuth configuration path was ignored");
    const auto defaultPath = daymark::oauthClientSettingsPath([](const char* key) -> std::string {
        if (std::string_view(key) == "HOME" || std::string_view(key) == "APPDATA") return "/fixture/home";
        return {};
    });
#if defined(_WIN32)
    require(defaultPath == std::filesystem::path("/fixture/home/Daymark/oauth.json"), "Windows OAuth config path changed");
#elif defined(__APPLE__)
    require(defaultPath == std::filesystem::path("/fixture/home/Library/Application Support/Daymark/oauth.json"),
            "macOS OAuth config path changed");
#else
    require(defaultPath == std::filesystem::path("/fixture/home/.config/Daymark/oauth.json"), "OAuth config path changed");
#endif
    rejects([] { (void)daymark::parseOAuthClientSettings(R"({"google":{"client_secret":"without-id"}})"); });
}
