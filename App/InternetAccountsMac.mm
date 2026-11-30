#include "InternetAccountsMac.h"
#import <Accounts/Accounts.h>
#include <stdexcept>
#include <utility>

namespace {
// Preserve the OS distinction between an absent property and an empty string.
// The returned C++ string owns its bytes after the autorelease pool drains.
std::optional<std::string> copyText(NSString* value) {
    if (!value) return std::nullopt;
    const char* bytes = value.UTF8String;
    if (!bytes) return std::nullopt;
    return std::string(bytes);
}
}

#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wdeprecated-declarations"
InternetAccountsSnapshot copyMacInternetAccounts(NSArray* accounts) {
    if (!accounts) throw std::runtime_error("macOS did not return an Internet Accounts list; access may be unavailable.");
    InternetAccountsSnapshot result;
    result.accounts.reserve(accounts.count);
    for (ACAccount* account in accounts) {
        ACAccountType* type = account.accountType;
        InternetAccount item;
        item.identifier = copyText(account.identifier);
        item.typeIdentifier = copyText(type.identifier);
        item.accessGranted = type && type.accessGranted;
        if (item.accessGranted) {
            item.displayName = copyText(account.accountDescription);
            item.username = copyText(account.username);
        }
        result.accounts.push_back(std::move(item));
    }
    return result;
}

InternetAccountsSnapshot readNativeInternetAccounts() {
    @autoreleasepool {
        @try {
            ACAccountStore* store = [[ACAccountStore alloc] init];
            if (!store) throw std::runtime_error("Could not open the macOS Accounts store.");
            return copyMacInternetAccounts(store.accounts);
        } @catch (NSException* exception) {
            (void)exception;
            throw std::runtime_error("Could not read the macOS Internet Accounts list.");
        }
    }
}
#pragma clang diagnostic pop
