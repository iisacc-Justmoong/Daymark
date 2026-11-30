#pragma once
#include "CalendarViewPreferences.h"
#include "CalendarCreationPreferences.h"
#include "CalendarColors.h"
#include "CalendarSets.h"
#include <iiCalendarIntegration>
#include <compare>
#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

struct LocalCalendar final {
    std::string id, name;
    // Empty for an in-memory calendar; external snapshots retain their owning account.
    std::string accountId;
    bool readOnly = false;
    // Local calendars may choose an LVUI color; -1 preserves legacy ordering.
    int color = automaticCalendarColor;
    // Provider-owned metadata is read-only and is never inferred from the LVUI palette.
    std::string providerColor;
    bool operator==(const LocalCalendar&) const = default;
};

// A confirmation is valid only while both other connections and this catalog
// connection have remained unchanged. It is opaque to the caller.
struct CalendarWorkspaceRevision final {
    std::int64_t externalGeneration = 0, ownChanges = 0;
    bool operator==(const CalendarWorkspaceRevision&) const = default;
};

struct CalendarEventDraft final {
    std::string calendarId, title, start, end, location, notes;
    std::string zone = "UTC";
    bool allDay = false, task = false, busy = true;
    // Omitted metadata preserves the stored value. Empty tags/URL clear them;
    // repeatCount zero removes the end condition. Progress excludes completion,
    // which has a separate explicit action and timestamp.
    std::optional<unsigned> priority, progress, repeatInterval, repeatCount;
    std::optional<std::vector<std::string>> tags;
    std::optional<std::string> url, deadline;
    std::optional<iiCalendarIntegration::Frequency> repeat;
    std::optional<int> alertMinutes;
    std::optional<std::pair<std::string, std::string>> linkedWork;
};

// The workspace owns these display-only identities independently of provider
// data. Event IDs are already account-scoped; recurring occurrences use the
// absolute original start. Connected task IDs are scoped by account and list.
// Values contain no service handles and may safely survive a disconnected source.
struct CalendarHiddenItem final {
    enum class Kind { Event, ConnectedTask };
    Kind kind = Kind::Event;
    std::string accountId, listId, itemId, occurrenceStart;
    auto operator<=>(const CalendarHiddenItem&) const = default;
};

using CalendarHiddenItems = std::set<CalendarHiddenItem>;

// Values in this independent overlay are owned by Daymark, never by a remote
// provider. Empty optionals inherit the original value; a present value is an
// explicit local override. The owner serializes access on the workspace thread.
struct CalendarPersonalDetails final {
    std::optional<unsigned> priority, progress;
    std::optional<std::string> deadline, url;
    std::optional<std::vector<std::string>> tags;
    bool operator==(const CalendarPersonalDetails&) const = default;
};
using CalendarPersonalDetailsMap = std::map<CalendarHiddenItem, CalendarPersonalDetails>;

// An event badge is keyed by an already scoped event ID and, for recurrence,
// the original absolute occurrence start. It does not belong to the provider.
using CalendarEventBadgeKey = std::pair<std::string, std::string>;
using CalendarEventBadges = std::map<CalendarEventBadgeKey, std::string>;

// Factories preserve the distinct identity domains; validation occurs at the
// workspace boundary before a key can be persisted.
[[nodiscard]] inline CalendarHiddenItem calendarHiddenEvent(std::string id, std::string occurrence = {}) {
    return {CalendarHiddenItem::Kind::Event, {}, {}, std::move(id), std::move(occurrence)};
}
[[nodiscard]] inline CalendarHiddenItem calendarHiddenTask(std::string account, std::string list, std::string id) {
    return {CalendarHiddenItem::Kind::ConnectedTask, std::move(account), std::move(list), std::move(id), {}};
}

// The inspector only opens web links using these two schemes.
[[nodiscard]] bool calendarWebLink(std::string_view value);

// Resolve exact local-minute input or read an absolute RFC 3339 instant.
[[nodiscard]] iiCalendarIntegration::Instant calendarParseTime(const std::string& value, const iiCalendarIntegration::TimeZone& zone);

// Derive one task occurrence's deadline in the source time zone. The original
// occurrence retains its exact instant; later occurrences preserve the local
// day offset and wall time, resolving DST folds earlier and gaps forward.
[[nodiscard]] std::optional<iiCalendarIntegration::Instant> calendarTaskDeadline(
    const iiCalendarIntegration::Event& event, iiCalendarIntegration::Instant occurrenceStart);

// Resolve the platform's per-user application-data location without opening it.
[[nodiscard]] std::filesystem::path localCalendarWorkspacePath(const std::function<std::string(const char*)>& environment);
// Open the native host's private, durable local calendar workspace.
[[nodiscard]] std::shared_ptr<class CalendarWorkspace> openPersistentCalendarWorkspace(std::string owner);

