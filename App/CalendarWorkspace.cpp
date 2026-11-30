#include "CalendarWorkspace.h"
#include <iiSDKCore>
#include <sqlite3.h>
#include <algorithm>
#include <array>
#include <charconv>
#include <cstdlib>
#include <limits>
#include <set>
#include <stdexcept>
#include <utility>
#ifdef _WIN32
#include <fcntl.h>
#include <io.h>
#include <sys/stat.h>
#else
#include <fcntl.h>
#include <unistd.h>
#endif

namespace {
std::string checked(std::string text){
    const auto first=text.find_first_not_of(" \t"),last=text.find_last_not_of(" \t");
    if(first==std::string::npos)throw std::invalid_argument("Name is required");
    text=text.substr(first,last-first+1);
    if(text.size()>256||!ii::core::valid_utf8(text)||std::any_of(text.begin(),text.end(),[](unsigned char c){return c<0x20||c==0x7f;}))
        throw std::invalid_argument("Invalid name");
    return text;
}
std::string optionalText(std::string text, std::size_t limit, bool multiline){
    if(text.size()>limit || !ii::core::valid_utf8(text) ||
       std::any_of(text.begin(),text.end(),[&](unsigned char c){return (c<0x20 && !(multiline && (c=='\n'||c=='\t'))) || c==0x7f;}))
        throw std::invalid_argument("Invalid text");
    return text;
}
// Completion stores the previous partial progress on the local item itself,
// so reopening and detached recurring occurrences can restore it atomically.
// The caller supplies the completion time and commits the returned mutation.
void applyTaskCompletion(iiCalendarIntegration::Event& task, bool completed, iiCalendarIntegration::Instant completedAt) {
    using iiCalendarIntegration::EventStatus;
    const std::string key = "daymark.task.progressBeforeCompletion";
    if (completed) {
        if (task.percentComplete > 99) throw std::invalid_argument("The unfinished task has invalid progress");
        task.properties.insert_or_assign(key, std::to_string(task.percentComplete));
        task.status = EventStatus::Completed; task.percentComplete = 100; task.completed = completedAt;
        return;
    }
    unsigned progress = 0;
    if (const auto stored = task.properties.find(key); stored != task.properties.end()) {
        const auto& text = stored->second;
        const auto parsed = std::from_chars(text.data(), text.data() + text.size(), progress);
        if (text.empty() || parsed.ec != std::errc{} || parsed.ptr != text.data() + text.size() || progress > 99)
            throw std::invalid_argument("The saved task progress is invalid");
        task.properties.erase(stored);
    }
    task.status = progress ? EventStatus::InProgress : EventStatus::Confirmed;
    task.percentComplete = progress; task.completed.reset();
}
// Newline cannot occur in a validated IANA ID. The stored order is user-owned;
// malformed or unterminated entries are rejected instead of silently changed.
std::string encodeFavoriteZones(const std::vector<std::string>& zones) {
    std::string result;
    for (const auto& zone : zones) { result += zone; result += '\n'; }
    return result;
}
std::vector<std::string> decodeFavoriteZones(const std::string& encoded) {
    std::vector<std::string> result;
    std::size_t start = 0;
    while (start < encoded.size()) {
        const auto end = encoded.find('\n', start);
        if (end == std::string::npos || end == start || end - start > 256 || result.size() >= CalendarViewPreferences::maxFavoriteTimeZones)
            throw std::runtime_error("Invalid stored favorite time zones");
        result.push_back(encoded.substr(start, end - start)); start = end + 1;
    }
    return result;
}
// Hidden IDs are local presentation metadata; validate every persisted field
// without requiring the associated provider to be currently connected.
void validateHiddenItem(const CalendarHiddenItem& item) {
    optionalText(item.accountId, 1024, false); optionalText(item.listId, 1024, false);
    optionalText(item.itemId, 4096, false); optionalText(item.occurrenceStart, 128, false);
    if (item.itemId.empty()) throw std::invalid_argument("Hidden item identity is required");
    if (item.kind == CalendarHiddenItem::Kind::Event) {
        if (!item.accountId.empty() || !item.listId.empty()) throw std::invalid_argument("Invalid hidden event identity");
        if (!item.occurrenceStart.empty() && iiCalendarIntegration::Instant::parse(item.occurrenceStart).toString() != item.occurrenceStart)
            throw std::invalid_argument("Hidden occurrence must be a canonical instant");
    } else if (item.kind == CalendarHiddenItem::Kind::ConnectedTask) {
        if (item.accountId.empty() || item.listId.empty() || !item.occurrenceStart.empty())
            throw std::invalid_argument("Invalid hidden connected task identity");
    } else throw std::invalid_argument("Invalid hidden item kind");
}
// Validate local overrides before any persistent mutation. A present empty
// string/vector explicitly clears the corresponding provider value.
void validatePersonalDetails(const CalendarPersonalDetails& details) {
    if ((details.priority && *details.priority > 9) || (details.progress && *details.progress > 99))
        throw std::invalid_argument("Invalid personal priority or progress");
    if (details.deadline) {
        optionalText(*details.deadline, 128, false);
        if (!details.deadline->empty() && iiCalendarIntegration::Instant::parse(*details.deadline).toString() != *details.deadline)
            throw std::invalid_argument("Deadline must be a canonical instant");
    }
    if (details.url) {
        optionalText(*details.url, 4096, false);
        if (!details.url->empty() && !calendarWebLink(*details.url)) throw std::invalid_argument("Invalid personal URL");
    }
    if (details.tags) {
        if (details.tags->size() > 100) throw std::invalid_argument("Too many personal tags");
        std::set<std::string> unique;
        for (const auto& tag : *details.tags) {
            optionalText(tag, 128, false);
            if (tag.empty() || tag.find_first_not_of(' ') == std::string::npos || !unique.insert(tag).second)
                throw std::invalid_argument("Invalid personal tag");
        }
    }
}
std::string encodePersonalTags(const std::vector<std::string>& tags) {
    std::string result; for (const auto& tag : tags) { result += tag; result += '\n'; } return result;
}
std::vector<std::string> decodePersonalTags(const std::string& encoded) {
    std::vector<std::string> result; std::size_t start = 0;
    while (start < encoded.size()) {
        const auto end = encoded.find('\n', start);
        if (end == std::string::npos) throw std::runtime_error("Invalid stored personal tags");
        result.push_back(encoded.substr(start, end - start)); start = end + 1;
        if (result.size() > 100) throw std::runtime_error("Too many stored personal tags");
    }
    return result;
}
// A badge is user-provided UTF-8 text, not a title-derived guess. This admits
// multi-scalar emoji and symbols while rejecting controls and unbounded data.
void validateEventBadge(const std::string& badge) {
    optionalText(badge, 128, false);
    if (!badge.empty() && badge.find_first_not_of(" ") == std::string::npos)
        throw std::invalid_argument("A badge cannot contain only spaces");
}
// Resolve an explicit occurrence to its canonical original start. Reusing
// this contract keeps local hide and badge metadata on the same identity.
std::string eventOccurrenceKey(const iiCalendarIntegration::Event& event, const std::string& occurrence, bool verify) {
    using namespace iiCalendarIntegration;
    const auto range = event.range();
    if (!range) throw std::invalid_argument("An event range is required");
    const bool repeating = event.recurrence.frequency != Frequency::None || !event.recurrence.additional.empty();
    if (!repeating) {
        if (!occurrence.empty() && Instant::parse(occurrence) != range->start)
            throw std::invalid_argument("The occurrence does not match this item");
        return {};
    }
    if (occurrence.empty()) throw std::invalid_argument("A recurring item requires an occurrence");
    const auto start = Instant::parse(occurrence);
    if (verify) {
        const auto matches = expand(event, {start, start + Duration(0, 1)}, CalendarRegistry{});
        if (std::ranges::none_of(matches, [&](const auto& item) { return item.range.start == start; }))
            throw std::invalid_argument("The occurrence is not present in this series");
    }
    return start.toString();
}
// Check the entire catalog before touching storage. Stale source IDs are
// permitted, but a default must still be a member of its owning set.
void validateCalendarSets(const CalendarSetState& state) {
    if (state.sets.size() > 100) throw std::invalid_argument("Too many calendar sets");
    optionalText(state.activeId, 1024, false);
    std::set<std::string, std::less<>> ids, names;
    for (const auto& set : state.sets) {
        if (set.id.empty() || optionalText(set.id, 1024, false) != set.id || checked(set.name) != set.name ||
            !ids.insert(set.id).second || !names.insert(set.name).second || set.calendarIds.size() > 1000 || set.taskLists.size() > 1000)
            throw std::invalid_argument("Invalid calendar set");
        if (set.timeRule.weekdays < 1 || set.timeRule.weekdays > 127 || set.timeRule.startMinute < 0 || set.timeRule.startMinute >= 1440 ||
            set.timeRule.endMinute < 0 || set.timeRule.endMinute >= 1440 || set.timeRule.startMinute == set.timeRule.endMinute)
            throw std::invalid_argument("Invalid calendar-set time rule");
        std::set<std::string, std::less<>> calendars;
        for (const auto& id : set.calendarIds)
            if (id.empty() || optionalText(id, 1024, false) != id || !calendars.insert(id).second)
                throw std::invalid_argument("Invalid calendar set member");
        std::set<std::pair<std::string, std::string>> lists;
        for (const auto& list : set.taskLists) {
            optionalText(list.accountId, 1024, false); optionalText(list.name, 1024, false);
            if (list.listId.empty() || optionalText(list.listId, 1024, false) != list.listId ||
                !lists.emplace(list.accountId, list.listId).second) throw std::invalid_argument("Invalid task-list member");
        }
        if (!set.defaultCalendarId.empty() && !calendars.contains(set.defaultCalendarId))
            throw std::invalid_argument("Default calendar must be included in the set");
        if (set.defaultTaskListId.empty() ? !set.defaultTaskAccountId.empty() :
            !lists.contains({set.defaultTaskAccountId, set.defaultTaskListId}))
            throw std::invalid_argument("Default task list must be included in the set");
    }
    if (!state.activeId.empty() && !ids.contains(state.activeId)) throw std::invalid_argument("Active calendar set is unavailable");
    optionalText(state.automaticSetId, 1024, false); optionalText(state.automaticRestoreId, 1024, false);
    optionalText(state.automaticWindow, 4096, false); optionalText(state.suppressedWindow, 4096, false);
    if (state.automaticSetId.empty()) {
        if (!state.automaticRestoreId.empty() || !state.automaticWindow.empty()) throw std::invalid_argument("Invalid automatic set state");
    } else if (!ids.contains(state.automaticSetId) || state.activeId != state.automaticSetId || state.automaticWindow.empty() ||
               (!state.automaticRestoreId.empty() && !ids.contains(state.automaticRestoreId)) || !state.suppressedWindow.empty())
        throw std::invalid_argument("Invalid automatic set state");
}
// Resolve the UI's optional metadata before committing the edited event.
void applyMetadata(iiCalendarIntegration::Event& event, const CalendarEventDraft& draft) {
    if (draft.repeat && *draft.repeat != event.recurrence.frequency) {
        event.recurrence = {};
        event.recurrence.frequency = *draft.repeat;
    }
    if (draft.repeatInterval) {
        if (*draft.repeatInterval < 1 || *draft.repeatInterval > 100000 ||
            (event.recurrence.frequency == iiCalendarIntegration::Frequency::None && *draft.repeatInterval != 1))
            throw std::invalid_argument("Repeat interval requires a repeating item and must be 1 to 100000");
        event.recurrence.interval = *draft.repeatInterval;
    }
    if (draft.repeatCount) {
        if (*draft.repeatCount > 100000 || (*draft.repeatCount && event.recurrence.frequency == iiCalendarIntegration::Frequency::None))
            throw std::invalid_argument("Repeat count requires a repeating item and must be 1 to 100000");
        event.recurrence.count = *draft.repeatCount ? std::optional(*draft.repeatCount) : std::nullopt;
        event.recurrence.until.reset();
    }
    if (draft.priority) {
        if (*draft.priority > 9) throw std::invalid_argument("Priority must be between 0 and 9");
        event.priority = *draft.priority;
    }
    if (draft.progress) {
        if (event.kind != iiCalendarIntegration::EventKind::Task || *draft.progress > 99 ||
            event.status == iiCalendarIntegration::EventStatus::Completed)
            throw std::invalid_argument("Progress must be 0 to 99 on an unfinished task");
        event.percentComplete = *draft.progress;
        event.status = *draft.progress ? iiCalendarIntegration::EventStatus::InProgress : iiCalendarIntegration::EventStatus::Confirmed;
    }
    if (draft.tags) {
        if (draft.tags->size() > 32) throw std::invalid_argument("Use no more than 32 tags");
        std::vector<std::string> tags; std::set<std::string, std::less<>> seen;
        for (const auto& value : *draft.tags) {
            auto tag = checked(value);
            if (!seen.insert(tag).second) throw std::invalid_argument("Tags must be unique");
            tags.push_back(std::move(tag));
        }
        event.tags = std::move(tags);
    }
    if (draft.alertMinutes) {
        const auto minutes = *draft.alertMinutes;
        if (minutes < -1 || minutes > 1440) throw std::invalid_argument("Alert must be off or within 24 hours");
        event.alarms.clear();
        if (minutes >= 0) event.alarms.push_back({iiCalendarIntegration::Duration(minutes * 60)});
    }
    if (draft.url) {
        if (!draft.url->empty() && !calendarWebLink(*draft.url))
            throw std::invalid_argument("Reference URL must use HTTP or HTTPS");
        event.url = *draft.url;
    }
    if (draft.linkedWork) {
        const auto& [name, url] = *draft.linkedWork;
        std::erase_if(event.attachments, [](const auto& item) { return item.id == "linked-work"; });
        if (!name.empty() || !url.empty()) {
            if (!calendarWebLink(url)) throw std::invalid_argument("Linked work must use HTTP or HTTPS");
            event.attachments.push_back({.id = "linked-work", .name = checked(name), .uri = url});
        }
    }
}
}

iiCalendarIntegration::Instant calendarParseTime(const std::string& value, const iiCalendarIntegration::TimeZone& zone) {
    if (value.size() != 16 || value[10] != ' ') return iiCalendarIntegration::Instant::parse(value);
    const auto date = iiCalendarIntegration::Date::parse(value.substr(0, 10));
    const auto time = iiCalendarIntegration::Time::parse(value.substr(11) + ":00");
    return zone.resolve({date, time}, iiCalendarIntegration::AmbiguousTime::Reject, iiCalendarIntegration::MissingTime::Reject);
}

std::optional<iiCalendarIntegration::Instant> calendarTaskDeadline(
    const iiCalendarIntegration::Event& event, iiCalendarIntegration::Instant occurrenceStart) {
    using namespace iiCalendarIntegration;
    if (!event.due) return std::nullopt;
    const auto base = event.range();
    if (!base) throw std::invalid_argument("A scheduled task is required for a deadline");
    if (occurrenceStart == base->start) return event.due;
    const TimeZone zone(event.zone());
    const auto initial = zone.at(base->start).local;
    const auto deadline = zone.at(*event.due).local;
    const auto occurrence = zone.at(occurrenceStart).local;
    const auto dayOffset = deadline.date.epochDay() - initial.date.epochDay();
    return zone.resolve({occurrence.date.addDays(dayOffset), deadline.time}, AmbiguousTime::Earlier, MissingTime::ShiftForward);
}

bool calendarWebLink(std::string_view value) {
    if (value.size() > 2048 || !ii::core::valid_utf8(value)) return false;
    if (value.starts_with("https://")) value.remove_prefix(8);
    else if (value.starts_with("http://")) value.remove_prefix(7);
    else return false;
    const auto authority = value.substr(0, value.find_first_of("/?#"));
    return !authority.empty() && authority.find('@') == authority.npos
        && std::none_of(value.begin(), value.end(), [](unsigned char c) { return c <= 0x20 || c == 0x7f || c == '\\'; });
}
// Each connection is owned independently: the SDK retains exclusive use of its
// event connection, while this consumer owns the catalog connection.
static std::shared_ptr<sqlite3> openWorkspaceDatabase(const std::filesystem::path& path) {
    if (path.empty() || !path.is_absolute()) throw std::invalid_argument("Workspace database path must be absolute");
    const auto utf8 = path.u8string();
    const std::string native(reinterpret_cast<const char*>(utf8.data()), utf8.size());
    sqlite3* raw = nullptr;
    int flags = SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE | SQLITE_OPEN_FULLMUTEX;
#ifdef SQLITE_OPEN_NOFOLLOW
    flags |= SQLITE_OPEN_NOFOLLOW;
#endif
    const auto result = sqlite3_open_v2(native.c_str(), &raw, flags, nullptr);
    std::shared_ptr<sqlite3> connection(raw, [](sqlite3* db) { if (db) sqlite3_close_v2(db); });
    if (result != SQLITE_OK || !raw) throw std::runtime_error("Cannot open the local calendar database");
    if (sqlite3_busy_timeout(raw, 5000) != SQLITE_OK) throw std::runtime_error("Cannot prepare the local calendar database");
    return connection;
}

