#include "InternetAccountsMac.h"
#import <Foundation/Foundation.h>
#include <stdexcept>

// These in-memory objects implement only the public properties consumed by the
// mapper. No ACAccountStore is created and no real account or credential is read.
@interface FixtureAccountType : NSObject
@property(nonatomic, copy) NSString* identifier;
@property(nonatomic) BOOL accessGranted;
@end
@implementation FixtureAccountType
@end

@interface FixtureAccount : NSObject
@property(nonatomic, copy) NSString* identifier;
@property(nonatomic, strong) FixtureAccountType* accountType;
@property(nonatomic, copy) NSString* fixtureName;
@property(nonatomic, copy) NSString* fixtureUsername;
@property(nonatomic) NSUInteger protectedReads;
@end
@implementation FixtureAccount
- (NSString*)accountDescription { ++self.protectedReads; return self.fixtureName; }
- (NSString*)username { ++self.protectedReads; return self.fixtureUsername; }
@end

static void require(bool value, const char* message) {
    if (!value) throw std::runtime_error(message);
}

int main() {
    @autoreleasepool {
        auto grantedType = [FixtureAccountType new]; grantedType.identifier = @"example.allowed"; grantedType.accessGranted = YES;
        auto deniedType = [FixtureAccountType new]; deniedType.identifier = @"example.denied"; deniedType.accessGranted = NO;
        auto first = [FixtureAccount new]; first.identifier = @"opaque-1"; first.accountType = grantedType;
        first.fixtureName = @"개인"; first.fixtureUsername = @"first@example.test";
        auto second = [FixtureAccount new]; second.identifier = @"opaque-2"; second.accountType = deniedType;
        second.fixtureName = @"protected"; second.fixtureUsername = @"secret@example.test";
        auto absent = [FixtureAccount new]; absent.identifier = nil; absent.accountType = nil;
        const auto snapshot = copyMacInternetAccounts(@[first, second, absent]);
        require(snapshot.accounts.size() == 3, "The source list was not copied");
        require(snapshot.accounts[0].identifier == "opaque-1" && snapshot.accounts[0].typeIdentifier == "example.allowed" &&
                snapshot.accounts[0].accessGranted && snapshot.accounts[0].displayName == "개인" &&
                snapshot.accounts[0].username == "first@example.test" && first.protectedReads == 2,
                "Granted account metadata was not copied faithfully");
        require(!snapshot.accounts[1].accessGranted && !snapshot.accounts[1].displayName && !snapshot.accounts[1].username &&
                second.protectedReads == 0, "Protected account properties were read without access");
        require(!snapshot.accounts[2].identifier && !snapshot.accounts[2].typeIdentifier && !snapshot.accounts[2].accessGranted &&
                absent.protectedReads == 0, "Missing metadata was guessed");
        require(copyMacInternetAccounts(@[]).accounts.empty(), "An explicit empty list was rejected");
        bool failed = false;
        try { (void)copyMacInternetAccounts(nil); } catch (const std::runtime_error&) { failed = true; }
        require(failed, "An unavailable list was treated as a successful empty list");
    }
}
