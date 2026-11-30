#include "ICloudCalendar.h"
#include "CalendarSession.h"
#include <stdexcept>
#include <string>
#include <vector>

using namespace daymark;
using namespace iiCalendarIntegration;
static void require(bool value, const char* message) { if (!value) throw std::runtime_error(message); }
static void rejects(const std::function<void()>& operation) {
    bool failed = false; try { operation(); } catch (const std::exception&) { failed = true; }
    require(failed, "Invalid iCloud response was accepted");
}

int main() {
    const std::string principal = R"(<?xml version="1.0"?><D:multistatus xmlns:D="DAV:"><D:response><D:href>/</D:href><D:propstat><D:prop><D:current-user-principal><D:href>/123/principal/</D:href></D:current-user-principal></D:prop><D:status>HTTP/1.1 200 OK</D:status></D:propstat></D:response></D:multistatus>)";
    const std::string home = R"(<d:multistatus xmlns:d="DAV:" xmlns:c="urn:ietf:params:xml:ns:caldav"><d:response><d:propstat><d:prop><c:calendar-home-set><d:href>/123/calendars/</d:href></c:calendar-home-set></d:prop><d:status>HTTP/1.1 200 OK</d:status></d:propstat></d:response></d:multistatus>)";
    const std::string listing = R"(<d:multistatus xmlns:d="DAV:" xmlns:c="urn:ietf:params:xml:ns:caldav"><d:response><d:href>/123/calendars/a/</d:href><d:propstat><d:prop><d:resourcetype><d:collection/><c:calendar/></d:resourcetype><d:displayname>Work &amp; Home</d:displayname></d:prop><d:status>HTTP/1.1 200 OK</d:status></d:propstat></d:response><d:response><d:href>/123/calendars/tasks/</d:href><d:propstat><d:prop><d:resourcetype><d:collection/><c:calendar/></d:resourcetype><c:supported-calendar-component-set><c:comp name="VTODO"/></c:supported-calendar-component-set></d:prop><d:status>HTTP/1.1 200 OK</d:status></d:propstat></d:response><d:response><d:href>/123/calendars/</d:href><d:propstat><d:prop><d:resourcetype><d:collection/></d:resourcetype></d:prop><d:status>HTTP/1.1 200 OK</d:status></d:propstat></d:response></d:multistatus>)";
    const std::string events = R"(<d:multistatus xmlns:d="DAV:" xmlns:c="urn:ietf:params:xml:ns:caldav"><d:response><d:href>/123/calendars/a/one.ics</d:href><d:propstat><d:prop><d:getetag>"etag-1"</d:getetag><c:calendar-data><![CDATA[BEGIN:VCALENDAR
VERSION:2.0
BEGIN:VEVENT
UID:meeting-one
DTSTART:20261129T010000Z
DTEND:20261129T020000Z
SUMMARY:First\, meeting
DESCRIPTION:Line one\nline two
LOCATION:Office
END:VEVENT
BEGIN:VEVENT
UID:meeting-one
RECURRENCE-ID:20261130T010000Z
DTSTART:20261130T010000Z
DTEND:20261130T020000Z
SUMMARY:Repeated
END:VEVENT
END:VCALENDAR
]]></c:calendar-data></d:prop><d:status>HTTP/1.1 200 OK</d:status></d:propstat></d:response><d:response><d:href>/123/calendars/a/all-day.ics</d:href><d:propstat><d:prop><d:getetag>"etag-2"</d:getetag><c:calendar-data><![CDATA[BEGIN:VCALENDAR
VERSION:2.0
BEGIN:VEVENT
UID:all-day
DTSTART;VALUE=DATE:20261125
DURATION:P3D
SUMMARY:Three-day event
END:VEVENT
END:VCALENDAR
]]></c:calendar-data></d:prop><d:status>HTTP/1.1 200 OK</d:status></d:propstat></d:response></d:multistatus>)";
    std::vector<ICloudRequest> calls;
    ICloudTransport transport = [&](const ICloudRequest& request, std::string_view account, std::string_view password) {
        require(account == "person@example.test" && password == "fixture-app-password", "Credentials were not supplied to the transport");
        require(request.url.find("fixture-app-password") == std::string::npos && request.url.find("person@example.test") == std::string::npos,
                "Credentials appeared in the URL");
        calls.push_back(request);
        if (request.url == "https://caldav.icloud.com/") return ICloudResponse{307, {}, "https://p62-caldav.icloud.com/"};
        if (request.url == "https://p62-caldav.icloud.com/") return ICloudResponse{207, principal, {}};
        if (request.url == "https://p62-caldav.icloud.com/123/principal/") return ICloudResponse{207, home, {}};
        if (request.url == "https://p62-caldav.icloud.com/123/calendars/") return ICloudResponse{207, listing, {}};
        if (request.url == "https://p62-caldav.icloud.com/123/calendars/a/") {
            require(request.method == "REPORT" && request.body.find("expand") != std::string::npos, "Recurring events were not requested expanded");
            return ICloudResponse{207, events, {}};
        }
        throw std::runtime_error("Unexpected iCloud fixture request");
    };
    ICloudCalendarProvider provider("person@example.test", "fixture-app-password", transport, "Asia/Seoul");
    require(provider.principal() == "https://p62-caldav.icloud.com/123/principal/", "Authenticated principal was not discovered");
    const auto calendars = provider.calendars();
    require(calendars.size() == 1 && calendars[0].title == "Work & Home" && calendars[0].readOnly, "Calendar collection was not discovered safely");
    const auto items = provider.events(calendars.front(), {Instant::parse("2026-11-01T00:00:00Z"), Instant::parse("2026-12-01T00:00:00Z")});
    require(items.size() == 3 && items[0].id != items[1].id && items[0].title == "First, meeting" &&
            items[0].description == "Line one\nline two" && items[0].location.name == "Office" &&
            items[0].range() && items[0].range()->start == Instant::parse("2026-11-29T01:00:00Z"), "Expanded events were not preserved");
    const auto* allDay = std::get_if<AllDaySchedule>(&items[2].schedule);
    require(allDay && allDay->start == Date(2026, 11, 25) && allDay->end == Date(2026, 11, 28) && allDay->zone == "Asia/Seoul",
            "An all-day duration was shortened");
    require(calls.size() == 5, "Unexpected iCloud discovery request count");
    rejects([&] { (void)provider.createEvent(calendars.front(), {}); });
    require(calls.size() == 5, "An unsupported write contacted iCloud");
    int requests = 0;
    ICloudCalendarProvider redirected("person@example.test", "fixture-app-password", [&](const auto&, auto, auto) {
        ++requests; return ICloudResponse{302, {}, "https://attacker.example/credentials"};
    });
    rejects([&] { (void)redirected.principal(); });
    require(requests == 1, "Credentials were sent to a non-iCloud redirect");
    ICloudCalendarProvider otherAppleHost("person@example.test", "fixture-app-password", [](const auto&, auto, auto) {
        return ICloudResponse{302, {}, "https://www.icloud.com/"};
    });
    rejects([&] { (void)otherAppleHost.principal(); });
    ICloudCalendarProvider denied("person@example.test", "fixture-app-password", [](const auto&, auto, auto) { return ICloudResponse{401, {}, {}}; });
    rejects([&] { (void)denied.calendars(); });
    ICloudCalendarProvider multipleHomes("person@example.test", "fixture-app-password", [&](const auto& request, auto, auto) {
        if (request.url == "https://caldav.icloud.com/") return ICloudResponse{207, principal, {}};
        return ICloudResponse{207, R"(<d:multistatus xmlns:d="DAV:" xmlns:c="urn:ietf:params:xml:ns:caldav"><d:response><d:propstat><d:prop><c:calendar-home-set><d:href>/one/</d:href><d:href>/two/</d:href></c:calendar-home-set></d:prop><d:status>HTTP/1.1 200 OK</d:status></d:propstat></d:response></d:multistatus>)", {}};
    });
    rejects([&] { (void)multipleHomes.calendars(); });
    CalendarSession session;
    session.openWorkspace({"test.daymark", "owner", "device"});
    auto connected = std::make_shared<ICloudCalendarProvider>("person@example.test", "fixture-app-password", transport, "Asia/Seoul");
    const auto account = session.connect({connected->principal(), "icloud", "Fixture"}, connected,
        TimeRange{Instant::parse("2026-11-01T00:00:00Z"), Instant::parse("2026-12-01T00:00:00Z")});
    const auto snapshots = session.calendars(account.id);
    require(snapshots.size() == 1 && snapshots[0].events.size() == 3 && snapshots[0].remote.readOnly,
            "The calendar session did not publish the complete validated iCloud snapshot");
}