// Create an owner-only scratch file with an exclusive name. The caller owns
// its cleanup and never replaces a pre-existing file.
static std::filesystem::path createPrivateScratch(const std::filesystem::path& directory, std::string_view prefix) {
    for (unsigned attempt = 0; attempt < 100; ++attempt) {
        auto temporaryDirectory = directory / (std::string(prefix) + std::to_string(attempt));
        std::error_code error;
        if (!std::filesystem::create_directory(temporaryDirectory, error)) continue;
#ifndef _WIN32
        std::filesystem::permissions(temporaryDirectory, std::filesystem::perms::owner_all,
                                     std::filesystem::perm_options::replace, error);
        if (error) { std::filesystem::remove(temporaryDirectory, error); continue; }
#endif
        auto path = temporaryDirectory / "workspace.sqlite";
#ifdef _WIN32
        const int handle = _wopen(path.c_str(), _O_CREAT | _O_EXCL | _O_RDWR | _O_BINARY, _S_IREAD | _S_IWRITE);
        if (handle >= 0) { _close(handle); return path; }
#else
        const int handle = open(path.c_str(), O_CREAT | O_EXCL | O_RDWR | O_CLOEXEC, 0600);
        if (handle >= 0) { close(handle); return path; }
#endif
        std::filesystem::remove(temporaryDirectory, error);
    }
    throw std::runtime_error("Cannot create a private temporary calendar file");
}
struct ScratchDatabase final {
    std::filesystem::path path;
    ~ScratchDatabase() {
        std::error_code error;
        auto sidecar = path; sidecar += "-wal"; std::filesystem::remove(sidecar, error);
        sidecar = path; sidecar += "-shm"; std::filesystem::remove(sidecar, error);
        sidecar = path; sidecar += "-journal"; std::filesystem::remove(sidecar, error);
        std::filesystem::remove(path, error);
        std::filesystem::remove(path.parent_path(), error);
    }
};
static std::string utf8Path(const std::filesystem::path& path) {
    const auto utf8 = path.u8string();
    return {reinterpret_cast<const char*>(utf8.data()), utf8.size()};
}
static std::shared_ptr<sqlite3> openBackupDatabase(const std::filesystem::path& path, int access) {
    sqlite3* raw = nullptr;
    int flags = access | SQLITE_OPEN_FULLMUTEX;
#ifdef SQLITE_OPEN_NOFOLLOW
    flags |= SQLITE_OPEN_NOFOLLOW;
#endif
    const auto result = sqlite3_open_v2(utf8Path(path).c_str(), &raw, flags, nullptr);
    std::shared_ptr<sqlite3> connection(raw, [](sqlite3* db) { if (db) sqlite3_close_v2(db); });
    if (result != SQLITE_OK || !raw) throw std::runtime_error("Cannot open the selected calendar backup");
    if (sqlite3_busy_timeout(raw, 5000) != SQLITE_OK) throw std::runtime_error("Cannot prepare the calendar backup");
    return connection;
}
static void copyDatabase(sqlite3* destination, sqlite3* source) {
    auto* backup = sqlite3_backup_init(destination, "main", source, "main");
    if (!backup) throw std::runtime_error("Cannot begin the calendar snapshot");
    const auto step = sqlite3_backup_step(backup, -1);
    const auto finished = sqlite3_backup_finish(backup);
    if (step != SQLITE_DONE || finished != SQLITE_OK) throw std::runtime_error("Could not complete the calendar snapshot");
}
static void useSingleFileJournal(sqlite3* database) {
    sqlite3_stmt* raw = nullptr;
    if (sqlite3_prepare_v2(database, "PRAGMA journal_mode=DELETE", -1, &raw, nullptr) != SQLITE_OK)
        throw std::runtime_error("Cannot finalize the backup file");
    std::unique_ptr<sqlite3_stmt, decltype(&sqlite3_finalize)> row(raw, sqlite3_finalize);
    if (sqlite3_step(row.get()) != SQLITE_ROW || !sqlite3_column_text(row.get(), 0) ||
        std::string_view(reinterpret_cast<const char*>(sqlite3_column_text(row.get(), 0))) != "delete" ||
        sqlite3_step(row.get()) != SQLITE_DONE)
        throw std::runtime_error("Cannot finalize the backup file");
}

