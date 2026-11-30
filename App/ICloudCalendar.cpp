#include "ICloudCalendar.h"
#include "ThirdParty/tinyxml2/tinyxml2.h"
#include <curl/curl.h>
#include <algorithm>
#include <cctype>
#include <limits>
#include <memory>
#include <set>
#include <stdexcept>
#include <utility>

namespace daymark {
namespace {
using namespace iiCalendarIntegration;
using namespace tinyxml2;
constexpr std::string_view dav = "DAV:", caldav = "urn:ietf:params:xml:ns:caldav";
constexpr std::size_t maximumResponse = 16 * 1024 * 1024;
[[noreturn]] void fail(ExternalCalendarErrorCode code, const char* message) { throw ExternalCalendarError(code, message); }

// Resolve URLs before making a request. Credentials never follow a redirect or
// server-supplied href outside an Apple iCloud HTTPS endpoint.
std::string resolve(std::string_view base, std::string_view reference) {
    if (reference.empty() || reference.size() > 8192 || reference.find_first_of("\r\n\t") != reference.npos)
        fail(ExternalCalendarErrorCode::InvalidResponse, "Invalid iCloud calendar URL");
    std::unique_ptr<CURLU, decltype(&curl_url_cleanup)> url(curl_url(), curl_url_cleanup);
    if (!url || curl_url_set(url.get(), CURLUPART_URL, std::string(base).c_str(), 0) != CURLUE_OK ||
        curl_url_set(url.get(), CURLUPART_URL, std::string(reference).c_str(), 0) != CURLUE_OK)
        fail(ExternalCalendarErrorCode::InvalidResponse, "Invalid iCloud calendar URL");
    auto part = [&](CURLUPart key) {
        char* raw = nullptr; const auto result = curl_url_get(url.get(), key, &raw, 0);
        std::unique_ptr<char, decltype(&curl_free)> value(raw, curl_free);
        return result == CURLUE_OK && value ? std::string(value.get()) : std::string{};
    };
    auto host = part(CURLUPART_HOST);
    std::transform(host.begin(), host.end(), host.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    const auto port = part(CURLUPART_PORT);
    constexpr std::string_view shardSuffix = "-caldav.icloud.com";
    const bool shard = host.starts_with('p') && host.ends_with(shardSuffix) && host.size() > 1 + shardSuffix.size() &&
        std::all_of(host.begin() + 1, host.end() - static_cast<std::ptrdiff_t>(shardSuffix.size()),
                    [](unsigned char c) { return c >= '0' && c <= '9'; });
    if (part(CURLUPART_SCHEME) != "https" || (host != "caldav.icloud.com" && !shard) ||
        (!port.empty() && port != "443") || !part(CURLUPART_USER).empty() || !part(CURLUPART_PASSWORD).empty() ||
        !part(CURLUPART_FRAGMENT).empty())
        fail(ExternalCalendarErrorCode::InvalidResponse, "iCloud returned an unsafe calendar URL");
    const auto result = part(CURLUPART_URL);
    if (result.empty()) fail(ExternalCalendarErrorCode::InvalidResponse, "Invalid iCloud calendar URL");
    return result;
}

std::string_view localName(const char* name) {
    const std::string_view value = name ? name : "";
    const auto colon = value.find(':');
    return colon == value.npos ? value : value.substr(colon + 1);
}
// Prefixes may differ across WebDAV servers; resolve their in-scope namespace
// declarations instead of treating a matching local name as sufficient.
std::string elementNamespace(const XMLElement* element) {
    const std::string_view name = element->Name(); const auto colon = name.find(':');
    const auto attribute = colon == name.npos ? std::string("xmlns") : "xmlns:" + std::string(name.substr(0, colon));
    for (auto* node = element; node; node = node->Parent() ? node->Parent()->ToElement() : nullptr)
        if (const auto* value = node->Attribute(attribute.c_str())) return value;
    return {};
}
bool named(const XMLElement* value, std::string_view ns, std::string_view name) {
    return value && localName(value->Name()) == name && elementNamespace(value) == ns;
}
const XMLElement* child(const XMLElement* parent, std::string_view ns, std::string_view name) {
    if (!parent) return nullptr;
    for (auto* item = parent->FirstChildElement(); item; item = item->NextSiblingElement()) if (named(item, ns, name)) return item;
    return nullptr;
}
std::string content(const XMLElement* element) {
    std::string result;
    if (element) for (auto* node = element->FirstChild(); node; node = node->NextSibling())
        if (const auto* text = node->ToText()) result += text->Value();
    return result;
}
const XMLElement* successfulProperties(const XMLElement* response) {
    for (auto* item = response ? response->FirstChildElement() : nullptr; item; item = item->NextSiblingElement()) {
        if (!named(item, dav, "propstat")) continue;
        const auto status = content(child(item, dav, "status"));
        if (status.find(" 200 ") != std::string::npos) return child(item, dav, "prop");
    }
    return nullptr;
}
struct Xml final {
    XMLDocument document;
    explicit Xml(const std::string& body) {
        if (body.size() > maximumResponse || body.find("<!DOCTYPE") != std::string::npos || body.find("<!ENTITY") != std::string::npos ||
            document.Parse(body.data(), body.size()) != XML_SUCCESS || !named(document.RootElement(), dav, "multistatus"))
            fail(ExternalCalendarErrorCode::InvalidResponse, "Invalid iCloud calendar response");
    }
};
std::string propertyHref(const std::string& body, std::string_view ns, std::string_view name) {
    Xml xml(body);
    for (auto* response = xml.document.RootElement()->FirstChildElement(); response; response = response->NextSiblingElement()) {
        if (!named(response, dav, "response")) continue;
        const auto* property = child(successfulProperties(response), ns, name);
        const auto* first = child(property, dav, "href");
        if (first) for (auto* other = first->NextSiblingElement(); other; other = other->NextSiblingElement())
            if (named(other, dav, "href")) fail(ExternalCalendarErrorCode::Unsupported, "Multiple iCloud account paths are not supported");
        const auto value = content(first);
        if (!value.empty()) return value;
    }
    fail(ExternalCalendarErrorCode::InvalidResponse, "iCloud did not return the required account information");
}
std::string compact(Instant time, bool roundUp = false) {
    if (roundUp && time.fraction()) {
        if (time.seconds() == std::numeric_limits<std::int64_t>::max()) fail(ExternalCalendarErrorCode::LimitExceeded, "iCloud time range is too large");
        time = Instant(time.seconds() + 1);
    } else time = Instant(time.seconds());
    auto value = time.toString();
    value.erase(std::remove_if(value.begin(), value.end(), [](char c) { return c == '-' || c == ':'; }), value.end());
    return value;
}
std::string dateText(std::string_view value) {
    if (value.size() != 8 || !std::all_of(value.begin(), value.end(), [](unsigned char c) { return std::isdigit(c); }))
        fail(ExternalCalendarErrorCode::InvalidResponse, "Invalid iCloud event date");
    return std::string(value.substr(0, 4)) + '-' + std::string(value.substr(4, 2)) + '-' + std::string(value.substr(6, 2));
}
std::string decoded(std::string_view value) {
    std::string out;
    for (std::size_t i = 0; i < value.size(); ++i) {
        if (value[i] != '\\') { out += value[i]; continue; }
        if (++i == value.size()) fail(ExternalCalendarErrorCode::InvalidResponse, "Invalid iCloud event text");
        const auto next = value[i];
        if (next == 'n' || next == 'N') out += '\n';
        else if (next == '\\' || next == ';' || next == ',') out += next;
        else fail(ExternalCalendarErrorCode::InvalidResponse, "Invalid iCloud event text");
    }
    return out;
}
struct Property { std::string name, parameters, value; };
std::vector<std::string> lines(std::string_view input) {
    std::vector<std::string> result;
    while (!input.empty()) {
        const auto end = input.find('\n'); auto line = input.substr(0, end);
        if (!line.empty() && line.back() == '\r') line.remove_suffix(1);
        if (!line.empty() && (line.front() == ' ' || line.front() == '\t')) {
            if (result.empty()) fail(ExternalCalendarErrorCode::InvalidResponse, "Invalid folded iCloud event");
            result.back() += line.substr(1);
        } else result.emplace_back(line);
        if (end == input.npos) break;
        input.remove_prefix(end + 1);
    }
    return result;
}
Property property(const std::string& line) {
    bool quoted = false; std::size_t colon = std::string::npos;
    for (std::size_t i = 0; i < line.size(); ++i) {
        if (line[i] == '"') quoted = !quoted;
        else if (line[i] == ':' && !quoted) { colon = i; break; }
    }
    if (colon == line.npos || quoted) fail(ExternalCalendarErrorCode::InvalidResponse, "Invalid iCloud event property");
    const auto first = line.substr(0, colon); const auto semicolon = first.find(';');
    auto name = first.substr(0, semicolon);
    std::transform(name.begin(), name.end(), name.begin(), [](unsigned char c) { return static_cast<char>(std::toupper(c)); });
    return {std::move(name), semicolon == first.npos ? std::string{} : first.substr(semicolon + 1), line.substr(colon + 1)};
}
std::string parameter(const Property& item, std::string_view name) {
    auto params = std::string_view(item.parameters);
    while (!params.empty()) {
        const auto end = params.find(';'); const auto piece = params.substr(0, end); const auto equal = piece.find('=');
        if (equal != piece.npos && piece.substr(0, equal) == name) {
            auto value = piece.substr(equal + 1);
            if (value.size() >= 2 && value.front() == '"' && value.back() == '"') { value.remove_prefix(1); value.remove_suffix(1); }
            return std::string(value);
        }
        if (end == params.npos) break; params.remove_prefix(end + 1);
    }
    return {};
}
Instant timed(const Property& item) {
    const std::string_view value(item.value);
    if ((value.size() != 15 && value.size() != 16) || value[8] != 'T')
        fail(ExternalCalendarErrorCode::InvalidResponse, "Invalid iCloud event time");
    const auto date = dateText(value.substr(0, 8));
    const auto clock = std::string(value.substr(9, 2)) + ':' + std::string(value.substr(11, 2)) + ':' + std::string(value.substr(13, 2));
    if (value.size() == 16 && value.back() == 'Z') return Instant::parse(date + 'T' + clock + 'Z');
    const auto zone = parameter(item, "TZID");
    if (zone.empty()) fail(ExternalCalendarErrorCode::Unsupported, "A floating iCloud event time needs an explicit time zone");
    return TimeZone(zone).resolve({Date::parse(date), Time::parse(clock)}, AmbiguousTime::Earlier, MissingTime::ShiftForward);
}
// iCalendar durations use weeks or day/time components, never months. Bound
// arithmetic before constructing an SDK Duration or advancing an all-day date.
std::int64_t eventDuration(std::string_view value) {
    if (!value.empty() && value.front() == '+') value.remove_prefix(1);
    if (value.empty() || value.front() != 'P') fail(ExternalCalendarErrorCode::InvalidResponse, "Invalid iCloud event duration");
    value.remove_prefix(1); bool time = false, any = false, weeks = false; int order = -1; std::int64_t total = 0;
    while (!value.empty()) {
        if (value.front() == 'T' && !time && !weeks) { time = true; value.remove_prefix(1); continue; }
        std::int64_t number = 0; std::size_t digits = 0;
        while (digits < value.size() && value[digits] >= '0' && value[digits] <= '9') {
            if (number > 10000000) fail(ExternalCalendarErrorCode::LimitExceeded, "iCloud event duration is too large");
            number = number * 10 + (value[digits++] - '0');
        }
        if (!digits || digits == value.size()) fail(ExternalCalendarErrorCode::InvalidResponse, "Invalid iCloud event duration");
        const char unit = value[digits]; value.remove_prefix(digits + 1);
        const int rank = !time && unit == 'W' ? 0 : !time && unit == 'D' ? 1 : time && unit == 'H' ? 2 : time && unit == 'M' ? 3 : time && unit == 'S' ? 4 : -1;
        if (rank < 0 || rank <= order || weeks || (rank == 0 && (any || !value.empty())))
            fail(ExternalCalendarErrorCode::InvalidResponse, "Invalid iCloud event duration");
        const std::int64_t scale = rank == 0 ? 604800 : rank == 1 ? 86400 : rank == 2 ? 3600 : rank == 3 ? 60 : 1;
        if (number > (std::numeric_limits<std::int64_t>::max() - total) / scale) fail(ExternalCalendarErrorCode::LimitExceeded, "iCloud event duration is too large");
        total += number * scale; any = true; weeks = rank == 0; order = rank;
    }
    if (!any || (time && order < 2)) fail(ExternalCalendarErrorCode::InvalidResponse, "Invalid iCloud event duration");
    return total;
}
std::vector<Event> parseEvents(const std::string& ical, const std::string& href, const std::string& etag, const std::string& zone) {
    std::vector<Event> result; std::vector<Property> properties; int calendar = 0, event = 0, nested = 0;
    for (const auto& line : lines(ical)) {
        if (line.empty()) continue;
        const auto item = property(line);
        if (item.name == "BEGIN" && item.value == "VCALENDAR") { if (calendar++) fail(ExternalCalendarErrorCode::InvalidResponse, "Invalid iCloud calendar object"); continue; }
        if (item.name == "END" && item.value == "VCALENDAR") { if (calendar != 1 || event || nested) fail(ExternalCalendarErrorCode::InvalidResponse, "Invalid iCloud calendar object"); calendar = 2; continue; }
        if (calendar != 1) fail(ExternalCalendarErrorCode::InvalidResponse, "Invalid iCloud calendar object");
        if (item.name == "BEGIN") {
            if (item.value == "VEVENT" && !event && !nested) { event = 1; properties.clear(); }
            else ++nested;
            continue;
        }
        if (item.name == "END") {
            if (nested) { --nested; continue; }
            if (item.value != "VEVENT" || !event) fail(ExternalCalendarErrorCode::InvalidResponse, "Invalid iCloud calendar object");
            event = 0;
            auto find = [&](std::string_view name) -> const Property* {
                const Property* found = nullptr;
                for (const auto& p : properties) if (p.name == name) { if (found) fail(ExternalCalendarErrorCode::InvalidResponse, "Duplicate iCloud event property"); found = &p; }
                return found;
            };
            const auto* uid = find("UID"), *start = find("DTSTART"), *end = find("DTEND"), *duration = find("DURATION"), *recurrence = find("RECURRENCE-ID");
            const auto* status = find("STATUS");
            if (status && status->value == "CANCELLED") continue;
            if (!uid || uid->value.empty() || !start) fail(ExternalCalendarErrorCode::InvalidResponse, "Missing iCloud event identity or start");
            if (end && duration) fail(ExternalCalendarErrorCode::InvalidResponse, "An iCloud event has two end times");
            if (find("RRULE") || find("RDATE") || find("EXDATE") || find("EXRULE"))
                fail(ExternalCalendarErrorCode::Unsupported, "iCloud did not expand a recurring event");
            Event entry; entry.id = href + '#' + (recurrence ? recurrence->value : std::string("master"));
            if (entry.id.size() > 4096) fail(ExternalCalendarErrorCode::LimitExceeded, "iCloud event identity is too long");
            if (const auto* p = find("SUMMARY")) entry.title = decoded(p->value);
            if (entry.title.empty()) entry.title = "Untitled event";
            if (const auto* p = find("DESCRIPTION")) entry.description = decoded(p->value);
            if (const auto* p = find("LOCATION")) entry.location.name = decoded(p->value);
            if (const auto* p = find("URL")) entry.url = p->value;
            if (const auto* p = find("TRANSP")) entry.busy = p->value != "TRANSPARENT";
            if (status && status->value == "TENTATIVE") entry.status = EventStatus::Tentative;
            if (start->value.size() == 8 || parameter(*start, "VALUE") == "DATE") {
                const auto first = Date::parse(dateText(start->value));
                const auto seconds = duration ? eventDuration(duration->value) : 86400;
                if (duration && seconds % 86400 != 0) fail(ExternalCalendarErrorCode::InvalidResponse, "Invalid all-day event duration");
                const auto last = end ? Date::parse(dateText(end->value)) : first.addDays(seconds / 86400);
                if (last <= first) fail(ExternalCalendarErrorCode::InvalidResponse, "Invalid iCloud all-day event");
                entry.schedule = AllDaySchedule{first, last, zone};
            } else {
                const auto first = timed(*start), last = end ? timed(*end) : duration ? first + Duration(eventDuration(duration->value)) : first;
                if (last < first) fail(ExternalCalendarErrorCode::InvalidResponse, "Invalid iCloud event duration");
                entry.schedule = TimedSchedule{{first, last}, "UTC"};
            }
            entry.properties["external.icalHref"] = href;
            entry.properties["external.icalUid"] = uid->value;
            if (!etag.empty()) entry.properties["external.version"] = etag;
            result.push_back(std::move(entry));
            continue;
        }
        if (event && nested == 0) properties.push_back(item);
    }
    if (calendar != 2 || event || nested) fail(ExternalCalendarErrorCode::InvalidResponse, "Incomplete iCloud calendar object");
    return result;
}
struct Receive { std::string body, location; bool tooLarge = false; };
// Each production transport owns one balanced libcurl initialization. Copies
// share its lifetime so a request cannot outlive the corresponding cleanup.
struct CurlScope final {
    CurlScope() { if (curl_global_init(CURL_GLOBAL_DEFAULT) != CURLE_OK) fail(ExternalCalendarErrorCode::Transport, "Could not initialize iCloud HTTPS"); }
    ~CurlScope() { curl_global_cleanup(); }
};
std::size_t bodyCallback(char* data, std::size_t size, std::size_t count, void* context) noexcept {
    auto& result = *static_cast<Receive*>(context);
    if (size && count > std::numeric_limits<std::size_t>::max() / size) { result.tooLarge = true; return 0; }
    const auto bytes = size * count;
    if (bytes > maximumResponse - result.body.size()) { result.tooLarge = true; return 0; }
    try { result.body.append(data, bytes); return bytes; } catch (...) { return 0; }
}
std::size_t headerCallback(char* data, std::size_t size, std::size_t count, void* context) noexcept {
    if (size && count > std::numeric_limits<std::size_t>::max() / size) return 0;
    const auto bytes = size * count;
    try {
        std::string_view line(data, bytes);
        constexpr std::string_view key = "location:";
        if (line.size() >= key.size() && std::equal(key.begin(), key.end(), line.begin(), [](char a, unsigned char b) { return a == std::tolower(b); })) {
            line.remove_prefix(key.size());
            while (!line.empty() && (line.front() == ' ' || line.front() == '\t')) line.remove_prefix(1);
            while (!line.empty() && (line.back() == '\r' || line.back() == '\n' || line.back() == ' ')) line.remove_suffix(1);
            if (line.size() > 8192) return 0;
            static_cast<Receive*>(context)->location.assign(line);
        }
        return bytes;
    } catch (...) { return 0; }
}
} // namespace

ICloudCalendarProvider::ICloudCalendarProvider(std::string account, std::string password, ICloudTransport transport, std::string displayZone)
    : account_(std::move(account)), password_(std::move(password)), displayZone_(std::move(displayZone)), transport_(std::move(transport)) {
    const auto invalid = [](const std::string& value) { return value.empty() || value.size() > 1024 || std::any_of(value.begin(), value.end(), [](unsigned char c) { return c < 0x20 || c == 0x7f; }); };
    if (invalid(account_) || invalid(password_) || !transport_) throw std::invalid_argument("iCloud account and app-specific password are required");
    (void)TimeZone(displayZone_);
}
ICloudResponse ICloudCalendarProvider::request(ICloudRequest request) {
    request.url = resolve("https://caldav.icloud.com/", request.url);
    for (int redirects = 0; redirects <= 5; ++redirects) {
        auto response = transport_(request, account_, password_);
        if (response.status >= 300 && response.status < 400) {
            if (redirects == 5) fail(ExternalCalendarErrorCode::LimitExceeded, "Too many iCloud redirects");
            request.url = resolve(request.url, response.location); continue;
        }
        if (response.status == 401) fail(ExternalCalendarErrorCode::AuthenticationRequired, "iCloud did not accept the account or app-specific password");
        if (response.status == 403) fail(ExternalCalendarErrorCode::PermissionDenied, "iCloud denied calendar access");
        if (response.status == 429) fail(ExternalCalendarErrorCode::RateLimited, "iCloud temporarily limited calendar access");
        if (response.status != 207) fail(ExternalCalendarErrorCode::Transport, "iCloud calendar request failed");
        if (response.body.size() > maximumResponse) fail(ExternalCalendarErrorCode::LimitExceeded, "iCloud calendar response is too large");
        response.location = request.url;
        return response;
    }
    fail(ExternalCalendarErrorCode::Transport, "iCloud calendar request failed");
}
void ICloudCalendarProvider::discover() {
    if (!principal_.empty() && !home_.empty()) return;
    ICloudRequest root{"https://caldav.icloud.com/", "PROPFIND", R"(<?xml version="1.0"?><d:propfind xmlns:d="DAV:"><d:prop><d:current-user-principal/></d:prop></d:propfind>)", {{"Depth", "0"}, {"Content-Type", "application/xml; charset=utf-8"}}};
    // A shard redirect changes the base for the principal's relative href.
    // request() returns the effective URL separately via its private header.
    auto response = request(std::move(root));
    auto base = response.location.empty() ? std::string("https://caldav.icloud.com/") : response.location;
    const auto principal = resolve(base, propertyHref(response.body, dav, "current-user-principal"));
    ICloudRequest query{principal, "PROPFIND", R"(<?xml version="1.0"?><d:propfind xmlns:d="DAV:" xmlns:c="urn:ietf:params:xml:ns:caldav"><d:prop><c:calendar-home-set/></d:prop></d:propfind>)", {{"Depth", "0"}, {"Content-Type", "application/xml; charset=utf-8"}}};
    auto found = request(std::move(query));
    const auto home = resolve(found.location.empty() ? principal : found.location, propertyHref(found.body, caldav, "calendar-home-set"));
    principal_ = principal; home_ = home;
}
std::string ICloudCalendarProvider::principal() { discover(); return principal_; }
std::string ICloudCalendarProvider::id() const { return "icloud"; }
std::vector<RemoteCalendar> ICloudCalendarProvider::calendars() {
    discover();
    ICloudRequest query{home_, "PROPFIND", R"(<?xml version="1.0"?><d:propfind xmlns:d="DAV:" xmlns:c="urn:ietf:params:xml:ns:caldav"><d:prop><d:resourcetype/><d:displayname/><c:supported-calendar-component-set/></d:prop></d:propfind>)", {{"Depth", "1"}, {"Content-Type", "application/xml; charset=utf-8"}}};
    auto response = request(std::move(query)); Xml xml(response.body); std::vector<RemoteCalendar> result; std::set<std::string> ids;
    for (auto* row = xml.document.RootElement()->FirstChildElement(); row; row = row->NextSiblingElement()) {
        if (!named(row, dav, "response")) continue;
        const auto* props = successfulProperties(row);
        if (!props || !child(props, dav, "resourcetype")) fail(ExternalCalendarErrorCode::InvalidResponse, "iCloud returned an incomplete calendar list");
        if (!child(child(props, dav, "resourcetype"), caldav, "calendar")) continue;
        if (const auto* components = child(props, caldav, "supported-calendar-component-set")) {
            bool events = false;
            for (auto* component = components->FirstChildElement(); component; component = component->NextSiblingElement())
                if (named(component, caldav, "comp") && component->Attribute("name") && std::string_view(component->Attribute("name")) == "VEVENT") events = true;
            if (!events) continue;
        }
        const auto href = content(child(row, dav, "href"));
        auto id = resolve(response.location.empty() ? home_ : response.location, href);
        if (!ids.insert(id).second || ids.size() > 1000) fail(ExternalCalendarErrorCode::InvalidResponse, "Invalid iCloud calendar list");
        auto title = content(child(props, dav, "displayname"));
        if (title.empty()) title = "iCloud Calendar";
        RemoteCalendar calendar; calendar.id = std::move(id); calendar.title = std::move(title); calendar.zone = displayZone_;
        calendar.readOnly = true; result.push_back(std::move(calendar));
    }
    return result;
}
std::vector<Event> ICloudCalendarProvider::events(const RemoteCalendar& calendar, TimeRange window) {
    window.validate();
    const auto start = compact(window.start), end = compact(window.end, true);
    ICloudRequest query{resolve(home_, calendar.id), "REPORT", "<?xml version=\"1.0\"?><c:calendar-query xmlns:d=\"DAV:\" xmlns:c=\"urn:ietf:params:xml:ns:caldav\"><d:prop><d:getetag/><c:calendar-data><c:expand start=\"" + start + "\" end=\"" + end + "\"/></c:calendar-data></d:prop><c:filter><c:comp-filter name=\"VCALENDAR\"><c:comp-filter name=\"VEVENT\"><c:time-range start=\"" + start + "\" end=\"" + end + "\"/></c:comp-filter></c:comp-filter></c:filter></c:calendar-query>", {{"Depth", "1"}, {"Content-Type", "application/xml; charset=utf-8"}}};
    auto response = request(std::move(query)); Xml xml(response.body); std::vector<Event> result; std::set<std::string> ids;
    for (auto* row = xml.document.RootElement()->FirstChildElement(); row; row = row->NextSiblingElement()) {
        if (!named(row, dav, "response")) continue;
        const auto* props = successfulProperties(row); const auto* data = child(props, caldav, "calendar-data");
        if (!data) fail(ExternalCalendarErrorCode::InvalidResponse, "iCloud returned an incomplete event");
        const auto href = resolve(response.location.empty() ? calendar.id : response.location, content(child(row, dav, "href")));
        auto items = parseEvents(content(data), href, content(child(props, dav, "getetag")), calendar.zone);
        for (auto& item : items) {
            if (!ids.insert(item.id).second || ids.size() > 10000) fail(ExternalCalendarErrorCode::InvalidResponse, "Invalid iCloud event list");
            result.push_back(std::move(item));
        }
    }
    return result;
}
ICloudTransport iCloudHttpsTransport() {
    auto lifetime = std::make_shared<CurlScope>();
    return [lifetime](const ICloudRequest& request, std::string_view account, std::string_view password) {
        (void)lifetime;
        const auto url = resolve("https://caldav.icloud.com/", request.url);
        std::unique_ptr<CURL, decltype(&curl_easy_cleanup)> handle(curl_easy_init(), curl_easy_cleanup);
        if (!handle) fail(ExternalCalendarErrorCode::Transport, "Could not start iCloud HTTPS");
        curl_slist* raw = nullptr;
        for (const auto& [name, value] : request.headers) {
            if (name.find_first_of("\r\n:") != name.npos || value.find_first_of("\r\n") != value.npos) { curl_slist_free_all(raw); fail(ExternalCalendarErrorCode::InvalidResponse, "Invalid iCloud request header"); }
            auto* next = curl_slist_append(raw, (name + ": " + value).c_str());
            if (!next) { curl_slist_free_all(raw); throw std::bad_alloc(); } raw = next;
        }
        std::unique_ptr<curl_slist, decltype(&curl_slist_free_all)> headers(raw, curl_slist_free_all);
        const std::string username(account), secret(password); Receive receive;
        auto option = [&](CURLoption key, auto value) { if (curl_easy_setopt(handle.get(), key, value) != CURLE_OK) fail(ExternalCalendarErrorCode::Transport, "Could not configure iCloud HTTPS"); };
        option(CURLOPT_URL, url.c_str()); option(CURLOPT_HTTPHEADER, headers.get()); option(CURLOPT_CUSTOMREQUEST, request.method.c_str());
        option(CURLOPT_USERNAME, username.c_str()); option(CURLOPT_PASSWORD, secret.c_str()); option(CURLOPT_HTTPAUTH, CURLAUTH_BASIC);
        option(CURLOPT_POSTFIELDS, request.body.data()); option(CURLOPT_POSTFIELDSIZE_LARGE, static_cast<curl_off_t>(request.body.size()));
        option(CURLOPT_PROTOCOLS_STR, "https"); option(CURLOPT_FOLLOWLOCATION, 0L); option(CURLOPT_SSL_VERIFYPEER, 1L); option(CURLOPT_SSL_VERIFYHOST, 2L);
        option(CURLOPT_CONNECTTIMEOUT_MS, 10000L); option(CURLOPT_TIMEOUT_MS, 30000L); option(CURLOPT_NOSIGNAL, 1L);
        option(CURLOPT_WRITEFUNCTION, &bodyCallback); option(CURLOPT_WRITEDATA, &receive);
        option(CURLOPT_HEADERFUNCTION, &headerCallback); option(CURLOPT_HEADERDATA, &receive);
        const auto status = curl_easy_perform(handle.get());
        if (receive.tooLarge) fail(ExternalCalendarErrorCode::LimitExceeded, "iCloud response is too large");
        if (status != CURLE_OK) fail(ExternalCalendarErrorCode::Transport, "iCloud HTTPS request failed");
        long code = 0; if (curl_easy_getinfo(handle.get(), CURLINFO_RESPONSE_CODE, &code) != CURLE_OK) fail(ExternalCalendarErrorCode::Transport, "iCloud HTTPS status unavailable");
        return ICloudResponse{static_cast<int>(code), std::move(receive.body), std::move(receive.location)};
    };
}
} // namespace daymark
