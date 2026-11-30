#include "BrowserConnection.h"
#include "OAuthCredentialStore.h"
#include "LoginViewModel.h"
#include "PreferencesView.generated.h"
#include <iiSDKCore/Runtime/HostLoop.h>
#include "../../../../SDK/iiGUI/src/Widgets/WidgetState.h"
#include <algorithm>
#include <atomic>
#include <curl/curl.h>
#include <future>
#include <memory>
#include <stdexcept>
#include <thread>

namespace {
void require(bool condition, const char* message) {
    if (!condition) throw std::runtime_error(message);
}

// These simulated providers are verified only for the isolated test fixtures.
BrowserConnectionServices verified(BrowserConnectionServices services) {
    services.googleDirectVerified = true;
    services.outlookDirectVerified = true;
    return services;
}

// Only synthetic data is read; the test never requests a real OS permission.
class FixtureProvider final : public iiCalendarIntegration::ExternalCalendarProvider {
public:
    std::atomic_int eventWrites{0}, taskWrites{0}, taskListReads{0}, taskSnapshotReads{0}, eventReads{0}, updateWrites{0};
    std::optional<iiCalendarIntegration::Event> fixtureEvent;
    std::atomic_bool updateFails{false};
    std::atomic_bool accessRevoked{false};
    bool invalidResponse = false;
    std::function<void()> onEventRead;
    std::string id() const override { return "apple"; }
    std::vector<iiCalendarIntegration::RemoteCalendar> calendars() override {
        iiCalendarIntegration::RemoteCalendar item{"calendar", "Selected source calendar", {}, {}, "UTC"}; item.readOnly = false; return {item};
    }
    std::vector<iiCalendarIntegration::Event> events(const iiCalendarIntegration::RemoteCalendar&,
                                                       iiCalendarIntegration::TimeRange) override {
        ++eventReads;
        if (onEventRead) onEventRead();
        if (accessRevoked) throw iiCalendarIntegration::ExternalCalendarError(
            iiCalendarIntegration::ExternalCalendarErrorCode::PermissionDenied, "synthetic permission revocation");
        if (invalidResponse) throw iiCalendarIntegration::ExternalCalendarError(
            iiCalendarIntegration::ExternalCalendarErrorCode::InvalidResponse, "synthetic provider failure");
        return fixtureEvent ? std::vector<iiCalendarIntegration::Event>{*fixtureEvent} : std::vector<iiCalendarIntegration::Event>{};
    }
    iiCalendarIntegration::Event updateOccurrence(const iiCalendarIntegration::RemoteCalendar&, const iiCalendarIntegration::Event& original,
                                                     const iiCalendarIntegration::EventOccurrenceUpdate& change) override {
        ++updateWrites;
        if (updateFails) throw iiCalendarIntegration::ExternalCalendarError(iiCalendarIntegration::ExternalCalendarErrorCode::Transport, "fixture");
        auto saved = original; saved.title = change.title; saved.schedule = change.schedule; return saved;
    }
    iiCalendarIntegration::Event createEvent(const iiCalendarIntegration::RemoteCalendar&, const iiCalendarIntegration::Event& draft) override {
        ++eventWrites; auto result = draft; result.id = "created"; return result;
    }
    std::vector<iiCalendarIntegration::RemoteTaskList> taskLists() override { ++taskListReads; return {{"tasks", "Tasks", true}}; }
    std::vector<iiCalendarIntegration::RemoteTaskList> allTaskLists() override { ++taskSnapshotReads; return {{"tasks", "Tasks", true}}; }
    std::vector<iiCalendarIntegration::RemoteTask> tasks(const iiCalendarIntegration::RemoteTaskList&) override { return {}; }
    iiCalendarIntegration::Event createTask(const iiCalendarIntegration::RemoteTaskList&, const iiCalendarIntegration::Event& draft, bool) override {
        ++taskWrites; auto result = draft; result.id = "created-task"; return result;
    }
};

// The host supplies its device authorization and source boundary to the flow.
class FakeDevice final : public DeviceCalendarAccess {
public:
    bool deviceAvailable = true;
    bool failAuthorization = false, noSources = false, denySources = false;
    iiCalendarIntegration::AppleCalendarAuthorization permission = iiCalendarIntegration::AppleCalendarAuthorization::FullAccess;
    iiCalendarIntegration::AppleCalendarAuthorization remindersPermission = iiCalendarIntegration::AppleCalendarAuthorization::NotDetermined;
    std::function<void(bool)> pending;
    std::function<void(bool)> pendingReminders;
    std::atomic_int authorizationCalls{0}, sourceCalls{0}, connectCalls{0}, remindersChecks{0};
    std::string connectedId;
    std::shared_ptr<FixtureProvider> provider = std::make_shared<FixtureProvider>();
    bool available() const noexcept override { return deviceAvailable; }
    iiCalendarIntegration::AppleCalendarAuthorization authorization() override {
        ++authorizationCalls;
        if (failAuthorization) throw std::runtime_error("Fixture authorization check failed");
        return permission;
    }
    void requestAccess(std::function<void(bool)> completion) override { pending = std::move(completion); }
    iiCalendarIntegration::AppleCalendarAuthorization remindersAuthorization() override { ++remindersChecks; return remindersPermission; }
    void requestRemindersAccess(std::function<void(bool)> completion) override { pendingReminders = std::move(completion); }
    std::vector<iiCalendarIntegration::AppleCalendarSource> sources() override {
        ++sourceCalls;
        if (denySources) throw iiCalendarIntegration::ExternalCalendarError(
            iiCalendarIntegration::ExternalCalendarErrorCode::PermissionDenied, "synthetic source permission failure");
        if (noSources) return {};
        return {{"first", "Personal", true}, {"second", "Work", true}};
    }
    std::vector<iiCalendarIntegration::RemoteCalendar> sourceCalendars() override {
        iiCalendarIntegration::RemoteCalendar home{"home", "Home"}; home.sourceId = "first";
        iiCalendarIntegration::RemoteCalendar work{"work", "Work"}; work.sourceId = "first";
        iiCalendarIntegration::RemoteCalendar shared{"shared", "Shared"}; shared.sourceId = "second";
        return {home, work, shared};
    }
    iiCalendarIntegration::CalendarAccount connect(CalendarSession& session, const std::string& id,
                                                    iiCalendarIntegration::TimeRange window) override {
        ++connectCalls;
        connectedId = id;
        return session.connect({id, "apple", "Selected account"}, provider, window);
    }
};

void drain(ii::runtime::Application& app) {
    require(static_cast<bool>(app.workers().wait_idle()), "Calendar worker did not finish");
    (void)app.event_loop().poll();
}

// Advance a real event-loop timer with a short fixture interval; provider I/O
// remains synthetic and the actual macOS permission is never touched.
void pumpPermissionRecovery(ii::runtime::Application& app) {
    std::this_thread::sleep_for(std::chrono::milliseconds(10));
    (void)app.event_loop().poll();
    drain(app);
}

// The product must use only the source the person selects, even when an old
// Google client is configured. All system services here are isolated fixtures.
void systemGoogleCalendarRoute() {
    ii::runtime::Application app;
    require(static_cast<bool>(prepareCalendarWorker(app)), "Could not prepare the provider worker");
    LoginViewModel model; model.requireServerAccounts(); model.startLocalWorkspace();
    const auto localWorkspace = model.workspace;
    auto device = std::make_shared<FakeDevice>();
    int browserCalls = 0, oauthCalls = 0, transportCalls = 0;
    BrowserConnectionServices services;
    services.device = device;
    services.configuration = [](const char*) { return std::string("obsolete-client"); };
    services.openBrowser = [&](std::string_view) -> ii::core::Result<void> { ++browserCalls; return ii::core::fail(ii::core::ErrorCode::failed, "unexpected browser"); };
    services.oauthPost = [&](const auto&, const auto&) -> std::string { ++oauthCalls; throw std::runtime_error("unexpected OAuth"); };
    services.calendarTransport = [&](const auto&) -> iiCalendarIntegration::CalendarHttpResponse { ++transportCalls; throw std::runtime_error("unexpected Google API"); };
    configureBrowserConnection(model, app, std::move(services));
    model.openAccountPicker(); model.connectGoogle(); drain(app);
    require(model.deviceSourcePickerOpen.get() && model.deviceSources.get().size() == 2 &&
            device->connectCalls == 0 && device->provider->eventReads == 0 && browserCalls == 0,
            "Google did not offer an explicit system calendar source before reading events");
    model.deviceSourceAction("second")(); drain(app);
    require(device->connectedId == "second" && device->connectCalls == 1 && model.workspace == localWorkspace &&
            model.localActive.get() && !model.deviceSourcePickerOpen.get(),
            "The selected Google system calendar was not attached to the existing workspace");
    require(model.workspace->systemGoogleSources().contains("second") && !model.workspace->systemGoogleSources().contains("first"),
            "The selected system source was not saved independently");
    model.openEventModal(); model.eventTitleEdited("System calendar event");
    model.eventStartEdited("2026-11-25T10:00:00Z"); model.eventEndEdited("2026-11-25T11:00:00Z");
    model.createEvent(); drain(app);
    require(device->provider->eventWrites == 1 && !model.eventModalOpen.get(),
            "An event was not saved through the selected system calendar");
    model.openTaskModal(); model.eventTitleEdited("Unsupported task");
    model.eventStartEdited("2026-11-25T10:00:00Z"); model.eventEndEdited("2026-11-25T11:00:00Z");
    model.createEvent(); drain(app);
    require(model.eventModalOpen.get() && device->provider->taskWrites == 0 && !device->pendingReminders &&
            model.modalMessage.get().find("not Google Tasks") != std::string::npos,
            "The Google calendar route attempted to write a system Reminder");
    model.cancelEvent();
    const auto eventReads = device->provider->eventReads.load();
    model.checkClock(iiCalendarIntegration::Clock::sample().wallTime + iiCalendarIntegration::Duration(360)); drain(app);
    require(device->provider->eventReads > eventReads, "The selected Google calendar did not refresh periodically");
    require(device->remindersChecks == 0 && device->provider->taskSnapshotReads == 0 &&
            browserCalls == 0 && oauthCalls == 0 && transportCalls == 0,
            "The system Google route used OAuth, Google APIs or device Reminders");
}

void automaticDevicePermissionRecovery() {
    using Permission = iiCalendarIntegration::AppleCalendarAuthorization;
    {
        ii::runtime::Application app;
        require(static_cast<bool>(prepareCalendarWorker(app)), "Could not prepare permission recovery worker");
        LoginViewModel model;
        auto device = std::make_shared<FakeDevice>(); device->permission = Permission::Denied;
        BrowserConnectionServices services{device, [](const char*) { return std::string{}; }};
        services.permissionRecheckInterval = std::chrono::milliseconds(1);
        configureBrowserConnection(model, app, std::move(services));
        pumpPermissionRecovery(app);
        require(device->authorizationCalls == 0 && device->sourceCalls == 0,
                "Calendar permission was observed before the user started connecting");
        model.connectDevice();
        require(model.deviceAccessNeedsSettings.get() && !model.localActive.get(), "Denied access did not show recovery");
        device->permission = Permission::WriteOnly;
        pumpPermissionRecovery(app);
        require(model.deviceAccessNeedsSettings.get() && !model.deviceSourcePickerOpen.get() && device->sourceCalls == 0,
                "Write-only access was treated as full calendar access");
        device->permission = Permission::FullAccess;
        pumpPermissionRecovery(app);
        require(model.deviceSourcePickerOpen.get() && !model.deviceAccessNeedsSettings.get() && !model.localActive.get(),
                "Granting access did not automatically advance to source selection");
        require(model.deviceSources.get().size() == 2 && device->sourceCalls == 1 && device->connectCalls == 0 && device->provider->eventReads == 0,
                "Automatic recovery connected a source or read events before the user selected one");
        const auto checks = device->authorizationCalls.load();
        pumpPermissionRecovery(app);
        require(device->authorizationCalls == checks && device->sourceCalls == 1,
                "Permission polling continued after the chooser opened");
    }
    {
        ii::runtime::Application app;
        require(static_cast<bool>(prepareCalendarWorker(app)), "Could not prepare cancellation worker");
        LoginViewModel model;
        auto device = std::make_shared<FakeDevice>(); device->permission = Permission::Denied;
        BrowserConnectionServices services{device, [](const char*) { return std::string{}; }};
        services.permissionRecheckInterval = std::chrono::milliseconds(1);
        configureBrowserConnection(model, app, std::move(services));
        model.connectDevice(); model.startLocalWorkspace();
        device->permission = Permission::FullAccess;
        pumpPermissionRecovery(app);
        require(model.localActive.get() && !model.deviceSourcePickerOpen.get() && device->sourceCalls == 0,
                "A cancelled connection resumed after the user chose local mode");
    }
    {
        ii::runtime::Application app;
        require(static_cast<bool>(prepareCalendarWorker(app)), "Could not prepare permission callback worker");
        LoginViewModel model;
        auto device = std::make_shared<FakeDevice>(); device->permission = Permission::NotDetermined;
        BrowserConnectionServices services{device, [](const char*) { return std::string{}; }};
        services.permissionRecheckInterval = std::chrono::milliseconds(1);
        configureBrowserConnection(model, app, std::move(services));
        model.connectDevice();
        require(static_cast<bool>(device->pending), "Initial system permission prompt was not requested");
        device->permission = Permission::Denied;
        auto initialDecision = std::move(device->pending);
        initialDecision(false); (void)app.event_loop().poll();
        require(model.deviceAccessNeedsSettings.get(), "Denied system prompt did not expose recovery");
        device->permission = Permission::FullAccess;
        pumpPermissionRecovery(app);
        require(model.deviceSourcePickerOpen.get() && device->connectCalls == 0 && device->provider->eventReads == 0,
                "Granting access after a denied system prompt did not show the source chooser");
    }
    {
        ii::runtime::Application app;
        require(static_cast<bool>(prepareCalendarWorker(app)), "Could not prepare preference recovery worker");
        LoginViewModel model;
        auto device = std::make_shared<FakeDevice>(); device->permission = Permission::Denied;
        BrowserConnectionServices services{device, [](const char*) { return std::string{}; }};
        services.permissionRecheckInterval = std::chrono::milliseconds(1);
        configureBrowserConnection(model, app, std::move(services));
        model.startLocalWorkspace(); const auto workspace = model.workspace;
        model.openAccountPicker(); model.connectDevice(); device->permission = Permission::FullAccess;
        pumpPermissionRecovery(app);
        require(model.localActive.get() && model.workspace == workspace && model.accountPickerOpen.get() &&
                model.deviceSourcePickerOpen.get() && device->connectCalls == 0,
                "Permission recovery displaced the local workspace while adding an account");
        model.cancelAccountPicker();
    }
    {
        ii::runtime::Application app;
        require(static_cast<bool>(prepareCalendarWorker(app)), "Could not prepare failed-check worker");
        LoginViewModel model;
        auto device = std::make_shared<FakeDevice>(); device->permission = Permission::Denied;
        BrowserConnectionServices services{device, [](const char*) { return std::string{}; }};
        services.permissionRecheckInterval = std::chrono::milliseconds(1);
        configureBrowserConnection(model, app, std::move(services));
        CalendarSettingsCompletion settingsCompletion;
        model.setCalendarSettingsRequest([&](CalendarSettingsCompletion completion) { settingsCompletion = std::move(completion); });
        model.connectDevice(); model.openCalendarSettings(); device->failAuthorization = true;
        pumpPermissionRecovery(app);
        require(model.deviceAccessNeedsSettings.get() && model.status.get().find("Try again") != std::string::npos,
                "A failed permission check did not retain manual recovery");
        require(static_cast<bool>(settingsCompletion), "Settings completion fixture was not installed");
        settingsCompletion({});
        require(model.status.get().find("Could not check calendar access") != std::string::npos,
                "A late settings completion hid the permission check failure");
        device->failAuthorization = false; device->permission = Permission::FullAccess;
        model.connectDevice(); drain(app);
        require(model.deviceSourcePickerOpen.get() && device->connectCalls == 0,
                "Manual retry failed after automatic permission detection failed");
    }
    {
        ii::runtime::Application app;
        require(static_cast<bool>(prepareCalendarWorker(app)), "Could not prepare no-sources worker");
        LoginViewModel model;
        auto device = std::make_shared<FakeDevice>(); device->permission = Permission::Denied; device->noSources = true;
        BrowserConnectionServices services{device, [](const char*) { return std::string{}; }};
        services.permissionRecheckInterval = std::chrono::milliseconds(1);
        configureBrowserConnection(model, app, std::move(services));
        model.connectDevice(); device->permission = Permission::FullAccess;
        pumpPermissionRecovery(app);
        require(model.deviceSourcePickerOpen.get() && model.deviceSources.get().empty() && !model.localActive.get() &&
                model.status.get().find("No calendar accounts") != std::string::npos,
                "Granting access with no sources did not explain the next step");
    }
    {
        ii::runtime::Application app;
        require(static_cast<bool>(prepareCalendarWorker(app)), "Could not prepare source-failure worker");
        LoginViewModel model;
        auto device = std::make_shared<FakeDevice>(); device->permission = Permission::Denied; device->denySources = true;
        BrowserConnectionServices services{device, [](const char*) { return std::string{}; }};
        services.permissionRecheckInterval = std::chrono::milliseconds(1);
        configureBrowserConnection(model, app, std::move(services));
        model.connectDevice(); device->permission = Permission::FullAccess;
        for (int i = 0; i != 4; ++i) pumpPermissionRecovery(app);
        require(device->sourceCalls == 1 && model.status.get().find("Try again") != std::string::npos,
                "A failed source request was retried continuously despite full permission");
        device->denySources = false;
        model.connectDevice(); drain(app);
        require(model.deviceSourcePickerOpen.get() && device->connectCalls == 0,
                "Manual retry failed after the source became available");
    }
    {
        ii::runtime::Application app;
        require(static_cast<bool>(prepareCalendarWorker(app)), "Could not prepare closed-view worker");
        auto device = std::make_shared<FakeDevice>(); device->permission = Permission::Denied;
        {
            LoginViewModel model;
            BrowserConnectionServices services{device, [](const char*) { return std::string{}; }};
            services.permissionRecheckInterval = std::chrono::milliseconds(1);
            configureBrowserConnection(model, app, std::move(services));
            model.connectDevice();
        }
        device->permission = Permission::FullAccess;
        pumpPermissionRecovery(app);
        require(device->sourceCalls == 0, "A destroyed view continued the retired permission check");
    }
}

// First-run recovery and account previews use only injected device fixtures.
void firstConnectionRecovery() {
    using Permission = iiCalendarIntegration::AppleCalendarAuthorization;
    ii::runtime::Application app;
    require(static_cast<bool>(prepareCalendarWorker(app)), "Could not prepare the provider worker");
    LoginViewModel model;
    model.startLocalWorkspace();
    const auto localWorkspace = model.workspace;
    auto device = std::make_shared<FakeDevice>();
    device->permission = Permission::Denied;
    int settingsOpened = 0;
    BrowserConnectionServices services{device, [](const char*) { return std::string{}; }};
    services.openCalendarSettings = [&](CalendarSettingsCompletion completion) { ++settingsOpened; completion({}); };
    configureBrowserConnection(model, app, std::move(services));
    require(model.deviceAvailable.get() && !model.googleDirectAvailable.get() && !model.outlookDirectAvailable.get(),
            "Preferences exposed an unverified sign-in route");
    model.openAccountPicker();
    model.connectDevice();
    require(model.deviceAccessNeedsSettings.get() && model.localActive.get() && model.workspace == localWorkspace,
            "Denied permission did not offer recovery while retaining the local workspace");
    model.openCalendarSettings();
    require(settingsOpened == 1, "Calendar privacy settings action was not dispatched");
    device->permission = Permission::FullAccess;
    model.connectDevice(); drain(app);
    require(model.deviceSourcePickerOpen.get() && !model.deviceAccessNeedsSettings.get(), "Permission retry did not enumerate sources");
    const auto sources = model.deviceSources.get();
    require(sources.size() == 2 && sources[0].identity.find("first") != std::string::npos &&
            sources[0].calendarCount == 2 && sources[0].calendarNames.find("Home") != std::string::npos &&
            sources[0].calendarNames.find("Work") != std::string::npos && sources[1].calendarCount == 1,
            "Account preview did not preserve source identity and calendar membership");
    require(device->connectCalls == 0 && device->provider->eventReads == 0,
            "Events were loaded or a source was connected before selection");
    model.cancelDeviceSourceSelection();
    model.cancelAccountPicker();
    require(model.localActive.get() && model.workspace == localWorkspace && !model.deviceSourcePickerOpen.get() && device->connectCalls == 0,
            "Cancelling account connection did not retain the local workspace");
    model.calendarEdited("Local work"); model.createCalendar();
    model.openAccountPicker(); model.connectDevice(); drain(app);
    model.deviceSourceAction("second")(); drain(app);
    require(model.localActive.get() && model.calendars.get().size() == 2 && device->connectedId == "second",
            "Adding a device account displaced the local workspace");
}

// Client IDs alone do not certify that a direct provider route works.
void directLoginAvailability() {
    ii::runtime::Application app;
    auto device = std::make_shared<FakeDevice>();
    auto configured = [](const char* key) {
        return std::string_view(key).ends_with("CLIENT_ID") ? std::string("fixture-client") : std::string{};
    };
    BrowserConnectionServices unverified{device, configured};
    unverified.googleDirectVerified = false; unverified.outlookDirectVerified = false;
    LoginViewModel hidden; configureBrowserConnection(hidden, app, std::move(unverified));
    require(!hidden.googleDirectAvailable.get() && !hidden.outlookDirectAvailable.get(),
            "Unverified registrations exposed direct sign-in");
    hidden.connectGoogle();
    require(device->authorizationCalls == 0 && device->sourceCalls == 0 && !hidden.localActive.get(),
            "An unavailable direct provider accessed the device");
    BrowserConnectionServices enabled{device, configured};
    enabled.googleDirectVerified = true; enabled.outlookDirectVerified = false;
    LoginViewModel mixed; configureBrowserConnection(mixed, app, std::move(enabled));
    require(mixed.googleDirectAvailable.get() && !mixed.outlookDirectAvailable.get(),
            "Direct providers were not enabled independently");
    BrowserConnectionServices noClient{device, [](const char*) { return std::string{}; }};
    noClient.googleDirectVerified = true;
    LoginViewModel missing; configureBrowserConnection(missing, app, std::move(noClient));
    require(!missing.googleDirectAvailable.get(), "A verified route without a client ID was exposed");
}

// Registrations can be supplied after startup without recompiling or silently
// falling back to EventKit. All URLs and OAuth state are synthetic.
void lateOAuthRegistration() {
    ii::runtime::Application app;
    require(static_cast<bool>(prepareCalendarWorker(app)), "Could not prepare the provider worker");
    LoginViewModel model; model.startLocalWorkspace();
    auto device = std::make_shared<FakeDevice>();
    std::string googleId, microsoftId;
    std::vector<std::string> urls;
    BrowserConnectionServices services{device, [&](const char* key) -> std::string {
        if (std::string_view(key) == "DAYMARK_GOOGLE_CLIENT_ID") return googleId;
        if (std::string_view(key) == "DAYMARK_MICROSOFT_CLIENT_ID") return microsoftId;
        return {};
    }, [&](std::string_view url) -> ii::core::Result<void> { urls.emplace_back(url); return {}; }};
    configureBrowserConnection(model, app, std::move(services));
    model.openAccountPicker(); model.connectGoogle();
    require(urls.empty() && !model.googleDirectAvailable.get() && model.localActive.get(),
            "A missing registration started authorization");
    googleId = "fixture-google-client";
    model.connectGoogle();
    require(model.googleDirectAvailable.get() && !model.outlookDirectAvailable.get() && urls.size() == 1 &&
            urls.back().find("accounts.google.com/") != std::string::npos,
            "A Google registration supplied after startup remained unavailable");
    model.cancelAccountPicker(); drain(app);
    microsoftId = "fixture-microsoft-client";
    model.openAccountPicker(); model.connectOutlook();
    require(model.outlookDirectAvailable.get() && urls.size() == 2 &&
            urls.back().find("login.microsoftonline.com/") != std::string::npos,
            "A Microsoft registration supplied after startup remained unavailable");
    model.cancelAccountPicker(); drain(app);
    googleId.clear(); model.openAccountPicker(); model.connectGoogle();
    require(!model.googleDirectAvailable.get() && urls.size() == 2 && device->authorizationCalls == 0 &&
            device->sourceCalls == 0 && model.localActive.get(),
            "A removed registration was reused or accessed device calendars");
}

// The product exposes the explicitly selected Google system route while
// preserving the direct Outlook route and rejecting generic device accounts.
void serverAccountRouting() {
    ii::runtime::Application app;
    require(static_cast<bool>(prepareCalendarWorker(app)), "Could not prepare the provider worker");
    auto device = std::make_shared<FakeDevice>();
    std::vector<std::string> urls;
    auto openBrowser = [&](std::string_view url) -> ii::core::Result<void> { urls.emplace_back(url); return {}; };
    LoginViewModel missing;
    missing.requireServerAccounts(); missing.startLocalWorkspace();
    missing.calendarEdited("Daymark calendar"); missing.createCalendar();
    const auto store = missing.workspace;
    BrowserConnectionServices absent{device, [](const char*) { return std::string{}; }, openBrowser};
    absent.googleDirectVerified = false; absent.outlookDirectVerified = false;
    configureBrowserConnection(missing, app, std::move(absent));
    missing.openAccountPicker(); missing.connectDevice(); missing.connectICloud();
    require(missing.deviceAvailable.get() && device->authorizationCalls == 0 && device->sourceCalls == 0 && device->connectCalls == 0,
            "Generic product routes accessed device calendars");
    missing.connectGoogle(); drain(app);
    require(missing.deviceSourcePickerOpen.get() && urls.empty() && missing.workspace == store,
            "Google did not offer system calendar selection without OAuth registration");
    missing.cancelDeviceSourceSelection();
    missing.connectOutlook();
    require(missing.status.get().find("OAuth") != std::string::npos && urls.empty() && missing.workspace == store,
            "Missing Outlook registration did not explain the blocker while preserving Daymark calendars");
    missing.openExternalWorkspace({"fixture", "owner", "device"});
    const auto deviceSession = missing.externalSession;
    const auto deviceAccount = deviceSession->connect({"fixture", "apple", "Device"}, std::make_shared<FixtureProvider>());
    bool rejected = false;
    try { missing.publishExternal(deviceSession, deviceAccount.id, deviceSession->calendars(deviceAccount.id)); }
    catch (const std::invalid_argument&) { rejected = true; }
    require(rejected && missing.workspace == store && missing.calendars.get().size() == 1,
            "A device account was published in the server-only product");

    auto configuration = [](const char* key) {
        return std::string_view(key).ends_with("CLIENT_ID") ? std::string("test-client-id") : std::string{};
    };
    LoginViewModel configured;
    configured.requireServerAccounts(); configured.startLocalWorkspace();
    configureBrowserConnection(configured, app, verified({device, configuration, openBrowser}));
    configured.openAccountPicker(); configured.connectOutlook();
    require(!urls.empty() && configured.localActive.get(), "A configured Outlook provider failed to start authorization");
    configured.cancelAccountPicker(); drain(app);
    require(urls.size() == 1 && urls[0].find("login.microsoftonline.com/") != std::string::npos,
            "Direct Outlook authorization used the wrong endpoint");
}

// A permission revoked after the chooser still leads to the same recovery UI.
void permissionRevokedAfterSelection() {
    ii::runtime::Application app;
    require(static_cast<bool>(prepareCalendarWorker(app)), "Could not prepare the provider worker");
    auto device = std::make_shared<FakeDevice>();
    LoginViewModel model;
    model.startLocalWorkspace();
    const auto localWorkspace = model.workspace;
    configureBrowserConnection(model, app, {device, [](const char*) { return std::string{}; }});
    model.openAccountPicker();
    model.connectDevice(); drain(app);
    device->provider->accessRevoked = true;
    model.deviceSourceAction("first")(); drain(app);
    require(model.deviceAccessNeedsSettings.get() && model.localActive.get() && model.workspace == localWorkspace && !model.deviceSourcePickerOpen.get(),
            "Permission revoked after selection did not offer settings and retry");
}

// A native host marks its UI thread as nonblocking, unlike the headless tests.
void deviceConnectionOnHostLoop() {
    ii::runtime::Application app;
    require(static_cast<bool>(prepareCalendarWorker(app)), "Could not prepare the provider worker");
    LoginViewModel model;
    auto device = std::make_shared<FakeDevice>();
    configureBrowserConnection(model, app, {device, [](const char*) { return std::string{}; }});
    ii::runtime::HostLoop host(app.event_loop(), []() noexcept {}, {false});
    model.connectICloud();
    require(model.status.get().find("Could not start the calendar worker") == std::string::npos,
            "Device connection attempted to start a worker on the native host thread");
    require(static_cast<bool>(host.close()), "Could not close the simulated host loop");
    drain(app);
    require(model.deviceSourcePickerOpen.get(), "Native-host connection did not find device sources");
}

// Exercise the production worker handoff using a synthetic connected occurrence.
void occurrenceUpdateWorker() {
    using namespace iiCalendarIntegration;
    ii::runtime::Application app; require(static_cast<bool>(prepareCalendarWorker(app)), "Could not prepare the provider worker");
    LoginViewModel model; auto device = std::make_shared<FakeDevice>();
    const auto start = Clock::sample().wallTime;
    Event item; item.id = "occurrence"; item.title = "Original";
    item.schedule = TimedSchedule{{start, start + Duration(3600)}, "UTC"};
    device->provider->fixtureEvent = item;
    configureBrowserConnection(model, app, {device, [](const char*) { return std::string{}; }});
    model.connectICloud(); drain(app); model.deviceSourceAction("first")(); drain(app);
    require(device->provider->taskSnapshotReads == 0, "Device tasks were read before Reminders access was granted");
    const auto event = model.workspace->allEvents().at(0);
    model.selectEvent(event.id); model.editSelectedEvent(); model.eventTitleEdited("Saved"); model.createEvent();
    require(model.eventSaving.get() && model.workspace->event(event.id)->title == "Original", "Worker update was optimistic");
    drain(app);
    require(device->provider->updateWrites == 1 && model.workspace->event(event.id)->title == "Saved" && !model.eventModalOpen.get(),
            "Worker did not publish the confirmed occurrence");
    device->provider->updateFails = true;
    model.editSelectedEvent(); model.eventTitleEdited("Rejected"); model.createEvent(); drain(app);
    require(device->provider->updateWrites == 2 && model.eventModalOpen.get() && model.workspace->event(event.id)->title == "Saved" &&
            !model.modalMessage.get().empty(), "Worker failure changed the snapshot or hid the error");
}

// Writes and the distinct Reminders permission use the actual host worker path.
void creationWorkerAndRemindersPermission() {
    using Permission = iiCalendarIntegration::AppleCalendarAuthorization;
    ii::runtime::Application app;
    require(static_cast<bool>(prepareCalendarWorker(app)), "Could not prepare the provider worker");
    LoginViewModel model;
    auto device = std::make_shared<FakeDevice>();
    configureBrowserConnection(model, app, {device, [](const char*) { return std::string{}; }});
    model.connectICloud(); drain(app); model.deviceSourceAction("first")(); drain(app);
    const auto reads = device->provider->eventReads.load();
    model.openEventModal(); model.eventTitleEdited("Event");
    model.eventStartEdited("2026-11-25T10:00:00Z"); model.eventEndEdited("2026-11-25T11:00:00Z");
    model.createEvent(); drain(app);
    require(device->provider->eventWrites == 1 && device->provider->eventReads == reads && !model.eventModalOpen.get(),
            "Event creation did not use one write without an extra provider read");
    model.openTaskModal(); model.eventTitleEdited("Task");
    model.eventStartEdited("2026-11-25T10:00:00Z"); model.eventEndEdited("2026-11-25T11:00:00Z");
    model.createEvent();
    require(static_cast<bool>(device->pendingReminders) && device->provider->taskListReads == 0,
            "Reminders permission was not requested before list access");
    device->pendingReminders(false); (void)app.event_loop().poll();
    require(!model.eventSaving.get() && model.eventModalOpen.get() && device->provider->taskWrites == 0,
            "Denied Reminders permission did not preserve the draft");
    model.createEvent();
    device->remindersPermission = Permission::FullAccess;
    device->pendingReminders(true); (void)app.event_loop().poll(); drain(app); drain(app);
    require(device->provider->taskListReads == 1 && device->provider->taskWrites == 1 && !model.eventModalOpen.get(),
            "An authorized task did not reach its account's default list");
}

// Navigation requests only missing ranges; the clock periodically refreshes the
// currently displayed range without an extra read for an already loaded day.
void synchronizeConnectedCalendars() {
    ii::runtime::Application app;
    require(static_cast<bool>(prepareCalendarWorker(app)), "Could not prepare the provider worker");
    LoginViewModel model;
    auto device = std::make_shared<FakeDevice>();
    configureBrowserConnection(model, app, {device, [](const char*) { return std::string{}; }});
    model.connectICloud(); drain(app); model.deviceSourceAction("first")(); drain(app);
    const auto initial = device->provider->eventReads.load();
    require(initial == 1, "The fixture did not load exactly once");
    model.selectDate("2032-06-01"); drain(app);
    require(device->provider->eventReads == initial + 1, "Navigation did not load the missing period");
    model.selectDate("2032-06-02"); drain(app);
    require(device->provider->eventReads == initial + 1, "A loaded period was unnecessarily re-read");
    model.checkClock(iiCalendarIntegration::Clock::sample().wallTime + iiCalendarIntegration::Duration(6 * 60));
    drain(app);
    require(device->provider->eventReads == initial + 2, "The connected account did not refresh periodically");
    require(device->provider->taskSnapshotReads == 0, "Periodic refresh read tasks before Reminders access was granted");
    device->remindersPermission = iiCalendarIntegration::AppleCalendarAuthorization::FullAccess;
    model.checkClock(iiCalendarIntegration::Clock::sample().wallTime + iiCalendarIntegration::Duration(12 * 60));
    drain(app);
    require(device->provider->taskSnapshotReads == 1, "Authorized periodic refresh did not read device tasks");

    std::promise<void> entered, release;
    auto ready = entered.get_future(); auto proceed = release.get_future().share();
    std::atomic_bool first{true};
    device->provider->onEventRead = [&] { if (first.exchange(false)) { entered.set_value(); proceed.wait(); } };
    model.selectDate("2036-06-01");
    const auto started = ready.wait_for(std::chrono::seconds(5)) == std::future_status::ready;
    if (started) model.selectDate("2040-06-01");
    release.set_value(); drain(app); drain(app);
    require(started && device->provider->eventReads == initial + 5,
            "Navigation during a refresh was lost or duplicated");
    std::promise<void> retiring, released;
    auto retiringReady = retiring.get_future(); auto retirementWait = released.get_future().share();
    device->provider->onEventRead = [&] { retiring.set_value(); retirementWait.wait(); };
    model.selectDate("2044-06-01");
    const auto retiringStarted = retiringReady.wait_for(std::chrono::seconds(5)) == std::future_status::ready;
    model.signOut();
    released.set_value(); drain(app);
    device->provider->onEventRead = {};
    model.checkClock(iiCalendarIntegration::Clock::sample().wallTime + iiCalendarIntegration::Duration(12 * 60));
    drain(app);
    require(retiringStarted && device->provider->eventReads == initial + 6 && !model.localActive.get(),
            "A retired refresh restored a signed-out account");
}

// A missing date range must not turn a failed provider request into a request
// on every clock tick or navigation. A user explicitly reopening free-time
// search can retry once. The fixture never contacts a real provider.
void failedSynchronizationWaitsBeforeRetry() {
    using namespace iiCalendarIntegration;
    ii::runtime::Application app;
    require(static_cast<bool>(prepareCalendarWorker(app)), "Could not prepare the provider worker");
    LoginViewModel model;
    auto device = std::make_shared<FakeDevice>();
    configureBrowserConnection(model, app, {device, [](const char*) { return std::string{}; }});
    model.connectICloud(); drain(app); model.deviceSourceAction("first")(); drain(app);
    const auto initial = device->provider->eventReads.load();
    const auto oldCalendars = model.workspace->calendars().size();

    device->provider->invalidResponse = true;
    model.selectDate("2032-06-01"); drain(app);
    require(device->provider->eventReads == initial + 1 &&
            model.workspace->calendars().size() == oldCalendars &&
            model.status.get().find("Could not refresh") != std::string::npos,
            "The failed refresh did not retain the previous snapshot and report the error");
    const auto failedAt = Clock::sample().wallTime;
    model.checkClock(failedAt + Duration(1)); drain(app);
    require(device->provider->eventReads == initial + 1, "A clock tick retried a failed refresh too early");
    model.selectDate("2033-06-01"); drain(app);
    require(device->provider->eventReads == initial + 1, "Navigation retried a failed refresh too early");
    model.toggleFreeTime(); drain(app);
    require(device->provider->eventReads == initial + 2, "Explicit free-time search did not retry the failed account");
    model.checkClock(failedAt + Duration(2)); drain(app);
    require(device->provider->eventReads == initial + 2, "A failed explicit retry started a clock-driven request loop");

    device->provider->invalidResponse = false;
    model.checkClock(failedAt + Duration(301)); drain(app);
    require(device->provider->eventReads == initial + 3, "The account did not retry after the cooldown");
    model.selectDate("2033-06-02"); drain(app);
    require(device->provider->eventReads == initial + 3, "A successful retry did not load the visible range");
}

// Exercise real Preferences controls and the production connection callback
// together, using only synthetic providers and an in-memory local workspace.
void providerButtons() {
    using View = lvui_generated::PreferencesView;
    using ii::gui::detail::WidgetState;
    ii::runtime::Application app;
    require(static_cast<bool>(prepareCalendarWorker(app)), "Could not prepare the provider worker");
    LoginViewModel model; model.startLocalWorkspace();
    model.calendarEdited("Local"); model.createCalendar();
    const auto retainedWorkspace = model.workspace;
    auto device = std::make_shared<FakeDevice>();
    std::vector<std::string> urls;
    auto config = [](const char* key) {
        return std::string_view(key).ends_with("CLIENT_ID") ? std::string("test-client-id") : std::string{};
    };
    auto openBrowser = [&](std::string_view url) -> ii::core::Result<void> { urls.emplace_back(url); return {}; };
    int settingsOpened = 0;
    std::vector<CalendarSettingsCompletion> pendingSettings;
    auto services = verified({device, config, openBrowser});
    services.openCalendarSettings = [&](CalendarSettingsCompletion completion) {
        ++settingsOpened;
        if (settingsOpened == 1) completion(ii::core::fail(ii::core::ErrorCode::failed, "Fixture could not open settings"));
        else if (settingsOpened == 2) completion({});
        else pendingSettings.push_back(std::move(completion));
    };
    configureBrowserConnection(model, app, std::move(services));
    auto tree = std::make_shared<WidgetState>([](ii::runtime::Task task) { task(); });
    auto host = tree->content_host({}, "preferences-host", {1024, 720});
    require(static_cast<bool>(host), "Could not create the headless Preferences host");
    std::shared_ptr<View::Scope> scope;
    auto factories = lvui::native::BackendFactories{}.with<PreferencesViewModel>([&] { return PreferencesViewModel(model); });
    auto mounted = host->set_content([&](auto& builder) { return View::build(builder, {}, {}, &scope, factories); });
    require(static_cast<bool>(mounted) && static_cast<bool>(scope), "Could not mount Preferences");
    auto find = [&](const std::string& id, const std::string& accessibleName = {}) {
        auto snapshots = tree->snapshots();
        if (!snapshots) throw std::runtime_error("Cannot read preference widgets");
        for (const auto& item : *snapshots)
            if (item.visible && (item.id == id || item.id.ends_with("/" + id)) &&
                (accessibleName.empty() || item.accessibility_name == accessibleName)) {
                auto widget = tree->find(item.id);
                if (!widget) throw std::runtime_error("Cannot find preference widget");
                return *widget;
            }
        throw std::runtime_error("Missing preference widget: " + id);
    };
    auto click = [&](const ii::gui::Widget& widget) {
        require(static_cast<bool>(tree->drawing_snapshot({1024, 720})), "Cannot lay out preference widgets");
        const auto snapshot = widget.snapshot();
        require(static_cast<bool>(snapshot), "Cannot measure preference widget");
        const auto bounds = snapshot->visual_bounds;
        const auto x = bounds.x + bounds.width / 2, y = bounds.y + bounds.height / 2;
        require(bounds.width > 0 && bounds.height > 0, "Preference widget has no hit area");
        require(static_cast<bool>(tree->input({.kind=ii::gui::WidgetInputKind::pointer_down,.x=x,.y=y,.buttons=1})), "Pointer down failed");
        require(static_cast<bool>(tree->input({.kind=ii::gui::WidgetInputKind::pointer_up,.x=x,.y=y})), "Pointer up failed");
    };
    click(find("preference-accounts"));
    require(!model.accountPickerOpen.get(), "Showing provider choices started account selection");
    device->permission = iiCalendarIntegration::AppleCalendarAuthorization::Denied;
    click(find("preference-connect-device"));
    require(model.deviceAccessNeedsSettings.get() && model.localActive.get() && model.workspace == retainedWorkspace,
            "Denied permission did not preserve the local workspace and show recovery in Preferences");
    click(find("preference-open-calendar-settings"));
    require(settingsOpened == 1 && model.status.get().find("Could not open System Settings") != std::string::npos,
            "Preferences did not report a settings launch failure");
    click(find("preference-open-calendar-settings"));
    require(settingsOpened == 2 && model.status.get() == "System Settings opened. Allow full calendar access; use Try again if needed.",
            "Each settings click must dispatch again and replace an earlier failure");
    click(find("preference-open-calendar-settings"));
    click(find("preference-open-calendar-settings"));
    require(settingsOpened == 4 && pendingSettings.size() == 2 && model.status.get() == "Opening Calendar Privacy Settings.",
            "Consecutive settings clicks were not dispatched independently");
    pendingSettings[1]({});
    pendingSettings[0](ii::core::fail(ii::core::ErrorCode::failed, "Late fixture failure"));
    require(model.status.get() == "System Settings opened. Allow full calendar access; use Try again if needed.",
            "An earlier settings result overwrote the latest result");
    click(find("preference-open-calendar-settings"));
    device->permission = iiCalendarIntegration::AppleCalendarAuthorization::FullAccess;
    click(find("preference-retry-device"));
    pendingSettings.back()(ii::core::fail(ii::core::ErrorCode::failed, "Failure after retry"));
    require(model.status.get().find("Could not open System Settings") == std::string::npos, "An old settings result overwrote the retry");
    drain(app);
    require(model.deviceSourcePickerOpen.get(), "Preferences did not open the device chooser");
    const auto displayedIdentity = find("preference-device-id").text_content({0, std::string_view("Source ID: first").size()});
    const auto displayedCalendars = find("preference-device-calendars").text_content({0, std::string_view("Home\nWork").size()});
    require(displayedIdentity && displayedIdentity->text == "Source ID: first" && displayedCalendars && displayedCalendars->text == "Home\nWork",
            "Preferences did not render account identity and calendars");
    (void)find("preference-device-help");
    click(find("preference-device-back"));
    require(device->connectCalls == 0 && model.workspace == retainedWorkspace, "Back connected a source or replaced the local workspace");
    const auto sourceCalls = device->sourceCalls.load(), authorizationCalls = device->authorizationCalls.load();
    for (const auto* id : {"preference-connect-outlook", "preference-connect-google"}) {
        click(find(id));
        require(!urls.empty() && model.status.get().find("browser") != std::string::npos, "Provider did not start browser authorization");
        require(device->authorizationCalls == authorizationCalls && device->sourceCalls == sourceCalls && !device->pending &&
                !model.deviceSourcePickerOpen.get(), "OAuth provider accessed device accounts");
        click(find("preference-cancel-account"));
        drain(app);
        require(!model.accountPickerOpen.get(), "Cancelling did not retire the provider attempt");
    }
    require(urls.size() == 2 && urls[0].find("login.microsoftonline.com/") != std::string::npos &&
            urls[1].find("accounts.google.com/") != std::string::npos, "Provider buttons opened the wrong authorization endpoints");
    for (const auto& url : urls)
        require(url.find("client_id=test-client-id") != std::string::npos && url.find("code_challenge_method=S256") != std::string::npos,
                "Authorization did not use the configured client and PKCE");
    click(find("preference-connect-device"));
    drain(app);
    click(find("preference-device-source", "Work"));
    drain(app);
    require(device->connectedId == "second" && model.localActive.get() && model.workspace == retainedWorkspace &&
            std::ranges::any_of(model.calendars.get(), [](const auto& calendar) { return calendar.name == "Local"; }),
            "Preferences did not connect the selected source while retaining local calendars");
}

void useDeviceSource() {
    ii::runtime::Application app;
    require(static_cast<bool>(prepareCalendarWorker(app)), "Could not prepare the provider worker");
    LoginViewModel model;
    auto device = std::make_shared<FakeDevice>();
    configureBrowserConnection(model, app, {device, [](const char*) { return std::string{}; }});
    model.connectICloud();
    drain(app);
    require(model.deviceSourcePickerOpen.get() && model.deviceSources.get().size() == 2,
            "Provider did not offer device calendar sources");
    require(device->connectCalls == 0 && !model.localActive.get(), "Calendar data was loaded before selection");
    model.deviceSourceAction("second")();
    drain(app);
    require(device->connectCalls == 1 && device->connectedId == "second" && model.localActive.get() &&
            model.calendars.get().size() == 1, "The selected source did not publish its calendar");
}

// Malformed provider data must be distinguished from authorization failures
// without exposing the provider's potentially private error content.
void invalidDeviceData() {
    ii::runtime::Application app;
    require(static_cast<bool>(prepareCalendarWorker(app)), "Could not prepare the provider worker");
    LoginViewModel model;
    auto device = std::make_shared<FakeDevice>();
    device->provider->invalidResponse = true;
    configureBrowserConnection(model, app, {device, [](const char*) { return std::string{}; }});
    model.connectICloud(); drain(app); model.deviceSourceAction("first")(); drain(app);
    require(model.status.get().find("calendar data") != std::string::npos &&
            model.status.get().find("synthetic provider failure") == std::string::npos,
            "Invalid provider data was not explained safely");
}

// Missing browser client settings must not request unrelated device permissions.
void missingOAuthSettings() {
    for (auto provider : {CalendarProvider::Google, CalendarProvider::Outlook}) {
        ii::runtime::Application app;
        LoginViewModel model;
        auto device = std::make_shared<FakeDevice>();
        device->deviceAvailable = false;
        device->permission = iiCalendarIntegration::AppleCalendarAuthorization::NotDetermined;
        bool browserOpened = false;
        configureBrowserConnection(model, app, {device, [](const char*) { return std::string{}; },
            [&](std::string_view) -> ii::core::Result<void> { browserOpened = true; return {}; }});
        if (provider == CalendarProvider::Google) model.connectGoogle(); else model.connectOutlook();
        require(device->authorizationCalls == 0 && !device->pending && device->sourceCalls == 0 &&
                !browserOpened && !model.localActive.get(),
                "Missing OAuth settings accessed another account");
        require(model.status.get().find("not available") != std::string::npos,
                "Unavailable direct login was not explained");
    }
}

// An unavailable direct route never silently falls back to a device source.
void deviceFallbackForBrowserProviders() {
    for (auto provider : {CalendarProvider::Google, CalendarProvider::Outlook}) {
        ii::runtime::Application app;
        require(static_cast<bool>(prepareCalendarWorker(app)), "Could not prepare the provider worker");
        LoginViewModel model;
        auto device = std::make_shared<FakeDevice>();
        bool browserOpened = false;
        configureBrowserConnection(model, app, {device, [](const char*) { return std::string{}; },
            [&](std::string_view) -> ii::core::Result<void> { browserOpened = true; return {}; }});
        if (provider == CalendarProvider::Google) model.connectGoogle(); else model.connectOutlook();
        drain(app);
        require(!model.deviceSourcePickerOpen.get() && device->connectCalls == 0 && !browserOpened && device->sourceCalls == 0,
                "Unavailable direct login silently accessed device accounts");
        model.connectDevice(); drain(app);
        require(model.deviceSourcePickerOpen.get(), "Explicit device route did not offer source selection");
        model.deviceSourceAction("second")(); drain(app);
        require(device->connectedId == "second" && model.localActive.get(),
                "Device fallback did not connect the selected source");
    }
}

void permissionAndCancellation() {
    ii::runtime::Application app;
    require(static_cast<bool>(prepareCalendarWorker(app)), "Could not prepare the provider worker");
    LoginViewModel model;
    auto device = std::make_shared<FakeDevice>();
    device->permission = iiCalendarIntegration::AppleCalendarAuthorization::NotDetermined;
    configureBrowserConnection(model, app, {device, [](const char*) { return std::string{}; }});
    model.connectICloud();
    require(static_cast<bool>(device->pending) && device->sourceCalls == 0, "Device permission was skipped");
    device->pending(true);
    (void)app.event_loop().poll();
    drain(app);
    auto stale = model.deviceSourceAction("first");
    model.cancelDeviceSourceSelection();
    stale();
    require(device->connectCalls == 0 && !model.localActive.get(), "A cancelled source was connected");
}

// A denied or late OS permission must never enumerate or connect an account.
void deniedAndRetiredPermission() {
    for (bool retire : {false, true}) {
        ii::runtime::Application app;
        LoginViewModel model;
        auto device = std::make_shared<FakeDevice>();
        device->permission = iiCalendarIntegration::AppleCalendarAuthorization::NotDetermined;
        configureBrowserConnection(model, app, {device, [](const char*) { return std::string{}; }});
        model.connectICloud();
        require(static_cast<bool>(device->pending), "Missing permission request");
        if (retire) model.signOut();
        device->pending(retire);
        (void)app.event_loop().poll();
        require(device->sourceCalls == 0 && device->connectCalls == 0 && !model.deviceSourcePickerOpen.get(),
                "Denied or retired permission accessed device sources");
        if (!retire) require(model.status.get().find("Allow Daymark") != std::string::npos,
                             "Denied calendar permission was not explained");
    }
}

// Relaunch uses a secure-store fixture and provider fixtures, never real accounts.
class MemoryCredentialStore final : public daymark::SecureCredentialStore {
public:
    std::optional<std::string> value;
    std::optional<std::string> load() override { return value; }
    void save(std::string_view input) override { value = std::string(input); }
    void clear() override { value.reset(); }
};
class UnavailableCredentialStore final : public daymark::SecureCredentialStore {
public:
    std::optional<std::string> load() override { throw std::runtime_error("isolated unavailable vault"); }
    void save(std::string_view) override { throw std::runtime_error("isolated unavailable vault"); }
    void clear() override { throw std::runtime_error("isolated unavailable vault"); }
};

// The saved selection is device-local metadata. A missing source never falls
// back to another account, and legacy Google tokens must not be exercised.
void systemGoogleRestoration() {
    using namespace daymark;
    const auto root = std::filesystem::path(__FILE__).parent_path().parent_path() / "resources/tests";
    const auto directory = root / ("daymark-system-source-" + oauthRandom());
    require(std::filesystem::create_directory(directory), "Could not create isolated system source fixture");
    struct Cleanup { std::filesystem::path path; ~Cleanup() { std::error_code error; std::filesystem::remove_all(path, error); }} cleanup{directory};
    const auto file = directory / "workspace.sqlite";
    { CalendarWorkspace workspace("daymark-local", file); workspace.setSystemGoogleSource("second", true); }
    auto vault = std::make_shared<OAuthCredentialStore>(std::make_shared<MemoryCredentialStore>());
    vault->upsert({"fixture", "daymark-local", "fixture-device", {}}, {OAuthProvider::Google, "legacy-google", "legacy-client", "legacy-token"});
    ii::runtime::Application app;
    require(static_cast<bool>(prepareCalendarWorker(app)), "Could not prepare the provider worker");
    int oauthCalls = 0, networkCalls = 0;
    auto fixtureServices = [&](std::shared_ptr<FakeDevice> device) {
        BrowserConnectionServices services;
        services.device = std::move(device); services.credentials = vault;
        services.configuration = [](const char*) { return std::string("legacy-client"); };
        services.oauthPost = [&](const auto&, const auto&) -> std::string { ++oauthCalls; throw std::runtime_error("unexpected OAuth"); };
        services.calendarTransport = [&](const auto&) -> iiCalendarIntegration::CalendarHttpResponse { ++networkCalls; throw std::runtime_error("unexpected API"); };
        return services;
    };
    {
        LoginViewModel model; model.requireServerAccounts();
        model.setWorkspaceFactory([file](std::string owner) { return std::make_shared<CalendarWorkspace>(std::move(owner), file); });
        model.startLocalWorkspace();
        auto device = std::make_shared<FakeDevice>(); device->noSources = true;
        configureBrowserConnection(model, app, fixtureServices(device)); drain(app);
        require(device->connectCalls == 0 && model.workspace->systemGoogleSources().contains("second") && model.localActive.get(),
                "A missing saved source was replaced or forgotten");
    }
    {
        LoginViewModel model; model.requireServerAccounts();
        model.setWorkspaceFactory([file](std::string owner) { return std::make_shared<CalendarWorkspace>(std::move(owner), file); });
        model.startLocalWorkspace();
        auto device = std::make_shared<FakeDevice>();
        auto services = fixtureServices(device);
        services.credentials = std::make_shared<OAuthCredentialStore>(std::make_shared<UnavailableCredentialStore>());
        configureBrowserConnection(model, app, std::move(services)); drain(app);
        require(device->connectedId == "second" && device->connectCalls == 1 && model.workspace->calendars().size() == 1,
                "An unavailable OAuth vault prevented system calendar restoration");
    }
    {
        LoginViewModel model; model.requireServerAccounts();
        model.setWorkspaceFactory([file](std::string owner) { return std::make_shared<CalendarWorkspace>(std::move(owner), file); });
        model.startLocalWorkspace();
        auto device = std::make_shared<FakeDevice>();
        configureBrowserConnection(model, app, fixtureServices(device)); drain(app);
        require(device->connectedId == "second" && device->connectCalls == 1 && device->remindersChecks == 0 &&
                model.workspace->calendars().size() == 1 && oauthCalls == 0 && networkCalls == 0 && vault->load().has_value(),
                "The saved system source did not restore safely or used old Google credentials");
        model.disconnectAccounts();
        require(model.workspace->systemGoogleSources().empty() && !vault->load(),
                "Explicit disconnect did not clear local selections and saved credentials");
    }
    { CalendarWorkspace workspace("daymark-local", file); require(workspace.systemGoogleSources().empty(), "Source removal was not durable"); }
}

void systemGooglePermissionRecovery() {
    ii::runtime::Application app;
    require(static_cast<bool>(prepareCalendarWorker(app)), "Could not prepare the provider worker");
    LoginViewModel model; model.requireServerAccounts(); model.startLocalWorkspace();
    auto device = std::make_shared<FakeDevice>();
    device->permission = iiCalendarIntegration::AppleCalendarAuthorization::Denied;
    BrowserConnectionServices services; services.device = device; services.configuration = [](const char*) { return std::string{}; };
    services.permissionRecheckInterval = std::chrono::milliseconds(1);
    configureBrowserConnection(model, app, std::move(services));
    model.openAccountPicker(); model.connectGoogle();
    require(model.deviceAccessNeedsSettings.get() && device->sourceCalls == 0, "Denied access read system sources");
    device->permission = iiCalendarIntegration::AppleCalendarAuthorization::FullAccess;
    pumpPermissionRecovery(app);
    require(model.deviceSourcePickerOpen.get() && device->sourceCalls == 1 && device->connectCalls == 0,
            "Permission recovery did not resume the Google source chooser");
}
// Direct iCloud attaches and restores without touching EventKit or a real vault.
void directICloudConnection() {
    using namespace daymark;
    auto backend = std::make_shared<MemoryCredentialStore>();
    auto vault = std::make_shared<OAuthCredentialStore>(backend);
    auto device = std::make_shared<FakeDevice>();
    std::atomic_int calendarReads{0};
    bool differentPrincipal = false;
    ICloudTransport transport = [&](const ICloudRequest& request, std::string_view account, std::string_view password) {
        require(account == "fixture@example.test" && password == "fixture-app-password", "The direct iCloud credentials were not passed privately");
        if (request.url == "https://caldav.icloud.com/") return ICloudResponse{207,
            std::string(R"(<d:multistatus xmlns:d="DAV:"><d:response><d:propstat><d:prop><d:current-user-principal><d:href>)") +
            (differentPrincipal ? "/different/principal/" : "/fixture/principal/") +
            R"(</d:href></d:current-user-principal></d:prop><d:status>HTTP/1.1 200 OK</d:status></d:propstat></d:response></d:multistatus>)", {}};
        if (request.url.ends_with("/principal/")) return ICloudResponse{207,
            R"(<d:multistatus xmlns:d="DAV:" xmlns:c="urn:ietf:params:xml:ns:caldav"><d:response><d:propstat><d:prop><c:calendar-home-set><d:href>/fixture/calendars/</d:href></c:calendar-home-set></d:prop><d:status>HTTP/1.1 200 OK</d:status></d:propstat></d:response></d:multistatus>)", {}};
        ++calendarReads;
        if (request.url.ends_with("/fixture/calendars/")) return ICloudResponse{207,
            R"(<d:multistatus xmlns:d="DAV:" xmlns:c="urn:ietf:params:xml:ns:caldav"><d:response><d:href>/fixture/calendars/home/</d:href><d:propstat><d:prop><d:resourcetype><c:calendar/></d:resourcetype><d:displayname>iCloud Home</d:displayname></d:prop><d:status>HTTP/1.1 200 OK</d:status></d:propstat></d:response></d:multistatus>)", {}};
        if (request.url.ends_with("/fixture/calendars/home/")) return ICloudResponse{207,
            R"(<d:multistatus xmlns:d="DAV:"/>)", {}};
        throw std::runtime_error("Unexpected direct iCloud request");
    };
    ii::runtime::Application app;
    require(static_cast<bool>(prepareCalendarWorker(app)), "Could not prepare the iCloud worker");
    const auto services = [&] {
        BrowserConnectionServices value{device, [](const char*) { return std::string{}; }, {}, vault};
        value.iCloudTransport = transport; return value;
    };
    {
        LoginViewModel model; model.startLocalWorkspace();
        model.calendarEdited("Local"); model.createCalendar();
        const auto local = model.workspace;
        configureBrowserConnection(model, app, services()); drain(app);
        model.openAccountPicker(); model.connectICloudDirect("fixture@example.test", "fixture-app-password"); drain(app);
        const auto saved = vault->load();
        require(model.localActive.get() && model.workspace == local && model.calendars.get().size() == 2 &&
                std::ranges::any_of(model.calendars.get(), [](const auto& item) { return item.name == "iCloud Home" && item.readOnly; }) &&
                saved && saved->accounts.size() == 1 && saved->accounts[0].provider == OAuthProvider::ICloudCalDAV &&
                saved->accounts[0].refreshToken == "fixture-app-password" && device->authorizationCalls == 0 && device->sourceCalls == 0,
                "Direct iCloud did not attach a read-only account without device access");
    }
    {
        LoginViewModel restored; restored.startLocalWorkspace(); const auto local = restored.workspace;
        configureBrowserConnection(restored, app, services()); drain(app);
        require(restored.localActive.get() && restored.workspace == local && restored.calendars.get().size() == 1 &&
                restored.calendars.get()[0].name == "iCloud Home", "The direct iCloud account did not restore into the local workspace");
    }
    calendarReads = 0; differentPrincipal = true;
    {
        LoginViewModel mismatch; mismatch.startLocalWorkspace();
        configureBrowserConnection(mismatch, app, services()); drain(app);
        require(calendarReads == 0 && mismatch.calendars.get().empty() &&
                mismatch.workspaceMessage.get().find("could not be restored") != std::string::npos && vault->load(),
                "An iCloud account with a different principal was read or treated as restored");
        mismatch.disconnectAccounts();
        require(!vault->load(), "Signing out retained the iCloud credential");
    }
    differentPrincipal = false;
    {
        LoginViewModel denied; denied.startLocalWorkspace();
        auto rejected = services();
        rejected.iCloudTransport = [](const auto&, auto, auto) { return ICloudResponse{401, {}, {}}; };
        configureBrowserConnection(denied, app, std::move(rejected)); drain(app);
        denied.openAccountPicker(); denied.connectICloudDirect("fixture@example.test", "fixture-app-password"); drain(app);
        require(denied.localActive.get() && denied.calendars.get().empty() && !vault->load() &&
                denied.status.get().find("did not accept") != std::string::npos && denied.status.get().find("fixture-app-password") == std::string::npos,
                "An iCloud authentication failure was hidden or persisted");
    }
    {
        std::promise<void> entered, release;
        auto ready = entered.get_future(); auto wait = release.get_future().share();
        LoginViewModel cancelled; cancelled.startLocalWorkspace();
        auto paused = services();
        paused.iCloudTransport = [&, transport](const ICloudRequest& request, std::string_view account, std::string_view password) {
            if (request.method == "REPORT") { entered.set_value(); wait.wait(); }
            return transport(request, account, password);
        };
        configureBrowserConnection(cancelled, app, std::move(paused)); drain(app);
        cancelled.openAccountPicker(); cancelled.connectICloudDirect("fixture@example.test", "fixture-app-password");
        const bool started = ready.wait_for(std::chrono::seconds(5)) == std::future_status::ready;
        if (started) cancelled.cancelAccountPicker();
        release.set_value(); drain(app);
        require(started && cancelled.localActive.get() && cancelled.calendars.get().empty() && !vault->load(),
                "A cancelled iCloud connection published a snapshot or credential");
    }
}
// A busy provider worker cannot defer or lose the user's sign-out deletion.
void signOutWhileWorkerBusy() {
    using namespace daymark;
    auto backend = std::make_shared<MemoryCredentialStore>();
    auto vault = std::make_shared<OAuthCredentialStore>(backend);
    ii::runtime::Application app;
    require(static_cast<bool>(prepareCalendarWorker(app)), "Could not prepare worker");
    LoginViewModel model;
    configureBrowserConnection(model, app, {std::make_shared<FakeDevice>(), [](const char*) { return std::string{}; }, {}, vault});
    drain(app);
    vault->upsert({"example.daymark", "owner", "device", {}}, {OAuthProvider::Google, "subject", "client", "refresh"});
    std::promise<void> entered, release;
    auto ready = entered.get_future(); auto wait = release.get_future().share();
    require(static_cast<bool>(app.workers().post([&] { entered.set_value(); wait.wait(); })), "Could not occupy worker");
    ready.wait();
    model.signOut();
    const bool deleted = !vault->load();
    release.set_value(); drain(app);
    require(deleted, "Sign out returned before stored credentials were removed");
    LoginViewModel failed;
    failed.setForgetCredentialsRequest([] { throw std::runtime_error("fixture vault failure"); });
    failed.signOut();
    require(!failed.localActive.get() && failed.status.get().find("could not be removed") != std::string::npos,
            "A failed credential deletion was presented as successful");
}
void restoreAccountsAndTasks() {
    using namespace daymark;
    using namespace iiCalendarIntegration;
    auto backend = std::make_shared<MemoryCredentialStore>();
    auto vault = std::make_shared<OAuthCredentialStore>(backend);
    OAuthStoredWorkspace workspace{"com.iisacc.daymark", "owner", "device", {}};
    vault->upsert(workspace, {OAuthProvider::Google, "g", "google-client", "google-refresh"});
    vault->upsert(workspace, {OAuthProvider::Microsoft, "m", "microsoft-client", "microsoft-refresh"});
    ii::runtime::Application app;
    require(static_cast<bool>(prepareCalendarWorker(app)), "Could not prepare restoration worker");
    LoginViewModel model;
    model.startLocalWorkspace();
    model.calendarEdited("Local preserved"); model.createCalendar();
    const auto retainedWorkspace = model.workspace;
    auto configuration = [](const char* key) -> std::string {
        const std::string_view name(key);
        if (name == "DAYMARK_GOOGLE_CLIENT_ID") return "google-client";
        if (name == "DAYMARK_MICROSOFT_CLIENT_ID") return "microsoft-client";
        return {};
    };
    OAuthPost post = [](const OAuthConfig& config, const std::string& body) {
        if (body.find("grant_type=authorization_code") != std::string::npos)
            return config.provider == OAuthProvider::Google
                ? std::string(R"({"access_token":"google-token","refresh_token":"google-first","expires_in":3600})")
                : std::string(R"({"access_token":"microsoft-token","refresh_token":"microsoft-first","expires_in":3600})");
        require(body.find("grant_type=refresh_token") != std::string::npos, "Expected a refresh grant");
        return config.provider == OAuthProvider::Google
            ? std::string(R"({"access_token":"google-token","refresh_token":"google-rotated","expires_in":3600})")
            : std::string(R"({"access_token":"microsoft-token","refresh_token":"microsoft-rotated","expires_in":3600})");
    };
    CalendarHttpGet get = [](const CalendarHttpRequest& request) -> CalendarHttpResponse {
        if (request.url.find("userinfo") != std::string::npos) return {200, R"({"sub":"g","name":"Google"})"};
        if (request.url.find("graph.microsoft.com/v1.0/me?$select=") != std::string::npos) return {200, R"({"id":"m","displayName":"Outlook"})"};
        if (request.url.find("/users/me/calendarList") != std::string::npos) return {200, R"({"items":[{"id":"gcal","summary":"Google"}]})"};
        if (request.url.find("/me/calendars?") != std::string::npos) return {200, R"({"value":[{"id":"mcal","name":"Outlook"}]})"};
        if (request.url.find("calendarView?") != std::string::npos) return {200, R"({"value":[]})"};
        if (request.url.find("/events?") != std::string::npos) return {200, R"({"items":[]})"};
        if (request.url.find("/users/@me/lists") != std::string::npos) return {200, R"({"items":[{"id":"gl","title":"Google list"}]})"};
        if (request.url.find("tasks.googleapis.com") != std::string::npos) return {200, R"({"items":[{"id":"gt","title":"Undated"}]})"};
        if (request.url.find("/todo/lists?") != std::string::npos) return {200, R"({"value":[{"id":"ml","displayName":"Microsoft list"}]})"};
        if (request.url.find("/todo/lists/ml/tasks?") != std::string::npos) return {200, R"({"value":[{"id":"mt","title":"Outlook task"}]})"};
        throw std::runtime_error("Unexpected fixture request");
    };
    configureBrowserConnection(model, app, {std::make_shared<FakeDevice>(), configuration, {}, vault, post, get});
    model.openAccountPicker();
    drain(app);
    require(model.localActive.get() && model.workspace == retainedWorkspace && model.calendars.get().size() == 3 &&
            std::ranges::any_of(model.calendars.get(), [](const auto& calendar) { return calendar.name == "Local preserved"; }) &&
            model.connectedTasks.get().size() == 2 && model.accountPickerOpen.get(),
            "Restoration replaced the local workspace or closed the active account picker");
    model.cancelAccountPicker();
    const auto saved = vault->load();
    require(saved && saved->accounts.size() == 2 && saved->accounts[0].refreshToken == "google-rotated" &&
            saved->accounts[1].refreshToken == "microsoft-rotated", "Rotated credentials were not saved");
    model.signOut();
    drain(app);
    require(!vault->load(), "Sign out retained restorable credentials");

    // A different authenticated subject never reaches a calendar endpoint and
    // cannot replace the stored refresh token even if the server rotates it.
    vault->upsert(workspace, {OAuthProvider::Google, "expected-other", "google-client", "before-mismatch"});
    int calendarReads = 0;
    CalendarHttpGet trackingGet = [&](const CalendarHttpRequest& request) {
        if (request.url.find("calendarList") != std::string::npos) ++calendarReads;
        return get(request);
    };
    LoginViewModel mismatch;
    mismatch.startLocalWorkspace();
    const auto mismatchWorkspace = mismatch.workspace;
    configureBrowserConnection(mismatch, app, {std::make_shared<FakeDevice>(), configuration, {}, vault, post, trackingGet});
    drain(app);
    const auto preserved = vault->load();
    require(mismatch.localActive.get() && mismatch.workspace == mismatchWorkspace &&
            mismatch.externalWorkspaceIdentity() == CalendarWorkspaceIdentity{"com.iisacc.daymark", "owner", "device"} &&
            mismatch.workspaceMessage.get().find("could not be restored") != std::string::npos && calendarReads == 0 && preserved &&
            preserved->accounts[0].refreshToken == "before-mismatch", "A mismatched account was read or overwrote its credential");
    // Existing local calendars remain available even if every provider is offline.
    LoginViewModel offline;
    offline.setWorkspaceFactory([](std::string owner) {
        auto result = std::make_shared<CalendarWorkspace>(std::move(owner));
        result->createCalendar("Saved local calendar");
        return result;
    });
    configureBrowserConnection(offline, app, {std::make_shared<FakeDevice>(), configuration, {}, vault, post, trackingGet});
    drain(app);
    require(offline.localActive.get() && offline.calendars.get().size() == 1 &&
            offline.calendars.get()[0].name == "Saved local calendar", "Offline startup hid saved local calendars");
    vault->clear();

    // Connect from Preferences and deliver the browser callback over loopback.
    std::future<void> callback;
    auto openBrowser = [&](std::string_view request) -> ii::core::Result<void> {
        callback = std::async(std::launch::async, [url = std::string(request)] {
            auto* curl = curl_easy_init(); require(curl != nullptr, "Could not create loopback fixture");
            const auto parameter = [&](const char* name) {
                const auto start = url.find(std::string(name) + '=');
                require(start != std::string::npos, "Missing authorization parameter");
                const auto valueStart = start + std::string_view(name).size() + 1;
                const auto valueEnd = url.find('&', valueStart);
                const auto encoded = url.substr(valueStart, valueEnd - valueStart);
                int length = 0; auto* decoded = curl_easy_unescape(curl, encoded.c_str(), static_cast<int>(encoded.size()), &length);
                require(decoded != nullptr, "Could not decode callback");
                std::string result(decoded, static_cast<std::size_t>(length)); curl_free(decoded); return result;
            };
            const auto target = parameter("redirect_uri") + "?state=" + parameter("state") + "&code=fixture";
            curl_easy_setopt(curl, CURLOPT_URL, target.c_str());
            curl_easy_setopt(curl, CURLOPT_TIMEOUT_MS, 3000L);
            curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, +[](char*, std::size_t size, std::size_t count, void*) { return size * count; });
            const auto result = curl_easy_perform(curl); long status = 0;
            curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &status); curl_easy_cleanup(curl);
            require(result == CURLE_OK && status == 200, "Loopback callback failed");
        });
        return {};
    };
    {
        // Cancelling after token exchange but before publication must not leave
        // credentials that silently reconnect on the next launch.
        std::promise<void> entered, release;
        auto ready = entered.get_future(); auto wait = release.get_future().share();
        CalendarHttpGet paused = [&](const CalendarHttpRequest& request) {
            if (request.url.find("/users/@me/lists") != std::string::npos) { entered.set_value(); wait.wait(); }
            return get(request);
        };
        LoginViewModel cancelled;
        cancelled.startLocalWorkspace();
        const auto localWorkspace = cancelled.workspace;
        configureBrowserConnection(cancelled, app, verified({std::make_shared<FakeDevice>(), configuration, openBrowser, vault, post, paused}));
        drain(app);
        cancelled.openAccountPicker();
        cancelled.connectGoogle();
        const auto started = ready.wait_for(std::chrono::seconds(5)) == std::future_status::ready;
        if (started) cancelled.cancelAccountPicker();
        release.set_value(); drain(app);
        callback.get();
        require(started && cancelled.localActive.get() && cancelled.workspace == localWorkspace && !vault->load(),
                "Cancelled authorization left credentials or replaced the local workspace");
    }
    LoginViewModel firstLogin;
    firstLogin.startLocalWorkspace();
    const auto localWorkspace = firstLogin.workspace;
    configureBrowserConnection(firstLogin, app, verified({std::make_shared<FakeDevice>(), configuration, openBrowser, vault, post, get}));
    drain(app);
    firstLogin.openAccountPicker();
    firstLogin.connectGoogle();
    drain(app);
    callback.get();
    const auto firstSaved = vault->load();
    require(firstLogin.localActive.get() && firstLogin.workspace == localWorkspace && firstLogin.connectedTasks.get().size() == 1 && firstSaved &&
            firstSaved->accounts.size() == 1 && firstSaved->accounts[0].subject == "g" &&
            firstSaved->accounts[0].refreshToken == "google-first", "First sign-in did not safely persist the connected identity");

    // Exercise the same host, browser callback, profile and protected-store
    // path for Microsoft without enabling a build-time verification flag.
    auto microsoftVault = std::make_shared<OAuthCredentialStore>(std::make_shared<MemoryCredentialStore>());
    LoginViewModel outlook;
    outlook.requireServerAccounts(); outlook.startLocalWorkspace();
    const auto outlookWorkspace = outlook.workspace;
    configureBrowserConnection(outlook, app, {std::make_shared<FakeDevice>(), configuration, openBrowser, microsoftVault, post, get});
    drain(app); outlook.openAccountPicker(); outlook.connectOutlook(); drain(app); callback.get();
    const auto microsoftSaved = microsoftVault->load();
    require(outlook.localActive.get() && outlook.workspace == outlookWorkspace && outlook.connectedTasks.get().size() == 1 &&
            microsoftSaved && microsoftSaved->accounts.size() == 1 && microsoftSaved->accounts[0].provider == OAuthProvider::Microsoft &&
            microsoftSaved->accounts[0].subject == "m" && microsoftSaved->accounts[0].refreshToken == "microsoft-first",
            "Microsoft browser sign-in did not preserve and securely persist the connected identity");

    // Provider error descriptions must not be surfaced, and a rejected token
    // exchange must leave both the workspace and secure store untouched.
    auto rejectedVault = std::make_shared<OAuthCredentialStore>(std::make_shared<MemoryCredentialStore>());
    LoginViewModel rejected;
    rejected.startLocalWorkspace();
    const auto rejectedWorkspace = rejected.workspace;
    auto rejectedPost = [](const OAuthConfig&, const std::string&) {
        return std::string(R"({"error":"invalid_client","error_description":"fixture-private-description"})");
    };
    configureBrowserConnection(rejected, app, {std::make_shared<FakeDevice>(), configuration, openBrowser, rejectedVault, rejectedPost, get});
    drain(app); rejected.openAccountPicker(); rejected.connectGoogle(); drain(app); callback.get();
    require(rejected.localActive.get() && rejected.workspace == rejectedWorkspace && !rejectedVault->load() &&
            rejected.status.get().find("client registration") != std::string::npos &&
            rejected.status.get().find("fixture-private-description") == std::string::npos,
            "A rejected OAuth client was hidden, leaked or treated as connected");
}
}

int main() {
    systemGoogleCalendarRoute();
    systemGoogleRestoration();
    systemGooglePermissionRecovery();
    automaticDevicePermissionRecovery();
    firstConnectionRecovery();
    directLoginAvailability();
    lateOAuthRegistration();
    serverAccountRouting();
    permissionRevokedAfterSelection();
    deviceConnectionOnHostLoop();
    creationWorkerAndRemindersPermission();
    occurrenceUpdateWorker();
    synchronizeConnectedCalendars();
    failedSynchronizationWaitsBeforeRetry();
    useDeviceSource();
    invalidDeviceData();
    missingOAuthSettings();
    deviceFallbackForBrowserProviders();
    permissionAndCancellation();
    deniedAndRetiredPermission();
    providerButtons();
    directICloudConnection();
    signOutWhileWorkerBusy();
    restoreAccountsAndTasks();
}