// Stores only local calendar metadata; remote snapshots and OAuth tokens are excluded.
class WorkspaceCatalog final {
public:
    // SQLite changes this connection-local generation when another connection
    // commits. It contains no calendar data and is safe to poll on the owner.
    [[nodiscard]] std::int64_t dataVersion() const {
        sqlite3_stmt* raw = nullptr;
        if (sqlite3_prepare_v2(db_.get(), "PRAGMA data_version", -1, &raw, nullptr) != SQLITE_OK)
            throw std::runtime_error("Cannot inspect calendar changes");
        std::unique_ptr<sqlite3_stmt, decltype(&sqlite3_finalize)> statement(raw, sqlite3_finalize);
        if (sqlite3_step(statement.get()) != SQLITE_ROW)
            throw std::runtime_error("Cannot inspect calendar changes");
        return sqlite3_column_int64(statement.get(), 0);
    }
    [[nodiscard]] CalendarWorkspaceRevision revision() const {
        return {dataVersion(), sqlite3_total_changes64(db_.get())};
    }
    [[nodiscard]] std::filesystem::path databaseFile() const {
        const auto* name = sqlite3_db_filename(db_.get(), "main");
        if (!name || !*name) throw std::runtime_error("The durable workspace has no file");
        const std::string_view bytes(name);
        return std::filesystem::path(std::u8string(reinterpret_cast<const char8_t*>(bytes.data()), bytes.size()));
    }
    explicit WorkspaceCatalog(const std::filesystem::path& path) : db_(openWorkspaceDatabase(path)) {
        // This connection also performs catalog-and-event transactions. Enable
        // the Store schema's cascades so deleting an event removes its tags.
        if (sqlite3_exec(db_.get(), "PRAGMA foreign_keys=ON", nullptr, nullptr, nullptr) != SQLITE_OK)
            throw std::runtime_error("Cannot enable calendar database integrity");
        if (sqlite3_exec(db_.get(), "CREATE TABLE IF NOT EXISTS daymark_local_calendars (id TEXT PRIMARY KEY NOT NULL, name TEXT NOT NULL UNIQUE, color INTEGER NOT NULL DEFAULT -1)",
                         nullptr, nullptr, nullptr) != SQLITE_OK)
            throw std::runtime_error("Cannot prepare local calendar metadata");
        ensureCalendarColorColumn();
        if (sqlite3_exec(db_.get(),
                         "CREATE TABLE IF NOT EXISTS daymark_view_preferences (id INTEGER PRIMARY KEY CHECK(id=1), "
                         "week_start INTEGER NOT NULL, week_days INTEGER NOT NULL, month_weeks INTEGER NOT NULL, "
                         "agenda_days INTEGER NOT NULL, selected_start INTEGER NOT NULL, show_end INTEGER NOT NULL, "
                         "show_tasks INTEGER NOT NULL, show_completed INTEGER NOT NULL, "
                         "show_week_numbers INTEGER NOT NULL DEFAULT 0, day_start INTEGER NOT NULL DEFAULT 8, "
                         "day_end INTEGER NOT NULL DEFAULT 18, visible_hours INTEGER NOT NULL DEFAULT 10, "
                         "dim_past_days INTEGER NOT NULL DEFAULT 0, event_text_size INTEGER NOT NULL DEFAULT 1, "
                         "multi_day_all_day INTEGER NOT NULL DEFAULT 0, override_display_timezone INTEGER NOT NULL DEFAULT 0, "
                         "display_timezone TEXT NOT NULL DEFAULT '', organize_tasks_by_list INTEGER NOT NULL DEFAULT 0, "
                         "custom_week_number INTEGER NOT NULL DEFAULT 0, custom_week_month INTEGER NOT NULL DEFAULT 1, custom_week_day INTEGER NOT NULL DEFAULT 1, "
                         "combine_identical_events INTEGER NOT NULL DEFAULT 0, show_declined_events INTEGER NOT NULL DEFAULT 0, "
                         "show_additional_timezone INTEGER NOT NULL DEFAULT 0, additional_timezone TEXT NOT NULL DEFAULT '', "
                         "show_favorite_timezones INTEGER NOT NULL DEFAULT 0, favorite_timezones TEXT NOT NULL DEFAULT '', "
                         "show_hidden_items INTEGER NOT NULL DEFAULT 0, show_emoji_badges INTEGER NOT NULL DEFAULT 1, "
                         "show_location_maps INTEGER NOT NULL DEFAULT 0, weekend_days INTEGER NOT NULL DEFAULT 96, "
                         "icon_date INTEGER NOT NULL DEFAULT 1, status_visible INTEGER NOT NULL DEFAULT 1, "
                         "status_upcoming INTEGER NOT NULL DEFAULT 1, status_remaining INTEGER NOT NULL DEFAULT 0, "
                         "status_conference INTEGER NOT NULL DEFAULT 1, badge_upcoming INTEGER NOT NULL DEFAULT 1)", nullptr, nullptr, nullptr) != SQLITE_OK)
            throw std::runtime_error("Cannot prepare calendar view preferences");
        // Older preference tables retain their values while new columns receive defaults.
        addPreferenceColumn("show_week_numbers", "ALTER TABLE daymark_view_preferences ADD COLUMN show_week_numbers INTEGER NOT NULL DEFAULT 0");
        addPreferenceColumn("day_start", "ALTER TABLE daymark_view_preferences ADD COLUMN day_start INTEGER NOT NULL DEFAULT 8");
        addPreferenceColumn("day_end", "ALTER TABLE daymark_view_preferences ADD COLUMN day_end INTEGER NOT NULL DEFAULT 18");
        addPreferenceColumn("visible_hours", "ALTER TABLE daymark_view_preferences ADD COLUMN visible_hours INTEGER NOT NULL DEFAULT 10");
        addPreferenceColumn("dim_past_days", "ALTER TABLE daymark_view_preferences ADD COLUMN dim_past_days INTEGER NOT NULL DEFAULT 0");
        addPreferenceColumn("event_text_size", "ALTER TABLE daymark_view_preferences ADD COLUMN event_text_size INTEGER NOT NULL DEFAULT 1");
        addPreferenceColumn("multi_day_all_day", "ALTER TABLE daymark_view_preferences ADD COLUMN multi_day_all_day INTEGER NOT NULL DEFAULT 0");
        addPreferenceColumn("override_display_timezone", "ALTER TABLE daymark_view_preferences ADD COLUMN override_display_timezone INTEGER NOT NULL DEFAULT 0");
        addPreferenceColumn("display_timezone", "ALTER TABLE daymark_view_preferences ADD COLUMN display_timezone TEXT NOT NULL DEFAULT ''");
        addPreferenceColumn("organize_tasks_by_list", "ALTER TABLE daymark_view_preferences ADD COLUMN organize_tasks_by_list INTEGER NOT NULL DEFAULT 0");
        addPreferenceColumn("custom_week_number", "ALTER TABLE daymark_view_preferences ADD COLUMN custom_week_number INTEGER NOT NULL DEFAULT 0");
        addPreferenceColumn("custom_week_month", "ALTER TABLE daymark_view_preferences ADD COLUMN custom_week_month INTEGER NOT NULL DEFAULT 1");
        addPreferenceColumn("custom_week_day", "ALTER TABLE daymark_view_preferences ADD COLUMN custom_week_day INTEGER NOT NULL DEFAULT 1");
        addPreferenceColumn("combine_identical_events", "ALTER TABLE daymark_view_preferences ADD COLUMN combine_identical_events INTEGER NOT NULL DEFAULT 0");
        addPreferenceColumn("show_declined_events", "ALTER TABLE daymark_view_preferences ADD COLUMN show_declined_events INTEGER NOT NULL DEFAULT 0");
        addPreferenceColumn("show_additional_timezone", "ALTER TABLE daymark_view_preferences ADD COLUMN show_additional_timezone INTEGER NOT NULL DEFAULT 0");
        addPreferenceColumn("additional_timezone", "ALTER TABLE daymark_view_preferences ADD COLUMN additional_timezone TEXT NOT NULL DEFAULT ''");
        addPreferenceColumn("show_favorite_timezones", "ALTER TABLE daymark_view_preferences ADD COLUMN show_favorite_timezones INTEGER NOT NULL DEFAULT 0");
        addPreferenceColumn("favorite_timezones", "ALTER TABLE daymark_view_preferences ADD COLUMN favorite_timezones TEXT NOT NULL DEFAULT ''");
        addPreferenceColumn("show_hidden_items", "ALTER TABLE daymark_view_preferences ADD COLUMN show_hidden_items INTEGER NOT NULL DEFAULT 0");
        addPreferenceColumn("show_emoji_badges", "ALTER TABLE daymark_view_preferences ADD COLUMN show_emoji_badges INTEGER NOT NULL DEFAULT 1");
        addPreferenceColumn("show_location_maps", "ALTER TABLE daymark_view_preferences ADD COLUMN show_location_maps INTEGER NOT NULL DEFAULT 0");
        addPreferenceColumn("weekend_days", "ALTER TABLE daymark_view_preferences ADD COLUMN weekend_days INTEGER NOT NULL DEFAULT 96");
        addPreferenceColumn("icon_date", "ALTER TABLE daymark_view_preferences ADD COLUMN icon_date INTEGER NOT NULL DEFAULT 1");
        addPreferenceColumn("status_visible", "ALTER TABLE daymark_view_preferences ADD COLUMN status_visible INTEGER NOT NULL DEFAULT 1");
        addPreferenceColumn("status_upcoming", "ALTER TABLE daymark_view_preferences ADD COLUMN status_upcoming INTEGER NOT NULL DEFAULT 1");
        addPreferenceColumn("status_remaining", "ALTER TABLE daymark_view_preferences ADD COLUMN status_remaining INTEGER NOT NULL DEFAULT 0");
        addPreferenceColumn("status_conference", "ALTER TABLE daymark_view_preferences ADD COLUMN status_conference INTEGER NOT NULL DEFAULT 1");
        addPreferenceColumn("badge_upcoming", "ALTER TABLE daymark_view_preferences ADD COLUMN badge_upcoming INTEGER NOT NULL DEFAULT 1");
        if (sqlite3_exec(db_.get(), "CREATE TABLE IF NOT EXISTS daymark_hidden_items (kind INTEGER NOT NULL, account_id TEXT NOT NULL, list_id TEXT NOT NULL, item_id TEXT NOT NULL, occurrence_start TEXT NOT NULL, PRIMARY KEY(kind,account_id,list_id,item_id,occurrence_start))", nullptr, nullptr, nullptr) != SQLITE_OK)
            throw std::runtime_error("Cannot prepare hidden item metadata");
        if (sqlite3_exec(db_.get(), "CREATE TABLE IF NOT EXISTS daymark_event_badges (event_id TEXT NOT NULL, occurrence_start TEXT NOT NULL, badge TEXT NOT NULL, PRIMARY KEY(event_id,occurrence_start))", nullptr, nullptr, nullptr) != SQLITE_OK)
            throw std::runtime_error("Cannot prepare event badge metadata");
        if (sqlite3_exec(db_.get(), "CREATE TABLE IF NOT EXISTS daymark_personal_details (kind INTEGER NOT NULL, account_id TEXT NOT NULL, list_id TEXT NOT NULL, item_id TEXT NOT NULL, occurrence_start TEXT NOT NULL, priority INTEGER, progress INTEGER, deadline TEXT, url TEXT, tags TEXT, PRIMARY KEY(kind,account_id,list_id,item_id,occurrence_start))", nullptr, nullptr, nullptr) != SQLITE_OK)
            throw std::runtime_error("Cannot prepare personal item metadata");
        // Store and catalog use separate connections to the same database. A
        // trigger makes event and display-metadata deletion one transaction,
        // including failures and later reuse of a local event identifier.
        if (sqlite3_exec(db_.get(),
            "CREATE TRIGGER IF NOT EXISTS daymark_remove_event_metadata AFTER DELETE ON events BEGIN "
            "DELETE FROM daymark_hidden_items WHERE kind=0 AND item_id=OLD.id; "
            "DELETE FROM daymark_event_badges WHERE event_id=OLD.id; END", nullptr, nullptr, nullptr) != SQLITE_OK)
            throw std::runtime_error("Cannot prepare local event deletion");
        if (sqlite3_exec(db_.get(),
            "CREATE TABLE IF NOT EXISTS daymark_sets (id TEXT PRIMARY KEY, name TEXT NOT NULL, pos INTEGER NOT NULL, default_calendar TEXT NOT NULL, default_task_account TEXT NOT NULL, default_task_list TEXT NOT NULL, time_enabled INTEGER NOT NULL DEFAULT 0, time_days INTEGER NOT NULL DEFAULT 31, time_start INTEGER NOT NULL DEFAULT 540, time_end INTEGER NOT NULL DEFAULT 1080);"
            "CREATE TABLE IF NOT EXISTS daymark_set_calendars (set_id TEXT NOT NULL, calendar_id TEXT NOT NULL, pos INTEGER NOT NULL);"
            "CREATE TABLE IF NOT EXISTS daymark_set_tasks (set_id TEXT NOT NULL, account_id TEXT NOT NULL, list_id TEXT NOT NULL, name TEXT NOT NULL, pos INTEGER NOT NULL);"
            "CREATE TABLE IF NOT EXISTS daymark_set_active (id INTEGER PRIMARY KEY CHECK(id=1), active_id TEXT NOT NULL, auto_set TEXT NOT NULL DEFAULT '', auto_restore TEXT NOT NULL DEFAULT '', auto_window TEXT NOT NULL DEFAULT '', suppressed_window TEXT NOT NULL DEFAULT '')", nullptr, nullptr, nullptr) != SQLITE_OK)
            throw std::runtime_error("Cannot prepare calendar sets");
        addSetColumn("time_enabled", "ALTER TABLE daymark_sets ADD COLUMN time_enabled INTEGER NOT NULL DEFAULT 0");
        addSetColumn("time_days", "ALTER TABLE daymark_sets ADD COLUMN time_days INTEGER NOT NULL DEFAULT 31");
        addSetColumn("time_start", "ALTER TABLE daymark_sets ADD COLUMN time_start INTEGER NOT NULL DEFAULT 540");
        addSetColumn("time_end", "ALTER TABLE daymark_sets ADD COLUMN time_end INTEGER NOT NULL DEFAULT 1080");
        addSetColumn("auto_set", "ALTER TABLE daymark_set_active ADD COLUMN auto_set TEXT NOT NULL DEFAULT ''", true);
        addSetColumn("auto_restore", "ALTER TABLE daymark_set_active ADD COLUMN auto_restore TEXT NOT NULL DEFAULT ''", true);
        addSetColumn("auto_window", "ALTER TABLE daymark_set_active ADD COLUMN auto_window TEXT NOT NULL DEFAULT ''", true);
        addSetColumn("suppressed_window", "ALTER TABLE daymark_set_active ADD COLUMN suppressed_window TEXT NOT NULL DEFAULT ''", true);
        if (sqlite3_exec(db_.get(), "CREATE TABLE IF NOT EXISTS daymark_creation_preferences (id INTEGER PRIMARY KEY CHECK(id=1), "
                         "default_calendar_id TEXT NOT NULL, event_duration INTEGER NOT NULL, "
                         "default_task_account TEXT NOT NULL DEFAULT '', default_task_list TEXT NOT NULL DEFAULT '', "
                         "default_task_name TEXT NOT NULL DEFAULT '', go_today_after_add INTEGER NOT NULL DEFAULT 0)", nullptr, nullptr, nullptr) != SQLITE_OK)
            throw std::runtime_error("Cannot prepare calendar creation preferences");
        addPreferenceColumn("default_task_account", "ALTER TABLE daymark_creation_preferences ADD COLUMN default_task_account TEXT NOT NULL DEFAULT ''", true);
        addPreferenceColumn("default_task_list", "ALTER TABLE daymark_creation_preferences ADD COLUMN default_task_list TEXT NOT NULL DEFAULT ''", true);
        addPreferenceColumn("default_task_name", "ALTER TABLE daymark_creation_preferences ADD COLUMN default_task_name TEXT NOT NULL DEFAULT ''", true);
        addPreferenceColumn("go_today_after_add", "ALTER TABLE daymark_creation_preferences ADD COLUMN go_today_after_add INTEGER NOT NULL DEFAULT 0", true);
        if (sqlite3_exec(db_.get(), "CREATE TABLE IF NOT EXISTS daymark_reminder_sources (calendar_source TEXT PRIMARY KEY NOT NULL, reminder_source TEXT NOT NULL)", nullptr, nullptr, nullptr) != SQLITE_OK)
            throw std::runtime_error("Cannot prepare reminder source links");
        // Device-local source IDs are selections, not credentials. Keep them
        // outside imported backups because they identify this Mac's accounts.
        if (sqlite3_exec(db_.get(), "CREATE TABLE IF NOT EXISTS daymark_system_google_sources (source_id TEXT PRIMARY KEY NOT NULL)", nullptr, nullptr, nullptr) != SQLITE_OK)
            throw std::runtime_error("Cannot prepare system calendar sources");
    }
    std::set<std::string, std::less<>> systemGoogleSources() const {
        sqlite3_stmt* raw = nullptr;
        if (sqlite3_prepare_v2(db_.get(), "SELECT source_id FROM daymark_system_google_sources ORDER BY source_id LIMIT 1001", -1, &raw, nullptr) != SQLITE_OK)
            throw std::runtime_error("Cannot read system calendar sources");
        std::unique_ptr<sqlite3_stmt, decltype(&sqlite3_finalize)> rows(raw, &sqlite3_finalize);
        std::set<std::string, std::less<>> result;
        int step;
        while ((step = sqlite3_step(rows.get())) == SQLITE_ROW) {
            const auto* value = sqlite3_column_text(rows.get(), 0);
            const auto size = sqlite3_column_bytes(rows.get(), 0);
            if (!value || size <= 0 || size > 1024 || result.size() >= 1000)
                throw std::runtime_error("Invalid system calendar source");
            auto id = optionalText(std::string(reinterpret_cast<const char*>(value), static_cast<std::size_t>(size)), 1024, false);
            if (!result.insert(std::move(id)).second) throw std::runtime_error("Duplicate system calendar source");
        }
        if (step != SQLITE_DONE) throw std::runtime_error("Cannot read system calendar sources");
        return result;
    }
    void setSystemGoogleSource(const std::string& id, bool selected) {
        const char* sql = selected ? "INSERT OR IGNORE INTO daymark_system_google_sources(source_id) VALUES(?)" :
                                     "DELETE FROM daymark_system_google_sources WHERE source_id=?";
        sqlite3_stmt* raw = nullptr;
        if (sqlite3_prepare_v2(db_.get(), sql, -1, &raw, nullptr) != SQLITE_OK)
            throw std::runtime_error("Cannot save system calendar source");
        std::unique_ptr<sqlite3_stmt, decltype(&sqlite3_finalize)> statement(raw, &sqlite3_finalize);
        if (sqlite3_bind_text(statement.get(), 1, id.data(), static_cast<int>(id.size()), SQLITE_TRANSIENT) != SQLITE_OK ||
            sqlite3_step(statement.get()) != SQLITE_DONE) throw std::runtime_error("Cannot save system calendar source");
    }
    // Read one user-approved mapping. No provider data or credentials are stored.
    std::optional<std::string> reminderSource(const std::string& calendarSource) const {
        sqlite3_stmt* raw = nullptr;
        if (sqlite3_prepare_v2(db_.get(), "SELECT reminder_source FROM daymark_reminder_sources WHERE calendar_source=?", -1, &raw, nullptr) != SQLITE_OK)
            throw std::runtime_error("Cannot read reminder source link");
        std::unique_ptr<sqlite3_stmt, decltype(&sqlite3_finalize)> statement(raw, &sqlite3_finalize);
        if (sqlite3_bind_text(statement.get(), 1, calendarSource.data(), static_cast<int>(calendarSource.size()), SQLITE_TRANSIENT) != SQLITE_OK)
            throw std::runtime_error("Cannot bind reminder source link");
        const auto step = sqlite3_step(statement.get());
        if (step == SQLITE_DONE) return {};
        if (step != SQLITE_ROW || sqlite3_column_type(statement.get(), 0) != SQLITE_TEXT)
            throw std::runtime_error("Invalid reminder source link");
        const auto* value = sqlite3_column_text(statement.get(), 0); const auto size = sqlite3_column_bytes(statement.get(), 0);
        if (!value || size <= 0 || size > 1024) throw std::runtime_error("Invalid reminder source link");
        auto result = optionalText(std::string(reinterpret_cast<const char*>(value), static_cast<std::size_t>(size)), 1024, false);
        if (sqlite3_step(statement.get()) != SQLITE_DONE) throw std::runtime_error("Duplicate reminder source link");
        return result;
    }
    // One link is updated atomically; an empty value removes only that link.
    void setReminderSource(const std::string& calendarSource, const std::string& reminderSource) {
        const char* sql = reminderSource.empty() ? "DELETE FROM daymark_reminder_sources WHERE calendar_source=?" :
            "INSERT INTO daymark_reminder_sources(calendar_source,reminder_source) VALUES(?,?) ON CONFLICT(calendar_source) DO UPDATE SET reminder_source=excluded.reminder_source";
        sqlite3_stmt* raw = nullptr;
        if (sqlite3_prepare_v2(db_.get(), sql, -1, &raw, nullptr) != SQLITE_OK) throw std::runtime_error("Cannot save reminder source link");
        std::unique_ptr<sqlite3_stmt, decltype(&sqlite3_finalize)> statement(raw, &sqlite3_finalize);
        if (sqlite3_bind_text(statement.get(), 1, calendarSource.data(), static_cast<int>(calendarSource.size()), SQLITE_TRANSIENT) != SQLITE_OK ||
            (!reminderSource.empty() && sqlite3_bind_text(statement.get(), 2, reminderSource.data(), static_cast<int>(reminderSource.size()), SQLITE_TRANSIENT) != SQLITE_OK) ||
            sqlite3_step(statement.get()) != SQLITE_DONE) throw std::runtime_error("Cannot save reminder source link");
    }
    // Hidden identities survive disconnected providers; reads and writes are
    // bounded and validated before publication in the owning workspace.
    CalendarHiddenItems loadHiddenItems() const {
        sqlite3_stmt* raw = nullptr;
        if (sqlite3_prepare_v2(db_.get(), "SELECT kind,account_id,list_id,item_id,occurrence_start FROM daymark_hidden_items LIMIT 100001", -1, &raw, nullptr) != SQLITE_OK)
            throw std::runtime_error("Cannot read hidden items");
        std::unique_ptr<sqlite3_stmt, decltype(&sqlite3_finalize)> statement(raw, &sqlite3_finalize);
        const auto text = [&](int index, int limit) {
            if (sqlite3_column_type(statement.get(), index) != SQLITE_TEXT) throw std::runtime_error("Invalid stored hidden item");
            const auto* value = sqlite3_column_text(statement.get(), index); const auto size = sqlite3_column_bytes(statement.get(), index);
            if (!value || size < 0 || size > limit) throw std::runtime_error("Invalid stored hidden item");
            return std::string(reinterpret_cast<const char*>(value), static_cast<std::size_t>(size));
        };
        CalendarHiddenItems result;
        int step;
        while ((step = sqlite3_step(statement.get())) == SQLITE_ROW) {
            if (result.size() >= 100000 || sqlite3_column_type(statement.get(), 0) != SQLITE_INTEGER ||
                sqlite3_column_int64(statement.get(), 0) < 0 || sqlite3_column_int64(statement.get(), 0) > 1)
                throw std::runtime_error("Invalid stored hidden item");
            CalendarHiddenItem item{static_cast<CalendarHiddenItem::Kind>(sqlite3_column_int(statement.get(), 0)),
                                    text(1,1024), text(2,1024), text(3,4096), text(4,128)};
            validateHiddenItem(item);
            if (!result.insert(std::move(item)).second) throw std::runtime_error("Duplicate hidden item");
        }
        if (step != SQLITE_DONE) throw std::runtime_error("Cannot read hidden items");
        return result;
    }
    // One key changes atomically; the caller owns the resulting in-memory set.
    void saveHiddenItem(const CalendarHiddenItem& item, bool hidden) {
        const char* sql = hidden ? "INSERT OR IGNORE INTO daymark_hidden_items(kind,account_id,list_id,item_id,occurrence_start) VALUES(?,?,?,?,?)" :
                                   "DELETE FROM daymark_hidden_items WHERE kind=? AND account_id=? AND list_id=? AND item_id=? AND occurrence_start=?";
        sqlite3_stmt* raw = nullptr;
        if (sqlite3_prepare_v2(db_.get(), sql, -1, &raw, nullptr) != SQLITE_OK) throw std::runtime_error("Cannot save hidden item");
        std::unique_ptr<sqlite3_stmt, decltype(&sqlite3_finalize)> statement(raw, &sqlite3_finalize);
        if (sqlite3_bind_int(statement.get(), 1, static_cast<int>(item.kind)) != SQLITE_OK ||
            sqlite3_bind_text(statement.get(), 2, item.accountId.c_str(), -1, SQLITE_TRANSIENT) != SQLITE_OK ||
            sqlite3_bind_text(statement.get(), 3, item.listId.c_str(), -1, SQLITE_TRANSIENT) != SQLITE_OK ||
            sqlite3_bind_text(statement.get(), 4, item.itemId.c_str(), -1, SQLITE_TRANSIENT) != SQLITE_OK ||
            sqlite3_bind_text(statement.get(), 5, item.occurrenceStart.c_str(), -1, SQLITE_TRANSIENT) != SQLITE_OK ||
            sqlite3_step(statement.get()) != SQLITE_DONE) throw std::runtime_error("Cannot save hidden item");
    }
    // Keep badge rows independent of provider availability and validate the
    // whole bounded snapshot before returning it to the owning workspace.
    CalendarEventBadges loadEventBadges() const {
        sqlite3_stmt* raw = nullptr;
        if (sqlite3_prepare_v2(db_.get(), "SELECT event_id,occurrence_start,badge FROM daymark_event_badges LIMIT 100001", -1, &raw, nullptr) != SQLITE_OK)
            throw std::runtime_error("Cannot read event badges");
        std::unique_ptr<sqlite3_stmt, decltype(&sqlite3_finalize)> statement(raw, &sqlite3_finalize);
        const auto text = [&](int index, int limit) {
            if (sqlite3_column_type(statement.get(), index) != SQLITE_TEXT) throw std::runtime_error("Invalid stored event badge");
            const auto* value = sqlite3_column_text(statement.get(), index); const auto size = sqlite3_column_bytes(statement.get(), index);
            if (!value || size < 0 || size > limit) throw std::runtime_error("Invalid stored event badge");
            return std::string(reinterpret_cast<const char*>(value), static_cast<std::size_t>(size));
        };
        CalendarEventBadges result;
        int step;
        while ((step = sqlite3_step(statement.get())) == SQLITE_ROW) {
            if (result.size() >= 100000) throw std::runtime_error("Too many stored event badges");
            auto id = text(0,4096), occurrence = text(1,128), badge = text(2,128);
            validateHiddenItem(calendarHiddenEvent(id, occurrence)); validateEventBadge(badge);
            if (badge.empty() || !result.emplace(CalendarEventBadgeKey{std::move(id),std::move(occurrence)}, std::move(badge)).second)
                throw std::runtime_error("Invalid stored event badge");
        }
        if (step != SQLITE_DONE) throw std::runtime_error("Cannot read event badges");
        return result;
    }
    void saveEventBadge(const CalendarEventBadgeKey& key, const std::string& badge) {
        const char* sql = badge.empty() ? "DELETE FROM daymark_event_badges WHERE event_id=? AND occurrence_start=?" :
            "INSERT INTO daymark_event_badges(event_id,occurrence_start,badge) VALUES(?,?,?) ON CONFLICT(event_id,occurrence_start) DO UPDATE SET badge=excluded.badge";
        sqlite3_stmt* raw = nullptr;
        if (sqlite3_prepare_v2(db_.get(), sql, -1, &raw, nullptr) != SQLITE_OK) throw std::runtime_error("Cannot save event badge");
        std::unique_ptr<sqlite3_stmt, decltype(&sqlite3_finalize)> statement(raw, &sqlite3_finalize);
        if (sqlite3_bind_text(statement.get(), 1, key.first.c_str(), -1, SQLITE_TRANSIENT) != SQLITE_OK ||
            sqlite3_bind_text(statement.get(), 2, key.second.c_str(), -1, SQLITE_TRANSIENT) != SQLITE_OK ||
            (!badge.empty() && sqlite3_bind_text(statement.get(), 3, badge.c_str(), -1, SQLITE_TRANSIENT) != SQLITE_OK) ||
            sqlite3_step(statement.get()) != SQLITE_DONE) throw std::runtime_error("Cannot save event badge");
    }
    // Read all overlays as one bounded snapshot and validate stored data before
    // publication; the source accounts do not need to be connected.
    CalendarPersonalDetailsMap loadPersonalDetails() const {
        sqlite3_stmt* raw = nullptr;
        if (sqlite3_prepare_v2(db_.get(), "SELECT kind,account_id,list_id,item_id,occurrence_start,priority,progress,deadline,url,tags FROM daymark_personal_details LIMIT 100001", -1, &raw, nullptr) != SQLITE_OK)
            throw std::runtime_error("Cannot read personal item details");
        std::unique_ptr<sqlite3_stmt, decltype(&sqlite3_finalize)> row(raw, &sqlite3_finalize);
        const auto text = [&](int index, int limit) {
            if (sqlite3_column_type(row.get(), index) != SQLITE_TEXT) throw std::runtime_error("Invalid stored personal details");
            const auto* value = sqlite3_column_text(row.get(), index); const auto size = sqlite3_column_bytes(row.get(), index);
            if (!value || size < 0 || size > limit) throw std::runtime_error("Invalid stored personal details");
            return std::string(reinterpret_cast<const char*>(value), static_cast<std::size_t>(size));
        };
        CalendarPersonalDetailsMap result; int step;
        while ((step = sqlite3_step(row.get())) == SQLITE_ROW) {
            if (result.size() >= 100000 || sqlite3_column_type(row.get(), 0) != SQLITE_INTEGER)
                throw std::runtime_error("Invalid stored personal details");
            const auto kind = sqlite3_column_int64(row.get(), 0);
            if (kind != 0 && kind != 1) throw std::runtime_error("Invalid stored personal item kind");
            CalendarHiddenItem key{static_cast<CalendarHiddenItem::Kind>(kind),text(1,1024),text(2,1024),text(3,4096),text(4,128)};
            CalendarPersonalDetails value;
            const auto number = [&](int index) -> std::optional<unsigned> {
                if (sqlite3_column_type(row.get(), index) == SQLITE_NULL) return {};
                if (sqlite3_column_type(row.get(), index) != SQLITE_INTEGER) throw std::runtime_error("Invalid personal number");
                const auto v = sqlite3_column_int64(row.get(), index);
                if (v < 0 || v > 100) throw std::runtime_error("Invalid personal number");
                return static_cast<unsigned>(v);
            };
            value.priority = number(5); value.progress = number(6);
            if (sqlite3_column_type(row.get(),7) != SQLITE_NULL) value.deadline = text(7,128);
            if (sqlite3_column_type(row.get(),8) != SQLITE_NULL) value.url = text(8,4096);
            if (sqlite3_column_type(row.get(),9) != SQLITE_NULL) value.tags = decodePersonalTags(text(9,12900));
            validateHiddenItem(key); validatePersonalDetails(value);
            if (value == CalendarPersonalDetails{} || !result.emplace(std::move(key),std::move(value)).second)
                throw std::runtime_error("Invalid stored personal details");
        }
        if (step != SQLITE_DONE) throw std::runtime_error("Cannot read personal item details");
        return result;
    }
    void savePersonalDetails(const CalendarHiddenItem& key, const CalendarPersonalDetails& value) {
        const bool remove = value == CalendarPersonalDetails{};
        const char* sql = remove ? "DELETE FROM daymark_personal_details WHERE kind=? AND account_id=? AND list_id=? AND item_id=? AND occurrence_start=?" :
            "INSERT INTO daymark_personal_details(kind,account_id,list_id,item_id,occurrence_start,priority,progress,deadline,url,tags) VALUES(?,?,?,?,?,?,?,?,?,?) ON CONFLICT(kind,account_id,list_id,item_id,occurrence_start) DO UPDATE SET priority=excluded.priority,progress=excluded.progress,deadline=excluded.deadline,url=excluded.url,tags=excluded.tags";
        sqlite3_stmt* raw = nullptr;
        if (sqlite3_prepare_v2(db_.get(), sql, -1, &raw, nullptr) != SQLITE_OK) throw std::runtime_error("Cannot save personal item details");
        std::unique_ptr<sqlite3_stmt, decltype(&sqlite3_finalize)> row(raw, &sqlite3_finalize);
        const auto bindText = [&](int index, const std::string& text) {
            if (sqlite3_bind_text(row.get(), index, text.c_str(), static_cast<int>(text.size()), SQLITE_TRANSIENT) != SQLITE_OK)
                throw std::runtime_error("Cannot save personal item details");
        };
        if (sqlite3_bind_int(row.get(), 1, static_cast<int>(key.kind)) != SQLITE_OK) throw std::runtime_error("Cannot save personal item details");
        bindText(2,key.accountId); bindText(3,key.listId); bindText(4,key.itemId); bindText(5,key.occurrenceStart);
        if (!remove) {
            const auto bindNumber = [&](int index, const auto& number) {
                const int status = number ? sqlite3_bind_int(row.get(),index,static_cast<int>(*number)) : sqlite3_bind_null(row.get(),index);
                if (status != SQLITE_OK) throw std::runtime_error("Cannot save personal item details");
            };
            const auto bindOptional = [&](int index, const auto& text) {
                if (text) bindText(index,*text); else if (sqlite3_bind_null(row.get(),index) != SQLITE_OK) throw std::runtime_error("Cannot save personal item details");
            };
            bindNumber(6,value.priority); bindNumber(7,value.progress); bindOptional(8,value.deadline); bindOptional(9,value.url);
            if (value.tags) bindText(10,encodePersonalTags(*value.tags));
            else if (sqlite3_bind_null(row.get(),10) != SQLITE_OK) throw std::runtime_error("Cannot save personal item details");
        }
        if (sqlite3_step(row.get()) != SQLITE_DONE) throw std::runtime_error("Cannot save personal item details");
    }
    // A missing row preserves legacy defaults; malformed stored data is rejected.
    CalendarCreationPreferences loadCreationPreferences() const {
        sqlite3_stmt* raw = nullptr;
        if (sqlite3_prepare_v2(db_.get(), "SELECT default_calendar_id,event_duration,default_task_account,default_task_list,default_task_name,go_today_after_add FROM daymark_creation_preferences WHERE id=1", -1, &raw, nullptr) != SQLITE_OK)
            throw std::runtime_error("Cannot read calendar creation preferences");
        std::unique_ptr<sqlite3_stmt, decltype(&sqlite3_finalize)> statement(raw, &sqlite3_finalize);
        const auto step = sqlite3_step(statement.get());
        if (step == SQLITE_DONE) return {};
        if (step != SQLITE_ROW || sqlite3_column_type(statement.get(), 0) != SQLITE_TEXT || sqlite3_column_type(statement.get(), 1) != SQLITE_INTEGER ||
            sqlite3_column_type(statement.get(), 2) != SQLITE_TEXT || sqlite3_column_type(statement.get(), 3) != SQLITE_TEXT || sqlite3_column_type(statement.get(), 4) != SQLITE_TEXT ||
            sqlite3_column_type(statement.get(), 5) != SQLITE_INTEGER || (sqlite3_column_int64(statement.get(), 5) != 0 && sqlite3_column_int64(statement.get(), 5) != 1))
            throw std::runtime_error("Invalid stored calendar creation preferences");
        const auto* text = sqlite3_column_text(statement.get(), 0);
        const auto bytes = sqlite3_column_bytes(statement.get(), 0);
        const auto duration = sqlite3_column_int64(statement.get(), 1);
        if (!text || bytes < 0 || bytes > 1024 || duration < 0 || duration > std::numeric_limits<int>::max())
            throw std::runtime_error("Invalid stored calendar creation preferences");
        CalendarCreationPreferences result;
        result.defaultCalendarId = std::string(reinterpret_cast<const char*>(text), static_cast<std::size_t>(bytes));
        result.eventDurationMinutes = static_cast<int>(duration);
        const auto readText = [&](int column) {
            const auto* value = sqlite3_column_text(statement.get(), column);
            const auto length = sqlite3_column_bytes(statement.get(), column);
            if (!value || length < 0 || length > 1024) throw std::runtime_error("Invalid stored task list identity");
            return optionalText(std::string(reinterpret_cast<const char*>(value), static_cast<std::size_t>(length)), 1024, false);
        };
        result.defaultTaskAccountId = readText(2); result.defaultTaskListId = readText(3);
        result.defaultTaskListName = readText(4);
        result.goTodayAfterAdding = sqlite3_column_int(statement.get(), 5) != 0;
        optionalText(result.defaultCalendarId, 1024, false);
        validateCalendarCreationPreferences(result);
        return result;
    }
    // One statement saves the complete selection and duration atomically.
    void saveCreationPreferences(const CalendarCreationPreferences& value) {
        sqlite3_stmt* raw = nullptr;
        if (sqlite3_prepare_v2(db_.get(), "INSERT INTO daymark_creation_preferences(id,default_calendar_id,event_duration,default_task_account,default_task_list,default_task_name,go_today_after_add) VALUES(1,?,?,?,?,?,?) "
            "ON CONFLICT(id) DO UPDATE SET default_calendar_id=excluded.default_calendar_id,event_duration=excluded.event_duration,"
            "default_task_account=excluded.default_task_account,default_task_list=excluded.default_task_list,default_task_name=excluded.default_task_name,go_today_after_add=excluded.go_today_after_add", -1, &raw, nullptr) != SQLITE_OK)
            throw std::runtime_error("Cannot save calendar creation preferences");
        std::unique_ptr<sqlite3_stmt, decltype(&sqlite3_finalize)> statement(raw, &sqlite3_finalize);
        if (sqlite3_bind_text(statement.get(), 1, value.defaultCalendarId.data(), static_cast<int>(value.defaultCalendarId.size()), SQLITE_TRANSIENT) != SQLITE_OK ||
            sqlite3_bind_int(statement.get(), 2, value.eventDurationMinutes) != SQLITE_OK ||
            sqlite3_bind_text(statement.get(), 3, value.defaultTaskAccountId.data(), static_cast<int>(value.defaultTaskAccountId.size()), SQLITE_TRANSIENT) != SQLITE_OK ||
            sqlite3_bind_text(statement.get(), 4, value.defaultTaskListId.data(), static_cast<int>(value.defaultTaskListId.size()), SQLITE_TRANSIENT) != SQLITE_OK ||
            sqlite3_bind_text(statement.get(), 5, value.defaultTaskListName.data(), static_cast<int>(value.defaultTaskListName.size()), SQLITE_TRANSIENT) != SQLITE_OK ||
            sqlite3_bind_int(statement.get(), 6, value.goTodayAfterAdding) != SQLITE_OK ||
            sqlite3_step(statement.get()) != SQLITE_DONE)
            throw std::runtime_error("Cannot save calendar creation preferences");
    }
    // A reset spans both preference records; rollback preserves both on failure.
    void resetPreferences() {
        if (sqlite3_exec(db_.get(), "BEGIN IMMEDIATE", nullptr, nullptr, nullptr) != SQLITE_OK)
            throw std::runtime_error("Cannot start preference reset");
        try {
            saveViewPreferences({});
            saveCreationPreferences({});
            if (sqlite3_exec(db_.get(), "UPDATE daymark_sets SET time_enabled=0 WHERE time_enabled<>0", nullptr, nullptr, nullptr) != SQLITE_OK)
                throw std::runtime_error("Cannot reset calendar-set time rules");
            if (sqlite3_exec(db_.get(), "INSERT INTO daymark_set_active(id,active_id) VALUES(1,'') ON CONFLICT(id) DO UPDATE SET active_id='',auto_set='',auto_restore='',auto_window='',suppressed_window=''", nullptr, nullptr, nullptr) != SQLITE_OK)
                throw std::runtime_error("Cannot reset active calendar set");
            if (sqlite3_exec(db_.get(), "COMMIT", nullptr, nullptr, nullptr) != SQLITE_OK)
                throw std::runtime_error("Cannot commit preference reset");
        } catch (...) {
            (void)sqlite3_exec(db_.get(), "ROLLBACK", nullptr, nullptr, nullptr);
            throw;
        }
    }
    // Read one bounded record; malformed persisted data is rejected rather than silently replaced.
    CalendarViewPreferences loadViewPreferences() const {
        sqlite3_stmt* raw = nullptr;
        if (sqlite3_prepare_v2(db_.get(), "SELECT week_start,week_days,month_weeks,agenda_days,selected_start,show_end,show_tasks,show_completed,show_week_numbers,day_start,day_end,visible_hours,dim_past_days,event_text_size,multi_day_all_day,override_display_timezone,display_timezone,organize_tasks_by_list,custom_week_number,custom_week_month,custom_week_day,combine_identical_events,show_declined_events,show_additional_timezone,additional_timezone,show_favorite_timezones,favorite_timezones,show_hidden_items,show_emoji_badges,show_location_maps,weekend_days,icon_date,status_visible,status_upcoming,status_remaining,status_conference,badge_upcoming FROM daymark_view_preferences WHERE id=1", -1, &raw, nullptr) != SQLITE_OK)
            throw std::runtime_error("Cannot read calendar view preferences");
        std::unique_ptr<sqlite3_stmt, decltype(&sqlite3_finalize)> statement(raw, &sqlite3_finalize);
        const int step = sqlite3_step(statement.get());
        if (step == SQLITE_DONE) return {};
        if (step != SQLITE_ROW) throw std::runtime_error("Cannot read calendar view preferences");
        for (int i = 0; i < 16; ++i)
            if (sqlite3_column_type(statement.get(), i) != SQLITE_INTEGER ||
                sqlite3_column_int64(statement.get(), i) < 0 || sqlite3_column_int64(statement.get(), i) > 1000 ||
                (((i >= 4 && i <= 8) || i == 12 || i == 14 || i == 15) && sqlite3_column_int(statement.get(), i) != 0 && sqlite3_column_int(statement.get(), i) != 1))
                throw std::runtime_error("Invalid stored calendar view preferences");
        CalendarViewPreferences result;
        result.weekStart = sqlite3_column_int(statement.get(), 0);
        result.weekDays = sqlite3_column_int(statement.get(), 1);
        result.monthWeeks = sqlite3_column_int(statement.get(), 2);
        result.agendaDays = sqlite3_column_int(statement.get(), 3);
        result.weekStartsOnSelectedDay = sqlite3_column_int(statement.get(), 4) != 0;
        result.showEventEndTimes = sqlite3_column_int(statement.get(), 5) != 0;
        result.showTasksInCalendar = sqlite3_column_int(statement.get(), 6) != 0;
        result.showCompletedTasks = sqlite3_column_int(statement.get(), 7) != 0;
        result.showWeekNumbers = sqlite3_column_int(statement.get(), 8) != 0;
        result.dayStartHour = sqlite3_column_int(statement.get(), 9);
        result.dayEndHour = sqlite3_column_int(statement.get(), 10);
        result.visibleHours = sqlite3_column_int(statement.get(), 11);
        result.dimPastDays = sqlite3_column_int(statement.get(), 12) != 0;
        result.eventTextSize = sqlite3_column_int(statement.get(), 13);
        result.multiDayInAllDayArea = sqlite3_column_int(statement.get(), 14) != 0;
        result.overrideDisplayTimeZone = sqlite3_column_int(statement.get(), 15) != 0;
        if (sqlite3_column_type(statement.get(), 16) != SQLITE_TEXT) throw std::runtime_error("Invalid stored time zone");
        const auto zone = sqlite3_column_text(statement.get(), 16);
        const auto zoneSize = sqlite3_column_bytes(statement.get(), 16);
        if (!zone || zoneSize < 0 || zoneSize > 256) throw std::runtime_error("Invalid stored time zone");
        result.displayTimeZone.assign(reinterpret_cast<const char*>(zone), static_cast<std::size_t>(zoneSize));
        if (sqlite3_column_type(statement.get(), 17) != SQLITE_INTEGER || sqlite3_column_int64(statement.get(), 17) < 0 ||
            sqlite3_column_int64(statement.get(), 17) > 1) throw std::runtime_error("Invalid stored task grouping");
        result.organizeTasksByList = sqlite3_column_int(statement.get(), 17) != 0;
        for (int i = 18; i <= 20; ++i)
            if (sqlite3_column_type(statement.get(), i) != SQLITE_INTEGER || sqlite3_column_int64(statement.get(), i) < 0 ||
                sqlite3_column_int64(statement.get(), i) > (i == 18 ? 1 : 31))
                throw std::runtime_error("Invalid stored first-week preference");
        result.customWeekNumberStart = sqlite3_column_int(statement.get(), 18) != 0;
        result.customWeekStartMonth = sqlite3_column_int(statement.get(), 19);
        result.customWeekStartDay = sqlite3_column_int(statement.get(), 20);
        if (sqlite3_column_type(statement.get(), 21) != SQLITE_INTEGER || sqlite3_column_int64(statement.get(), 21) < 0 ||
            sqlite3_column_int64(statement.get(), 21) > 1) throw std::runtime_error("Invalid stored event grouping");
        result.combineIdenticalEvents = sqlite3_column_int(statement.get(), 21) != 0;
        if (sqlite3_column_type(statement.get(), 22) != SQLITE_INTEGER || sqlite3_column_int64(statement.get(), 22) < 0 ||
            sqlite3_column_int64(statement.get(), 22) > 1) throw std::runtime_error("Invalid stored invitation visibility");
        result.showDeclinedEvents = sqlite3_column_int(statement.get(), 22) != 0;
        if (sqlite3_column_type(statement.get(), 23) != SQLITE_INTEGER || sqlite3_column_int64(statement.get(), 23) < 0 ||
            sqlite3_column_int64(statement.get(), 23) > 1 || sqlite3_column_type(statement.get(), 24) != SQLITE_TEXT)
            throw std::runtime_error("Invalid stored additional time zone");
        result.showAdditionalTimeZone = sqlite3_column_int(statement.get(), 23) != 0;
        const auto additional = sqlite3_column_text(statement.get(), 24);
        const auto additionalSize = sqlite3_column_bytes(statement.get(), 24);
        if (!additional || additionalSize < 0 || additionalSize > 256) throw std::runtime_error("Invalid stored additional time zone");
        result.additionalTimeZone.assign(reinterpret_cast<const char*>(additional), static_cast<std::size_t>(additionalSize));
        if (sqlite3_column_type(statement.get(), 25) != SQLITE_INTEGER || sqlite3_column_int64(statement.get(), 25) < 0 ||
            sqlite3_column_int64(statement.get(), 25) > 1 || sqlite3_column_type(statement.get(), 26) != SQLITE_TEXT)
            throw std::runtime_error("Invalid stored favorite time zones");
        result.showFavoriteTimeZones = sqlite3_column_int(statement.get(), 25) != 0;
        const auto favorites = sqlite3_column_text(statement.get(), 26);
        const auto favoritesSize = sqlite3_column_bytes(statement.get(), 26);
        if (!favorites || favoritesSize < 0 || static_cast<std::size_t>(favoritesSize) > CalendarViewPreferences::maxFavoriteTimeZones * 257)
            throw std::runtime_error("Invalid stored favorite time zones");
        result.favoriteTimeZones = decodeFavoriteZones(std::string(reinterpret_cast<const char*>(favorites), static_cast<std::size_t>(favoritesSize)));
        if (sqlite3_column_type(statement.get(), 27) != SQLITE_INTEGER || sqlite3_column_int64(statement.get(), 27) < 0 ||
            sqlite3_column_int64(statement.get(), 27) > 1) throw std::runtime_error("Invalid stored hidden item visibility");
        result.showHiddenItems = sqlite3_column_int(statement.get(), 27) != 0;
        if (sqlite3_column_type(statement.get(), 28) != SQLITE_INTEGER || sqlite3_column_int64(statement.get(), 28) < 0 ||
            sqlite3_column_int64(statement.get(), 28) > 1) throw std::runtime_error("Invalid stored badge visibility");
        result.showEmojiBadges = sqlite3_column_int(statement.get(), 28) != 0;
        if (sqlite3_column_type(statement.get(), 29) != SQLITE_INTEGER || sqlite3_column_int64(statement.get(), 29) < 0 ||
            sqlite3_column_int64(statement.get(), 29) > 1) throw std::runtime_error("Invalid stored location map visibility");
        result.showLocationMaps = sqlite3_column_int(statement.get(), 29) != 0;
        if (sqlite3_column_type(statement.get(), 30) != SQLITE_INTEGER || sqlite3_column_int64(statement.get(), 30) < 0 ||
            sqlite3_column_int64(statement.get(), 30) > 127) throw std::runtime_error("Invalid stored weekend weekdays");
        result.weekendDays = sqlite3_column_int(statement.get(), 30);
        for (int i = 31; i <= 36; ++i)
            if (sqlite3_column_type(statement.get(), i) != SQLITE_INTEGER || sqlite3_column_int64(statement.get(), i) < 0 ||
                sqlite3_column_int64(statement.get(), i) > 1) throw std::runtime_error("Invalid stored desktop indicator preference");
        result.iconDate=sqlite3_column_int(statement.get(),31)!=0; result.statusVisible=sqlite3_column_int(statement.get(),32)!=0;
        result.statusUpcoming=sqlite3_column_int(statement.get(),33)!=0; result.statusRemaining=sqlite3_column_int(statement.get(),34)!=0;
        result.statusConference=sqlite3_column_int(statement.get(),35)!=0; result.badgeUpcoming=sqlite3_column_int(statement.get(),36)!=0;
        validateCalendarViewPreferences(result);
        optionalText(result.displayTimeZone, 256, false);
        if (!result.displayTimeZone.empty()) (void)iiCalendarIntegration::TimeZone(result.displayTimeZone);
        optionalText(result.additionalTimeZone, 256, false);
        if (!result.additionalTimeZone.empty()) (void)iiCalendarIntegration::TimeZone(result.additionalTimeZone);
        for (const auto& id : result.favoriteTimeZones) { optionalText(id, 256, false); (void)iiCalendarIntegration::TimeZone(id); }
        return result;
    }
    // A single SQLite statement atomically replaces all view options.
    void saveViewPreferences(const CalendarViewPreferences& value) {
        sqlite3_stmt* raw = nullptr;
        if (sqlite3_prepare_v2(db_.get(), "INSERT INTO daymark_view_preferences(id,week_start,week_days,month_weeks,agenda_days,selected_start,show_end,show_tasks,show_completed,show_week_numbers,day_start,day_end,visible_hours,dim_past_days,event_text_size,multi_day_all_day,override_display_timezone,display_timezone,organize_tasks_by_list,custom_week_number,custom_week_month,custom_week_day,combine_identical_events,show_declined_events,show_additional_timezone,additional_timezone,show_favorite_timezones,favorite_timezones,show_hidden_items,show_emoji_badges,show_location_maps,weekend_days,icon_date,status_visible,status_upcoming,status_remaining,status_conference,badge_upcoming) VALUES(1,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?) "
            "ON CONFLICT(id) DO UPDATE SET week_start=excluded.week_start,week_days=excluded.week_days,"
            "month_weeks=excluded.month_weeks,agenda_days=excluded.agenda_days,selected_start=excluded.selected_start,"
            "show_end=excluded.show_end,show_tasks=excluded.show_tasks,show_completed=excluded.show_completed,"
            "show_week_numbers=excluded.show_week_numbers,day_start=excluded.day_start,day_end=excluded.day_end,visible_hours=excluded.visible_hours,dim_past_days=excluded.dim_past_days,event_text_size=excluded.event_text_size,multi_day_all_day=excluded.multi_day_all_day,override_display_timezone=excluded.override_display_timezone,display_timezone=excluded.display_timezone,organize_tasks_by_list=excluded.organize_tasks_by_list,custom_week_number=excluded.custom_week_number,custom_week_month=excluded.custom_week_month,custom_week_day=excluded.custom_week_day,combine_identical_events=excluded.combine_identical_events,show_declined_events=excluded.show_declined_events,show_additional_timezone=excluded.show_additional_timezone,additional_timezone=excluded.additional_timezone,show_favorite_timezones=excluded.show_favorite_timezones,favorite_timezones=excluded.favorite_timezones,show_hidden_items=excluded.show_hidden_items,show_emoji_badges=excluded.show_emoji_badges,show_location_maps=excluded.show_location_maps,weekend_days=excluded.weekend_days,icon_date=excluded.icon_date,status_visible=excluded.status_visible,status_upcoming=excluded.status_upcoming,status_remaining=excluded.status_remaining,status_conference=excluded.status_conference,badge_upcoming=excluded.badge_upcoming", -1, &raw, nullptr) != SQLITE_OK)
            throw std::runtime_error("Cannot save calendar view preferences");
        std::unique_ptr<sqlite3_stmt, decltype(&sqlite3_finalize)> statement(raw, &sqlite3_finalize);
        const int values[]{value.weekStart,value.weekDays,value.monthWeeks,value.agendaDays,
                           value.weekStartsOnSelectedDay,value.showEventEndTimes,value.showTasksInCalendar,value.showCompletedTasks,
                           value.showWeekNumbers,value.dayStartHour,value.dayEndHour,value.visibleHours,value.dimPastDays,value.eventTextSize,value.multiDayInAllDayArea,value.overrideDisplayTimeZone};
        for (int i=0;i<16;++i) if (sqlite3_bind_int(statement.get(), i+1, values[i]) != SQLITE_OK)
            throw std::runtime_error("Cannot save calendar view preferences");
        const auto favorites = encodeFavoriteZones(value.favoriteTimeZones);
        if (sqlite3_bind_text(statement.get(), 17, value.displayTimeZone.c_str(), -1, SQLITE_TRANSIENT) != SQLITE_OK ||
            sqlite3_bind_int(statement.get(), 18, value.organizeTasksByList) != SQLITE_OK ||
            sqlite3_bind_int(statement.get(), 19, value.customWeekNumberStart) != SQLITE_OK ||
            sqlite3_bind_int(statement.get(), 20, value.customWeekStartMonth) != SQLITE_OK ||
            sqlite3_bind_int(statement.get(), 21, value.customWeekStartDay) != SQLITE_OK ||
            sqlite3_bind_int(statement.get(), 22, value.combineIdenticalEvents) != SQLITE_OK ||
            sqlite3_bind_int(statement.get(), 23, value.showDeclinedEvents) != SQLITE_OK ||
            sqlite3_bind_int(statement.get(), 24, value.showAdditionalTimeZone) != SQLITE_OK ||
            sqlite3_bind_text(statement.get(), 25, value.additionalTimeZone.c_str(), -1, SQLITE_TRANSIENT) != SQLITE_OK ||
            sqlite3_bind_int(statement.get(), 26, value.showFavoriteTimeZones) != SQLITE_OK ||
            sqlite3_bind_text(statement.get(), 27, favorites.c_str(), static_cast<int>(favorites.size()), SQLITE_TRANSIENT) != SQLITE_OK ||
            sqlite3_bind_int(statement.get(), 28, value.showHiddenItems) != SQLITE_OK ||
            sqlite3_bind_int(statement.get(), 29, value.showEmojiBadges) != SQLITE_OK ||
            sqlite3_bind_int(statement.get(), 30, value.showLocationMaps) != SQLITE_OK ||
            sqlite3_bind_int(statement.get(), 31, value.weekendDays) != SQLITE_OK ||
            sqlite3_bind_int(statement.get(), 32, value.iconDate) != SQLITE_OK ||
            sqlite3_bind_int(statement.get(), 33, value.statusVisible) != SQLITE_OK ||
            sqlite3_bind_int(statement.get(), 34, value.statusUpcoming) != SQLITE_OK ||
            sqlite3_bind_int(statement.get(), 35, value.statusRemaining) != SQLITE_OK ||
            sqlite3_bind_int(statement.get(), 36, value.statusConference) != SQLITE_OK ||
            sqlite3_bind_int(statement.get(), 37, value.badgeUpcoming) != SQLITE_OK)
            throw std::runtime_error("Cannot save calendar view preferences");
        if (sqlite3_step(statement.get()) != SQLITE_DONE) throw std::runtime_error("Cannot save calendar view preferences");
    }
    // Load members independently of current providers so an offline source
    // remains identifiable. Reject orphaned or malformed rows as a unit.
    CalendarSetState loadCalendarSets() const {
        using Statement = std::unique_ptr<sqlite3_stmt, decltype(&sqlite3_finalize)>;
        const auto statement = [&](const char* sql) {
            sqlite3_stmt* raw = nullptr;
            if (sqlite3_prepare_v2(db_.get(), sql, -1, &raw, nullptr) != SQLITE_OK) throw std::runtime_error("Cannot read calendar sets");
            return Statement(raw, &sqlite3_finalize);
        };
        const auto text = [](sqlite3_stmt* row, int index, int limit = 1024) {
            if (sqlite3_column_type(row, index) != SQLITE_TEXT) throw std::runtime_error("Invalid stored calendar set");
            const auto* value = sqlite3_column_text(row, index); const auto size = sqlite3_column_bytes(row, index);
            if (!value || size < 0 || size > limit) throw std::runtime_error("Invalid stored calendar set");
            return std::string(reinterpret_cast<const char*>(value), static_cast<std::size_t>(size));
        };
        CalendarSetState result;
        auto sets = statement("SELECT id,name,default_calendar,default_task_account,default_task_list,time_enabled,time_days,time_start,time_end FROM daymark_sets ORDER BY pos,id LIMIT 101");
        int step;
        while ((step = sqlite3_step(sets.get())) == SQLITE_ROW) {
            if (result.sets.size() >= 100) throw std::runtime_error("Too many stored calendar sets");
            for (int index = 5; index <= 8; ++index)
                if (sqlite3_column_type(sets.get(), index) != SQLITE_INTEGER || sqlite3_column_int64(sets.get(), index) < 0 ||
                    sqlite3_column_int64(sets.get(), index) > (index == 5 ? 1 : index == 6 ? 127 : 1439))
                    throw std::runtime_error("Invalid stored calendar-set time rule");
            CalendarSet set{text(sets.get(),0), text(sets.get(),1), {}, {}, text(sets.get(),2), text(sets.get(),3), text(sets.get(),4)};
            set.timeRule = {sqlite3_column_int(sets.get(),5) != 0, sqlite3_column_int(sets.get(),6),
                            sqlite3_column_int(sets.get(),7), sqlite3_column_int(sets.get(),8)};
            result.sets.push_back(std::move(set));
        }
        if (step != SQLITE_DONE) throw std::runtime_error("Cannot read calendar sets");
        const auto findSet = [&](const std::string& id) -> CalendarSet& {
            const auto found = std::ranges::find_if(result.sets, [&](const auto& item) { return item.id == id; });
            if (found == result.sets.end()) throw std::runtime_error("Orphaned calendar set member");
            return *found;
        };
        auto calendars = statement("SELECT set_id,calendar_id FROM daymark_set_calendars ORDER BY set_id,pos");
        while ((step = sqlite3_step(calendars.get())) == SQLITE_ROW) {
            auto& set = findSet(text(calendars.get(),0));
            if (set.calendarIds.size() >= 1000) throw std::runtime_error("Too many calendar set members");
            set.calendarIds.push_back(text(calendars.get(),1));
        }
        if (step != SQLITE_DONE) throw std::runtime_error("Cannot read calendar set members");
        auto tasks = statement("SELECT set_id,account_id,list_id,name FROM daymark_set_tasks ORDER BY set_id,pos");
        while ((step = sqlite3_step(tasks.get())) == SQLITE_ROW) {
            auto& set = findSet(text(tasks.get(),0));
            if (set.taskLists.size() >= 1000) throw std::runtime_error("Too many task-list members");
            set.taskLists.push_back({text(tasks.get(),1), text(tasks.get(),2), text(tasks.get(),3)});
        }
        if (step != SQLITE_DONE) throw std::runtime_error("Cannot read task-list members");
        auto active = statement("SELECT active_id,auto_set,auto_restore,auto_window,suppressed_window FROM daymark_set_active WHERE id=1");
        step = sqlite3_step(active.get());
        if (step == SQLITE_ROW) {
            result.activeId = text(active.get(),0); result.automaticSetId = text(active.get(),1);
            result.automaticRestoreId = text(active.get(),2); result.automaticWindow = text(active.get(),3,4096);
            result.suppressedWindow = text(active.get(),4,4096);
        }
        else if (step != SQLITE_DONE) throw std::runtime_error("Cannot read active calendar set");
        validateCalendarSets(result); return result;
    }
    // A transaction replaces only set metadata; calendar and event tables are
    // never touched, and any failed insert rolls the whole catalog back.
    void saveCalendarSets(const CalendarSetState& state) {
        using Statement = std::unique_ptr<sqlite3_stmt, decltype(&sqlite3_finalize)>;
        const auto write = [&](const char* sql, const std::vector<std::string>& values, const std::vector<int>& numbers) {
            sqlite3_stmt* raw = nullptr;
            if (sqlite3_prepare_v2(db_.get(), sql, -1, &raw, nullptr) != SQLITE_OK) throw std::runtime_error("Cannot save calendar sets");
            Statement statement(raw, &sqlite3_finalize);
            for (std::size_t i = 0; i < values.size(); ++i)
                if (sqlite3_bind_text(statement.get(), static_cast<int>(i+1), values[i].c_str(), -1, SQLITE_TRANSIENT) != SQLITE_OK)
                    throw std::runtime_error("Cannot save calendar sets");
            for (std::size_t i = 0; i < numbers.size(); ++i)
                if (sqlite3_bind_int(statement.get(), static_cast<int>(values.size()+i+1), numbers[i]) != SQLITE_OK)
                    throw std::runtime_error("Cannot save calendar sets");
            if (sqlite3_step(statement.get()) != SQLITE_DONE) throw std::runtime_error("Cannot save calendar sets");
        };
        if (sqlite3_exec(db_.get(), "BEGIN IMMEDIATE", nullptr, nullptr, nullptr) != SQLITE_OK) throw std::runtime_error("Cannot save calendar sets");
        try {
            if (sqlite3_exec(db_.get(), "DELETE FROM daymark_set_calendars; DELETE FROM daymark_set_tasks; DELETE FROM daymark_sets; DELETE FROM daymark_set_active", nullptr, nullptr, nullptr) != SQLITE_OK)
                throw std::runtime_error("Cannot save calendar sets");
            for (std::size_t i=0; i<state.sets.size(); ++i) {
                const auto& set = state.sets[i];
                write("INSERT INTO daymark_sets(id,name,default_calendar,default_task_account,default_task_list,pos,time_enabled,time_days,time_start,time_end) VALUES(?,?,?,?,?,?,?,?,?,?)",
                      {set.id,set.name,set.defaultCalendarId,set.defaultTaskAccountId,set.defaultTaskListId},
                      {static_cast<int>(i),set.timeRule.enabled,set.timeRule.weekdays,set.timeRule.startMinute,set.timeRule.endMinute});
                for (std::size_t n=0; n<set.calendarIds.size(); ++n)
                    write("INSERT INTO daymark_set_calendars(set_id,calendar_id,pos) VALUES(?,?,?)", {set.id,set.calendarIds[n]}, {static_cast<int>(n)});
                for (std::size_t n=0; n<set.taskLists.size(); ++n) {
                    const auto& list = set.taskLists[n];
                    write("INSERT INTO daymark_set_tasks(set_id,account_id,list_id,name,pos) VALUES(?,?,?,?,?)",
                          {set.id,list.accountId,list.listId,list.name}, {static_cast<int>(n)});
                }
            }
            write("INSERT INTO daymark_set_active(id,active_id,auto_set,auto_restore,auto_window,suppressed_window) VALUES(1,?,?,?,?,?)",
                  {state.activeId,state.automaticSetId,state.automaticRestoreId,state.automaticWindow,state.suppressedWindow}, {});
            if (sqlite3_exec(db_.get(), "COMMIT", nullptr, nullptr, nullptr) != SQLITE_OK) throw std::runtime_error("Cannot save calendar sets");
        } catch (...) { (void)sqlite3_exec(db_.get(), "ROLLBACK", nullptr, nullptr, nullptr); throw; }
    }
    // Load a bounded catalog and validate every stored identifier and name.
    std::vector<LocalCalendar> load() const {
        sqlite3_stmt* raw = nullptr;
        if (sqlite3_prepare_v2(db_.get(), "SELECT id,name,color FROM daymark_local_calendars ORDER BY rowid LIMIT 1001", -1, &raw, nullptr) != SQLITE_OK)
            throw std::runtime_error("Cannot read local calendar metadata");
        std::unique_ptr<sqlite3_stmt, decltype(&sqlite3_finalize)> statement(raw, &sqlite3_finalize);
        std::vector<LocalCalendar> result;
        for (;;) {
            const auto step = sqlite3_step(statement.get());
            if (step == SQLITE_DONE) break;
            if (step != SQLITE_ROW || result.size() == 1000) throw std::runtime_error("Invalid local calendar metadata");
            auto text = [&](int column) {
                const auto value = sqlite3_column_text(statement.get(), column);
                const auto size = sqlite3_column_bytes(statement.get(), column);
                if (!value || size <= 0) throw std::runtime_error("Invalid local calendar metadata");
                return checked(std::string(reinterpret_cast<const char*>(value), static_cast<std::size_t>(size)));
            };
            auto id = text(0), name = text(1);
            if (!id.starts_with("calendar-")) throw std::runtime_error("Invalid local calendar identity");
            if (sqlite3_column_type(statement.get(), 2) != SQLITE_INTEGER || sqlite3_column_int64(statement.get(), 2) < automaticCalendarColor ||
                sqlite3_column_int64(statement.get(), 2) >= static_cast<sqlite3_int64>(calendarColorOptions.size()))
                throw std::runtime_error("Invalid local calendar color");
            result.push_back({std::move(id), std::move(name), {}, false, sqlite3_column_int(statement.get(), 2)});
        }
        return result;
    }
    // SQLite commits the new catalog row before the host exposes the calendar.
    void insert(const LocalCalendar& calendar) {
        sqlite3_stmt* raw = nullptr;
        if (sqlite3_prepare_v2(db_.get(), "INSERT INTO daymark_local_calendars(id,name,color) VALUES(?,?,?)", -1, &raw, nullptr) != SQLITE_OK)
            throw std::runtime_error("Cannot save local calendar metadata");
        std::unique_ptr<sqlite3_stmt, decltype(&sqlite3_finalize)> statement(raw, &sqlite3_finalize);
        if (sqlite3_bind_text(statement.get(), 1, calendar.id.c_str(), -1, SQLITE_TRANSIENT) != SQLITE_OK ||
            sqlite3_bind_text(statement.get(), 2, calendar.name.c_str(), -1, SQLITE_TRANSIENT) != SQLITE_OK ||
            sqlite3_bind_int(statement.get(), 3, calendar.color) != SQLITE_OK ||
            sqlite3_step(statement.get()) != SQLITE_DONE)
            throw std::runtime_error("Cannot save local calendar metadata");
    }
    // SQLite's backup API reads one transactionally consistent database image,
    // including WAL commits. A hard-link publishes the finished private file
    // without replacing an existing destination; failure removes only our temp.
    void backupTo(const std::filesystem::path& file) const {
        if (file.empty() || !file.is_absolute() || file.filename().empty())
            throw std::invalid_argument("Choose an absolute backup file path");
        ScratchDatabase temporary{createPrivateScratch(file.parent_path(), ".daymark-backup-")};
        auto destination = openBackupDatabase(temporary.path, SQLITE_OPEN_READWRITE);
        copyDatabase(destination.get(), db_.get());
        // Backups are single portable files. WAL mode would otherwise require
        // writable sidecars even for a later read-only validation.
        useSingleFileJournal(destination.get());
        destination.reset();
        std::error_code error;
        std::filesystem::create_hard_link(temporary.path, file, error);
        if (error) throw std::runtime_error("Cannot create backup; choose a new filename on a supported volume");
    }
    // A backup must use this exact table schema. This rejects arbitrary SQLite
    // files and unknown future tables rather than silently discarding them.
    void validateBackup(const std::filesystem::path& file) const {
        auto source = openBackupDatabase(file, SQLITE_OPEN_READONLY);
        using Statement = std::unique_ptr<sqlite3_stmt, decltype(&sqlite3_finalize)>;
        const auto scalar = [&](const char* sql) {
            sqlite3_stmt* raw = nullptr;
            if (sqlite3_prepare_v2(source.get(), sql, -1, &raw, nullptr) != SQLITE_OK)
                throw std::runtime_error("Invalid Daymark backup");
            Statement row(raw, sqlite3_finalize);
            if (sqlite3_step(row.get()) != SQLITE_ROW) throw std::runtime_error("Invalid Daymark backup");
            return sqlite3_column_int64(row.get(), 0);
        };
        if (scalar("PRAGMA application_id") != 1766409057 || scalar("PRAGMA user_version") != 1)
            throw std::runtime_error("The file is not a compatible Daymark backup");
        sqlite3_stmt* raw = nullptr;
        if (sqlite3_prepare_v2(source.get(), "PRAGMA quick_check", -1, &raw, nullptr) != SQLITE_OK)
            throw std::runtime_error("Cannot check the backup");
        Statement check(raw, sqlite3_finalize);
        if (sqlite3_step(check.get()) != SQLITE_ROW || !sqlite3_column_text(check.get(), 0) ||
            std::string_view(reinterpret_cast<const char*>(sqlite3_column_text(check.get(), 0))) != "ok" ||
            sqlite3_step(check.get()) != SQLITE_DONE)
            throw std::runtime_error("The backup failed its integrity check");
        check.reset(); raw = nullptr;
        if (sqlite3_prepare_v2(source.get(), "PRAGMA foreign_key_check", -1, &raw, nullptr) != SQLITE_OK)
            throw std::runtime_error("Cannot check backup references");
        Statement foreign(raw, sqlite3_finalize);
        if (sqlite3_step(foreign.get()) != SQLITE_DONE) throw std::runtime_error("The backup contains invalid references");
        const auto schema = [](sqlite3* db) {
            sqlite3_stmt* raw = nullptr;
            if (sqlite3_prepare_v2(db, "SELECT name,sql FROM sqlite_master WHERE type='table' AND name NOT LIKE 'sqlite_%' ORDER BY name", -1, &raw, nullptr) != SQLITE_OK)
                throw std::runtime_error("Cannot inspect backup schema");
            Statement rows(raw, sqlite3_finalize);
            std::vector<std::pair<std::string, std::string>> tables;
            int step;
            while ((step = sqlite3_step(rows.get())) == SQLITE_ROW) {
                const auto* name = sqlite3_column_text(rows.get(), 0); const auto* sql = sqlite3_column_text(rows.get(), 1);
                if (!name || !sql || tables.size() >= 32) throw std::runtime_error("Invalid backup schema");
                tables.emplace_back(reinterpret_cast<const char*>(name), reinterpret_cast<const char*>(sql));
            }
            if (step != SQLITE_DONE) throw std::runtime_error("Cannot inspect backup schema");
            return tables;
        };
        // Older workspaces may retain a retired weather table. The product no
        // longer reads it, and restore deliberately preserves the current copy.
        // Other unknown tables still make the backup incompatible.
        const auto withoutLegacyWeather = [](auto tables) {
            std::erase_if(tables, [](const auto& table) {
                return table.first == "daymark_weather_preferences" || table.first == "daymark_system_google_sources";
            });
            return tables;
        };
        const auto current = withoutLegacyWeather(schema(db_.get()));
        static constexpr std::array names{"daymark_creation_preferences", "daymark_event_badges", "daymark_hidden_items",
            "daymark_local_calendars", "daymark_personal_details", "daymark_reminder_sources", "daymark_set_active", "daymark_set_calendars",
            "daymark_set_tasks", "daymark_sets", "daymark_view_preferences", "event_tags", "events"};
        if (current.size() != names.size()) throw std::runtime_error("This workspace contains unsupported backup data");
        for (std::size_t i = 0; i < names.size(); ++i)
            if (current[i].first != names[i]) throw std::runtime_error("This workspace contains unsupported backup data");
        auto sourceTables = withoutLegacyWeather(schema(source.get()));
        if (sourceTables != current) {
            // Backups produced before personal overlays are still valid. Only
            // this exact missing table is permitted; staging creates it empty
            // after all existing tables and the application ID are checked.
            auto prior = current;
            std::erase_if(prior, [](const auto& table) { return table.first == "daymark_personal_details"; });
            if (sourceTables != prior) throw std::runtime_error("The backup schema is incompatible with this workspace");
        }
    }
    // The staged database was validated and is private to this call. All live
    // rows change inside one transaction, guarded by the caller's revision.
    void replaceFrom(const std::filesystem::path& file, CalendarWorkspaceRevision confirmed) {
        execute("ATTACH DATABASE ? AS daymark_restore", {utf8Path(file)});
        try {
            transact([&] {
                if (revision() != confirmed) throw std::runtime_error("Calendar changed; review it before restoring");
                static constexpr std::array tables{"event_tags", "events", "daymark_event_badges", "daymark_hidden_items", "daymark_personal_details",
                    "daymark_local_calendars", "daymark_reminder_sources", "daymark_set_calendars", "daymark_set_tasks",
                    "daymark_sets", "daymark_set_active", "daymark_view_preferences", "daymark_creation_preferences"};
                for (const auto* table : tables) {
                    const auto sql = std::string("DELETE FROM main.") + table;
                    if (sqlite3_exec(db_.get(), sql.c_str(), nullptr, nullptr, nullptr) != SQLITE_OK)
                        throw std::runtime_error("Cannot replace calendar data");
                }
                static constexpr std::array insertion{"events", "event_tags", "daymark_local_calendars", "daymark_view_preferences",
                    "daymark_creation_preferences", "daymark_reminder_sources", "daymark_sets", "daymark_set_calendars",
                    "daymark_set_tasks", "daymark_set_active", "daymark_hidden_items", "daymark_event_badges", "daymark_personal_details"};
                for (const auto* table : insertion) {
                    const auto sql = std::string("INSERT INTO main.") + table + " SELECT * FROM daymark_restore." + table;
                    if (sqlite3_exec(db_.get(), sql.c_str(), nullptr, nullptr, nullptr) != SQLITE_OK)
                        throw std::runtime_error("Cannot restore calendar data");
                }
            });
        } catch (...) { (void)sqlite3_exec(db_.get(), "DETACH DATABASE daymark_restore", nullptr, nullptr, nullptr); throw; }
        (void)sqlite3_exec(db_.get(), "DETACH DATABASE daymark_restore", nullptr, nullptr, nullptr);
    }
    // Restrict mutations to the named local calendar. Dependent defaults and
    // task-list labels share the transaction; other calendar data is untouched.
    void rename(const std::string& id, const std::string& name) {
        transact([&] {
            execute("UPDATE daymark_local_calendars SET name=? WHERE id=?", {name, id});
            if (sqlite3_changes(db_.get()) != 1) throw std::runtime_error("Calendar is no longer available");
            execute("UPDATE daymark_set_tasks SET name=? WHERE account_id='' AND list_id=?", {name, id});
            execute("UPDATE daymark_creation_preferences SET default_task_name=? WHERE default_task_account='' AND default_task_list=?", {name, id});
        });
    }
    // Lock the write transaction before comparing the complete item snapshot.
    // Any concurrent addition or edit invalidates the user's confirmation.
    void erase(const std::string& id, const std::vector<std::pair<std::string, std::uint64_t>>& expected) {
        transact([&] {
            sqlite3_stmt* raw = nullptr;
            if (sqlite3_prepare_v2(db_.get(), "SELECT id,revision FROM events WHERE calendar_id=? ORDER BY id", -1, &raw, nullptr) != SQLITE_OK)
                throw std::runtime_error("Cannot inspect calendar items");
            std::unique_ptr<sqlite3_stmt, decltype(&sqlite3_finalize)> row(raw, sqlite3_finalize);
            if (sqlite3_bind_text(row.get(), 1, id.c_str(), -1, SQLITE_TRANSIENT) != SQLITE_OK)
                throw std::runtime_error("Cannot inspect calendar items");
            std::vector<std::pair<std::string, std::uint64_t>> actual;
            int step;
            while ((step = sqlite3_step(row.get())) == SQLITE_ROW) {
                const auto* value = sqlite3_column_text(row.get(), 0);
                const auto revision = sqlite3_column_int64(row.get(), 1);
                if (!value || revision <= 0 || actual.size() >= 10000)
                    throw std::runtime_error("Invalid calendar item snapshot");
                actual.emplace_back(reinterpret_cast<const char*>(value), static_cast<std::uint64_t>(revision));
            }
            if (step != SQLITE_DONE) throw std::runtime_error("Cannot inspect calendar items");
            row.reset();
            auto confirmed = expected;
            std::ranges::sort(confirmed);
            if (actual != confirmed) throw std::runtime_error("Calendar items changed; review them before deleting");
            execute("DELETE FROM events WHERE calendar_id=?", {id});
            execute("DELETE FROM daymark_local_calendars WHERE id=?", {id});
            if (sqlite3_changes(db_.get()) != 1) throw std::runtime_error("Calendar is no longer available");
            execute("DELETE FROM daymark_set_calendars WHERE calendar_id=?", {id});
            execute("DELETE FROM daymark_set_tasks WHERE account_id='' AND list_id=?", {id});
            execute("UPDATE daymark_sets SET default_calendar='' WHERE default_calendar=?", {id});
            execute("UPDATE daymark_sets SET default_task_account='',default_task_list='' WHERE default_task_account='' AND default_task_list=?", {id});
            execute("UPDATE daymark_creation_preferences SET default_calendar_id='' WHERE default_calendar_id=?", {id});
            execute("UPDATE daymark_creation_preferences SET default_task_account='',default_task_list='',default_task_name='' WHERE default_task_account='' AND default_task_list=?", {id});
        });
    }
private:
    // SQL statements are static at call sites; values are always bound.
    void execute(const char* sql, const std::vector<std::string>& values) {
        sqlite3_stmt* raw = nullptr;
        if (sqlite3_prepare_v2(db_.get(), sql, -1, &raw, nullptr) != SQLITE_OK)
            throw std::runtime_error("Cannot update calendar metadata");
        std::unique_ptr<sqlite3_stmt, decltype(&sqlite3_finalize)> statement(raw, sqlite3_finalize);
        for (std::size_t i = 0; i < values.size(); ++i)
            if (sqlite3_bind_text(statement.get(), static_cast<int>(i + 1), values[i].c_str(), -1, SQLITE_TRANSIENT) != SQLITE_OK)
                throw std::runtime_error("Cannot update calendar metadata");
        if (sqlite3_step(statement.get()) != SQLITE_DONE)
            throw std::runtime_error("Cannot update calendar metadata");
    }
    // The catalog is owned by the workspace thread; no callback escapes the
    // transaction. Failure leaves both calendar contents and metadata intact.
    template<class Action> void transact(Action action) {
        if (sqlite3_exec(db_.get(), "BEGIN IMMEDIATE", nullptr, nullptr, nullptr) != SQLITE_OK)
            throw std::runtime_error("Cannot begin calendar transaction");
        try {
            action();
            if (sqlite3_exec(db_.get(), "COMMIT", nullptr, nullptr, nullptr) != SQLITE_OK)
                throw std::runtime_error("Cannot commit calendar transaction");
        } catch (...) { (void)sqlite3_exec(db_.get(), "ROLLBACK", nullptr, nullptr, nullptr); throw; }
    }
    // Migration preserves the previous sequence-based color for old rows.
    void ensureCalendarColorColumn() {
        sqlite3_stmt* raw = nullptr;
        if (sqlite3_prepare_v2(db_.get(), "PRAGMA table_info(daymark_local_calendars)", -1, &raw, nullptr) != SQLITE_OK)
            throw std::runtime_error("Cannot inspect local calendar metadata");
        std::unique_ptr<sqlite3_stmt, decltype(&sqlite3_finalize)> statement(raw, &sqlite3_finalize);
        bool found = false;
        for (;;) {
            const auto step = sqlite3_step(statement.get());
            if (step == SQLITE_DONE) break;
            if (step != SQLITE_ROW) throw std::runtime_error("Cannot inspect local calendar metadata");
            const auto* name = sqlite3_column_text(statement.get(), 1);
            if (name && std::string_view(reinterpret_cast<const char*>(name)) == "color") found = true;
        }
        statement.reset();
        if (!found && sqlite3_exec(db_.get(), "ALTER TABLE daymark_local_calendars ADD COLUMN color INTEGER NOT NULL DEFAULT -1", nullptr, nullptr, nullptr) != SQLITE_OK)
            throw std::runtime_error("Cannot migrate local calendar colors");
    }
    // The SQL is fixed at the call site; no user-controlled identifier is interpolated.
    void addPreferenceColumn(std::string_view name, const char* sql, bool creation = false) {
        sqlite3_stmt* raw = nullptr;
        const char* pragma = creation ? "PRAGMA table_info(daymark_creation_preferences)" : "PRAGMA table_info(daymark_view_preferences)";
        if (sqlite3_prepare_v2(db_.get(), pragma, -1, &raw, nullptr) != SQLITE_OK)
            throw std::runtime_error("Cannot inspect calendar view preferences");
        std::unique_ptr<sqlite3_stmt, decltype(&sqlite3_finalize)> statement(raw, &sqlite3_finalize);
        bool found = false; int step = SQLITE_ROW;
        while ((step = sqlite3_step(statement.get())) == SQLITE_ROW) {
            const auto text = sqlite3_column_text(statement.get(), 1);
            if (text && name == reinterpret_cast<const char*>(text)) found = true;
        }
        if (step != SQLITE_DONE) throw std::runtime_error("Cannot inspect calendar view preferences");
        statement.reset();
        if (!found && sqlite3_exec(db_.get(), sql, nullptr, nullptr, nullptr) != SQLITE_OK)
            throw std::runtime_error("Cannot migrate calendar view preferences");
    }
    // Set-table migrations use only fixed SQL supplied at the call site.
    void addSetColumn(std::string_view name, const char* sql, bool active = false) {
        sqlite3_stmt* raw = nullptr;
        if (sqlite3_prepare_v2(db_.get(), active ? "PRAGMA table_info(daymark_set_active)" : "PRAGMA table_info(daymark_sets)", -1, &raw, nullptr) != SQLITE_OK)
            throw std::runtime_error("Cannot inspect calendar-set metadata");
        std::unique_ptr<sqlite3_stmt, decltype(&sqlite3_finalize)> statement(raw, &sqlite3_finalize);
        bool found = false; int step;
        while ((step = sqlite3_step(statement.get())) == SQLITE_ROW) {
            const auto value = sqlite3_column_text(statement.get(), 1);
            if (value && name == reinterpret_cast<const char*>(value)) found = true;
        }
        if (step != SQLITE_DONE) throw std::runtime_error("Cannot inspect calendar-set metadata");
        statement.reset();
        if (!found && sqlite3_exec(db_.get(), sql, nullptr, nullptr, nullptr) != SQLITE_OK)
            throw std::runtime_error("Cannot migrate calendar-set metadata");
    }
    std::shared_ptr<sqlite3> db_;
};

