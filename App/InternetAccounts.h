#pragma once

#include <functional>
#include <optional>
#include <string>
#include <vector>

// Non-secret metadata copied from a single OS-visible account. Missing fields
// remain absent; the OS, not Daymark, determines which metadata is accessible.
struct InternetAccount final {
    std::optional<std::string> identifier;
    std::optional<std::string> typeIdentifier;
    bool accessGranted = false;
    std::optional<std::string> displayName;
    std::optional<std::string> username;
};

// This is a point-in-time, caller-owned result, not a complete-account claim
// or a calendar source binding. It contains no credential material.
struct InternetAccountsSnapshot final {
    std::vector<InternetAccount> accounts;
};

// Hosts explicitly inject the OS boundary. The function may throw when the
// platform cannot supply a result and must not request or mutate credentials.
using InternetAccountsReader = std::function<InternetAccountsSnapshot()>;

// Native host adapter. Call only in response to an explicit account-list
// request and never on the UI thread; unsupported platforms report an error.
[[nodiscard]] InternetAccountsSnapshot readNativeInternetAccounts();
