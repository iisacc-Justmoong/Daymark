#pragma once
#include <string_view>

// A user's provider choice is independent of the mechanism used to connect it.
enum class CalendarProvider { Device, ICloud, Outlook, Google };

// Select a connection route without assuming that a provider is authenticated.
enum class CalendarConnectionRoute { Device, Browser, RegistrationRequired, Unsupported };

// Device access and direct provider login are distinct user choices. A direct
// provider request never silently changes into a device-account request.
[[nodiscard]] constexpr CalendarConnectionRoute calendarConnectionRoute(
        CalendarProvider provider, bool deviceAvailable, bool oauthConfigured) noexcept {
    if (provider == CalendarProvider::Device || provider == CalendarProvider::ICloud)
        return deviceAvailable ? CalendarConnectionRoute::Device : CalendarConnectionRoute::Unsupported;
    if (oauthConfigured) return CalendarConnectionRoute::Browser;
    return CalendarConnectionRoute::RegistrationRequired;
}

// Display the provider the user chose without inferring the identity of a device source.
[[nodiscard]] constexpr std::string_view calendarProviderName(CalendarProvider provider) noexcept {
    switch (provider) {
        case CalendarProvider::Device: return "device";
        case CalendarProvider::ICloud: return "iCloud";
        case CalendarProvider::Outlook: return "Outlook";
        case CalendarProvider::Google: return "Google";
    }
    return "Calendar";
}
