#include "CalendarSession.h"
#include <stdexcept>

using namespace iiCalendarIntegration;
static void check(bool value) { if (!value) throw std::runtime_error("calendar session assertion failed"); }
class Fixture final : public ExternalCalendarProvider {
public:
    int listings = 0;
    int eventWrites = 0, taskWrites = 0, taskListReads = 0;
    std::string id() const override { return "fixture"; }
    std::vector<RemoteCalendar> calendars() override { ++listings; RemoteCalendar item{"one", "Work", {}, {}, "UTC"}; item.readOnly = false; return {item}; }
    std::vector<Event> events(const RemoteCalendar&, TimeRange range) override {
        Event e; e.id="event"; e.title="Planning"; e.schedule=TimedSchedule{range,"UTC"}; return {e};
    }
    Event createEvent(const RemoteCalendar&, const Event& draft) override { ++eventWrites; auto saved = draft; saved.id = "created"; return saved; }
    std::vector<RemoteTaskList> taskLists() override { ++taskListReads; return {{"list", "Tasks", true}}; }
    Event createTask(const RemoteTaskList&, const Event& draft, bool) override { ++taskWrites; auto saved = draft; saved.id = "task"; return saved; }
};

// Explicit selection and unambiguous discovery keep unrelated sources out.
static void appleSourceSelection() {
    std::vector<AppleCalendarSource> sources{{"local", "iCloud", false}, {"mail", "Other server", true}, {"cloud", "iCloud", true}};
    check(chooseAppleCalendarSource(sources) == "cloud");
    check(chooseAppleCalendarSource(sources, "cloud") == "cloud");
    auto rejects = [&](std::string_view preferred) {
        try { (void)chooseAppleCalendarSource(sources, preferred); }
        catch (const ExternalCalendarError& error) { check(error.code() == ExternalCalendarErrorCode::NotFound); return; }
        throw std::runtime_error("Unexpected Apple calendar source selection");
    };
    rejects("local");
    sources.push_back({"duplicate", "iCloud", true});
    rejects("");
    check(chooseAppleCalendarSource(sources, "duplicate") == "duplicate");
    sources.resize(2);
    rejects("");
}

int main() {
    appleSourceSelection();
    CalendarSession session;
    auto provider=std::make_shared<Fixture>();
    bool rejected=false;
    try { session.connect({"external","fixture","Work"},provider); }
    catch(const ExternalCalendarError& e) { rejected=e.code()==ExternalCalendarErrorCode::AuthenticationRequired; }
    check(rejected);
    session.openWorkspace({"org.iisacc.daymark", "owner", "device"});
    check(session.isOpen() && session.accounts().empty());
    auto window=TimeRange{Instant::parse("2026-11-01T00:00:00Z"),Instant::parse("2026-12-01T00:00:00Z")};
    auto account=session.connect({"external","fixture","Work"},provider,window);
    check(account.ownerId == "owner" && !account.primary && provider->listings == 1);
    auto calendars=session.calendars(account.id);
    check(calendars.size()==1 && calendars[0].events.at(0).title=="Planning");
    Event draft; draft.title = "Created"; draft.calendarId = calendars[0].id; draft.schedule = TimedSchedule{window, "UTC"};
    check(session.createEvent(account.id, calendars[0].id, draft).title == "Created");
    auto taskLists = session.taskLists(account.id);
    draft.kind = EventKind::Task;
    check(session.createTask(account.id, calendars[0].id, taskLists.at(0).id, draft).kind == EventKind::Task);
    check(provider->eventWrites == 1 && provider->taskWrites == 1 && provider->listings == 1 && provider->taskListReads == 1);
    auto google=session.connectGoogle([] { return "google-token"; }, [](const CalendarHttpRequest& request) {
        if (request.url.find("userinfo") != std::string::npos) return CalendarHttpResponse{200, R"({"sub":"google-user","name":"Google"})"};
        if (request.url.find("/events") != std::string::npos) return CalendarHttpResponse{200, R"({"items":[]})"};
        return CalendarHttpResponse{200, R"({"items":[{"id":"g","summary":"Google calendar","timeZone":"UTC"}]})"};
    });
    auto outlook=session.connectMicrosoft([] { return "outlook-token"; }, [](const CalendarHttpRequest& request) {
        if (request.url.find("$select=id") != std::string::npos) return CalendarHttpResponse{200, R"({"id":"outlook-user","displayName":"Outlook"})"};
        if (request.url.find("calendarView") != std::string::npos) return CalendarHttpResponse{200, R"({"value":[]})"};
        return CalendarHttpResponse{200, R"({"value":[{"id":"o","name":"Outlook calendar"}]})"};
    });
    check(session.synchronize(google.id, window).size() == 1);
    check(session.synchronize(outlook.id, window).size() == 1);
    auto document=session.connectionDocument();
    check(document.find("google-token") == std::string::npos && document.find("outlook-token") == std::string::npos);
    CalendarSession restored; restored.openWorkspace({"org.iisacc.daymark", "owner", "device"});
    restored.restoreConnections(document); check(restored.accounts().size()==3);
    session.setEnabled(account.id,false); check(session.calendars(account.id).empty());
    session.signOut(); check(!session.isOpen() && session.accounts().empty());
}