CalendarWorkspace::CalendarWorkspace(std::string owner)
    : owner_(checked(std::move(owner))), store_(new iiCalendarIntegration::Store(iiCalendarIntegration::Store::inMemory())) {}
CalendarWorkspace::CalendarWorkspace(std::string owner, const std::filesystem::path& file)
    : owner_(checked(std::move(owner))), store_(std::make_unique<iiCalendarIntegration::Store>(openWorkspaceDatabase(file))),
      catalog_(std::make_unique<WorkspaceCatalog>(file)) {
    calendars_ = catalog_->load();
    viewPreferences_ = catalog_->loadViewPreferences();
    creationPreferences_ = catalog_->loadCreationPreferences();
    calendarSets_ = catalog_->loadCalendarSets();
    hiddenItems_ = catalog_->loadHiddenItems();
    eventBadges_ = catalog_->loadEventBadges();
    personalDetails_ = catalog_->loadPersonalDetails();
    iiCalendarIntegration::EventQuery query; query.limit = 10000;
    for (const auto& event : store_->query(query)) {
        if (std::none_of(calendars_.begin(), calendars_.end(), [&](const auto& calendar) { return calendar.id == event.calendarId; }) ||
            !localEventIds_.insert(event.id).second)
            throw std::runtime_error("Invalid local calendar event index");
    }
    query.offset = 10000; query.limit = 1;
    if (!store_->query(query).empty()) throw std::runtime_error("Local calendar event limit exceeded");
    catalogVersion_ = catalog_->dataVersion();
}
CalendarWorkspace::~CalendarWorkspace() = default;
void CalendarWorkspace::backupTo(const std::filesystem::path& file) const {
    if (!catalog_) throw std::runtime_error("Backups require a durable Daymark workspace");
    catalog_->backupTo(file);
}
CalendarWorkspaceRevision CalendarWorkspace::backupRestoreRevision() const {
    if (!catalog_) throw std::runtime_error("Restore requires a durable Daymark workspace");
    return catalog_->revision();
}
void CalendarWorkspace::restoreFrom(const std::filesystem::path& file, CalendarWorkspaceRevision confirmed) {
    if (!catalog_) throw std::runtime_error("Restore requires a durable Daymark workspace");
    if (file.empty() || !file.is_absolute()) throw std::invalid_argument("Choose an absolute backup file path");
    // Never modify the selected backup. An owner-only SQLite snapshot in the
    // workspace directory isolates validation from later changes to that file.
    ScratchDatabase scratch{createPrivateScratch(catalog_->databaseFile().parent_path(), ".daymark-restore-")};
    {
        auto source = openBackupDatabase(file, SQLITE_OPEN_READONLY);
        auto destination = openBackupDatabase(scratch.path, SQLITE_OPEN_READWRITE);
        copyDatabase(destination.get(), source.get());
        useSingleFileJournal(destination.get());
    }
    catalog_->validateBackup(scratch.path);
    std::vector<LocalCalendar> nextCalendars;
    CalendarViewPreferences nextView;
    CalendarCreationPreferences nextCreation;
    CalendarSetState nextSets;
    CalendarHiddenItems nextHidden;
    CalendarEventBadges nextBadges;
    CalendarPersonalDetailsMap nextPersonal;
    std::set<std::string, std::less<>> nextIds;
    {
        // The ordinary workspace reader validates every catalog and event
        // payload before the live transaction can begin.
        CalendarWorkspace staging(owner_, scratch.path);
        nextCalendars = staging.calendars(); nextView = staging.viewPreferences();
        nextCreation = staging.creationPreferences(); nextSets = staging.calendarSets();
        nextHidden = staging.hiddenItems(); nextBadges = staging.eventBadges(); nextPersonal = staging.personalDetails();
        for (const auto& calendar : nextCalendars)
            if (externalCalendar(calendar.id)) throw std::runtime_error("A backup calendar conflicts with a connected calendar");
        for (const auto& event : staging.allEvents()) {
            if (externalEventIds_.contains(event.id) || !nextIds.insert(event.id).second)
                throw std::runtime_error("A backup item conflicts with a connected item");
        }
    }
    catalog_->replaceFrom(scratch.path, confirmed);
    // All copies were allocated before commit. A later external commit is
    // detected by the next data-version poll against the confirmed generation.
    calendars_.swap(nextCalendars); std::swap(viewPreferences_, nextView);
    std::swap(creationPreferences_, nextCreation); std::swap(calendarSets_, nextSets);
    hiddenItems_.swap(nextHidden); eventBadges_.swap(nextBadges); personalDetails_.swap(nextPersonal); localEventIds_.swap(nextIds);
    nextCalendar_ = 1; nextEvent_ = 1; catalogVersion_ = confirmed.externalGeneration;
}
bool CalendarWorkspace::refreshFromDisk() {
    if (!catalog_) return false;
    const auto version = catalog_->dataVersion();
    if (version == catalogVersion_) return false;

    // Prepare a complete replacement before publishing any observable state.
    // Reject a concurrent commit and retry on the next tick rather than mixing
    // catalog and event snapshots from different transactions.
    auto calendars = catalog_->load();
    auto view = catalog_->loadViewPreferences();
    auto creation = catalog_->loadCreationPreferences();
    auto sets = catalog_->loadCalendarSets();
    auto hidden = catalog_->loadHiddenItems();
    auto badges = catalog_->loadEventBadges();
    auto personal = catalog_->loadPersonalDetails();
    iiCalendarIntegration::EventQuery query; query.limit = 10000;
    std::set<std::string, std::less<>> ids;
    for (const auto& event : store_->query(query)) {
        if (std::ranges::none_of(calendars, [&](const auto& item) { return item.id == event.calendarId; }) ||
            externalEventIds_.contains(event.id) || !ids.insert(event.id).second)
            throw std::runtime_error("Invalid refreshed calendar event index");
    }
    query.offset = 10000; query.limit = 1;
    if (!store_->query(query).empty()) throw std::runtime_error("Local calendar event limit exceeded");
    if (catalog_->dataVersion() != version) throw std::runtime_error("Calendar changed during refresh");
    calendars_ = std::move(calendars);
    viewPreferences_ = std::move(view);
    creationPreferences_ = std::move(creation);
    calendarSets_ = std::move(sets);
    hiddenItems_ = std::move(hidden);
    eventBadges_ = std::move(badges);
    personalDetails_ = std::move(personal);
    localEventIds_ = std::move(ids);
    catalogVersion_ = version;
    return true;
}

