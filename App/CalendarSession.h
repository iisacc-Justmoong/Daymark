#pragma once
#include <iiCalendarIntegration>
#include <span>
#include <string_view>

// Choose exactly one EventKit account for Daymark's iCloud option. An explicit
// source ID takes precedence over the automatic match for a named iCloud source.
[[nodiscard]] std::string chooseAppleCalendarSource(std::span<const iiCalendarIntegration::AppleCalendarSource> sources,
                                                    std::string_view configuredId = {});

// Owns one host-defined workspace and its external provider attachments.
// I/O methods are synchronous and must be called on the application worker.
class CalendarSession final {
public:
    // Opening the same identity retains connections; replacing it retires them.
    void openWorkspace(iiCalendarIntegration::CalendarWorkspaceIdentity identity);
    // Retire all account connections and their cached data.
    void signOut();
    // A workspace is an isolation boundary, not an authentication assertion.
    [[nodiscard]] bool isOpen() const;
    [[nodiscard]] std::vector<iiCalendarIntegration::CalendarAccount> accounts() const;
    // Attach an authenticated custom provider supplied by the host.
    iiCalendarIntegration::CalendarAccount connect(iiCalendarIntegration::ExternalAccount, std::shared_ptr<iiCalendarIntegration::ExternalCalendarProvider>,
                                        std::optional<iiCalendarIntegration::TimeRange> window = {});
    // The host supplies current OAuth credentials and optionally a test transport.
    iiCalendarIntegration::CalendarAccount connectGoogle(iiCalendarIntegration::CalendarAccessToken, iiCalendarIntegration::CalendarHttpGet = {},
                                              std::optional<iiCalendarIntegration::TimeRange> window = {});
    iiCalendarIntegration::CalendarAccount connectMicrosoft(iiCalendarIntegration::CalendarAccessToken, iiCalendarIntegration::CalendarHttpGet = {},
                                                 std::optional<iiCalendarIntegration::TimeRange> window = {});
    // Reattach only the saved identity before accessing its provider calendars.
    iiCalendarIntegration::CalendarAccount restoreGoogle(std::string subject, iiCalendarIntegration::CalendarAccessToken,
        iiCalendarIntegration::CalendarHttpGet = {}, std::optional<iiCalendarIntegration::TimeRange> window = {});
    iiCalendarIntegration::CalendarAccount restoreMicrosoft(std::string subject, iiCalendarIntegration::CalendarAccessToken,
        iiCalendarIntegration::CalendarHttpGet = {}, std::optional<iiCalendarIntegration::TimeRange> window = {});
    // Apple authorization is obtained separately before attaching device sources.
    iiCalendarIntegration::CalendarAccount connectApple(iiCalendarIntegration::AppleCalendarOptions, iiCalendarIntegration::TimeRange window);
    // Refresh a provider and retrieve complete snapshots for the requested interval.
    [[nodiscard]] std::vector<iiCalendarIntegration::CalendarObject> synchronize(const std::string& account, iiCalendarIntegration::TimeRange);
    // These synchronous writes use the already-attached account on the worker.
    [[nodiscard]] iiCalendarIntegration::Event createEvent(const std::string& account, const std::string& calendar, iiCalendarIntegration::Event draft);
    // The event ID addresses one occurrence in the published account snapshot.
    [[nodiscard]] iiCalendarIntegration::Event updateOccurrence(const std::string& account, const std::string& calendar,
        const std::string& eventId, const iiCalendarIntegration::EventOccurrenceUpdate& change);
    // The expected account snapshot must still match when the worker writes.
    [[nodiscard]] iiCalendarIntegration::Event updateOccurrenceIfUnchanged(const std::string& account, const std::string& calendar,
        const std::string& eventId, const iiCalendarIntegration::Event& expected,
        const iiCalendarIntegration::EventOccurrenceUpdate& change);
    // Execute on the provider worker; the expected snapshot remains caller-owned.
    void deleteOccurrenceIfUnchanged(const std::string& account, const std::string& calendar,
        const std::string& eventId, const iiCalendarIntegration::Event& expected);
    [[nodiscard]] std::vector<iiCalendarIntegration::RemoteTaskList> taskLists(const std::string& account);
    // Read every available task collection for this connected account on a worker.
    [[nodiscard]] std::vector<iiCalendarIntegration::RemoteTask> readTasks(const std::string& account);
    // Link an explicitly selected device reminder source on the provider worker.
    void linkTaskSource(const std::string& account, const std::string& source);
    [[nodiscard]] iiCalendarIntegration::RemoteTask updateTask(const std::string& account, const iiCalendarIntegration::RemoteTask& expected,
        const iiCalendarIntegration::RemoteTaskUpdate& change);
    void deleteTask(const std::string& account, const iiCalendarIntegration::RemoteTask& expected);
    [[nodiscard]] iiCalendarIntegration::Event createTask(const std::string& account, const std::string& calendar,
                                                           const std::string& list, iiCalendarIntegration::Event draft,
                                                           bool confirmUnverifiedSource = false);
    void setEnabled(const std::string& account, bool enabled);
    [[nodiscard]] bool disconnect(const std::string& account);
    [[nodiscard]] std::vector<iiCalendarIntegration::CalendarObject> calendars(const std::string& account) const;
    // Documents contain metadata only; the host separately owns credential storage.
    [[nodiscard]] std::string connectionDocument() const;
    void restoreConnections(const std::string& document);
private:
    iiCalendarIntegration::CalendarAccountManager accounts_;
};