class WorkspaceCatalog;
// Local workspace and external snapshots; persistence is explicitly supplied by the host.
class CalendarWorkspace final {
public:
    explicit CalendarWorkspace(std::string owner);
    // Opens a durable SQLite workspace without replacing an unrelated database.
    CalendarWorkspace(std::string owner, const std::filesystem::path& file);
    ~CalendarWorkspace();
    // Re-read an externally changed durable store on the owning thread.
    // Returns false for an unchanged or in-memory workspace; errors retain the
    // last published snapshot and must be reported by the caller.
    bool refreshFromDisk();
    // Write one consistent durable snapshot to a new, absolute file. Existing
    // files, including the live database, are never replaced.
    void backupTo(const std::filesystem::path& file) const;
    [[nodiscard]] CalendarWorkspaceRevision backupRestoreRevision() const;
    // Validate an independent backup first, then replace the local tables in
    // one transaction only if the confirmed workspace revision still matches.
    void restoreFrom(const std::filesystem::path& file, CalendarWorkspaceRevision confirmed);
    [[nodiscard]] const std::string& owner() const noexcept { return owner_; }
    // The workspace owns the last successfully persisted display configuration.
    [[nodiscard]] const CalendarViewPreferences& viewPreferences() const noexcept { return viewPreferences_; }
    // Validate and persist the entire configuration before publishing it in memory.
    void setViewPreferences(const CalendarViewPreferences& preferences);
    // New-item defaults belong to this workspace and do not alter existing items.
    [[nodiscard]] const CalendarCreationPreferences& creationPreferences() const noexcept { return creationPreferences_; }
    // Validate and persist before publishing; stale IDs can be retained for recovery.
    void setCreationPreferences(const CalendarCreationPreferences& preferences);
    // A user-approved mapping uses opaque OS source IDs, never source names.
    // Empty reminderSource removes a mapping; durable writes precede publication.
    [[nodiscard]] std::optional<std::string> reminderSource(const std::string& calendarSource) const;
    void setReminderSource(const std::string& calendarSource, const std::string& reminderSource);
    // Only opaque source IDs explicitly selected on this device are stored;
    // callers serialize access on the workspace thread. No credentials are held.
    [[nodiscard]] std::set<std::string, std::less<>> systemGoogleSources() const;
    void setSystemGoogleSource(const std::string& sourceId, bool selected);
    // Save the entire set catalog atomically; sources remain independently owned.
    [[nodiscard]] const CalendarSetState& calendarSets() const noexcept { return calendarSets_; }
    void setCalendarSets(const CalendarSetState& state);
    // Snapshot only: callers serialize mutations on the owning thread. Hidden
    // records are not provider mutations and survive restoring preferences.
    [[nodiscard]] const CalendarHiddenItems& hiddenItems() const noexcept { return hiddenItems_; }
    [[nodiscard]] bool isEventHidden(const std::string& id, const std::string& occurrence) const;
    [[nodiscard]] bool isConnectedTaskHidden(const std::string& account, const std::string& list, const std::string& id) const;
    // A recurring hide names one verified occurrence; a missing or excluded
    // occurrence is rejected. Persist before publishing to avoid partial state.
    void setEventHidden(const std::string& id, const std::string& occurrence, bool hidden);
    void setConnectedTaskHidden(const std::string& account, const std::string& list, const std::string& id, bool hidden);
    // Independent personal data is keyed by the provider-scoped identity and
    // persists even while the provider is disconnected. An empty record removes
    // the override. Errors leave both the provider and stored overlay untouched.
    [[nodiscard]] const CalendarPersonalDetailsMap& personalDetails() const noexcept { return personalDetails_; }
    [[nodiscard]] CalendarPersonalDetails personalDetails(const CalendarHiddenItem& item) const;
    void setPersonalDetails(const CalendarHiddenItem& item, const CalendarPersonalDetails& details);
    // Badge values are explicit user-entered UTF-8 symbols; empty removes one.
    // Each successful write is local and leaves event and provider data intact.
    [[nodiscard]] const CalendarEventBadges& eventBadges() const noexcept { return eventBadges_; }
    [[nodiscard]] std::string eventBadge(const std::string& id, const std::string& occurrence) const;
    void setEventBadge(const std::string& id, const std::string& occurrence, const std::string& badge);
    // Restore all implemented preference groups atomically without touching calendars or accounts.
    void resetPreferences();
    LocalCalendar createCalendar(std::string name, int color = automaticCalendarColor);
    // Rename only a Daymark-owned calendar, retaining its stable identity.
    LocalCalendar renameCalendar(const std::string& calendarId, std::string name);
    // The confirmed ID/revision snapshot protects newly changed items from a
    // stale destructive action. Durable deletion is one SQLite transaction.
    void deleteCalendar(const std::string& calendarId,
                        const std::vector<std::pair<std::string, std::uint64_t>>& confirmedItems);
    iiCalendarIntegration::Event createEvent(const std::string& calendarId, std::string title,
                                  const std::string& start, const std::string& end);
    iiCalendarIntegration::Event createEvent(const CalendarEventDraft& draft);
    // Insert a prevalidated file snapshot into one local calendar as a single
    // create-only transaction. IDs are assigned by the workspace; source UID
    // duplicates and concurrent index conflicts abort the entire batch.
    [[nodiscard]] std::vector<iiCalendarIntegration::Event> importEvents(
        const std::string& calendarId, std::vector<iiCalendarIntegration::Event> events);
    // Commit only newly assigned file UIDs against the exact export snapshot.
    // A stale revision aborts the whole batch; event content is untouched.
    void commitIcsUids(const std::vector<iiCalendarIntegration::Event>& expected,
                       const std::vector<iiCalendarIntegration::Event>& prepared);
    // Validate a remote draft without inserting it into the local store.
    [[nodiscard]] iiCalendarIntegration::Event prepareExternal(const CalendarEventDraft& draft) const;
    // An expected revision makes stale editor writes fail without changing data.
    iiCalendarIntegration::Event updateEvent(const std::string& eventId, const CalendarEventDraft& draft,
                                             std::optional<std::uint64_t> expectedRevision = {});
    // Detach exactly one local recurrence and atomically exclude its original
    // occurrence. Only the draft title and schedule apply; other occurrence
    // metadata is copied unchanged and the remaining series is preserved.
    iiCalendarIntegration::Event updateLocalOccurrence(const std::string& eventId, iiCalendarIntegration::Instant occurrence,
                                                       const CalendarEventDraft& draft,
                                                       std::optional<std::uint64_t> expectedRevision = {});
    // Delete a local item or exclude exactly one recurring occurrence. The
    // required revision guards the user's confirmed snapshot; errors leave the
    // store and presentation metadata unchanged. No provider is contacted.
    void deleteLocalItem(const std::string& eventId, std::optional<iiCalendarIntegration::Instant> occurrence,
                         std::uint64_t expectedRevision);
    // Delete the local series source after explicit scope confirmation. Existing
    // detached events are separate records and intentionally remain untouched.
    void deleteLocalSeries(const std::string& eventId, std::uint64_t expectedRevision);
    // Applies completion and its timestamp to a task as a single store update.
    iiCalendarIntegration::Event setTaskCompleted(const std::string& eventId, bool completed);
    // Detach and complete one verified recurring task occurrence atomically.
    // The caller supplies the clock sample and revision; hidden occurrences are
    // rejected to avoid splitting presentation metadata across transactions.
    iiCalendarIntegration::Event setTaskOccurrenceCompleted(const std::string& eventId, iiCalendarIntegration::Instant occurrence,
        bool completed, iiCalendarIntegration::Instant completedAt, std::uint64_t expectedRevision);
    [[nodiscard]] std::optional<iiCalendarIntegration::Event> event(const std::string& eventId) const;
    [[nodiscard]] std::vector<LocalCalendar> calendars() const;
    [[nodiscard]] std::vector<iiCalendarIntegration::Event> events(const std::string& calendarId) const;
    // Read the local store once and combine it with already-loaded account snapshots.
    [[nodiscard]] std::vector<iiCalendarIntegration::Event> allEvents() const;
    // Atomically replace one account's read-only external snapshot.
    void replaceExternal(const std::string& accountId, std::vector<iiCalendarIntegration::CalendarObject> objects);
    [[nodiscard]] bool externalCalendar(const std::string& calendarId) const;
private:
    [[nodiscard]] iiCalendarIntegration::Event applyDraft(iiCalendarIntegration::Event event, const CalendarEventDraft& draft) const;
    // Commit a prevalidated display identity without exposing the catalog.
    void commitHiddenItem(CalendarHiddenItem item, bool hidden);
    // Remove one validated local source and its presentation metadata only
    // after the store's revision-checked transaction succeeds.
    void eraseLocalSource(const std::string& eventId, std::uint64_t expectedRevision);
    std::string owner_;
    CalendarViewPreferences viewPreferences_;
    CalendarCreationPreferences creationPreferences_;
    std::map<std::string, std::string, std::less<>> reminderSources_;
    std::set<std::string, std::less<>> systemGoogleSources_;
    CalendarSetState calendarSets_;
    CalendarHiddenItems hiddenItems_;
    CalendarPersonalDetailsMap personalDetails_;
    CalendarEventBadges eventBadges_;
    std::unique_ptr<iiCalendarIntegration::Store> store_;
    std::unique_ptr<WorkspaceCatalog> catalog_;
    std::vector<LocalCalendar> calendars_;
    std::map<std::string, std::vector<iiCalendarIntegration::CalendarObject>> external_;
    // IDs mirror successful local writes and the currently committed snapshots.
    std::set<std::string, std::less<>> localEventIds_, externalEventIds_;
    unsigned long long nextCalendar_=1, nextEvent_=1;
    std::int64_t catalogVersion_ = 0;
};