std::optional<std::string> CalendarWorkspace::reminderSource(const std::string& calendarSource) const {
    optionalText(calendarSource, 1024, false);
    if (calendarSource.empty()) throw std::invalid_argument("Calendar source is required");
    if (catalog_) return catalog_->reminderSource(calendarSource);
    const auto found = reminderSources_.find(calendarSource);
    return found == reminderSources_.end() ? std::nullopt : std::optional(found->second);
}
std::set<std::string, std::less<>> CalendarWorkspace::systemGoogleSources() const {
    return catalog_ ? catalog_->systemGoogleSources() : systemGoogleSources_;
}
void CalendarWorkspace::setSystemGoogleSource(const std::string& sourceId, bool selected) {
    optionalText(sourceId, 1024, false);
    if (sourceId.empty()) throw std::invalid_argument("Calendar source is required");
    const auto current = systemGoogleSources();
    if (selected && !current.contains(sourceId) && current.size() >= 1000)
        throw std::runtime_error("Too many system calendar sources");
    if (catalog_) catalog_->setSystemGoogleSource(sourceId, selected);
    if (selected) systemGoogleSources_.insert(sourceId); else systemGoogleSources_.erase(sourceId);
}
void CalendarWorkspace::setReminderSource(const std::string& calendarSource, const std::string& reminderSource) {
    optionalText(calendarSource, 1024, false); optionalText(reminderSource, 1024, false);
    if (calendarSource.empty()) throw std::invalid_argument("Calendar source is required");
    if (catalog_) catalog_->setReminderSource(calendarSource, reminderSource);
    if (reminderSource.empty()) reminderSources_.erase(calendarSource); else reminderSources_[calendarSource] = reminderSource;
}

