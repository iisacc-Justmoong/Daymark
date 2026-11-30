#include "CalendarWorkspace.h"
#include "CalendarSetSchedule.h"
#include <chrono>
#include <filesystem>
#include <fstream>
#include <sqlite3.h>
#include <stdexcept>
#include <string>
static void check(bool value){if(!value)throw std::runtime_error("Workspace assertion failed");}
template<class F> static void rejects(F f){try{f();}catch(const std::exception&){return;}throw std::runtime_error("Invalid operation accepted");}
// A private resource fixture is removed only when this test created it.
struct TestDirectory final {
    std::filesystem::path path;
    explicit TestDirectory(const std::filesystem::path& root) {
        for (int i = 0; i < 100; ++i) {
            path = root / ("daymark-workspace-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()) + "-" + std::to_string(i));
            if (std::filesystem::create_directory(path)) return;
        }
        throw std::runtime_error("Could not create private workspace fixture");
    }
    ~TestDirectory() { std::error_code error; std::filesystem::remove_all(path, error); }
};
int main(int argc, char** argv){
    if (argc != 2) throw std::runtime_error("Workspace fixture root is required");
    {
        // Connected item overlays must survive restarts and backup/restore while
        // remaining scoped to the exact account, list and remote item.
        TestDirectory fixture(argv[1]); const auto file = fixture.path / "overlays.sqlite";
        const auto backup = fixture.path / "overlays.daymark";
        const auto first = calendarHiddenTask("account-a", "list-a", "item");
        const auto otherAccount = calendarHiddenTask("account-b", "list-a", "item");
        const auto otherList = calendarHiddenTask("account-a", "list-b", "item");
        CalendarPersonalDetails details; details.priority = 2; details.progress = 35;
        details.deadline = "2026-12-01T18:00:00Z"; details.url = "https://example.test/note";
        details.tags = std::vector<std::string>{"work", "개인"};
        {
            CalendarWorkspace workspace("owner", file); workspace.setPersonalDetails(first, details);
            check(workspace.personalDetails(first) == details && workspace.personalDetails(otherAccount) == CalendarPersonalDetails{} &&
                  workspace.personalDetails(otherList) == CalendarPersonalDetails{});
            auto invalid = details; invalid.progress = 100;
            rejects([&] { workspace.setPersonalDetails(first, invalid); });
            invalid = details; invalid.tags = std::vector<std::string>{"work", "work"};
            rejects([&] { workspace.setPersonalDetails(first, invalid); });
            invalid = details; invalid.url = "file:///private";
            rejects([&] { workspace.setPersonalDetails(first, invalid); });
            check(workspace.personalDetails(first) == details);
            workspace.backupTo(backup); workspace.setPersonalDetails(first, {});
            check(workspace.personalDetails(first) == CalendarPersonalDetails{});
            workspace.restoreFrom(backup, workspace.backupRestoreRevision());
            check(workspace.personalDetails(first) == details);
        }
        { CalendarWorkspace reopened("owner", file); check(reopened.personalDetails(first) == details); }
        // An older backup has no overlay table; restoration must not alter that
        // file and must restore an empty overlay instead of rejecting the backup.
        const auto legacyBackup = fixture.path / "legacy.daymark";
        std::filesystem::copy_file(backup, legacyBackup);
        sqlite3* old = nullptr; check(sqlite3_open(legacyBackup.string().c_str(), &old) == SQLITE_OK);
        check(sqlite3_exec(old, "DROP TABLE daymark_personal_details", nullptr, nullptr, nullptr) == SQLITE_OK);
        check(sqlite3_close(old) == SQLITE_OK);
        {
            CalendarWorkspace reopened("owner", file); reopened.restoreFrom(legacyBackup, reopened.backupRestoreRevision());
            check(reopened.personalDetails(first) == CalendarPersonalDetails{});
            reopened.setPersonalDetails(first, details);
        }
        {
            CalendarWorkspace reader("owner", file), writer("owner", file);
            auto changed = details; changed.priority = 4; writer.setPersonalDetails(otherAccount, changed);
            check(reader.refreshFromDisk() && reader.personalDetails(otherAccount) == changed && reader.personalDetails(first) == details);
        }
        {
            using namespace iiCalendarIntegration;
            CalendarWorkspace workspace("owner", file);const auto target=workspace.createCalendar("ICS import");
            Event a;a.id="uid-a";a.title="First";a.properties["ics.uid"]="uid-a";
            a.schedule=TimedSchedule{{Instant::parse("2026-12-01T09:00:00Z"),Instant::parse("2026-12-01T10:00:00Z")},"UTC"};
            auto b=a;b.id="uid-b";b.title="Second";b.properties["ics.uid"]="uid-b";
            const auto saved=workspace.importEvents(target.id,{a,b});
            check(saved.size()==2 && saved[0].id!=a.id && saved[1].calendarId==target.id && workspace.events(target.id).size()==2);
            rejects([&]{(void)workspace.importEvents(target.id,{a});});
            auto invalid=b;invalid.id="uid-c";invalid.properties["ics.uid"]="uid-c";invalid.priority=20;
            rejects([&]{(void)workspace.importEvents(target.id,{invalid});});
            check(workspace.events(target.id).size()==2);
            sqlite3* connection=nullptr;check(sqlite3_open(file.string().c_str(),&connection)==SQLITE_OK);
            check(sqlite3_exec(connection,"CREATE TRIGGER reject_second_import BEFORE INSERT ON events WHEN NEW.id='event-4' BEGIN SELECT RAISE(ABORT,'fixture'); END",nullptr,nullptr,nullptr)==SQLITE_OK);
            auto c=a;c.id="uid-c";c.properties["ics.uid"]="uid-c";
            auto d=a;d.id="uid-d";d.properties["ics.uid"]="uid-d";
            rejects([&]{(void)workspace.importEvents(target.id,{c,d});});
            check(workspace.events(target.id).size()==2);
            check(sqlite3_exec(connection,"DROP TRIGGER reject_second_import",nullptr,nullptr,nullptr)==SQLITE_OK);
            check(sqlite3_close(connection)==SQLITE_OK);
        }
    }
    {
        TestDirectory fixture(argv[1]);
        const auto file = fixture.path / "manage.sqlite";
        CalendarWorkspace calendar("owner", file);
        const auto original = calendar.createCalendar("Personal");
        CalendarEventDraft draft; draft.calendarId = original.id; draft.title = "Keep until confirmed";
        draft.start = "2026-11-26T10:00:00Z"; draft.end = "2026-11-26T11:00:00Z";
        auto item = calendar.createEvent(draft);
        CalendarCreationPreferences defaults; defaults.defaultCalendarId = original.id;
        calendar.setCreationPreferences(defaults);
        CalendarSetState sets; CalendarSet set; set.id = "set-1"; set.name = "Personal";
        set.calendarIds.push_back(original.id); set.defaultCalendarId = original.id;
        set.taskLists.push_back({"", original.id, original.name}); set.defaultTaskListId = original.id;
        sets.sets.push_back(set); calendar.setCalendarSets(sets);
        const auto renamed = calendar.renameCalendar(original.id, "Renamed");
        if (renamed.id != original.id || renamed.name != "Renamed" || !calendar.event(item.id) ||
            calendar.calendarSets().sets.front().taskLists.front().name != "Renamed")
            throw std::runtime_error("Calendar rename lost identity or associated data");
        const auto stale = item.revision;
        draft.title = "Changed before confirmation"; item = calendar.updateEvent(item.id, draft, item.revision);
        rejects([&] { calendar.deleteCalendar(original.id, {{item.id, stale}}); });
        if (!calendar.event(item.id)) throw std::runtime_error("A stale calendar deletion removed an item");
        calendar.deleteCalendar(original.id, {{item.id, item.revision}});
        if (!calendar.calendars().empty() || calendar.event(item.id) ||
            !calendar.creationPreferences().defaultCalendarId.empty() ||
            !calendar.calendarSets().sets.front().calendarIds.empty())
            throw std::runtime_error("Confirmed calendar deletion left dangling data");
        CalendarWorkspace reopened("owner", file);
        if (!reopened.calendars().empty() || !reopened.allEvents().empty() ||
            !reopened.calendarSets().sets.front().taskLists.empty())
            throw std::runtime_error("Calendar deletion was not durable");
    }
    {
        TestDirectory fixture(argv[1]);
        CalendarWorkspace source("owner", fixture.path / "source.sqlite");
        const auto calendar = source.createCalendar("Backup calendar");
        CalendarEventDraft draft; draft.calendarId = calendar.id; draft.title = "Backup item";
        draft.start = "2026-11-26T10:00:00Z"; draft.end = "2026-11-26T11:00:00Z";
        draft.tags = std::vector<std::string>{"personal"}; draft.priority = 3;
        const auto item = source.createEvent(draft);
        sqlite3* legacy = nullptr;
        if (sqlite3_open((fixture.path / "source.sqlite").string().c_str(), &legacy) != SQLITE_OK ||
            sqlite3_exec(legacy, "CREATE TABLE daymark_weather_preferences(id INTEGER PRIMARY KEY, value TEXT); INSERT INTO daymark_weather_preferences VALUES(1,'legacy');", nullptr, nullptr, nullptr) != SQLITE_OK)
            throw std::runtime_error("Could not prepare legacy metadata fixture");
        sqlite3_close(legacy);
        const auto backup = fixture.path / "calendar.daymark";
        source.backupTo(backup);
        sqlite3* readonly = nullptr;
        if (sqlite3_open_v2(backup.string().c_str(), &readonly, SQLITE_OPEN_READONLY, nullptr) != SQLITE_OK)
            throw std::runtime_error("The backup was not independently readable");
        sqlite3_stmt* journal = nullptr;
        if (sqlite3_prepare_v2(readonly, "PRAGMA journal_mode", -1, &journal, nullptr) != SQLITE_OK ||
            sqlite3_step(journal) != SQLITE_ROW || !sqlite3_column_text(journal, 0) ||
            std::string(reinterpret_cast<const char*>(sqlite3_column_text(journal, 0))) != "delete")
            throw std::runtime_error("The backup depends on writable WAL sidecars");
        sqlite3_finalize(journal); sqlite3_close(readonly);
        CalendarWorkspace copy("owner", backup);
        if (!copy.event(item.id) || copy.event(item.id)->tags != std::vector<std::string>{"personal"} ||
            copy.event(item.id)->priority != 3 || copy.calendars().front().name != calendar.name)
            throw std::runtime_error("Backup did not preserve calendar data");
        rejects([&] { source.backupTo(backup); });
        if (!copy.event(item.id)) throw std::runtime_error("Backup replaced an existing file");
        rejects([&] { source.backupTo("relative.daymark"); });
        const auto oldConfirmation = source.backupRestoreRevision();
        draft.title = "After backup"; const auto extra = source.createEvent(draft);
        if (sqlite3_open((fixture.path / "source.sqlite").string().c_str(), &legacy) != SQLITE_OK ||
            sqlite3_exec(legacy, "UPDATE daymark_weather_preferences SET value='preserve-current'", nullptr, nullptr, nullptr) != SQLITE_OK)
            throw std::runtime_error("Could not update legacy metadata fixture");
        sqlite3_close(legacy);
        rejects([&] { source.restoreFrom(backup, oldConfirmation); });
        if (!source.event(extra.id)) throw std::runtime_error("Stale restore changed the workspace");
        source.restoreFrom(backup, source.backupRestoreRevision());
        if (!source.event(item.id) || source.event(extra.id) || source.calendars().front().name != calendar.name)
            throw std::runtime_error("Restore did not replace the confirmed local snapshot");
        if (sqlite3_open_v2((fixture.path / "source.sqlite").string().c_str(), &legacy, SQLITE_OPEN_READONLY, nullptr) != SQLITE_OK)
            throw std::runtime_error("Could not inspect legacy metadata fixture");
        sqlite3_stmt* legacyValue = nullptr;
        if (sqlite3_prepare_v2(legacy, "SELECT value FROM daymark_weather_preferences WHERE id=1", -1, &legacyValue, nullptr) != SQLITE_OK ||
            sqlite3_step(legacyValue) != SQLITE_ROW || !sqlite3_column_text(legacyValue, 0) ||
            std::string(reinterpret_cast<const char*>(sqlite3_column_text(legacyValue, 0))) != "preserve-current")
            throw std::runtime_error("Restore changed retired weather metadata");
        sqlite3_finalize(legacyValue); sqlite3_close(legacy);
        CalendarWorkspace reopened("owner", fixture.path / "source.sqlite");
        if (!reopened.event(item.id) || reopened.event(extra.id)) throw std::runtime_error("Restore was not durable");
        const auto beforePeerWrite = source.backupRestoreRevision();
        draft.title = "Concurrent item"; const auto concurrent = reopened.createEvent(draft);
        rejects([&] { source.restoreFrom(backup, beforePeerWrite); });
        (void)source.refreshFromDisk();
        if (!source.event(concurrent.id)) throw std::runtime_error("Restore discarded another process's changes");
        rejects([&] { source.restoreFrom(fixture.path / "missing.daymark", source.backupRestoreRevision()); });
        if (!source.event(item.id)) throw std::runtime_error("Invalid backup changed the workspace");
        const auto corrupt = fixture.path / "corrupt.daymark"; source.backupTo(corrupt);
        sqlite3* raw = nullptr;
        if (sqlite3_open(corrupt.string().c_str(), &raw) != SQLITE_OK ||
            sqlite3_exec(raw, "UPDATE events SET payload=x'00'", nullptr, nullptr, nullptr) != SQLITE_OK)
            throw std::runtime_error("Could not prepare malformed backup fixture");
        sqlite3_close(raw);
        rejects([&] { source.restoreFrom(corrupt, source.backupRestoreRevision()); });
        if (!source.event(item.id) || !source.event(concurrent.id))
            throw std::runtime_error("Invalid backup payload changed the workspace");
    }
    {
        TestDirectory fixture(argv[1]);
        const auto file = fixture.path / "shared.sqlite";
        CalendarWorkspace gui("owner", file), agent("owner", file);
        const auto source = agent.createCalendar("Shared");
        CalendarEventDraft draft; draft.calendarId = source.id; draft.title = "From agent";
        draft.start = "2026-11-26T10:00:00Z"; draft.end = "2026-11-26T11:00:00Z";
        const auto created = agent.createEvent(draft);
        if (!gui.refreshFromDisk() || gui.calendars().size() != 1 || !gui.event(created.id))
            throw std::runtime_error("GUI workspace did not observe agent changes");
        draft.title = "From GUI";
        const auto edited = gui.updateEvent(created.id, draft, created.revision);
        if (!agent.refreshFromDisk() || agent.event(created.id)->title != "From GUI")
            throw std::runtime_error("Agent workspace did not observe GUI changes");
        rejects([&] { (void)agent.updateEvent(created.id, draft, created.revision); });
        if (agent.event(created.id)->revision != edited.revision)
            throw std::runtime_error("A stale agent edit overwrote the GUI change");
        CalendarWorkspace reopened("owner", file);
        if (!reopened.event(created.id) || reopened.event(created.id)->title != "From GUI")
            throw std::runtime_error("Shared workspace did not survive reopening");
    }
    // Legacy weather data is opaque: even malformed old settings must not block
    // calendar use or be modified by an ordinary preference reset.
    {
        TestDirectory fixture(argv[1]);
        const auto file = fixture.path / "legacy-weather.sqlite";
        std::string eventId;
        {
            CalendarWorkspace workspace("owner", file);
            const auto calendar = workspace.createCalendar("Saved");
            CalendarEventDraft event; event.calendarId = calendar.id; event.title = "Keep"; event.zone = "UTC";
            event.start = "2026-11-26T10:00:00Z"; event.end = "2026-11-26T11:00:00Z";
            eventId = workspace.createEvent(event).id;
        }
        sqlite3* database = nullptr;
        check(sqlite3_open(file.string().c_str(), &database) == SQLITE_OK);
        sqlite3_stmt* statement = nullptr;
        check(sqlite3_prepare_v2(database, "SELECT COUNT(*) FROM sqlite_master WHERE name='daymark_weather_preferences'", -1, &statement, nullptr) == SQLITE_OK);
        check(sqlite3_step(statement) == SQLITE_ROW && sqlite3_column_int(statement, 0) == 0);
        sqlite3_finalize(statement);
        check(sqlite3_exec(database, "CREATE TABLE daymark_weather_preferences (id INTEGER PRIMARY KEY, enabled INTEGER, units INTEGER, has_location INTEGER, name TEXT, timezone TEXT, latitude REAL, longitude REAL, current_device INTEGER); INSERT INTO daymark_weather_preferences VALUES (1, 9, 2, 1, 'Legacy place', 'invalid zone', 99, 0, 1)", nullptr, nullptr, nullptr) == SQLITE_OK);
        check(sqlite3_close(database) == SQLITE_OK);
        {
            CalendarWorkspace restored("owner", file);
            check(restored.event(eventId).has_value() && restored.calendars().size() == 1);
            restored.resetPreferences();
            check(restored.event(eventId).has_value() && restored.calendars().size() == 1);
        }
        check(sqlite3_open(file.string().c_str(), &database) == SQLITE_OK);
        check(sqlite3_prepare_v2(database, "SELECT enabled,units,has_location,name,timezone,latitude,longitude,current_device FROM daymark_weather_preferences WHERE id=1", -1, &statement, nullptr) == SQLITE_OK);
        check(sqlite3_step(statement) == SQLITE_ROW && sqlite3_column_int(statement, 0) == 9 &&
              sqlite3_column_int(statement, 1) == 2 && sqlite3_column_int(statement, 2) == 1 &&
              std::string(reinterpret_cast<const char*>(sqlite3_column_text(statement, 3))) == "Legacy place" &&
              std::string(reinterpret_cast<const char*>(sqlite3_column_text(statement, 4))) == "invalid zone" &&
              sqlite3_column_double(statement, 5) == 99 && sqlite3_column_double(statement, 6) == 0 &&
              sqlite3_column_int(statement, 7) == 1);
        check(sqlite3_step(statement) == SQLITE_DONE);
        sqlite3_finalize(statement); check(sqlite3_close(database) == SQLITE_OK);
    }
    {
        using namespace iiCalendarIntegration;
        CalendarWorkspace local("owner");
        const auto calendar = local.createCalendar("Concurrency");
        CalendarEventDraft draft; draft.calendarId = calendar.id; draft.title = "Original"; draft.zone = "UTC";
        draft.start = "2026-11-26T10:00:00Z"; draft.end = "2026-11-26T11:00:00Z";
        const auto original = local.createEvent(draft);
        draft.title = "Current"; const auto latest = local.updateEvent(original.id, draft, original.revision);
        draft.title = "Stale";
        rejects([&] { (void)local.updateEvent(original.id, draft, original.revision); });
        check(local.event(original.id) == std::optional(latest));
        draft.title = "Series"; draft.repeat = Frequency::Daily; const auto series = local.createEvent(draft);
        draft.title = "New series"; const auto current = local.updateEvent(series.id, draft, series.revision);
        rejects([&] { (void)local.updateLocalOccurrence(series.id, Instant::parse("2026-11-27T10:00:00Z"), draft, series.revision); });
        check(local.event(series.id) == std::optional(current) && local.allEvents().size() == 2);
    }
    {
        using namespace iiCalendarIntegration;
        CalendarWorkspace local("owner"); const auto calendar = local.createCalendar("Task occurrence");
        CalendarEventDraft draft; draft.calendarId = calendar.id; draft.title = "Daily task"; draft.zone = "UTC";
        draft.start = "2026-11-26T10:00:00Z"; draft.end = "2026-11-26T11:00:00Z";
        draft.task = true; draft.repeat = Frequency::Daily; draft.alertMinutes = 15; draft.progress = 25;
        const auto series = local.createEvent(draft); const auto occurrence = Instant::parse("2026-11-27T10:00:00Z");
        const auto completedAt = Instant::parse("2026-11-27T12:00:00Z");
        rejects([&] { (void)local.setTaskOccurrenceCompleted(series.id, occurrence, true, completedAt, series.revision + 1); });
        local.setEventHidden(series.id, occurrence.toString(), true);
        rejects([&] { (void)local.setTaskOccurrenceCompleted(series.id, occurrence, true, completedAt, series.revision); });
        check(local.event(series.id) == std::optional(series) && local.allEvents().size() == 1);
        local.setEventHidden(series.id, occurrence.toString(), false);
        const auto done = local.setTaskOccurrenceCompleted(series.id, occurrence, true, completedAt, series.revision);
        const auto remaining = local.event(series.id);
        check(done.id != series.id && done.status == EventStatus::Completed && done.completed == std::optional(completedAt) &&
              done.range()->start == occurrence && done.alarms == series.alarms && done.recurrence == RecurrenceRule{} &&
              remaining && remaining->status != EventStatus::Completed && remaining->recurrence.excluded.size() == 1);
        const auto occurrences = expand(*remaining, {Instant::parse("2026-11-26T00:00:00Z"), Instant::parse("2026-11-29T00:00:00Z")}, CalendarRegistry());
        check(occurrences.size() == 2 && occurrences.front().range.start != occurrence && occurrences.back().range.start != occurrence);
        const auto reopened = local.setTaskCompleted(done.id, false);
        check(reopened.status == EventStatus::InProgress && reopened.percentComplete == 25 && !reopened.completed &&
              local.event(series.id) == remaining);
        CalendarEventDraft allDay = draft; allDay.title = "DST task"; allDay.zone = "America/New_York";
        allDay.allDay = true; allDay.start = "2024-03-09"; allDay.end = "2024-03-10";
        const auto dstSeries = local.createEvent(allDay);
        const auto dstOccurrence = Instant::parse("2024-03-10T05:00:00Z");
        const auto dstDone = local.setTaskOccurrenceCompleted(dstSeries.id, dstOccurrence, true, completedAt, dstSeries.revision);
        const auto days = std::get<AllDaySchedule>(dstDone.schedule);
        check(days.start == Date(2024, 3, 10) && days.end == Date(2024, 3, 11) &&
              dstDone.range()->end - dstDone.range()->start == Duration(23 * 60 * 60));
    }
    {
        using namespace iiCalendarIntegration;
        CalendarWorkspace local("owner"); const auto calendar = local.createCalendar("Deadline zones");
        CalendarEventDraft draft; draft.calendarId = calendar.id; draft.title = "DST"; draft.task = true;
        draft.zone = "America/New_York"; draft.start = "2026-03-01 09:00"; draft.end = "2026-03-01 10:00";
        draft.deadline = "2026-03-01 02:30"; draft.repeat = Frequency::Weekly;
        const auto gap = local.createEvent(draft);
        check(calendarTaskDeadline(gap, Instant::parse("2026-03-08T13:00:00Z")) == Instant::parse("2026-03-08T07:30:00Z"));
        draft.start = "2026-10-25 09:00"; draft.end = "2026-10-25 10:00"; draft.deadline = "2026-10-25 01:30";
        const auto fold = local.createEvent(draft);
        check(calendarTaskDeadline(fold, Instant::parse("2026-11-01T14:00:00Z")) == Instant::parse("2026-11-01T05:30:00Z"));
        draft.start = "2026-11-01 09:00"; draft.end = "2026-11-01 10:00"; draft.deadline = "2026-11-01T06:30:00Z";
        const auto original = local.createEvent(draft);
        check(calendarTaskDeadline(original, original.range()->start) == Instant::parse("2026-11-01T06:30:00Z"));
    }
    {
        TestDirectory fixture(argv[1]);
        const auto file = fixture.path / "workspace.sqlite";
        {
            const auto progressFile = fixture.path / "progress.sqlite";
            std::string id;
            {
                CalendarWorkspace local("owner", progressFile); const auto calendar = local.createCalendar("Progress");
                CalendarEventDraft draft; draft.calendarId = calendar.id; draft.title = "Partial"; draft.task = true; draft.progress = 40;
                draft.start = "2026-11-26T10:00:00Z"; draft.end = "2026-11-26T11:00:00Z";
                id = local.createEvent(draft).id; (void)local.setTaskCompleted(id, true);
            }
            {
                CalendarWorkspace local("owner", progressFile);
                const auto restored = local.setTaskCompleted(id, false);
                check(restored.percentComplete == 40 && restored.status == iiCalendarIntegration::EventStatus::InProgress);
            }
        }
        {
            using namespace iiCalendarIntegration;
            const auto personalFile = fixture.path / "personal.sqlite";
            std::string taskId;
            {
                CalendarWorkspace personal("owner", personalFile);
                const auto calendar = personal.createCalendar("Personal");
                CalendarEventDraft draft; draft.calendarId = calendar.id; draft.title = "Writing";
                draft.start = "2026-11-30T09:00:00Z"; draft.end = "2026-11-30T10:00:00Z";
                draft.task = true; draft.priority = 2; draft.progress = 35;
                draft.deadline = "2026-12-01 18:00";
                draft.tags = std::vector<std::string>{"writing", "personal"};
                draft.url = "https://example.com/notes"; draft.repeat = Frequency::Weekly;
                draft.repeatInterval = 2; draft.repeatCount = 5;
                const auto saved = personal.createEvent(draft); taskId = saved.id;
                check(saved.priority == 2 && saved.percentComplete == 35 && saved.due == Instant::parse("2026-12-01T18:00:00Z") && saved.tags == *draft.tags &&
                      saved.url == *draft.url && saved.recurrence.interval == 2 && saved.recurrence.count == 5);
                auto invalid = draft; invalid.priority = 10;
                rejects([&] { personal.updateEvent(taskId, invalid, saved.revision); });
                invalid = draft; invalid.progress = 100;
                rejects([&] { personal.updateEvent(taskId, invalid, saved.revision); });
                invalid = draft; invalid.repeatInterval = 0;
                rejects([&] { personal.updateEvent(taskId, invalid, saved.revision); });
                invalid = draft; invalid.url = "file:///tmp/private";
                rejects([&] { personal.updateEvent(taskId, invalid, saved.revision); });
                invalid = draft; invalid.tags = std::vector<std::string>{"home", "home"};
                rejects([&] { personal.updateEvent(taskId, invalid, saved.revision); });
                invalid = draft; invalid.task = false;
                rejects([&] { personal.updateEvent(taskId, invalid, saved.revision); });
                invalid.progress.reset();
                rejects([&] { personal.updateEvent(taskId, invalid, saved.revision); });
                invalid = draft; invalid.deadline = "not-a-date";
                rejects([&] { personal.updateEvent(taskId, invalid, saved.revision); });
                check(personal.event(taskId) == std::optional(saved));
            }
            // Simulate historical participant metadata without reintroducing an invite API.
            {
                sqlite3* raw = nullptr; check(sqlite3_open(personalFile.string().c_str(), &raw) == SQLITE_OK);
                auto connection = std::shared_ptr<sqlite3>(raw, [](sqlite3* db) { sqlite3_close_v2(db); });
                Store store(connection);
                auto legacy = store.get(taskId); check(legacy.has_value());
                legacy->participants.push_back({.id = "legacy", .name = "Old participant", .address = "old@example.test"});
                (void)store.put(*legacy, legacy->revision);
            }
            {
                CalendarWorkspace reopened("owner", personalFile);
                const auto saved = reopened.event(taskId); check(saved.has_value());
                check(saved->priority == 2 && saved->percentComplete == 35 && saved->due == Instant::parse("2026-12-01T18:00:00Z") && saved->tags.size() == 2 &&
                      saved->url == "https://example.com/notes" && saved->recurrence.interval == 2 && saved->recurrence.count == 5);
                const auto occurrences = expand(*saved, {Instant::parse("2026-11-30T00:00:00Z"),
                                                       Instant::parse("2027-02-15T00:00:00Z")}, CalendarRegistry{});
                check(occurrences.size() == 5 && occurrences[1].range.start == Instant::parse("2026-12-14T09:00:00Z") &&
                      occurrences.back().range.start == Instant::parse("2027-01-25T09:00:00Z"));
                CalendarEventDraft unchanged; unchanged.calendarId = saved->calendarId; unchanged.title = "Edited";
                unchanged.start = "2026-11-30T09:00:00Z"; unchanged.end = "2026-11-30T10:00:00Z"; unchanged.task = true;
                const auto updated = reopened.updateEvent(taskId, unchanged, saved->revision);
                check(updated.tags == saved->tags && updated.priority == saved->priority && updated.percentComplete == 35 &&
                      updated.url == saved->url && updated.due == saved->due && updated.recurrence == saved->recurrence &&
                      updated.participants == saved->participants && updated.participants.size() == 1);
                const auto done = reopened.setTaskCompleted(taskId, true);
                check(done.status == EventStatus::Completed && done.percentComplete == 100);
                const auto undone = reopened.setTaskCompleted(taskId, false);
                check(undone.status == EventStatus::InProgress && undone.percentComplete == 35 && undone.due == updated.due);
                auto resetProgress = unchanged; resetProgress.progress = 0;
                const auto noProgress = reopened.updateEvent(taskId, resetProgress, undone.revision);
                auto convert = unchanged; convert.task = false;
                rejects([&] { reopened.updateEvent(taskId, convert, noProgress.revision); });
                auto resetDeadline = unchanged; resetDeadline.deadline = "";
                const auto noDeadline = reopened.updateEvent(taskId, resetDeadline, noProgress.revision);
                const auto converted = reopened.updateEvent(taskId, convert, noDeadline.revision);
                check(converted.kind == EventKind::Event && !converted.due && converted.percentComplete == 0 &&
                      converted.participants == saved->participants);
            }
        }
        {
            const auto linksFile = fixture.path / "reminder-links.sqlite";
            {
                CalendarWorkspace workspace("owner", linksFile);
                check(!workspace.reminderSource("calendar-source"));
                workspace.setReminderSource("calendar-source", "reminder-source");
                workspace.setReminderSource("other-calendar", "other-reminder");
                rejects([&] { workspace.setReminderSource("", "bad"); });
            }
            {
                CalendarWorkspace reopened("owner", linksFile);
                check(reopened.reminderSource("calendar-source") == std::optional(std::string("reminder-source")));
                check(reopened.reminderSource("other-calendar") == std::optional(std::string("other-reminder")));
                reopened.setReminderSource("calendar-source", "");
            }
            CalendarWorkspace reopened("owner", linksFile);
            check(!reopened.reminderSource("calendar-source") && reopened.reminderSource("other-calendar"));
        }
        {
            using namespace iiCalendarIntegration;
            const auto deletionFile = fixture.path / "deletion.sqlite";
            std::string removedId;
            {
                CalendarWorkspace local("owner", deletionFile);
                const auto calendar = local.createCalendar("Deletion");
                CalendarEventDraft draft; draft.calendarId = calendar.id; draft.title = "Remove"; draft.zone = "UTC";
                draft.start = "2026-11-26T10:00:00Z"; draft.end = "2026-11-26T11:00:00Z";
                const auto original = local.createEvent(draft); removedId = original.id;
                local.setEventHidden(original.id, "", true); local.setEventBadge(original.id, "", "★");
                sqlite3* db = nullptr; check(sqlite3_open(deletionFile.string().c_str(), &db) == SQLITE_OK);
                check(sqlite3_exec(db, "CREATE TRIGGER reject_event_deletion BEFORE DELETE ON events BEGIN SELECT RAISE(ABORT,'test failure'); END", nullptr, nullptr, nullptr) == SQLITE_OK);
                rejects([&] { local.deleteLocalItem(original.id, {}, original.revision); });
                check(local.event(original.id) == std::optional(original) && local.isEventHidden(original.id, "") && local.eventBadge(original.id, "") == "★");
                check(sqlite3_exec(db, "DROP TRIGGER reject_event_deletion", nullptr, nullptr, nullptr) == SQLITE_OK);
                check(sqlite3_close(db) == SQLITE_OK);
                rejects([&] { local.deleteLocalItem(original.id, {}, original.revision + 1); });
                check(local.event(original.id).has_value());
                local.deleteLocalItem(original.id, {}, original.revision);
                check(!local.event(original.id) && local.hiddenItems().empty() && local.eventBadges().empty());
            }
            {
                CalendarWorkspace local("owner", deletionFile);
                CalendarEventDraft draft; draft.calendarId = local.calendars().front().id; draft.title = "New"; draft.zone = "UTC";
                draft.start = "2026-11-26T10:00:00Z"; draft.end = "2026-11-26T11:00:00Z";
                const auto replacement = local.createEvent(draft);
                check(replacement.id == removedId && !local.isEventHidden(replacement.id, "") && local.eventBadge(replacement.id, "").empty());
                draft.title = "Recurring"; draft.repeat = Frequency::Daily; const auto series = local.createEvent(draft);
                const auto selected = Instant::parse("2026-11-27T10:00:00Z");
                rejects([&] { local.deleteLocalItem(series.id, {}, series.revision); });
                rejects([&] { local.deleteLocalItem(series.id, Instant::parse("2026-11-27T10:30:00Z"), series.revision); });
                local.deleteLocalItem(series.id, selected, series.revision);
                const auto current = local.event(series.id);
                check(current && current->recurrence.excluded.size() == 1 && current->recurrence.excluded.front() == selected);
                rejects([&] { local.deleteLocalItem(series.id, selected, series.revision); });
                const auto expanded = expand(*current, {Instant::parse("2026-11-26T00:00:00Z"), Instant::parse("2026-11-29T00:00:00Z")}, CalendarRegistry());
                check(expanded.size() == 2 && expanded.front().range.start != selected && expanded.back().range.start != selected);
                draft.title = "Task"; draft.repeat = Frequency::None; draft.task = true;
                const auto task = local.createEvent(draft); local.deleteLocalItem(task.id, {}, task.revision);
                check(!local.event(task.id));
                draft.title = "Recurring task"; draft.repeat = Frequency::Daily;
                const auto repeatedTask = local.createEvent(draft);
                local.deleteLocalItem(repeatedTask.id, Instant::parse("2026-11-27T10:00:00Z"), repeatedTask.revision);
                const auto remainingTask = local.event(repeatedTask.id);
                check(remainingTask && remainingTask->recurrence.excluded.size() == 1);
                local.deleteLocalSeries(repeatedTask.id, remainingTask->revision);
                check(!local.event(repeatedTask.id));
            }
            CalendarWorkspace reopened("owner", deletionFile);
            const auto restored = reopened.allEvents();
            const auto series = std::ranges::find_if(restored, [](const auto& e) { return e.title == "Recurring"; });
            check(series != restored.end() && series->recurrence.excluded.size() == 1);
            CalendarEventDraft one; one.calendarId = series->calendarId; one.title = "Detached"; one.zone = "UTC";
            one.start = "2026-11-28T12:00:00Z"; one.end = "2026-11-28T13:00:00Z";
            const auto detached = reopened.updateLocalOccurrence(series->id, Instant::parse("2026-11-28T10:00:00Z"), one, series->revision);
            const auto current = reopened.event(series->id); check(current.has_value());
            rejects([&] { reopened.deleteLocalSeries(series->id, series->revision); });
            check(reopened.event(series->id).has_value() && reopened.event(detached.id).has_value());
            reopened.deleteLocalSeries(series->id, current->revision);
            check(!reopened.event(series->id) && reopened.event(detached.id).has_value());
            CalendarWorkspace checked("owner", deletionFile);
            check(!checked.event(series->id) && checked.event(detached.id).has_value());
        }
        {
            using namespace iiCalendarIntegration;
            const auto scheduleFile = fixture.path / "schedule.sqlite";
            CalendarSetState state; state.sets.push_back({"work", "Work"}); state.sets.back().timeRule = {true, 31, 540, 1080};
            state.sets.push_back({"personal", "Personal"}); state.activeId = "work"; state.automaticSetId = "work";
            state.automaticRestoreId = "personal";
            state.automaticWindow = matchCalendarSetTime(state, Instant::parse("2026-11-23T10:00:00Z"), TimeZone("UTC"))->windowKey;
            { CalendarWorkspace stored("owner", scheduleFile); stored.setCalendarSets(state); }
            {
                CalendarWorkspace reopened("owner", scheduleFile);
                check(reopened.calendarSets() == state);
                auto ended = advanceCalendarSetTime(reopened.calendarSets(), Instant::parse("2026-11-23T18:00:00Z"), TimeZone("UTC"));
                check(ended.activeId == "personal" && ended.automaticSetId.empty());
                ended.suppressedWindow = state.automaticWindow; reopened.setCalendarSets(ended);
            }
            {
                CalendarWorkspace reopened("owner", scheduleFile);
                const auto sameWindow = advanceCalendarSetTime(reopened.calendarSets(), Instant::parse("2026-11-23T11:00:00Z"), TimeZone("UTC"));
                check(sameWindow.activeId == "personal" && sameWindow.suppressedWindow == state.automaticWindow);
                const auto nextWindow = advanceCalendarSetTime(sameWindow, Instant::parse("2026-11-24T09:00:00Z"), TimeZone("UTC"));
                check(nextWindow.activeId == "work" && nextWindow.automaticRestoreId == "personal");
                reopened.setCalendarSets(nextWindow);
                sqlite3* failure = nullptr;
                check(sqlite3_open(scheduleFile.string().c_str(), &failure) == SQLITE_OK);
                check(sqlite3_exec(failure, "CREATE TRIGGER reject_schedule_reset BEFORE UPDATE ON daymark_set_active BEGIN SELECT RAISE(ABORT,'test failure'); END", nullptr, nullptr, nullptr) == SQLITE_OK);
                rejects([&] { reopened.resetPreferences(); });
                check(reopened.calendarSets() == nextWindow);
                check(sqlite3_exec(failure, "DROP TRIGGER reject_schedule_reset", nullptr, nullptr, nullptr) == SQLITE_OK);
                check(sqlite3_close(failure) == SQLITE_OK);
                reopened.resetPreferences();
                check(reopened.calendarSets().activeId.empty() && reopened.calendarSets().automaticSetId.empty() &&
                      reopened.calendarSets().sets.size() == 2 && !reopened.calendarSets().sets.front().timeRule.enabled &&
                      reopened.calendarSets().sets.front().timeRule.startMinute == 540);
            }
            {
                CalendarWorkspace reopened("owner", scheduleFile);
                check(reopened.calendarSets().activeId.empty() && !reopened.calendarSets().sets.front().timeRule.enabled);
            }
        }
        std::string calendarId, eventId, taskId, seriesId, detachedId;
        {
            CalendarWorkspace persisted("owner", file);
            CalendarViewPreferences preferences;
            preferences.weekStart = 7; preferences.weekDays = 5; preferences.monthWeeks = 4;
            preferences.agendaDays = 14; preferences.showCompletedTasks = false;
            preferences.showWeekNumbers = true; preferences.dayStartHour = 9; preferences.dayEndHour = 17;
            preferences.visibleHours = 12; preferences.dimPastDays = true; preferences.eventTextSize = 2;
            preferences.multiDayInAllDayArea = true;
            preferences.combineIdenticalEvents = true;
            preferences.showDeclinedEvents = true;
            preferences.overrideDisplayTimeZone = true; preferences.displayTimeZone = "America/New_York";
            preferences.showAdditionalTimeZone = true; preferences.additionalTimeZone = "Asia/Seoul";
            preferences.showFavoriteTimeZones = true; preferences.favoriteTimeZones = {"America/New_York", "Asia/Seoul"};
            preferences.showHiddenItems = true;
            preferences.showEmojiBadges = false;
            preferences.showLocationMaps = true;
            preferences.weekendDays = 48;
            preferences.iconDate = false; preferences.statusVisible = false; preferences.statusUpcoming = false;
            preferences.statusRemaining = true; preferences.statusConference = false; preferences.badgeUpcoming = false;
            preferences.organizeTasksByList = true;
            preferences.customWeekNumberStart = true; preferences.customWeekStartMonth = 7; preferences.customWeekStartDay = 1;
            persisted.setViewPreferences(preferences);
            auto invalidPreferences = preferences; invalidPreferences.weekStart = 0;
            rejects([&] { persisted.setViewPreferences(invalidPreferences); });
            invalidPreferences = preferences; invalidPreferences.weekendDays = 128;
            rejects([&] { persisted.setViewPreferences(invalidPreferences); });
            invalidPreferences = preferences; invalidPreferences.weekendDays = -1;
            rejects([&] { persisted.setViewPreferences(invalidPreferences); });
            invalidPreferences = preferences; invalidPreferences.dayStartHour = 17;
            rejects([&] { persisted.setViewPreferences(invalidPreferences); });
            invalidPreferences = preferences; invalidPreferences.visibleHours = 11;
            rejects([&] { persisted.setViewPreferences(invalidPreferences); });
            invalidPreferences = preferences; invalidPreferences.eventTextSize = 3;
            rejects([&] { persisted.setViewPreferences(invalidPreferences); });
            invalidPreferences = preferences; invalidPreferences.displayTimeZone = "Not/A_Time_Zone";
            rejects([&] { persisted.setViewPreferences(invalidPreferences); });
            invalidPreferences = preferences; invalidPreferences.additionalTimeZone = "Not/A_Time_Zone";
            rejects([&] { persisted.setViewPreferences(invalidPreferences); });
            invalidPreferences = preferences; invalidPreferences.additionalTimeZone.clear();
            rejects([&] { persisted.setViewPreferences(invalidPreferences); });
            invalidPreferences = preferences; invalidPreferences.favoriteTimeZones.push_back("Asia/Seoul");
            rejects([&] { persisted.setViewPreferences(invalidPreferences); });
            invalidPreferences = preferences; invalidPreferences.favoriteTimeZones = {"Not/A_Time_Zone"};
            rejects([&] { persisted.setViewPreferences(invalidPreferences); });
            invalidPreferences = preferences; invalidPreferences.customWeekStartMonth = 2; invalidPreferences.customWeekStartDay = 29;
            rejects([&] { persisted.setViewPreferences(invalidPreferences); });
            invalidPreferences = preferences; invalidPreferences.customWeekStartMonth = 4; invalidPreferences.customWeekStartDay = 31;
            rejects([&] { persisted.setViewPreferences(invalidPreferences); });
            check(persisted.viewPreferences() == preferences);
            calendarId = persisted.createCalendar("Local work", 4).id;
            CalendarSetState sets;
            sets.sets.push_back({"set-1", "Work set", {calendarId}, {{"", calendarId, "Local work"}, {"account-1", "list-1", "Tasks"}},
                                 calendarId, "account-1", "list-1"});
            sets.sets.front().timeRule = {true, 31, 540, 1080};
            sets.activeId = "set-1";
            persisted.setCalendarSets(sets);
            auto invalidSets = sets; invalidSets.sets.front().taskLists.push_back({"account-1", "list-1", "Duplicate"});
            rejects([&] { persisted.setCalendarSets(invalidSets); });
            invalidSets = sets; invalidSets.activeId = "missing";
            rejects([&] { persisted.setCalendarSets(invalidSets); });
            check(persisted.calendarSets() == sets);
            rejects([&] { persisted.createCalendar("Invalid color", 5); });
            CalendarCreationPreferences creation; creation.defaultCalendarId = calendarId; creation.eventDurationMinutes = 30;
            creation.defaultTaskListId = calendarId;
            creation.goTodayAfterAdding = true;
            persisted.setCreationPreferences(creation);
            auto invalidCreation = creation; invalidCreation.eventDurationMinutes = 17;
            rejects([&] { persisted.setCreationPreferences(invalidCreation); });
            invalidCreation = creation; invalidCreation.defaultTaskListId.clear(); invalidCreation.defaultTaskAccountId = "account";
            rejects([&] { persisted.setCreationPreferences(invalidCreation); });
            check(persisted.creationPreferences() == creation);
            eventId = persisted.createEvent(calendarId, "Persisted event", "2026-11-25T09:00:00Z", "2026-11-25T10:00:00Z").id;
            CalendarEventDraft draft; draft.calendarId = calendarId; draft.title = "Persisted task";
            draft.start = "2026-11-25T10:00:00Z"; draft.end = "2026-11-25T11:00:00Z"; draft.task = true;
            taskId = persisted.createEvent(draft).id;
            (void)persisted.setTaskCompleted(taskId, true);
            CalendarEventDraft repeated; repeated.calendarId = calendarId; repeated.title = "Recurring";
            repeated.start = "2026-11-25T09:00:00Z"; repeated.end = "2026-11-25T10:00:00Z";
            repeated.repeat = iiCalendarIntegration::Frequency::Daily;
            seriesId = persisted.createEvent(repeated).id;
            repeated.title = "Detached"; repeated.start = "2026-11-26T11:00:00Z"; repeated.end = "2026-11-26T12:00:00Z";
            detachedId = persisted.updateLocalOccurrence(seriesId, iiCalendarIntegration::Instant::parse("2026-11-26T09:00:00Z"), repeated).id;
            persisted.setEventHidden(eventId, "", true);
            persisted.setEventHidden(seriesId, "2026-11-27T09:00:00Z", true);
            persisted.setConnectedTaskHidden("account-1", "list-1", "task-1", true);
            persisted.setEventBadge(eventId, "", "☕️");
            persisted.setEventBadge(seriesId, "2026-11-27T09:00:00Z", "👩‍💻");
            rejects([&] { persisted.setEventBadge(eventId, "", std::string(129, 'x')); });
            rejects([&] { persisted.setEventBadge(eventId, "", "bad\ntext"); });
            rejects([&] { persisted.setEventBadge(seriesId, "2026-11-26T09:00:00Z", "🚀"); });
            rejects([&] { persisted.setEventHidden(seriesId, "2026-11-26T09:00:00Z", true); });
            rejects([&] { persisted.setEventHidden(seriesId, "", true); });
            check(persisted.isEventHidden(eventId, "") && persisted.isEventHidden(seriesId, "2026-11-27T09:00:00Z") &&
                  !persisted.isEventHidden(seriesId, "2026-11-28T09:00:00Z") &&
                  persisted.isConnectedTaskHidden("account-1", "list-1", "task-1") &&
                  !persisted.isConnectedTaskHidden("account-2", "list-1", "task-1") &&
                  persisted.eventBadge(eventId, "") == "☕️" && persisted.eventBadge(seriesId, "2026-11-27T09:00:00Z") == "👩‍💻" &&
                  persisted.event(eventId)->title == "Persisted event");
        }
        {
            CalendarWorkspace restored("owner", file);
            check(restored.viewPreferences().showHiddenItems && !restored.viewPreferences().showEmojiBadges && restored.viewPreferences().showLocationMaps && restored.isEventHidden(eventId, "") &&
                  restored.isEventHidden(seriesId, "2026-11-27T09:00:00Z") &&
                  restored.isConnectedTaskHidden("account-1", "list-1", "task-1") &&
                  restored.eventBadge(eventId, "") == "☕️" && restored.eventBadge(seriesId, "2026-11-27T09:00:00Z") == "👩‍💻");
            restored.setEventBadge(eventId, "", "");
            check(restored.eventBadge(eventId, "").empty());
            restored.setEventHidden(eventId, "", false);
            restored.setConnectedTaskHidden("account-1", "list-1", "task-1", false);
            check(!restored.isEventHidden(eventId, "") && !restored.isConnectedTaskHidden("account-1", "list-1", "task-1"));
            check(restored.calendarSets().activeId == "set-1" && restored.calendarSets().sets.size() == 1 &&
                  restored.calendarSets().sets.front().taskLists.size() == 2 &&
                  restored.calendarSets().sets.front().defaultTaskListId == "list-1" &&
                  restored.calendarSets().sets.front().timeRule.enabled && restored.calendarSets().sets.front().timeRule.endMinute == 1080);
            check(restored.viewPreferences().weekStart == 7 && restored.viewPreferences().weekDays == 5 &&
                  restored.viewPreferences().monthWeeks == 4 && restored.viewPreferences().agendaDays == 14 &&
                  !restored.viewPreferences().showCompletedTasks && restored.viewPreferences().showWeekNumbers &&
                  restored.viewPreferences().dayStartHour == 9 && restored.viewPreferences().dayEndHour == 17 &&
                  restored.viewPreferences().visibleHours == 12 && restored.viewPreferences().dimPastDays &&
                  restored.viewPreferences().eventTextSize == 2 && restored.viewPreferences().multiDayInAllDayArea && restored.viewPreferences().combineIdenticalEvents && restored.viewPreferences().showDeclinedEvents &&
                  restored.viewPreferences().overrideDisplayTimeZone && restored.viewPreferences().displayTimeZone == "America/New_York" &&
                  restored.viewPreferences().showAdditionalTimeZone && restored.viewPreferences().additionalTimeZone == "Asia/Seoul" &&
                  restored.viewPreferences().showFavoriteTimeZones && restored.viewPreferences().favoriteTimeZones == std::vector<std::string>{"America/New_York", "Asia/Seoul"} &&
                  restored.viewPreferences().weekendDays == 48 && !restored.viewPreferences().iconDate && !restored.viewPreferences().statusVisible &&
                  !restored.viewPreferences().statusUpcoming && restored.viewPreferences().statusRemaining && !restored.viewPreferences().statusConference &&
                  !restored.viewPreferences().badgeUpcoming && restored.viewPreferences().organizeTasksByList && restored.viewPreferences().customWeekNumberStart &&
                  restored.viewPreferences().customWeekStartMonth == 7 && restored.viewPreferences().customWeekStartDay == 1);
            check(restored.creationPreferences().defaultCalendarId == calendarId &&
                  restored.creationPreferences().eventDurationMinutes == 30 &&
                  restored.creationPreferences().defaultTaskListId == calendarId && restored.creationPreferences().defaultTaskAccountId.empty() &&
                  restored.creationPreferences().goTodayAfterAdding);
            check(restored.calendars().front().color == 4);
            check(restored.calendars().size() == 1 && restored.calendars()[0].id == calendarId);
            check(restored.event(eventId)->title == "Persisted event");
            check(restored.event(taskId)->status == iiCalendarIntegration::EventStatus::Completed);
            check(restored.event(seriesId)->recurrence.excluded.size() == 1 && restored.event(detachedId)->title == "Detached");
            check(restored.createCalendar("Next").id != calendarId);
            check(restored.createEvent(calendarId, "Next event", "2026-11-26T09:00:00Z", "2026-11-26T10:00:00Z").id != eventId);
        }
        // Migrate an earlier preferences record without replacing its choices.
        sqlite3* legacy = nullptr;
        check(sqlite3_open(file.string().c_str(), &legacy) == SQLITE_OK);
        check(sqlite3_exec(legacy,
            "CREATE TABLE previous_calendars (id TEXT PRIMARY KEY NOT NULL, name TEXT NOT NULL UNIQUE);"
            "INSERT INTO previous_calendars SELECT id,name FROM daymark_local_calendars;"
            "DROP TABLE daymark_local_calendars; ALTER TABLE previous_calendars RENAME TO daymark_local_calendars;"
            "CREATE TABLE previous_preferences (id INTEGER PRIMARY KEY,week_start INTEGER,week_days INTEGER,month_weeks INTEGER,agenda_days INTEGER,selected_start INTEGER,show_end INTEGER,show_tasks INTEGER,show_completed INTEGER);"
            "INSERT INTO previous_preferences SELECT id,week_start,week_days,month_weeks,agenda_days,selected_start,show_end,show_tasks,show_completed FROM daymark_view_preferences;"
            "DROP TABLE daymark_view_preferences; ALTER TABLE previous_preferences RENAME TO daymark_view_preferences;"
            "CREATE TABLE previous_sets (id TEXT PRIMARY KEY, name TEXT NOT NULL, pos INTEGER NOT NULL, default_calendar TEXT NOT NULL, default_task_account TEXT NOT NULL, default_task_list TEXT NOT NULL);"
            "INSERT INTO previous_sets SELECT id,name,pos,default_calendar,default_task_account,default_task_list FROM daymark_sets;"
            "DROP TABLE daymark_sets; ALTER TABLE previous_sets RENAME TO daymark_sets;"
            "CREATE TABLE previous_active (id INTEGER PRIMARY KEY, active_id TEXT NOT NULL);"
            "INSERT INTO previous_active SELECT id,active_id FROM daymark_set_active;"
            "DROP TABLE daymark_set_active; ALTER TABLE previous_active RENAME TO daymark_set_active;",
            nullptr, nullptr, nullptr) == SQLITE_OK);
        check(sqlite3_close(legacy) == SQLITE_OK);
        {
            CalendarWorkspace migrated("owner", file);
            const auto settings = migrated.viewPreferences();
            check(migrated.calendars().front().color == automaticCalendarColor);
            check(migrated.calendarSets().activeId == "set-1" && !migrated.calendarSets().sets.front().timeRule.enabled &&
                  migrated.calendarSets().sets.front().timeRule.weekdays == 31 && migrated.calendarSets().automaticSetId.empty());
            check(settings.weekStart == 7 && settings.weekDays == 5 && !settings.showCompletedTasks &&
                  !settings.showWeekNumbers && settings.dayStartHour == 8 && settings.dayEndHour == 18 &&
                  settings.visibleHours == 10 && !settings.dimPastDays && settings.eventTextSize == 1 &&
                  !settings.multiDayInAllDayArea && !settings.combineIdenticalEvents && !settings.showDeclinedEvents && !settings.overrideDisplayTimeZone && settings.displayTimeZone.empty() &&
                  !settings.showAdditionalTimeZone && settings.additionalTimeZone.empty() && !settings.showFavoriteTimeZones && settings.favoriteTimeZones.empty() &&
                  !settings.showHiddenItems && settings.showEmojiBadges && !settings.showLocationMaps && settings.weekendDays == 96 &&
                  settings.iconDate && settings.statusVisible && settings.statusUpcoming && !settings.statusRemaining && settings.statusConference && settings.badgeUpcoming && !settings.organizeTasksByList &&
                  !settings.customWeekNumberStart && settings.customWeekStartMonth == 1 && settings.customWeekStartDay == 1);
            auto nextSettings = settings; nextSettings.showWeekNumbers = true;
            migrated.setViewPreferences(nextSettings);
            check(migrated.viewPreferences().showWeekNumbers);
        }
        check(sqlite3_open(file.string().c_str(), &legacy) == SQLITE_OK);
        check(sqlite3_exec(legacy, "CREATE TRIGGER reject_set_tasks BEFORE INSERT ON daymark_set_tasks BEGIN SELECT RAISE(ABORT,'test failure'); END", nullptr, nullptr, nullptr) == SQLITE_OK);
        {
            CalendarWorkspace protectedSets("owner", file);
            const auto previous = protectedSets.calendarSets();
            auto changed = previous; changed.sets.front().name = "Changed";
            rejects([&] { protectedSets.setCalendarSets(changed); });
            check(protectedSets.calendarSets() == previous);
        }
        check(sqlite3_exec(legacy, "DROP TRIGGER reject_set_tasks", nullptr, nullptr, nullptr) == SQLITE_OK);
        {
            CalendarWorkspace reopenedSets("owner", file);
            check(reopenedSets.calendarSets().sets.front().name == "Work set" && reopenedSets.calendarSets().activeId == "set-1");
        }
        check(sqlite3_exec(legacy, "CREATE TRIGGER reject_view_preferences BEFORE UPDATE ON daymark_view_preferences BEGIN SELECT RAISE(ABORT,'test failure'); END", nullptr, nullptr, nullptr) == SQLITE_OK);
        {
            CalendarWorkspace protectedSettings("owner", file);
            const auto previous = protectedSettings.viewPreferences();
            auto changed = previous; changed.monthWeeks = 5;
            rejects([&] { protectedSettings.setViewPreferences(changed); });
            check(protectedSettings.viewPreferences() == previous);
        }
        check(sqlite3_exec(legacy, "DROP TRIGGER reject_view_preferences", nullptr, nullptr, nullptr) == SQLITE_OK);
        check(sqlite3_exec(legacy, "CREATE TRIGGER reject_hidden_item BEFORE INSERT ON daymark_hidden_items BEGIN SELECT RAISE(ABORT,'test failure'); END", nullptr, nullptr, nullptr) == SQLITE_OK);
        {
            CalendarWorkspace protectedHidden("owner", file);
            rejects([&] { protectedHidden.setEventHidden(eventId, "", true); });
            check(!protectedHidden.isEventHidden(eventId, "") && protectedHidden.isEventHidden(seriesId, "2026-11-27T09:00:00Z"));
        }
        check(sqlite3_exec(legacy, "DROP TRIGGER reject_hidden_item", nullptr, nullptr, nullptr) == SQLITE_OK);
        check(sqlite3_exec(legacy, "CREATE TRIGGER reject_event_badge BEFORE INSERT ON daymark_event_badges BEGIN SELECT RAISE(ABORT,'test failure'); END", nullptr, nullptr, nullptr) == SQLITE_OK);
        {
            CalendarWorkspace protectedBadge("owner", file);
            rejects([&] { protectedBadge.setEventBadge(eventId, "", "🚀"); });
            check(protectedBadge.eventBadge(eventId, "").empty() &&
                  protectedBadge.eventBadge(seriesId, "2026-11-27T09:00:00Z") == "👩‍💻");
        }
        check(sqlite3_exec(legacy, "DROP TRIGGER reject_event_badge", nullptr, nullptr, nullptr) == SQLITE_OK);
        check(sqlite3_exec(legacy, "CREATE TRIGGER reject_creation_preferences BEFORE UPDATE ON daymark_creation_preferences BEGIN SELECT RAISE(ABORT,'test failure'); END", nullptr, nullptr, nullptr) == SQLITE_OK);
        {
            CalendarWorkspace protectedSettings("owner", file);
            const auto previous = protectedSettings.creationPreferences();
            auto changed = previous; changed.eventDurationMinutes = 90;
            rejects([&] { protectedSettings.setCreationPreferences(changed); });
            check(protectedSettings.creationPreferences() == previous);
        }
        check(sqlite3_exec(legacy, "DROP TRIGGER reject_creation_preferences", nullptr, nullptr, nullptr) == SQLITE_OK);
        check(sqlite3_exec(legacy, "CREATE TRIGGER reject_creation_reset BEFORE UPDATE ON daymark_creation_preferences BEGIN SELECT RAISE(ABORT,'test failure'); END", nullptr, nullptr, nullptr) == SQLITE_OK);
        {
            CalendarWorkspace protectedReset("owner", file);
            const auto beforeView = protectedReset.viewPreferences();
            const auto beforeCreation = protectedReset.creationPreferences();
            rejects([&] { protectedReset.resetPreferences(); });
            check(protectedReset.viewPreferences() == beforeView && protectedReset.creationPreferences() == beforeCreation);
        }
        check(sqlite3_exec(legacy, "DROP TRIGGER reject_creation_reset", nullptr, nullptr, nullptr) == SQLITE_OK);
        check(sqlite3_exec(legacy, "CREATE TRIGGER reject_set_reset BEFORE UPDATE ON daymark_set_active BEGIN SELECT RAISE(ABORT,'test failure'); END", nullptr, nullptr, nullptr) == SQLITE_OK);
        {
            CalendarWorkspace protectedReset("owner", file);
            const auto beforeView = protectedReset.viewPreferences(); const auto beforeCreation = protectedReset.creationPreferences();
            const auto beforeSets = protectedReset.calendarSets();
            rejects([&] { protectedReset.resetPreferences(); });
            check(protectedReset.viewPreferences() == beforeView && protectedReset.creationPreferences() == beforeCreation &&
                  protectedReset.calendarSets() == beforeSets);
        }
        check(sqlite3_exec(legacy, "DROP TRIGGER reject_set_reset", nullptr, nullptr, nullptr) == SQLITE_OK);
        {
            CalendarWorkspace reset("owner", file);
            check(reset.viewPreferences().weekStart == 7 && reset.creationPreferences().eventDurationMinutes == 30);
            reset.resetPreferences();
            check(reset.viewPreferences() == CalendarViewPreferences{} && reset.creationPreferences() == CalendarCreationPreferences{} &&
                  reset.calendarSets().activeId.empty() && reset.calendarSets().sets.size() == 1 &&
                  reset.event(eventId).has_value() && reset.calendars().size() == 2 &&
                  reset.isEventHidden(seriesId, "2026-11-27T09:00:00Z") &&
                  reset.eventBadge(seriesId, "2026-11-27T09:00:00Z") == "👩‍💻");
        }
        {
            CalendarWorkspace reopened("owner", file);
            check(reopened.viewPreferences() == CalendarViewPreferences{} && reopened.creationPreferences() == CalendarCreationPreferences{} &&
                  reopened.calendarSets().activeId.empty() && reopened.calendarSets().sets.size() == 1 && reopened.event(eventId).has_value() &&
                  reopened.isEventHidden(seriesId, "2026-11-27T09:00:00Z") &&
                  reopened.eventBadge(seriesId, "2026-11-27T09:00:00Z") == "👩‍💻");
        }
        check(sqlite3_close(legacy) == SQLITE_OK);
        const auto unrelated = fixture.path / "unrelated.sqlite";
        { std::ofstream stream(unrelated); stream << "do not overwrite"; }
        rejects([&] { CalendarWorkspace invalid("owner", unrelated); });
        std::ifstream stream(unrelated); std::string content; std::getline(stream, content); check(content == "do not overwrite");
        const auto otherDatabase = fixture.path / "other-database.sqlite";
        sqlite3* database = nullptr;
        check(sqlite3_open(otherDatabase.string().c_str(), &database) == SQLITE_OK);
        check(sqlite3_exec(database, "CREATE TABLE user_data (value TEXT); INSERT INTO user_data VALUES ('keep')", nullptr, nullptr, nullptr) == SQLITE_OK);
        check(sqlite3_close(database) == SQLITE_OK);
        rejects([&] { CalendarWorkspace invalid("owner", otherDatabase); });
        check(sqlite3_open(otherDatabase.string().c_str(), &database) == SQLITE_OK);
        sqlite3_stmt* statement = nullptr;
        check(sqlite3_prepare_v2(database, "SELECT value FROM user_data", -1, &statement, nullptr) == SQLITE_OK);
        check(sqlite3_step(statement) == SQLITE_ROW && std::string(reinterpret_cast<const char*>(sqlite3_column_text(statement, 0))) == "keep");
        sqlite3_finalize(statement); check(sqlite3_close(database) == SQLITE_OK);
        rejects([] { (void)localCalendarWorkspacePath([](const char*) { return std::string{}; }); });
        const auto location = localCalendarWorkspacePath([&](const char*) { return fixture.path.string(); });
        check(location.is_absolute() && location.filename() == "workspace.sqlite");
    }
    {
        using namespace iiCalendarIntegration;
        CalendarWorkspace repeats("owner"); const auto calendar = repeats.createCalendar("Repeated");
        CalendarEventDraft rule; rule.calendarId = calendar.id; rule.title = "Series";
        rule.start = "2026-11-25T10:00:00Z"; rule.end = "2026-11-25T11:00:00Z"; rule.repeat = Frequency::Daily;
        rule.tags = std::vector<std::string>{"Focus"}; rule.alertMinutes = 10;
        const auto master = repeats.createEvent(rule);
        const auto occurrence = Instant::parse("2026-11-26T10:00:00Z");
        auto edit = rule; edit.title = "One only"; edit.start = "2026-11-26T12:00:00Z"; edit.end = "2026-11-26T13:00:00Z";
        rejects([&] { repeats.updateLocalOccurrence(master.id, Instant::parse("2026-11-26T10:30:00Z"), edit); });
        check(repeats.allEvents().size() == 1 && repeats.event(master.id)->recurrence.excluded.empty());
        const auto detached = repeats.updateLocalOccurrence(master.id, occurrence, edit);
        check(detached.id != master.id && detached.title == "One only" && detached.recurrence == RecurrenceRule{});
        check(detached.alarms == master.alarms && detached.tags == master.tags);
        check(repeats.event(master.id)->title == "Series" && repeats.event(master.id)->recurrence.excluded.size() == 1);
        const auto expanded = expand(*repeats.event(master.id), {Instant::parse("2026-11-25T00:00:00Z"), Instant::parse("2026-11-28T00:00:00Z")}, CalendarRegistry());
        check(expanded.size() == 2 && expanded[0].range.start != occurrence && expanded[1].range.start != occurrence);
    }
    CalendarWorkspace workspace("local-owner");
    rejects([&]{workspace.createCalendar("  ");});
    auto first=workspace.createCalendar(" Work ");
    auto second=workspace.createCalendar("Personal");
    check(first.id!=second.id && first.name=="Work" && workspace.calendars().size()==2);
    rejects([&]{workspace.createCalendar("Work");});
    rejects([&]{workspace.createCalendar(std::string("\xFF",1));});
    rejects([&]{workspace.createEvent("unknown","Meeting","2026-11-05T10:00:00Z","2026-11-05T11:00:00Z");});
    rejects([&]{workspace.createEvent(first.id," ","2026-11-05T10:00:00Z","2026-11-05T11:00:00Z");});
    rejects([&]{workspace.createEvent(first.id,"Meeting","bad","2026-11-05T11:00:00Z");});
    rejects([&]{workspace.createEvent(first.id,"Meeting","2026-11-05T11:00:00Z","2026-11-05T10:00:00Z");});
    auto event=workspace.createEvent(first.id," Meeting ","2026-11-05T10:00:00Z","2026-11-05T11:00:00Z");
    check(event.title=="Meeting" && event.ownerId=="local-owner" && event.calendarId==first.id);
    check(workspace.events(first.id).size()==1 && workspace.events(second.id).empty());
    check(workspace.allEvents().size()==1 && workspace.allEvents().front().id==event.id);
    rejects([&]{workspace.createEvent(first.id,std::string("\xFF",1),"2026-11-05T10:00:00Z","2026-11-05T11:00:00Z");});
    check(workspace.events(first.id).size()==1);
    CalendarEventDraft draft;
    draft.calendarId=first.id;draft.title="All-day work";draft.start="2026-11-06";draft.end="2026-11-08";
    draft.zone="Asia/Seoul";draft.allDay=true;draft.task=true;draft.busy=false;
    draft.location="Studio";draft.notes="Bring notes";
    auto allDay=workspace.createEvent(draft);
    check(allDay.kind==iiCalendarIntegration::EventKind::Task && std::holds_alternative<iiCalendarIntegration::AllDaySchedule>(allDay.schedule));
    check(!allDay.busy && allDay.location.name=="Studio" && allDay.description=="Bring notes");
    draft.title="Revised";draft.notes="Updated";
    auto revised=workspace.updateEvent(allDay.id,draft);
    check(revised.id==allDay.id && revised.title=="Revised" && revised.description=="Updated" && revised.revision>allDay.revision);
    draft.end=draft.start;
    rejects([&]{workspace.updateEvent(allDay.id,draft);});
    check(workspace.event(allDay.id)->title=="Revised");
    CalendarEventDraft local;
    local.calendarId=first.id; local.title="Local time"; local.zone="Asia/Seoul";
    local.start="2026-11-06 09:30"; local.end="2026-11-06 10:30";
    auto localEvent=workspace.createEvent(local);
    const auto& timed=std::get<iiCalendarIntegration::TimedSchedule>(localEvent.schedule);
    check(timed.range.start.toString()=="2026-11-06T00:30:00Z");
    check(timed.range.end.toString()=="2026-11-06T01:30:00Z");
    local.zone="America/New_York"; local.start="2026-03-08 02:30"; local.end="2026-03-08 03:30";
    rejects([&]{workspace.createEvent(local);});
    local.start="2026-11-01 01:30"; local.end="2026-11-01 02:30";
    rejects([&]{workspace.createEvent(local);});
    iiCalendarIntegration::CalendarObject remote;
    remote.id = "remote-calendar"; remote.accountId = "remote-account"; remote.remote.title = "Remote";
    iiCalendarIntegration::Event imported; imported.id = "remote-event"; imported.calendarId = remote.id;
    imported.title = "External"; imported.schedule = iiCalendarIntegration::TimedSchedule{{iiCalendarIntegration::Instant::parse("2026-11-05T10:00:00Z"), iiCalendarIntegration::Instant::parse("2026-11-05T11:00:00Z")}, "UTC"};
    remote.events = {imported};
    workspace.replaceExternal("remote-account", {remote});
    check(workspace.calendars().size() == 3 && workspace.events(remote.id).at(0).title == "External");
    check(workspace.event(imported.id)->title == "External");
    check(workspace.allEvents().size() == 4);
    auto conflicting = remote;
    conflicting.events.front().id = event.id;
    rejects([&]{ workspace.replaceExternal("remote-account", {conflicting}); });
    check(workspace.event(imported.id)->title == "External");
    CalendarEventDraft forbidden; forbidden.calendarId=remote.id; forbidden.title="Edit"; forbidden.start="2026-11-05T10:00:00Z"; forbidden.end="2026-11-05T11:00:00Z";
    const auto remoteDraft = workspace.prepareExternal(forbidden);
    check(remoteDraft.calendarId == remote.id && remoteDraft.title == "Edit" && remoteDraft.kind == iiCalendarIntegration::EventKind::Event);
    forbidden.task = true;
    check(workspace.prepareExternal(forbidden).kind == iiCalendarIntegration::EventKind::Task);
    rejects([&]{ workspace.updateEvent(imported.id, forbidden); });
    rejects([&]{ workspace.createEvent(forbidden); });
    workspace.replaceExternal("remote-account", {});
    check(workspace.calendars().size() == 2 && !workspace.event(imported.id));
    CalendarWorkspace fresh("local-owner");check(fresh.calendars().empty());
    remote.id = "calendar-1";
    imported.id = "event-1"; imported.calendarId = remote.id; remote.events = {imported};
    fresh.replaceExternal("remote-account", {remote});
    auto localCalendar = fresh.createCalendar("Local");
    check(localCalendar.id != remote.id);
    auto withoutCollision = fresh.createEvent(localCalendar.id, "Next", "2026-11-05T10:00:00Z", "2026-11-05T11:00:00Z");
    check(withoutCollision.id != imported.id && fresh.allEvents().size() == 2);
    check(fresh.event(imported.id)->title == "External");
}
