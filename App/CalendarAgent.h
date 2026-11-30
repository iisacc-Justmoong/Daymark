#pragma once

#include "InternetAccounts.h"
#include <memory>
#include <functional>
#include <iosfwd>
#include <optional>
#include <string>
#include <string_view>

class CalendarWorkspace;
class CalendarPresentation;

// The host injects access to the durable Daymark workspace explicitly.
using CalendarAgentWorkspaceFactory = std::function<std::shared_ptr<CalendarWorkspace>()>;

// One local session per MCP transport; the host chooses its storage boundary.
class CalendarAgent final {
public:
    explicit CalendarAgent(InternetAccountsReader internetAccounts = {}, CalendarAgentWorkspaceFactory persistentWorkspace = {});
    ~CalendarAgent();
    CalendarAgent(const CalendarAgent&) = delete;
    CalendarAgent& operator=(const CalendarAgent&) = delete;
    [[nodiscard]] std::optional<std::string> handle(std::string_view line);
private:
    bool initialized_ = false, ready_ = false;
    // The session's opening clock is retained so display-zone changes do not
    // silently substitute the host's current date for a caller-supplied date.
    std::string owner_, zone_, referenceNow_;
    std::shared_ptr<CalendarWorkspace> workspace_;
    std::unique_ptr<CalendarPresentation> presentation_;
    InternetAccountsReader internetAccounts_;
    CalendarAgentWorkspaceFactory persistentWorkspace_;
};

// The caller owns the transport and explicitly supplies any OS account reader;
// without one, account queries fail instead of implicitly accessing the system.
void runCalendarAgent(std::istream& input, std::ostream& output, InternetAccountsReader internetAccounts = {},
                      CalendarAgentWorkspaceFactory persistentWorkspace = {});