void CalendarWorkspace::setViewPreferences(const CalendarViewPreferences& preferences) {
    validateCalendarViewPreferences(preferences);
    optionalText(preferences.displayTimeZone, 256, false);
    if (!preferences.displayTimeZone.empty()) (void)iiCalendarIntegration::TimeZone(preferences.displayTimeZone);
    optionalText(preferences.additionalTimeZone, 256, false);
    if (!preferences.additionalTimeZone.empty()) (void)iiCalendarIntegration::TimeZone(preferences.additionalTimeZone);
    for (const auto& id : preferences.favoriteTimeZones) { optionalText(id, 256, false); (void)iiCalendarIntegration::TimeZone(id); }
    if (catalog_) catalog_->saveViewPreferences(preferences);
    viewPreferences_ = preferences;
}

void CalendarWorkspace::setCreationPreferences(const CalendarCreationPreferences& preferences) {
    validateCalendarCreationPreferences(preferences);
    optionalText(preferences.defaultCalendarId, 1024, false);
    optionalText(preferences.defaultTaskAccountId, 1024, false);
    optionalText(preferences.defaultTaskListId, 1024, false);
    optionalText(preferences.defaultTaskListName, 1024, false);
    if (catalog_) catalog_->saveCreationPreferences(preferences);
    creationPreferences_ = preferences;
}

