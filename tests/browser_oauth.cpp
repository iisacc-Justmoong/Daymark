#include "BrowserOAuth.h"
#include "CalendarSession.h"
#include <stdexcept>
#include <string>
#include <curl/curl.h>
#include <future>
#include <vector>

static void check(bool value) { if (!value) throw std::runtime_error("OAuth assertion failed"); }
template<class F> static void rejects(F f) { try { f(); } catch (const std::exception&) { return; } throw std::runtime_error("OAuth invalid input accepted"); }

// Exercise a provider's browser callback, authenticated account attachment and
// both writes together, with every external HTTP response supplied by a fixture.
static void providerWritePath(daymark::OAuthProvider provider) {
    using namespace daymark;
    using namespace iiCalendarIntegration;
    const bool google = provider == OAuthProvider::Google;
    BrowserOAuth flow({provider, "fixture-client", {}}, [](const OAuthConfig&, const std::string& form) {
        check(form.find("code=fixture-code") != std::string::npos && form.find("code_verifier=") != std::string::npos);
        return std::string(R"({"access_token":"fixture-token","refresh_token":"fixture-refresh","expires_in":3600})");
    });
    const auto begin = flow.url().find("&state=") + 7;
    const auto state = flow.url().substr(begin, flow.url().find('&', begin) - begin);
    auto pending = std::async(std::launch::async, [&] { return flow.complete(); });
    auto* curl = curl_easy_init(); check(curl != nullptr);
    const auto callback = flow.redirectUri() + "?state=" + state + "&code=fixture-code";
    curl_easy_setopt(curl, CURLOPT_URL, callback.c_str());
    curl_easy_setopt(curl, CURLOPT_TIMEOUT_MS, 3000L);
    curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, +[](char*, std::size_t size, std::size_t n, void*) { return size*n; });
    const auto result = curl_easy_perform(curl); long status = 0;
    curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &status); curl_easy_cleanup(curl);
    check(result == CURLE_OK && status == 200);
    const auto tokens = pending.get();

    std::vector<CalendarHttpRequest> requests;
    auto transport = [&](const CalendarHttpRequest& request) -> CalendarHttpResponse {
        requests.push_back(request);
        check(request.headers.at("Authorization") == "Bearer fixture-token");
        if (request.method == "POST") check(request.headers.at("Content-Type") == "application/json");
        if (google) {
            if (request.url == "https://openidconnect.googleapis.com/v1/userinfo")
                return {200, R"({"sub":"google-user","email":"owner@example.invalid"})"};
            if (request.url.find("/users/me/calendarList?") != std::string::npos)
                return {200, R"({"items":[{"id":"work","summary":"Work","timeZone":"Asia/Seoul","accessRole":"owner"}]})"};
            if (request.method == "GET" && request.url.find("/calendars/work/events?") != std::string::npos)
                return {200, R"({"timeZone":"Asia/Seoul","items":[]})"};
            if (request.method == "POST" && request.url == "https://www.googleapis.com/calendar/v3/calendars/work/events") {
                check(request.body.find("\"summary\":\"Remote meeting\"") != std::string::npos);
                check(request.body.find("\"timeZone\":\"Asia/Seoul\"") != std::string::npos);
                return {201, R"({"id":"event-1","summary":"Remote meeting","start":{"dateTime":"2026-11-25T00:00:00Z","timeZone":"Asia/Seoul"},"end":{"dateTime":"2026-11-25T01:00:00Z","timeZone":"Asia/Seoul"}})"};
            }
            if (request.method == "POST" && request.url == "https://tasks.googleapis.com/tasks/v1/lists/@default/tasks") {
                check(request.body.find("\"due\":\"2026-11-25T00:00:00Z\"") != std::string::npos);
                check(request.body.find("\"title\":\"Remote task\"") != std::string::npos);
                return {200, R"({"id":"task-1","title":"Remote task","due":"2026-11-25T00:00:00.000Z"})"};
            }
        } else {
            if (request.url == "https://graph.microsoft.com/v1.0/me?$select=id,displayName,mail,userPrincipalName")
                return {200, R"({"id":"outlook-user","displayName":"Owner","mail":null,"userPrincipalName":"owner@example.invalid"})"};
            if (request.url == "https://graph.microsoft.com/v1.0/me/calendars?$top=200")
                return {200, R"({"value":[{"id":"work","name":"Work","canEdit":true}]})"};
            if (request.method == "GET" && request.url.find("/me/calendars/work/calendarView?") != std::string::npos)
                return {200, R"({"value":[]})"};
            if (request.method == "POST" && request.url == "https://graph.microsoft.com/v1.0/me/calendars/work/events") {
                check(request.body.find("\"subject\":\"Remote meeting\"") != std::string::npos &&
                      request.body.find("Korea Standard Time") != std::string::npos &&
                      request.body.find("2026-11-25T09:00:00") != std::string::npos);
                return {201, R"({"id":"event-1","subject":"Remote meeting","originalStartTimeZone":"Korea Standard Time","start":{"dateTime":"2026-11-25T00:00:00","timeZone":"UTC"},"end":{"dateTime":"2026-11-25T01:00:00","timeZone":"UTC"}})"};
            }
            if (request.method == "GET" && request.url.find("/me/todo/lists?") != std::string::npos)
                return {200, R"({"value":[{"id":"default-list","displayName":"Tasks","wellknownListName":"defaultList"}]})"};
            if (request.method == "POST" && request.url == "https://graph.microsoft.com/v1.0/me/todo/lists/default-list/tasks") {
                check(request.body.find("\"title\":\"Remote task\"") != std::string::npos &&
                      request.body.find("Korea Standard Time") != std::string::npos &&
                      request.body.find("2026-11-25T10:00:00") != std::string::npos);
                return {201, R"({"id":"task-1","title":"Remote task","startDateTime":{"dateTime":"2026-11-25T00:00:00","timeZone":"UTC"},"dueDateTime":{"dateTime":"2026-11-25T01:00:00","timeZone":"UTC"}})"};
            }
        }
        throw std::runtime_error("Unexpected provider request in write-path fixture");
    };
    CalendarSession session; session.openWorkspace({"example.daymark", "owner", "device"});
    const TimeRange window{Instant::parse("2026-11-01T00:00:00Z"), Instant::parse("2026-12-01T00:00:00Z")};
    auto credential = [tokens] { return tokens->accessToken(); };
    const auto account = google ? session.connectGoogle(credential, transport, window)
                                : session.connectMicrosoft(credential, transport, window);
    const auto calendars = session.calendars(account.id);
    check(calendars.size() == 1 && !calendars.front().remote.readOnly && requests.size() == 3);
    Event draft; draft.calendarId = calendars.front().id; draft.title = "Remote meeting";
    draft.schedule = TimedSchedule{{Instant::parse("2026-11-25T00:00:00Z"), Instant::parse("2026-11-25T01:00:00Z")}, "Asia/Seoul"};
    const auto event = session.createEvent(account.id, draft.calendarId, draft);
    check(event.title == draft.title && session.calendars(account.id).front().events.size() == 1 && requests.size() == 4);
    const auto lists = session.taskLists(account.id);
    const auto before = requests.size();
    check(lists.size() == 1 && lists.front().isDefault && before == (google ? 4U : 5U));
    check(session.taskLists(account.id).front().id == lists.front().id && requests.size() == before);
    draft.kind = EventKind::Task; draft.title = "Remote task";
    const auto task = session.createTask(account.id, draft.calendarId, lists.front().id, draft);
    check(task.kind == EventKind::Task && task.title == draft.title && requests.size() == before + 1);
    check(session.connectionDocument().find("fixture-token") == std::string::npos);
}

