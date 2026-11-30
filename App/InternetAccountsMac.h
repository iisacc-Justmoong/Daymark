#pragma once

#include "InternetAccounts.h"
#import <Foundation/Foundation.h>

// Copy metadata from an already supplied Accounts array. The input and its
// objects remain owned by the caller; nil is an unavailable result, not an
// empty account list. Protected fields are read only after type access is
// granted. No account is changed and no credential is accessed.
[[nodiscard]] InternetAccountsSnapshot copyMacInternetAccounts(NSArray* accounts);