void CalendarWorkspace::setCalendarSets(const CalendarSetState& state) {
    validateCalendarSets(state);
    if (catalog_) catalog_->saveCalendarSets(state);
    calendarSets_ = state;
}

// Allocate the replacement set before storage changes, then publish it only
// after the single-row write succeeds. The workspace owns all identities.
void CalendarWorkspace::commitHiddenItem(CalendarHiddenItem item, bool hidden) {
    validateHiddenItem(item);
    if (hidden == hiddenItems_.contains(item)) return;
    if (hidden && hiddenItems_.size() >= 100000) throw std::invalid_argument("Too many hidden items");
    auto next = hiddenItems_;
    if (hidden) next.insert(item); else next.erase(item);
    if (catalog_) catalog_->saveHiddenItem(item, hidden);
    hiddenItems_.swap(next);
}

bool CalendarWorkspace::isEventHidden(const std::string& id, const std::string& occurrence) const {
    const auto canonical = occurrence.empty() ? std::string() : iiCalendarIntegration::Instant::parse(occurrence).toString();
    return hiddenItems_.contains(calendarHiddenEvent(id, canonical));
}
bool CalendarWorkspace::isConnectedTaskHidden(const std::string& account, const std::string& list, const std::string& id) const {
    return hiddenItems_.contains(calendarHiddenTask(account, list, id));
}
void CalendarWorkspace::setEventHidden(const std::string& id, const std::string& occurrence, bool hidden) {
    const auto source = event(id);
    if (!source || !source->range()) throw std::invalid_argument("Unknown calendar item");
    auto canonical = eventOccurrenceKey(*source, occurrence, false);
    // A stale local record can be removed after the source changes; creating a
    // record always requires a currently present occurrence.
    if (hidden || !hiddenItems_.contains(calendarHiddenEvent(id, canonical)))
        (void)eventOccurrenceKey(*source, occurrence, true);
    commitHiddenItem(calendarHiddenEvent(id, std::move(canonical)), hidden);
}
void CalendarWorkspace::setConnectedTaskHidden(const std::string& account, const std::string& list, const std::string& id, bool hidden) {
    commitHiddenItem(calendarHiddenTask(account, list, id), hidden);
}

CalendarPersonalDetails CalendarWorkspace::personalDetails(const CalendarHiddenItem& item) const {
    validateHiddenItem(item);
    const auto found = personalDetails_.find(item);
    return found == personalDetails_.end() ? CalendarPersonalDetails{} : found->second;
}
void CalendarWorkspace::setPersonalDetails(const CalendarHiddenItem& item, const CalendarPersonalDetails& details) {
    validateHiddenItem(item); validatePersonalDetails(details);
    if (item.kind == CalendarHiddenItem::Kind::Event && !externalEventIds_.contains(item.itemId))
        throw std::invalid_argument("A connected calendar item is required");
    const auto found = personalDetails_.find(item);
    if (found != personalDetails_.end() && found->second == details) return;
    if (details == CalendarPersonalDetails{} && found == personalDetails_.end()) return;
    if (found == personalDetails_.end() && personalDetails_.size() >= 100000) throw std::invalid_argument("Too many personal items");
    auto next = personalDetails_;
    if (details == CalendarPersonalDetails{}) next.erase(item); else next.insert_or_assign(item, details);
    if (catalog_) catalog_->savePersonalDetails(item, details);
    personalDetails_.swap(next);
}

std::string CalendarWorkspace::eventBadge(const std::string& id, const std::string& occurrence) const {
    const auto canonical = occurrence.empty() ? std::string() : iiCalendarIntegration::Instant::parse(occurrence).toString();
    const auto found = eventBadges_.find({id, canonical});
    return found == eventBadges_.end() ? std::string() : found->second;
}
void CalendarWorkspace::setEventBadge(const std::string& id, const std::string& occurrence, const std::string& badge) {
    validateEventBadge(badge);
    const auto source = event(id);
    if (!source || source->kind != iiCalendarIntegration::EventKind::Event || !source->range())
        throw std::invalid_argument("An event is required for a badge");
    CalendarEventBadgeKey key{id, eventOccurrenceKey(*source, occurrence, false)};
    validateHiddenItem(calendarHiddenEvent(key.first, key.second));
    const auto existing = eventBadges_.find(key);
    if (badge.empty() && existing == eventBadges_.end()) return;
    if (existing != eventBadges_.end() && existing->second == badge) return;
    if (!badge.empty() || existing == eventBadges_.end()) (void)eventOccurrenceKey(*source, occurrence, true);
    if (!badge.empty() && existing == eventBadges_.end() && eventBadges_.size() >= 100000)
        throw std::invalid_argument("Too many event badges");
    auto next = eventBadges_;
    if (badge.empty()) next.erase(key); else next.insert_or_assign(key, badge);
    if (catalog_) catalog_->saveEventBadge(key, badge);
    eventBadges_.swap(next);
}

void CalendarWorkspace::resetPreferences() {
    if (catalog_) catalog_->resetPreferences();
    viewPreferences_ = {};
    creationPreferences_ = {};
    for (auto& set : calendarSets_.sets) set.timeRule.enabled = false;
    calendarSets_.activeId.clear();
    calendarSets_.automaticSetId.clear(); calendarSets_.automaticRestoreId.clear();
    calendarSets_.automaticWindow.clear(); calendarSets_.suppressedWindow.clear();
}