int main() {
    using namespace daymark;
    check(pkceChallenge("dBjftJeZ4CVP-mB92K27uhbUJU1p1r_wW1gFWFOEjXk") == "E9Melhoa2OwvFrEMTJguCHaoeK1t8URWbuGJSstw-cM");
    OAuthConfig google{OAuthProvider::Google,"client-id",{}};
    const auto request = authorizationUrl(google, "http://127.0.0.1:12345/callback", "state-123", "challenge");
    check(request.find("accounts.google.com/o/oauth2/v2/auth?") != std::string::npos);
    check(request.find("code_challenge_method=S256") != std::string::npos && request.find("client_id=client-id") != std::string::npos);
    check(request.find("calendar.events") != std::string::npos && request.find("auth%2Ftasks") != std::string::npos);
    check(callbackCode("/callback?state=state-123&code=a%2Bb", "state-123") == "a+b");
    rejects([&] { (void)callbackCode("/callback?state=wrong&code=x", "state-123"); });
    rejects([&] { (void)callbackCode("/callback?state=state-123&state=state-123&code=x", "state-123"); });
    rejects([&] { (void)callbackCode("/wrong?state=state-123&code=x", "state-123"); });
    rejects([&] { (void)callbackCode("/callback?state=state-123&error=access_denied", "state-123"); });
    // A provider configuration error is not a user declining consent.
    bool providerError = false;
    try { (void)callbackCode("/callback?state=state-123&error=invalid_scope", "state-123"); }
    catch (const OAuthDenied&) { throw std::runtime_error("Invalid OAuth scope was reported as user denial"); }
    catch (const std::exception&) { providerError = true; }
    check(providerError);
    rejects([&] { (void)callbackCode("/callback?state=state-123&code=%00", "state-123"); });
    OAuthConfig microsoft{OAuthProvider::Microsoft,"client-id",{}};
    const auto ms = authorizationUrl(microsoft, "http://localhost:12345/callback", "state-123", "challenge");
    check(ms.find("login.microsoftonline.com/common/oauth2/v2.0/authorize?") != std::string::npos);
    check(ms.find("offline_access") != std::string::npos);
    check(ms.find("Calendars.ReadWrite") != std::string::npos && ms.find("Tasks.ReadWrite") != std::string::npos);
    rejects([&] { (void)authorizationUrl({OAuthProvider::Google,"",{}}, "http://127.0.0.1:12345/callback", "state", "challenge"); });
    std::string posted;
    BrowserOAuth flow(google, [&](const OAuthConfig&, const std::string& form) {
        posted = form;
        return std::string(R"({"access_token":"fixture-token","refresh_token":"fixture-refresh","expires_in":3600})");
    });
    const auto stateStart = flow.url().find("&state=") + 7;
    const auto stateEnd = flow.url().find('&', stateStart);
    const auto state = flow.url().substr(stateStart, stateEnd-stateStart);
    auto pending = std::async(std::launch::async, [&] { return flow.complete(); });
    auto requestCallback = [&](const BrowserOAuth& current, const std::string& query) {
        auto* curl = curl_easy_init(); check(curl != nullptr);
        const auto url = current.redirectUri() + query;
        curl_easy_setopt(curl, CURLOPT_URL, url.c_str());
        curl_easy_setopt(curl, CURLOPT_TIMEOUT_MS, 3000L);
        curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, +[](char*, std::size_t size, std::size_t n, void*) { return size*n; });
        const auto result = curl_easy_perform(curl); long status=0;
        curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &status); curl_easy_cleanup(curl);
        check(result == CURLE_OK); return status;
    };
    // A provider-reported configuration failure must finish the attempt
    // promptly, keep its category, and never expose the provider description.
    int exchangesOnFailure = 0;
    BrowserOAuth rejectedScope(google, [&](const OAuthConfig&, const std::string&) {
        ++exchangesOnFailure; return std::string{};
    });
    const auto rejectedStart = rejectedScope.url().find("&state=") + 7;
    const auto rejectedState = rejectedScope.url().substr(rejectedStart, rejectedScope.url().find('&', rejectedStart)-rejectedStart);
    auto rejected = std::async(std::launch::async, [&] { return rejectedScope.complete(); });
    check(requestCallback(rejectedScope, "?state=" + rejectedState + "&error=invalid_scope&error_description=fixture-secret") == 400);
    try { (void)rejected.get(); throw std::runtime_error("Provider error was accepted"); }
    catch (const OAuthProviderError& error) {
        check(error.issue() == OAuthProviderIssue::Scope && std::string(error.what()).find("fixture-secret") == std::string::npos);
    }
    check(exchangesOnFailure == 0);
    auto rejectedToken = OAuthTokens::restore(google, "fixture-refresh", [](std::string_view) {},
        [](const OAuthConfig&, const std::string&) {
            return std::string(R"({"error":"invalid_client","error_description":"fixture-secret"})");
        });
    try { (void)rejectedToken->accessToken(); throw std::runtime_error("Invalid client response was accepted"); }
    catch (const OAuthProviderError& error) {
        check(error.issue() == OAuthProviderIssue::ClientRegistration && std::string(error.what()).find("fixture-secret") == std::string::npos);
    }
    check(classifyOAuthProviderIssue("redirect_uri_mismatch") == OAuthProviderIssue::RedirectUri &&
          classifyOAuthProviderIssue("invalid_grant") == OAuthProviderIssue::ExpiredGrant &&
          classifyOAuthProviderIssue("admin_policy_enforced") == OAuthProviderIssue::AccountPolicy &&
          classifyOAuthProviderIssue("server_error") == OAuthProviderIssue::Temporary &&
          classifyOAuthProviderIssue("untrusted-value") == OAuthProviderIssue::Unknown);
    check(requestCallback(flow, "?state=wrong&code=bad") == 400);
    check(requestCallback(flow, "?state=" + state + "&code=test-code") == 200);
    const auto tokens = pending.get();
    rejects([&] { (void)flow.complete(); });
    check(tokens->accessToken() == "fixture-token");
    CalendarSession session; session.openWorkspace({"example.daymark", "owner", "device"});
    const auto account = session.connectGoogle([tokens] { return tokens->accessToken(); }, [](const iiCalendarIntegration::CalendarHttpRequest& request) {
        if (request.url.find("userinfo") != std::string::npos) return iiCalendarIntegration::CalendarHttpResponse{200, R"({"sub":"google-user","name":"Google"})"};
        if (request.url.find("/events") != std::string::npos) return iiCalendarIntegration::CalendarHttpResponse{200, R"({"items":[]})"};
        return iiCalendarIntegration::CalendarHttpResponse{200, R"({"items":[{"id":"work","summary":"Work","timeZone":"UTC"}]})"};
    });
    const iiCalendarIntegration::TimeRange range{iiCalendarIntegration::Instant::parse("2026-11-01T00:00:00Z"),iiCalendarIntegration::Instant::parse("2026-12-01T00:00:00Z")};
    check(session.synchronize(account.id, range).size() == 1);
    check(session.connectionDocument().find("fixture-token") == std::string::npos);
    check(posted.find("code=test-code") != std::string::npos && posted.find("code_verifier=") != std::string::npos);
    check(posted.find("fixture-token") == std::string::npos);
    int exchanges = 0;
    BrowserOAuth refreshing(google, [&](const OAuthConfig&, const std::string& form) {
        ++exchanges;
        if (exchanges == 1) return std::string(R"({"access_token":"old-token","refresh_token":"refresh-token","expires_in":1})");
        check(form.find("grant_type=refresh_token") != std::string::npos);
        return std::string(R"({"access_token":"fresh-token","expires_in":3600})");
    });
    const auto refreshStart = refreshing.url().find("&state=") + 7;
    const auto refreshState = refreshing.url().substr(refreshStart, refreshing.url().find('&', refreshStart)-refreshStart);
    auto refreshed = std::async(std::launch::async, [&] { return refreshing.complete(); });
    check(requestCallback(refreshing, "?state=" + refreshState + "&code=test-code") == 200);
    check(refreshed.get()->accessToken() == "fresh-token" && exchanges == 2);
    // The host persists refresh credentials only through the injected secure sink.
    std::string savedRefresh;
    tokens->retainRefreshToken([&](std::string_view value) { savedRefresh = value; });
    check(savedRefresh == "fixture-refresh");
    auto restored = OAuthTokens::restore(google, savedRefresh, [&](std::string_view value) { savedRefresh = value; },
        [](const OAuthConfig&, const std::string& form) {
            check(form.find("refresh_token=fixture-refresh") != std::string::npos);
            return std::string(R"({"access_token":"restored-token","refresh_token":"rotated-refresh","expires_in":3600})");
        });
    check(restored->accessToken() == "restored-token" && savedRefresh == "rotated-refresh");
    rejects([&] { (void)OAuthTokens::restore(google, "", [](std::string_view) {}); });
    int rotationPosts = 0, saves = 0;
    auto retryingStore = OAuthTokens::restore(google, "before-rotation", [&](std::string_view value) {
        check(value == "after-rotation");
        if (++saves == 1) throw std::runtime_error("fixture keychain error");
    }, [&](const OAuthConfig&, const std::string&) {
        ++rotationPosts;
        return std::string(R"({"access_token":"current-token","refresh_token":"after-rotation","expires_in":3600})");
    });
    rejects([&] { (void)retryingStore->accessToken(); });
    check(retryingStore->accessToken() == "current-token" && rotationPosts == 1 && saves == 2);
    BrowserOAuth cancelled(google, [](const OAuthConfig&, const std::string&) { throw std::runtime_error("should not exchange"); return std::string{}; });
    auto stopped = std::async(std::launch::async, [&] { try { (void)cancelled.complete(); return false; } catch (const std::exception&) { return true; } });
    cancelled.cancel(); check(stopped.get());
    providerWritePath(OAuthProvider::Google);
    providerWritePath(OAuthProvider::Microsoft);
}
