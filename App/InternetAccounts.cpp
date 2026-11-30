#include "InternetAccounts.h"
#include <stdexcept>

// Other platforms must supply their own verified account provider; they must
// never turn an unsupported query into a successful empty account list.
InternetAccountsSnapshot readNativeInternetAccounts() {
    throw std::runtime_error("Internet Accounts enumeration is not supported on this platform.");
}
