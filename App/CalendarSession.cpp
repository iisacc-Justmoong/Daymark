#include "CalendarSession.h"
#include <utility>

std::string chooseAppleCalendarSource(std::span<const iiCalendarIntegration::AppleCalendarSource> sources,
                                      std::string_view configuredId) {
    const iiCalendarIntegration::AppleCalendarSource* selected = nullptr;
    for (const auto& source : sources) {
        if (!source.calDav || source.id.empty()) continue;
        if (configuredId.empty() ? source.title != "iCloud" : source.id != configuredId) continue;
        if (selected) throw iiCalendarIntegration::ExternalCalendarError(iiCalendarIntegration::ExternalCalendarErrorCode::NotFound,
            "An explicit Apple calendar source is required");
        selected = &source;
    }
    if (!selected) throw iiCalendarIntegration::ExternalCalendarError(iiCalendarIntegration::ExternalCalendarErrorCode::NotFound,
        "No matching iCloud calendar source is configured on this device");
    return selected->id;
}

void CalendarSession::openWorkspace(iiCalendarIntegration::CalendarWorkspaceIdentity identity) { accounts_.setWorkspace(std::move(identity)); }
void CalendarSession::signOut() { accounts_.setWorkspace(std::nullopt); }
bool CalendarSession::isOpen() const { return accounts_.workspaceOpen(); }
std::vector<iiCalendarIntegration::CalendarAccount> CalendarSession::accounts() const { return accounts_.accounts(); }
iiCalendarIntegration::CalendarAccount CalendarSession::connect(iiCalendarIntegration::ExternalAccount account,
    std::shared_ptr<iiCalendarIntegration::ExternalCalendarProvider> provider, std::optional<iiCalendarIntegration::TimeRange> window) {
    return accounts_.connect(std::move(account), std::move(provider), window);
}
iiCalendarIntegration::CalendarAccount CalendarSession::connectGoogle(iiCalendarIntegration::CalendarAccessToken token,
    iiCalendarIntegration::CalendarHttpGet get, std::optional<iiCalendarIntegration::TimeRange> window) {
    return accounts_.connectGoogle(std::move(token), std::move(get), {}, window);
}
iiCalendarIntegration::CalendarAccount CalendarSession::connectMicrosoft(iiCalendarIntegration::CalendarAccessToken token,
    iiCalendarIntegration::CalendarHttpGet get, std::optional<iiCalendarIntegration::TimeRange> window) {
    return accounts_.connectMicrosoft(std::move(token), std::move(get), {}, window);
}
iiCalendarIntegration::CalendarAccount CalendarSession::restoreGoogle(std::string subject, iiCalendarIntegration::CalendarAccessToken token,
    iiCalendarIntegration::CalendarHttpGet get, std::optional<iiCalendarIntegration::TimeRange> window) {
    return accounts_.connectGoogleForSubject(std::move(subject), std::move(token), std::move(get), {}, window);
}
iiCalendarIntegration::CalendarAccount CalendarSession::restoreMicrosoft(std::string subject, iiCalendarIntegration::CalendarAccessToken token,
    iiCalendarIntegration::CalendarHttpGet get, std::optional<iiCalendarIntegration::TimeRange> window) {
    return accounts_.connectMicrosoftForSubject(std::move(subject), std::move(token), std::move(get), {}, window);
}
iiCalendarIntegration::CalendarAccount CalendarSession::connectApple(iiCalendarIntegration::AppleCalendarOptions options, iiCalendarIntegration::TimeRange window) {
    return accounts_.connectApple(std::move(options), window);
}
std::vector<iiCalendarIntegration::CalendarObject> CalendarSession::synchronize(const std::string& account, iiCalendarIntegration::TimeRange window) {
    accounts_.synchronize(account, window);
    return accounts_.calendars(account);
}
iiCalendarIntegration::Event CalendarSession::createEvent(const std::string& account, const std::string& calendar, iiCalendarIntegration::Event draft) {
    return accounts_.createEvent(account, calendar, std::move(draft));
}
iiCalendarIntegration::Event CalendarSession::updateOccurrence(const std::string& account, const std::string& calendar,
    const std::string& eventId, const iiCalendarIntegration::EventOccurrenceUpdate& change) {
    return accounts_.updateOccurrence(account, calendar, eventId, change);
}
iiCalendarIntegration::Event CalendarSession::updateOccurrenceIfUnchanged(const std::string& account, const std::string& calendar,
    const std::string& eventId, const iiCalendarIntegration::Event& expected, const iiCalendarIntegration::EventOccurrenceUpdate& change) {
    return accounts_.updateOccurrenceIfUnchanged(account, calendar, eventId, expected, change);
}
void CalendarSession::deleteOccurrenceIfUnchanged(const std::string& account, const std::string& calendar,
    const std::string& eventId, const iiCalendarIntegration::Event& expected) {
    accounts_.deleteOccurrenceIfUnchanged(account, calendar, eventId, expected);
}
std::vector<iiCalendarIntegration::RemoteTaskList> CalendarSession::taskLists(const std::string& account) { return accounts_.taskLists(account); }
std::vector<iiCalendarIntegration::RemoteTask> CalendarSession::readTasks(const std::string& account) { return accounts_.readTasks(account); }
void CalendarSession::linkTaskSource(const std::string& account, const std::string& source) { accounts_.linkTaskSource(account, source); }
iiCalendarIntegration::RemoteTask CalendarSession::updateTask(const std::string& account, const iiCalendarIntegration::RemoteTask& expected,
    const iiCalendarIntegration::RemoteTaskUpdate& change) { return accounts_.updateTask(account, expected, change); }
void CalendarSession::deleteTask(const std::string& account, const iiCalendarIntegration::RemoteTask& expected) { accounts_.deleteTask(account, expected); }
iiCalendarIntegration::Event CalendarSession::createTask(const std::string& account, const std::string& calendar,
                                                         const std::string& list, iiCalendarIntegration::Event draft,
                                                         bool confirmUnverifiedSource) {
    return accounts_.createTask(account, calendar, list, std::move(draft), confirmUnverifiedSource);
}
void CalendarSession::setEnabled(const std::string& account, bool enabled) { accounts_.setEnabled(account, enabled); }
bool CalendarSession::disconnect(const std::string& account) { return accounts_.disconnect(account); }
std::vector<iiCalendarIntegration::CalendarObject> CalendarSession::calendars(const std::string& account) const { return accounts_.calendars(account); }
std::string CalendarSession::connectionDocument() const { return accounts_.connectionDocument(); }
void CalendarSession::restoreConnections(const std::string& document) { accounts_.restoreConnections(document); }