std::filesystem::path localCalendarWorkspacePath(const std::function<std::string(const char*)>& environment) {
    if (!environment) throw std::invalid_argument("Application data location is unavailable");
#ifdef _WIN32
    const auto base = environment("LOCALAPPDATA");
    auto directory = std::filesystem::path(base) / "Daymark" / "LocalData";
#elif defined(__APPLE__)
    const auto base = environment("HOME");
    auto directory = std::filesystem::path(base) / "Library" / "Application Support" / "Daymark" / "LocalData";
#else
    auto base = environment("XDG_DATA_HOME");
    if (base.empty()) {
        const auto home = environment("HOME");
        if (home.empty()) throw std::runtime_error("Application data location is unavailable");
        base = (std::filesystem::path(home) / ".local" / "share").string();
    }
    auto directory = std::filesystem::path(base) / "Daymark" / "LocalData";
#endif
    if (base.empty() || !directory.is_absolute()) throw std::runtime_error("Application data location is unavailable");
    return directory / "workspace.sqlite";
}
std::shared_ptr<CalendarWorkspace> openPersistentCalendarWorkspace(std::string owner) {
#ifdef _WIN32
    // The Windows environment is UTF-16; avoid lossy narrow-code-page paths.
    const auto base = _wgetenv(L"LOCALAPPDATA");
    if (!base || !*base || !std::filesystem::path(base).is_absolute())
        throw std::runtime_error("Application data location is unavailable");
    const auto file = std::filesystem::path(base) / L"Daymark" / L"LocalData" / L"workspace.sqlite";
#else
    const auto file = localCalendarWorkspacePath([](const char* key) {
        const auto value = std::getenv(key); return value ? std::string(value) : std::string();
    });
#endif
    const auto directory = file.parent_path();
    std::error_code error;
    (void)std::filesystem::create_directories(directory, error);
    if (error || std::filesystem::is_symlink(std::filesystem::symlink_status(directory, error)) || error)
        throw std::runtime_error("Cannot prepare the private calendar data directory");
#ifndef _WIN32
    std::filesystem::permissions(directory, std::filesystem::perms::owner_all, std::filesystem::perm_options::replace, error);
    if (error) throw std::runtime_error("Cannot protect the calendar data directory");
#endif
    return std::make_shared<CalendarWorkspace>(std::move(owner), file);
}
LocalCalendar CalendarWorkspace::createCalendar(std::string name,int color){
    name=checked(std::move(name));
    if(color < automaticCalendarColor || color >= static_cast<int>(calendarColorOptions.size())) throw std::invalid_argument("Invalid calendar color");
    if(calendars_.size()>=1000)throw std::length_error("Calendar limit reached");
    if(std::any_of(calendars_.begin(),calendars_.end(),[&](const auto& c){return c.name==name;}))throw std::invalid_argument("Calendar name already exists");
    auto candidate = nextCalendar_;
    while (candidate != (std::numeric_limits<unsigned long long>::max)() &&
           (externalCalendar("calendar-" + std::to_string(candidate)) || std::ranges::any_of(calendars_, [&](const auto& item) {
                return item.id == "calendar-" + std::to_string(candidate);
           }))) ++candidate;
    if(candidate==(std::numeric_limits<unsigned long long>::max)())throw std::length_error("Calendar limit reached");
    LocalCalendar calendar{"calendar-"+std::to_string(candidate),std::move(name),{},false,color};
    auto result = calendar;
    calendars_.reserve(calendars_.size() + 1);
    if (catalog_) catalog_->insert(calendar);
    calendars_.push_back(std::move(calendar));nextCalendar_ = candidate + 1;return result;
}
LocalCalendar CalendarWorkspace::renameCalendar(const std::string& id, std::string name) {
    (void)refreshFromDisk();
    name = checked(std::move(name));
    auto nextCalendars = calendars_;
    auto found = std::ranges::find_if(nextCalendars, [&](const auto& item) { return item.id == id; });
    if (found == nextCalendars.end()) throw std::invalid_argument("Only Daymark calendars can be renamed");
    if (std::ranges::any_of(nextCalendars, [&](const auto& item) { return item.id != id && item.name == name; }))
        throw std::invalid_argument("Calendar name already exists");
    found->name = name;
    auto result = *found;
    auto nextSets = calendarSets_;
    for (auto& set : nextSets.sets)
        for (auto& list : set.taskLists)
            if (list.accountId.empty() && list.listId == id) list.name = name;
    auto nextCreation = creationPreferences_;
    if (nextCreation.defaultTaskAccountId.empty() && nextCreation.defaultTaskListId == id)
        nextCreation.defaultTaskListName = name;
    if (catalog_) catalog_->rename(id, name);
    calendars_.swap(nextCalendars);
    std::swap(calendarSets_, nextSets);
    std::swap(creationPreferences_, nextCreation);
    return result;
}
void CalendarWorkspace::deleteCalendar(const std::string& id,
        const std::vector<std::pair<std::string, std::uint64_t>>& confirmedItems) {
    (void)refreshFromDisk();
    if (std::ranges::none_of(calendars_, [&](const auto& item) { return item.id == id; }))
        throw std::invalid_argument("Only Daymark calendars can be deleted");
    auto current = events(id);
    std::vector<std::pair<std::string, std::uint64_t>> actual;
    for (const auto& item : current) actual.emplace_back(item.id, item.revision);
    auto confirmed = confirmedItems;
    std::ranges::sort(actual); std::ranges::sort(confirmed);
    if (actual != confirmed) throw std::runtime_error("Calendar items changed; review them before deleting");
    // An in-memory Store has no shared catalog connection for atomic bulk
    // deletion. Refuse nonempty deletion instead of risking partial loss.
    if (!catalog_ && !actual.empty()) throw std::runtime_error("Nonempty calendar deletion requires durable storage");
    auto nextCalendars = calendars_;
    std::erase_if(nextCalendars, [&](const auto& item) { return item.id == id; });
    auto nextSets = calendarSets_;
    for (auto& set : nextSets.sets) {
        std::erase(set.calendarIds, id);
        std::erase_if(set.taskLists, [&](const auto& item) { return item.accountId.empty() && item.listId == id; });
        if (set.defaultCalendarId == id) set.defaultCalendarId.clear();
        if (set.defaultTaskAccountId.empty() && set.defaultTaskListId == id) set.defaultTaskListId.clear();
    }
    auto nextCreation = creationPreferences_;
    if (nextCreation.defaultCalendarId == id) nextCreation.defaultCalendarId.clear();
    if (nextCreation.defaultTaskAccountId.empty() && nextCreation.defaultTaskListId == id) {
        nextCreation.defaultTaskListId.clear(); nextCreation.defaultTaskListName.clear();
    }
    auto nextIds = localEventIds_;
    auto nextHidden = hiddenItems_;
    auto nextBadges = eventBadges_;
    for (const auto& [itemId, revision] : actual) {
        (void)revision;
        nextIds.erase(itemId);
        std::erase_if(nextHidden, [&](const auto& item) { return item.kind == CalendarHiddenItem::Kind::Event && item.itemId == itemId; });
        std::erase_if(nextBadges, [&](const auto& item) { return item.first.first == itemId; });
    }
    if (catalog_) catalog_->erase(id, confirmed);
    calendars_.swap(nextCalendars);
    std::swap(calendarSets_, nextSets);
    std::swap(creationPreferences_, nextCreation);
    localEventIds_.swap(nextIds); hiddenItems_.swap(nextHidden); eventBadges_.swap(nextBadges);
}
iiCalendarIntegration::Event CalendarWorkspace::createEvent(const std::string& id,std::string title,const std::string& start,const std::string& end){
    CalendarEventDraft draft;draft.calendarId=id;draft.title=std::move(title);draft.start=start;draft.end=end;
    return createEvent(draft);
}
iiCalendarIntegration::Event CalendarWorkspace::applyDraft(iiCalendarIntegration::Event event,const CalendarEventDraft& draft)const{
    if(std::none_of(calendars_.begin(),calendars_.end(),[&](const auto& c){return c.id==draft.calendarId;}) && !externalCalendar(draft.calendarId))
        throw std::invalid_argument("Unknown calendar");
    // Progress belongs to a task. Require an explicit reset/reopen before a
    // type conversion so the editor never hides a still-recorded percentage.
    if (!draft.task && event.kind == iiCalendarIntegration::EventKind::Task && event.percentComplete != 0)
        throw std::invalid_argument("Reopen completed tasks and set progress to 0 before converting to an event");
    if (!draft.task && event.kind == iiCalendarIntegration::EventKind::Task && event.due)
        throw std::invalid_argument("Clear the task deadline before converting it to an event");
    event.calendarId=draft.calendarId;event.title=checked(draft.title);
    event.location.name=optionalText(draft.location,1024,false);event.description=optionalText(draft.notes,8192,true);
    event.kind=draft.task?iiCalendarIntegration::EventKind::Task:iiCalendarIntegration::EventKind::Event;event.busy=draft.busy;
    if (!draft.task && event.status == iiCalendarIntegration::EventStatus::Completed) {
        event.status = iiCalendarIntegration::EventStatus::Confirmed;
        event.percentComplete = 0;
        event.completed.reset();
    }
    const iiCalendarIntegration::TimeZone zone(draft.zone);
    if (draft.deadline) {
        if (!draft.task) throw std::invalid_argument("Only tasks can have a deadline");
        if (draft.deadline->size() > 128) throw std::invalid_argument("Invalid task deadline");
        event.due = draft.deadline->empty() ? std::nullopt : std::optional(calendarParseTime(*draft.deadline, zone));
    }
    if(draft.allDay){
        const auto from=iiCalendarIntegration::Date::parse(draft.start),to=iiCalendarIntegration::Date::parse(draft.end);
        if(to<=from)throw std::invalid_argument("End date must be exclusive and after start");
        event.schedule=iiCalendarIntegration::AllDaySchedule{from,to,zone.id()};
    }else{
        const auto from=calendarParseTime(draft.start,zone),to=calendarParseTime(draft.end,zone);
        if(to<=from)throw std::invalid_argument("End must be after start");
        event.schedule=iiCalendarIntegration::TimedSchedule{{from,to},zone.id()};
    }
    applyMetadata(event, draft);
    return event;
}
iiCalendarIntegration::Event CalendarWorkspace::createEvent(const CalendarEventDraft& draft){
    if (externalCalendar(draft.calendarId)) throw std::invalid_argument("External calendar requires provider creation");
    auto candidate = nextEvent_;
    while (candidate <= 10000 && (externalEventIds_.contains("event-" + std::to_string(candidate)) ||
                                   localEventIds_.contains("event-" + std::to_string(candidate)))) ++candidate;
    if (candidate > 10000) throw std::length_error("Event limit reached");
    iiCalendarIntegration::Event event;event.id="event-"+std::to_string(candidate);event.ownerId=owner_;
    event = applyDraft(std::move(event), draft);
    // Allocate the index entry before committing so it always reflects the store.
    const auto [entry, inserted] = localEventIds_.insert(event.id);
    if (!inserted) throw std::logic_error("Duplicate local event identifier");
    try {
        auto saved = store_->put(std::move(event), 0);
        nextEvent_ = candidate + 1;
        return saved;
    } catch (...) {
        localEventIds_.erase(entry);
        throw;
    }
}
std::vector<iiCalendarIntegration::Event> CalendarWorkspace::importEvents(
        const std::string& calendarId, std::vector<iiCalendarIntegration::Event> incoming) {
    (void)refreshFromDisk();
    if (std::ranges::none_of(calendars_, [&](const auto& calendar) { return calendar.id == calendarId; }))
        throw std::invalid_argument("Choose a Daymark calendar as the import destination");
    if (incoming.size() > 10000 || incoming.size() > 10000 - localEventIds_.size())
        throw std::length_error("Import would exceed the item limit");
    std::set<std::string, std::less<>> uids;
    for (const auto& event : events(calendarId)) {
        const auto uid = event.properties.find("ics.uid");
        uids.insert(uid == event.properties.end() ? event.id : uid->second);
    }
    auto nextIds = localEventIds_; auto candidate = nextEvent_;
    std::vector<iiCalendarIntegration::EventWrite> writes; writes.reserve(incoming.size());
    for (auto& event : incoming) {
        const auto uid = event.properties.find("ics.uid");
        if (uid == event.properties.end() || uid->second.empty() || !uids.insert(uid->second).second)
            throw std::invalid_argument("This calendar already contains an imported UID");
        while (candidate <= 10000 && (externalEventIds_.contains("event-" + std::to_string(candidate)) ||
                                       nextIds.contains("event-" + std::to_string(candidate)))) ++candidate;
        if (candidate > 10000) throw std::length_error("Event limit reached");
        event.id = "event-" + std::to_string(candidate++); event.calendarId = calendarId;
        event.ownerId = owner_; event.revision = 0;
        event.validate(iiCalendarIntegration::CalendarRegistry{});
        nextIds.insert(event.id); writes.push_back({std::move(event), 0});
    }
    if (writes.empty()) return {};
    auto saved = store_->putBatch(std::move(writes));
    localEventIds_.swap(nextIds); nextEvent_ = candidate;
    return saved;
}
void CalendarWorkspace::commitIcsUids(const std::vector<iiCalendarIntegration::Event>& expected,
                                      const std::vector<iiCalendarIntegration::Event>& prepared) {
    if(expected.size()!=prepared.size())throw std::invalid_argument("Invalid export identity snapshot");
    std::vector<iiCalendarIntegration::EventWrite> writes;
    for(std::size_t i=0;i<expected.size();++i) {
        const auto& before=expected[i];const auto& after=prepared[i];
        if(!localEventIds_.contains(before.id) || externalCalendar(before.calendarId))throw std::invalid_argument("Only Daymark items can be exported");
        auto comparison=after;const auto newUid=comparison.properties.find("ics.uid");
        if(newUid==comparison.properties.end() || newUid->second.empty() || newUid->second.size()>4096)
            throw std::invalid_argument("Invalid export UID");
        if(!before.properties.contains("ics.uid"))comparison.properties.erase("ics.uid");
        if(comparison!=before)throw std::invalid_argument("Export would change item data");
        if(!before.properties.contains("ics.uid"))writes.push_back({after,before.revision});
    }
    if(!writes.empty())(void)store_->putBatch(std::move(writes));
}
iiCalendarIntegration::Event CalendarWorkspace::prepareExternal(const CalendarEventDraft& draft) const {
    if (!externalCalendar(draft.calendarId)) throw std::invalid_argument("An external calendar is required");
    if (draft.priority || draft.progress || draft.tags || draft.url || draft.deadline || draft.repeatInterval || draft.repeatCount)
        throw std::invalid_argument("Personal details are currently available only for local items");
    iiCalendarIntegration::Event event; event.id = "draft"; event.ownerId = owner_;
    return applyDraft(std::move(event), draft);
}
iiCalendarIntegration::Event CalendarWorkspace::updateEvent(const std::string& id,const CalendarEventDraft& draft,
                                                              std::optional<std::uint64_t> expectedRevision){
    if (externalCalendar(draft.calendarId)) throw std::invalid_argument("External calendar requires provider editing");
    auto existing=store_->get(id);if(!existing)throw std::invalid_argument("Unknown event");
    if (expectedRevision && existing->revision != *expectedRevision) throw std::invalid_argument("Event changed since editing began");
    const auto revision=expectedRevision.value_or(existing->revision);
    return store_->put(applyDraft(std::move(*existing),draft),revision);
}
iiCalendarIntegration::Event CalendarWorkspace::updateLocalOccurrence(const std::string& id, iiCalendarIntegration::Instant occurrence,
                                                                      const CalendarEventDraft& draft,
                                                                      std::optional<std::uint64_t> expectedRevision) {
    using namespace iiCalendarIntegration;
    if (!localEventIds_.contains(id)) throw std::invalid_argument("A local series is required");
    auto master = store_->get(id);
    if (!master || master->kind != EventKind::Event || master->recurrence == RecurrenceRule{} || master->calendarId != draft.calendarId || draft.task)
        throw std::invalid_argument("An editable local series is required");
    if (expectedRevision && master->revision != *expectedRevision) throw std::invalid_argument("Event changed since editing began");
    const auto matches = expand(*master, {occurrence, occurrence + Duration(0, 1)}, CalendarRegistry());
    if (std::ranges::none_of(matches, [&](const auto& item) { return item.range.start == occurrence; }))
        throw std::invalid_argument("The selected occurrence is unavailable");
    CalendarEventDraft fields;
    fields.calendarId = draft.calendarId; fields.title = draft.title; fields.start = draft.start; fields.end = draft.end;
    fields.zone = draft.zone; fields.allDay = draft.allDay;
    const auto updated = applyDraft(Event{}, fields);
    if (updated.schedule.index() != master->schedule.index()) throw std::invalid_argument("Changing all-day type is not supported");
    auto candidate = nextEvent_;
    while (candidate <= 10000 && (externalEventIds_.contains("event-" + std::to_string(candidate)) ||
                                  localEventIds_.contains("event-" + std::to_string(candidate)))) ++candidate;
    if (candidate > 10000) throw std::length_error("Event limit reached");
    Event detached = *master;
    detached.id = "event-" + std::to_string(candidate); detached.revision = 0;
    detached.title = updated.title; detached.schedule = updated.schedule; detached.recurrence = {};
    master->recurrence.excluded.push_back(occurrence);
    const auto revision = expectedRevision.value_or(master->revision);
    const auto [entry, inserted] = localEventIds_.insert(detached.id);
    if (!inserted) throw std::logic_error("Duplicate local event identifier");
    try {
        auto saved = store_->putBatch({{std::move(*master), revision}, {std::move(detached), 0}});
        nextEvent_ = candidate + 1;
        return std::move(saved.at(1));
    } catch (...) { localEventIds_.erase(entry); throw; }
}
void CalendarWorkspace::deleteLocalItem(const std::string& id, std::optional<iiCalendarIntegration::Instant> occurrence,
                                        std::uint64_t expectedRevision) {
    using namespace iiCalendarIntegration;
    if (!localEventIds_.contains(id)) throw std::invalid_argument("Only local items can be deleted");
    auto source = store_->get(id);
    if (!source || source->revision != expectedRevision) throw std::invalid_argument("Item changed since deletion was requested");
    const bool repeating = source->recurrence.frequency != Frequency::None || !source->recurrence.additional.empty();
    if (repeating) {
        if ((source->kind != EventKind::Event && source->kind != EventKind::Task) || !occurrence)
            throw std::invalid_argument("Select one occurrence of the local item");
        (void)eventOccurrenceKey(*source, occurrence->toString(), true);
        source->recurrence.excluded.push_back(*occurrence);
        (void)store_->put(std::move(*source), expectedRevision);
        return;
    }
    if (occurrence) (void)eventOccurrenceKey(*source, occurrence->toString(), true);
    eraseLocalSource(id, expectedRevision);
}
void CalendarWorkspace::deleteLocalSeries(const std::string& id, std::uint64_t expectedRevision) {
    using namespace iiCalendarIntegration;
    if (!localEventIds_.contains(id)) throw std::invalid_argument("Only local series can be deleted");
    const auto source = store_->get(id);
    if (!source || source->revision != expectedRevision) throw std::invalid_argument("Item changed since deletion was requested");
    if ((source->kind != EventKind::Event && source->kind != EventKind::Task) ||
        (source->recurrence.frequency == Frequency::None && source->recurrence.additional.empty()))
        throw std::invalid_argument("A recurring local item is required");
    eraseLocalSource(id, expectedRevision);
}
void CalendarWorkspace::eraseLocalSource(const std::string& id, std::uint64_t expectedRevision) {
    if (!store_->erase(id, expectedRevision)) throw std::invalid_argument("Item is no longer available");
    // The persistent trigger has already committed; update in-memory indexes
    // only after success so an aborted delete preserves the visible state.
    localEventIds_.erase(id);
    std::erase_if(hiddenItems_, [&](const auto& item) { return item.kind == CalendarHiddenItem::Kind::Event && item.itemId == id; });
    std::erase_if(eventBadges_, [&](const auto& item) { return item.first.first == id; });
}
std::optional<iiCalendarIntegration::Event> CalendarWorkspace::event(const std::string& id)const {
    if (localEventIds_.contains(id)) return store_->get(id);
    for (const auto& [account, objects] : external_) {
        (void)account;
        for (const auto& object : objects)
            for (const auto& item : object.events) if (item.id == id) return item;
    }
    return {};
}

iiCalendarIntegration::Event CalendarWorkspace::setTaskCompleted(const std::string& id, bool completed) {
    auto task = store_->get(id);
    if (!task || task->kind != iiCalendarIntegration::EventKind::Task) throw std::invalid_argument("Unknown task");
    if ((task->status == iiCalendarIntegration::EventStatus::Completed) == completed) return *task;
    const auto revision = task->revision;
    applyTaskCompletion(*task, completed, completed ? iiCalendarIntegration::Clock::sample().wallTime : iiCalendarIntegration::Instant{});
    return store_->put(std::move(*task), revision);
}
iiCalendarIntegration::Event CalendarWorkspace::setTaskOccurrenceCompleted(const std::string& id, iiCalendarIntegration::Instant occurrence,
    bool completed, iiCalendarIntegration::Instant completedAt, std::uint64_t expectedRevision) {
    using namespace iiCalendarIntegration;
    if (!localEventIds_.contains(id)) throw std::invalid_argument("A local task is required");
    auto source = store_->get(id);
    if (!source || source->revision != expectedRevision) throw std::invalid_argument("Task changed since it was selected");
    if (source->kind != EventKind::Task || (source->recurrence.frequency == Frequency::None && source->recurrence.additional.empty()))
        throw std::invalid_argument("A recurring local task is required");
    const auto matches = expand(*source, {occurrence, occurrence + Duration(0, 1)}, CalendarRegistry{});
    const auto match = std::ranges::find_if(matches, [&](const auto& item) { return item.range.start == occurrence; });
    if (match == matches.end()) throw std::invalid_argument("Task occurrence is unavailable");
    if (isEventHidden(id, occurrence.toString())) throw std::invalid_argument("Unhide this task occurrence before changing its completion");
    if ((source->status == EventStatus::Completed) == completed) return *source;
    auto candidate = nextEvent_;
    while (candidate <= 10000 && (externalEventIds_.contains("event-" + std::to_string(candidate)) ||
                                  localEventIds_.contains("event-" + std::to_string(candidate)))) ++candidate;
    if (candidate > 10000) throw std::length_error("Event limit reached");
    Event detached = *source;
    detached.id = "event-" + std::to_string(candidate); detached.revision = 0; detached.recurrence = {};
    if (const auto* timed = std::get_if<TimedSchedule>(&source->schedule)) detached.schedule = TimedSchedule{match->range, timed->zone};
    else if (const auto* day = std::get_if<AllDaySchedule>(&source->schedule))
        detached.schedule = AllDaySchedule{match->localDate, match->localDate.addDays(day->end.epochDay() - day->start.epochDay()), day->zone};
    else throw std::invalid_argument("Task schedule is unavailable");
    if (source->due) detached.due = calendarTaskDeadline(*source, match->range.start);
    applyTaskCompletion(detached, completed, completedAt);
    source->recurrence.excluded.push_back(occurrence);
    const auto [entry, inserted] = localEventIds_.insert(detached.id);
    if (!inserted) throw std::logic_error("Duplicate local task identifier");
    try {
        auto saved = store_->putBatch({{std::move(*source), expectedRevision}, {std::move(detached), 0}});
        nextEvent_ = candidate + 1; return std::move(saved.at(1));
    } catch (...) { localEventIds_.erase(entry); throw; }
}
std::vector<LocalCalendar> CalendarWorkspace::calendars()const {
    auto result = calendars_;
    for (const auto& [account, objects] : external_) {
        (void)account;
        for (const auto& object : objects) result.push_back({object.id, object.remote.title, account, object.remote.readOnly,
                                                             automaticCalendarColor, object.remote.color});
    }
    return result;
}
bool CalendarWorkspace::externalCalendar(const std::string& calendarId) const {
    for (const auto& [account, objects] : external_) {
        (void)account;
        for (const auto& object : objects) if (object.id == calendarId) return true;
    }
    return false;
}
void CalendarWorkspace::replaceExternal(const std::string& accountId, std::vector<iiCalendarIntegration::CalendarObject> objects) {
    if (accountId.empty()) throw std::invalid_argument("External account is required");
    std::set<std::string, std::less<>> calendars, events;
    for (const auto& calendar : calendars_) calendars.insert(calendar.id);
    for (const auto& [other, current] : external_) if (other != accountId)
        for (const auto& object : current) {
            calendars.insert(object.id);
            for (const auto& item : object.events) events.insert(item.id);
        }
    for (const auto& object : objects) {
        if (object.accountId != accountId || object.id.empty() || !calendars.insert(object.id).second)
            throw std::invalid_argument("Invalid external calendar snapshot");
        optionalText(object.remote.color, 256, false);
        for (const auto& item : object.events)
            if (item.calendarId != object.id || item.id.empty() || !events.insert(item.id).second || localEventIds_.contains(item.id))
                throw std::invalid_argument("Invalid external event snapshot");
    }
    if (objects.empty()) external_.erase(accountId); else external_[accountId] = std::move(objects);
    externalEventIds_ = std::move(events);
}
std::vector<iiCalendarIntegration::Event> CalendarWorkspace::events(const std::string& id)const{
    for (const auto& [account, objects] : external_) {
        (void)account;
        for (const auto& object : objects) if (object.id == id) return object.events;
    }
    if(std::none_of(calendars_.begin(),calendars_.end(),[&](const auto& c){return c.id==id;}))throw std::invalid_argument("Unknown calendar");
    iiCalendarIntegration::EventQuery query;query.calendarId=id;query.limit=10000;return store_->query(query);
}
std::vector<iiCalendarIntegration::Event> CalendarWorkspace::allEvents() const {
    std::vector<iiCalendarIntegration::Event> result;
    if (!localEventIds_.empty()) {
        iiCalendarIntegration::EventQuery query; query.limit = 10000;
        result = store_->query(query);
    }
    for (const auto& [account, objects] : external_) {
        (void)account;
        for (const auto& object : objects)
            result.insert(result.end(), object.events.begin(), object.events.end());
    }
    return result;
}
