#include "PreferencesView.generated.h"
#include "PreferencesWindow.h"
#include "../../../../SDK/iiGUI/src/Widgets/WidgetState.h"
#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <memory>
#include <stdexcept>
#include <string>

namespace {
using State = ii::gui::detail::WidgetState;
using View = lvui_generated::PreferencesView;
template<class T> T take(ii::core::Result<T> result) {
    if (!result) throw std::runtime_error(result.error().message);
    return std::move(*result);
}
void good(ii::core::Result<void> result) { if (!result) throw std::runtime_error(result.error().message); }
void require(bool value, const char* message) { if (!value) throw std::runtime_error(message); }
ii::gui::Widget find(const std::shared_ptr<State>& tree, const std::string& id, const std::string& name = {}) {
    for (const auto& item : take(tree->snapshots()))
        if (item.visible && (item.id == id || item.id.ends_with("/" + id)) && (name.empty() || item.accessibility_name == name))
            return take(tree->find(item.id));
    throw std::runtime_error("Missing preference widget: " + id);
}
// The LVUI selector's native control is nested inside its public host.
ii::gui::Widget selector(const std::shared_ptr<State>& tree, const std::string& name) {
    for (const auto& item : take(tree->snapshots()))
        if (item.visible && item.accessibility_name == name && item.id.ends_with("/control")) return take(tree->find(item.id));
    throw std::runtime_error("Missing preference selector: " + name);
}
// A synthetic device provider exercises permission and stale-result handling
// without opening a real account or requesting operating-system access.
class PreferenceTaskProvider final : public iiCalendarIntegration::ExternalCalendarProvider {
public:
    std::string id() const override { return "apple"; }
    std::vector<iiCalendarIntegration::RemoteCalendar> calendars() override {
        iiCalendarIntegration::RemoteCalendar item{"device-calendar", "Device calendar"}; item.readOnly = false; item.sourceId = "calendar-source"; return {item};
    }
    std::vector<iiCalendarIntegration::Event> events(const iiCalendarIntegration::RemoteCalendar&,
                                                      iiCalendarIntegration::TimeRange) override { return {}; }
};
class ReadOnlyPreferenceProvider final : public iiCalendarIntegration::ExternalCalendarProvider {
public:
    std::string id() const override { return "fixture"; }
    std::vector<iiCalendarIntegration::RemoteCalendar> calendars() override {
        iiCalendarIntegration::RemoteCalendar item{"shared", "Shared", {}, "#3377cc", "UTC"}; item.readOnly = true; return {item};
    }
    std::vector<iiCalendarIntegration::Event> events(const iiCalendarIntegration::RemoteCalendar&, iiCalendarIntegration::TimeRange) override { return {}; }
};

// The persistent sidebar uses LVUI menu-item semantics and decoded icons;
// selection follows both user activation and programmatic navigation.
void preferenceNavigationMenu() {
    LoginViewModel model; model.requireServerAccounts(); model.startLocalWorkspace();
    auto tree = std::make_shared<State>([](ii::runtime::Task task) { task(); }, View::appearance());
    auto host = take(tree->content_host({}, "navigation-preferences-host", {640, 480}));
    std::shared_ptr<View::Scope> scope;
    auto factories = lvui::native::BackendFactories{}.with<PreferencesViewModel>([&] { return PreferencesViewModel(model); });
    good(host.set_content([&](auto& builder) { return View::build(builder, {}, {}, &scope, factories); }));
    using Active = ii::core::Observable<bool> PreferencesViewModel::*;
    struct Entry { const char* id; const char* label; Active active; };
    const std::array entries{
        Entry{"preference-general", "General", &PreferencesViewModel::showGeneral},
        Entry{"preference-appearance", "Appearance", &PreferencesViewModel::showAppearance},
        Entry{"preference-events-tasks", "Events & Tasks", &PreferencesViewModel::showEventsTasks},
        Entry{"preference-accounts", "Accounts", &PreferencesViewModel::showAccounts},
        Entry{"preference-calendars-lists", "Calendars & Lists", &PreferencesViewModel::showCalendars},
        Entry{"preference-availability", "Availability", &PreferencesViewModel::showAvailability},
        Entry{"preference-advanced", "Advanced", &PreferencesViewModel::showAdvanced},
    };
    // MenuItem uses an iiGUI paint handler, whose images are published in the
    // canvas layer rather than the widget's retained-drawing snapshot.
    const auto frame = take(tree->drawing_snapshot({640, 480}));
    require(std::ranges::none_of(take(tree->snapshots()), [](const auto& item) {
        return item.id.find("preference-weather") != std::string::npos;
    }), "The removed weather page is still reachable from Preferences");
    for (const auto& entry : entries) {
        const auto item = take(find(tree, entry.id).snapshot());
        require(item.action_role == ii::gui::ActionRole::menu_item && item.accessibility_name == entry.label,
                "Preference navigation did not expose named menu items");
        const bool iconDrawn = std::ranges::any_of(frame.overlays, [&](const auto& layer) {
            return std::ranges::any_of(layer.texts, [&](const auto& text) { return text.text == entry.label; }) &&
                std::ranges::any_of(layer.images, [](const auto& image) {
                    return image.image && image.bounds.width > 0 && image.bounds.height > 0;
                });
        });
        if (!iconDrawn || item.bounds.width <= 0 || item.bounds.height <= 0)
            throw std::runtime_error(std::string("Preference menu icon missing: ") + entry.id);
    }
    for (std::size_t chosen = 0; chosen < entries.size(); ++chosen) {
        auto item = find(tree, entries[chosen].id);
        if (chosen == 0) {
            good(item.focus());
            good(tree->input({.kind=ii::gui::WidgetInputKind::key_down,.key=ii::gui::WidgetKey::enter}));
            good(tree->input({.kind=ii::gui::WidgetInputKind::key_up,.key=ii::gui::WidgetKey::enter}));
        } else good(item.activate());
        for (std::size_t index = 0; index < entries.size(); ++index) {
            const bool selected = index == chosen;
            require((scope->backend_0.*entries[index].active).get() == selected &&
                    take(find(tree, entries[index].id).snapshot()).selected == selected,
                    "Preference navigation selection did not follow the visible page");
        }
    }
    scope->backend_0.openAccounts();
    require(take(find(tree, "preference-accounts").snapshot()).selected &&
            !take(find(tree, "preference-advanced").snapshot()).selected,
            "Programmatic account navigation did not update the menu selection");
    good(host.clear_content()); scope.reset(); tree->close();
}

// A sidebar request reaches the same account chooser whether Preferences is
// being created or is already showing another page; it never starts a login.
void sidebarAccountNavigation() {
    LoginViewModel model;
    model.requireServerAccounts(); model.startLocalWorkspace();
    model.setICloudRequest([](std::string, std::string) {});
    int windows = 0;
    model.setPreferencesRequest([&] { ++windows; });
    model.openAccountConnection();
    require(windows == 1 && model.accountConnectionRequested.get() && !model.accountPickerOpen.get(),
            "A sidebar request did not wait for the Preferences window");
    auto tree = std::make_shared<State>([](ii::runtime::Task task) { task(); }, View::appearance());
    auto host = take(tree->content_host({}, "sidebar-preferences-host", {640, 480}));
    std::shared_ptr<View::Scope> scope;
    auto factories = lvui::native::BackendFactories{}.with<PreferencesViewModel>([&] { return PreferencesViewModel(model); });
    good(host.set_content([&](auto& builder) { return View::build(builder, {}, {}, &scope, factories); }));
    require(!model.accountConnectionRequested.get() && model.accountPickerOpen.get() && scope->backend_0.showAccounts.get(),
            "New Preferences did not consume the account request");
    (void)find(tree, "preference-connect-google");
    good(find(tree, "preference-connect-icloud").activate());
    scope->backend_0.iCloudPasswordEdited("unsaved-fixture");
    scope->backend_0.openAppearance();
    model.openAccountConnection();
    require(windows == 2 && scope->backend_0.showAccounts.get() && !scope->backend_0.showAppearance.get() &&
            model.accountPickerOpen.get() && scope->backend_0.iCloudPassword.get() == "unsaved-fixture",
            "An existing Preferences window lost its in-progress account connection");
    (void)find(tree, "preference-icloud-form");
    scope->backend_0.cancelICloudForm(); scope->backend_0.cancelAccountPicker(); scope->backend_0.openAppearance();
    model.openAccountConnection();
    require(windows == 3 && scope->backend_0.showAccounts.get() && model.accountPickerOpen.get(),
            "An existing Preferences window did not reopen provider selection");
    (void)find(tree, "preference-connect-outlook");
    good(host.clear_content()); scope.reset(); tree->close();

    LoginViewModel unavailable; unavailable.requireServerAccounts(); unavailable.startLocalWorkspace();
    unavailable.openAccountConnection();
    require(!unavailable.accountConnectionRequested.get() && !unavailable.accountPickerOpen.get() &&
            unavailable.workspaceMessage.get().find("Preferences") != std::string::npos,
            "A missing Preferences host silently blocked the workspace");
    unavailable.setPreferencesRequest([] { throw std::runtime_error("fixture failure"); });
    unavailable.openAccountConnection();
    require(!unavailable.accountConnectionRequested.get() && !unavailable.accountPickerOpen.get() &&
            unavailable.workspaceMessage.get().find("Preferences") != std::string::npos,
            "A failed Preferences request left a hidden account chooser");
    auto unopenedHost = std::make_shared<ii::gui::Host>();
    DaymarkPreferencesWindow failedWindow(unopenedHost, unavailable);
    unavailable.setPreferencesRequest([&] { failedWindow.open(); });
    unavailable.openAccountConnection();
    require(!unavailable.accountConnectionRequested.get() && !unavailable.accountPickerOpen.get() &&
            unavailable.workspaceMessage.get().find("Preferences") != std::string::npos,
            "A native window failure retained an invisible account request");
}

// Accounts exposes providers without a duplicate add button. Showing the
// choices has no authentication side effect, and cancellation leaves them usable.
void directAccountChoices() {
    LoginViewModel model; model.requireServerAccounts(); model.startLocalWorkspace();
    model.calendarEdited("Daymark calendar"); model.createCalendar();
    int requests = 0; CalendarProvider selected = CalendarProvider::Device;
    model.setProviderRequest([&](CalendarProvider value) { ++requests; selected = value; });
    model.setICloudRequest([](std::string, std::string) {});
    auto tree = std::make_shared<State>([](ii::runtime::Task task) { task(); }, View::appearance());
    auto host = take(tree->content_host({}, "direct-accounts-host", {640, 480}));
    std::shared_ptr<View::Scope> scope;
    auto factories = lvui::native::BackendFactories{}.with<PreferencesViewModel>([&] { return PreferencesViewModel(model); });
    good(host.set_content([&](auto& builder) { return View::build(builder, {}, {}, &scope, factories); }));
    const auto visible = [&](std::string_view id) {
        const auto items = take(tree->snapshots());
        return std::ranges::any_of(items, [&](const auto& item) {
            return item.visible && (item.id == id || item.id.ends_with("/" + std::string(id)));
        });
    };
    require(!visible("preference-add-account"), "The duplicate Add account button is still visible");
    require(visible("preference-connect-icloud") && visible("preference-connect-google") && visible("preference-connect-outlook") &&
            !model.accountPickerOpen.get() && requests == 0,
            "Accounts did not display providers without starting a connection");
    model.openEventModal();
    require(model.eventModalOpen.get(), "Could not prepare the existing event draft");
    good(find(tree, "preference-connect-google").activate());
    require(!model.accountPickerOpen.get() && requests == 0 && model.eventModalOpen.get() &&
            model.status.get().find("Close the current calendar dialog") != std::string::npos,
            "Provider selection bypassed an existing calendar dialog");
    model.cancelEvent();
    good(find(tree, "preference-connect-google").activate());
    require(model.accountPickerOpen.get() && requests == 1 && selected == CalendarProvider::Google,
            "Selecting Google did not start the existing account flow");
    good(find(tree, "preference-cancel-account").activate());
    require(!model.accountPickerOpen.get() && model.localActive.get() && visible("preference-connect-google") &&
            visible("preference-connect-outlook") && !visible("preference-add-account"),
            "Cancellation made provider choices unavailable or lost the workspace");
    good(find(tree, "preference-connect-icloud").activate());
    require(model.accountPickerOpen.get() && visible("preference-icloud-form"),
            "Selecting iCloud did not start its credential form");
    scope->backend_0.iCloudPasswordEdited("fixture-password");
    good(find(tree, "preference-icloud-back").activate());
    require(scope->backend_0.iCloudPassword.get().empty() && visible("preference-connect-icloud"),
            "Returning from iCloud retained a secret or hid provider choices");
    good(find(tree, "preference-cancel-account").activate());
    require(!model.accountPickerOpen.get() && visible("preference-connect-icloud") && model.calendars.get().size() == 1,
            "Cancelling account selection removed providers or the Daymark calendar");
    // A completed iCloud form leaves its page state behind; another provider
    // must still start from the visible choices without resurrecting that form.
    good(find(tree, "preference-connect-icloud").activate());
    scope->backend_0.iCloudAccountEdited("fixture@example.test");
    scope->backend_0.iCloudPasswordEdited("fixture-app-password");
    good(find(tree, "preference-icloud-submit").activate());
    model.openExternalWorkspace({"fixture", "owner", "browser"});
    const auto session = model.externalSession;
    const auto account = session->connect({"fixture-user", "fixture", "Web account"}, std::make_shared<ReadOnlyPreferenceProvider>());
    model.publishExternal(session, account.id, session->calendars(account.id));
    require(!model.accountPickerOpen.get() && visible("preference-connect-outlook") && visible("preference-account.row"),
            "A completed connection hid the other provider choices");
    good(find(tree, "preference-connect-outlook").activate());
    require(model.accountPickerOpen.get() && requests == 2 && selected == CalendarProvider::Outlook &&
            visible("preference-connect-outlook") && !visible("preference-icloud-form") &&
            scope->backend_0.iCloudPassword.get().empty() && session->isOpen(),
            "Another provider revived an old iCloud form or discarded the connected account");
    good(find(tree, "preference-cancel-account").activate());
    good(host.clear_content()); scope.reset(); tree->close();
}

// The Google system route exposes its chooser and permission recovery while
// Daymark calendars remain separate and Outlook stays visible.
void serverAccountPreferences() {
    LoginViewModel model;
    model.requireServerAccounts();
    model.startLocalWorkspace();
    model.calendarEdited("Daymark calendar"); model.createCalendar();
    CalendarProvider selected = CalendarProvider::Device;
    model.setProviderRequest([&](CalendarProvider value) { selected = value; });
    model.setICloudRequest([](std::string, std::string) {});
    model.deviceAvailable.set(true);
    model.deviceAccessNeedsSettings.set(true);
    auto tree = std::make_shared<State>([](ii::runtime::Task task) { task(); }, View::appearance());
    auto host = take(tree->content_host({}, "server-preferences-host", {640, 480}));
    std::shared_ptr<View::Scope> scope;
    auto factories = lvui::native::BackendFactories{}.with<PreferencesViewModel>([&] { return PreferencesViewModel(model); });
    good(host.set_content([&](auto& builder) { return View::build(builder, {}, {}, &scope, factories); }));
    const auto visible = [&](std::string_view id) {
        const auto items = take(tree->snapshots());
        return std::ranges::any_of(items, [&](const auto& item) {
            return item.visible && (item.id == id || item.id.ends_with("/" + std::string(id)));
        });
    };
    require(!visible("preference-account.row"), "Daymark storage was presented as a connected account");
    require(take(find(tree, "preference-sign-out").snapshot()).text == "Clear saved connections",
            "Saved credentials could not be cleared after a failed account restoration");
    require(!visible("preference-add-account") && !model.accountPickerOpen.get(),
            "Accounts still required a separate add action");
    require(visible("preference-connect-icloud") && visible("preference-connect-google") && visible("preference-connect-outlook"),
            "A direct provider choice was hidden when OAuth was not configured");
    require(!visible("preference-connect-device") && visible("preference-open-calendar-settings") && visible("preference-retry-google"),
            "The Google calendar permission recovery controls are unavailable");
    require(take(find(tree, "preference-connect-google").snapshot()).text == "Connect Google calendar on this Mac",
            "The product did not explain the Google system calendar route");
    good(find(tree, "preference-connect-google").activate());
    require(selected == CalendarProvider::Google && model.localActive.get() && model.calendars.get().size() == 1,
            "Selecting Google displaced the Daymark calendar");
    std::string selectedSource;
    model.offerDeviceSources(CalendarProvider::Google, {{"fixture-source", "Google account"}},
        [&](const auto& source) { selectedSource = source.id; });
    require(visible("preference-device-selection") && visible("preference-device-source"),
            "The Google system source chooser was hidden in the product");
    good(find(tree, "preference-device-source").activate());
    require(selectedSource == "fixture-source" && !model.deviceSourcePickerOpen.get(),
            "The source chooser did not select the requested Google source");
    model.openExternalWorkspace({"fixture", "owner", "browser"});
    const auto session = model.externalSession;
    const auto account = session->connect({"fixture-user", "fixture", "Web account"}, std::make_shared<ReadOnlyPreferenceProvider>());
    model.publishExternal(session, account.id, session->calendars(account.id));
    require(visible("preference-account.row") && take(find(tree, "preference-account.row").snapshot()).accessibility_name == "Web account" &&
            take(find(tree, "preference-sign-out").snapshot()).text == "Sign out" && visible("preference-connect-google"),
            "A connected web account was not shown independently of Daymark storage");
    model.disconnectAccounts();
    require(!visible("preference-account.row") && model.calendars.get().size() == 1 &&
            take(find(tree, "preference-sign-out").snapshot()).text == "Clear saved connections",
            "Signing out did not retain the Daymark calendar or account recovery action");
    scope->backend_0.openDefaultTaskList();
    const auto accounts = scope->backend_0.preferenceTaskAccounts.get();
    require(!accounts.options.empty() && accounts.options.front().text == "Daymark",
            "The Daymark task list was not available under its own source label");
    good(host.clear_content()); scope.reset(); tree->close();
}
}
int main(int argc, char** argv) {
    if (argc != 2) throw std::runtime_error("Preferences fixture root is required");
    {
        const auto directory = std::filesystem::path(argv[1]) / ("daymark-preferences-backup-" +
            std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
        if (!std::filesystem::create_directory(directory)) throw std::runtime_error("Cannot create backup fixture");
        struct Guard { std::filesystem::path path; ~Guard() { std::error_code error; std::filesystem::remove_all(path, error); } } guard{directory};
        const auto file = directory / "workspace.sqlite", backup = directory / "backup.daymark";
        LoginViewModel model; model.requireServerAccounts();
        model.setWorkspaceFactory([file](std::string owner) { return std::make_shared<CalendarWorkspace>(std::move(owner), file); });
        model.startLocalWorkspace();
        model.calendarEdited("Backup calendar"); model.createCalendar();
        model.openEventModal(); model.eventTitleEdited("Before backup"); model.createEvent();
        PreferencesViewModel preferences(model, {}, {}, [backup](bool, ii::gui::FileDialogCompletion completion) -> ii::core::Result<void> {
            completion(ii::gui::FileDialogSelection{.paths={backup.string()}}); return {};
        });
        preferences.openCalendars(); preferences.chooseBackupDestination();
        require(std::filesystem::exists(backup), "Preferences did not create the selected backup");
        model.openEventModal(); model.eventTitleEdited("After backup"); model.createEvent();
        preferences.chooseBackupToRestore();
        require(preferences.backupRestoreConfirmation.get() && model.workspace->allEvents().size() == 2,
                "Restore did not wait for confirmation");
        preferences.cancelBackupRestore();
        require(model.workspace->allEvents().size() == 2, "Cancel changed the workspace");
        preferences.chooseBackupToRestore(); preferences.confirmBackupRestore();
        require(!preferences.backupRestoreConfirmation.get() && model.workspace->allEvents().size() == 1 &&
                model.workspace->allEvents().front().title == "Before backup", "Confirmed restore did not refresh the workspace");
        const auto ics = directory / "calendar.ics";
        PreferencesViewModel transfer(model, {}, {}, {}, [ics](bool, ii::gui::FileDialogCompletion completion) -> ii::core::Result<void> {
            completion(ii::gui::FileDialogSelection{.paths={ics.string()}});return {};
        });
        transfer.openCalendars();transfer.openIcsExport();transfer.chooseIcsFile();
        require(std::filesystem::exists(ics) && !transfer.icsTransferOpen.get(), "Calendar export did not publish its file");
        const auto destination=model.workspace->createCalendar("Imported");model.refreshCalendar();
        transfer.openIcsImport();transfer.chooseIcsCalendar(1);transfer.chooseIcsFile();
        require(transfer.icsPreviewReady.get() && model.workspace->events(destination.id).empty(), "Import did not wait for explicit confirmation");
        transfer.confirmIcsImport();
        require(model.workspace->events(destination.id).size()==1 && model.workspace->events(destination.id).front().title=="Before backup",
                "Confirmed calendar import did not persist the selected file");
        transfer.openIcsImport();transfer.chooseIcsCalendar(1);transfer.chooseIcsFile();transfer.confirmIcsImport();
        require(model.workspace->events(destination.id).size()==1 && !transfer.preferenceError.get().empty(),
                "Repeated import duplicated an existing UID");
        transfer.cancelIcsTransfer();
        std::function<void()> workerJob, uiJob;
        const auto lateExport=directory/"late.ics";
        PreferencesViewModel asynchronous(model, {}, [&](auto job){uiJob=std::move(job);return true;}, {},
            [ics,lateExport](bool save, ii::gui::FileDialogCompletion completion) -> ii::core::Result<void> {
                completion(ii::gui::FileDialogSelection{.paths={(save?lateExport:ics).string()}});return {};
            }, [&](auto job){workerJob=std::move(job);return true;});
        asynchronous.openCalendars();asynchronous.openIcsImport();asynchronous.chooseIcsFile();
        require(asynchronous.icsWorking.get() && static_cast<bool>(workerJob),"ICS parse did not leave the UI thread");
        asynchronous.cancelIcsTransfer();workerJob();require(static_cast<bool>(uiJob),"ICS worker did not post its completion");uiJob();
        require(!asynchronous.icsTransferOpen.get() && !asynchronous.icsPreviewReady.get(),"Cancelled ICS work published a stale result");
        asynchronous.openIcsExport();asynchronous.chooseIcsFile();workerJob();
        model.workspace->createEvent(model.workspace->calendars().front().id, "Concurrent", "2026-12-05T09:00:00Z", "2026-12-05T10:00:00Z");
        uiJob();require(!std::filesystem::exists(lateExport) && !asynchronous.preferenceError.get().empty(),
                        "Export published an out-of-date calendar snapshot");
    }
    {
        LoginViewModel workspace;
        workspace.requireServerAccounts();
        workspace.startLocalWorkspace();
        workspace.setICloudRequest([](std::string, std::string) {});
        PreferencesViewModel preferences(workspace);
        preferences.openCalendars();
        workspace.status.set("Could not create calendar.");
        preferences.openAccounts();
        require(workspace.status.get().empty(), "Calendar error leaked into Accounts");
        workspace.status.set("Outlook sign-in needs a registered client.");
        preferences.openICloudForm();
        require(workspace.status.get().empty(), "Outlook error leaked into iCloud connection");
    }
    preferenceNavigationMenu();
    sidebarAccountNavigation();
    directAccountChoices();
    serverAccountPreferences();
    {
        LoginViewModel defaults;
        defaults.edited("owner"); defaults.continueLocal();
        defaults.calendarEdited("First"); defaults.createCalendar();
        defaults.calendarEdited("Second"); defaults.createCalendar();
        const auto second = defaults.calendars.get().back();
        CalendarCreationPreferences settings; settings.defaultCalendarId = second.id; settings.eventDurationMinutes = 30;
        require(defaults.applyCreationPreferences(settings), "Could not save default destination and duration");
        defaults.openEventModal();
        require(defaults.eventModalOpen.get() && defaults.eventCalendar.get() == "Second" &&
                defaults.eventStart.get().ends_with("09:00") && defaults.eventEnd.get().ends_with("09:30"),
                "New event did not use the selected default calendar and duration");
        auto next = settings; next.eventDurationMinutes = 90;
        require(defaults.applyCreationPreferences(next) && defaults.eventEnd.get().ends_with("09:30"),
                "Changing defaults modified an already-open draft");
        defaults.cancelEvent(); defaults.openEventModal();
        require(defaults.eventEnd.get().ends_with("10:30"), "The next draft did not use the changed duration");
        defaults.cancelEvent(); next.defaultCalendarId = "removed-calendar";
        require(defaults.applyCreationPreferences(next), "Could not retain an unavailable default identity");
        defaults.openEventModal();
        require(defaults.eventModalOpen.get() && defaults.eventCalendar.get().empty() &&
                defaults.modalMessage.get().find("default calendar") != std::string::npos,
                "An unavailable default was silently replaced by another calendar");
    }
    {
        LoginViewModel empty;
        empty.edited("owner"); empty.continueLocal();
        int closed = 0;
        PreferencesViewModel preferences(empty, [&] { ++closed; });
        preferences.openGeneral();
        require(!preferences.hasWritableCalendar.get(), "An empty workspace claimed a writable destination");
        preferences.createLocalCalendar();
        require(empty.calendarModalOpen.get() && empty.localActive.get() && closed == 1,
                "The no-destination recovery did not open the existing local calendar flow");
        empty.cancelCalendar(); preferences.openGeneral(); preferences.addAccountFromDefaults();
        require(empty.accountPickerOpen.get() && empty.localActive.get(),
                "The no-destination recovery lost the workspace when adding an account");
    }
    {
        LoginViewModel local; local.edited("owner"); local.continueLocal();
        PreferencesViewModel preferences(local);
        preferences.openCalendars(); preferences.openPreferenceCalendarCreate();
        preferences.preferenceCalendarNameEdited("Work"); preferences.preferenceCalendarColorChosen(calendarColorIndex("red"));
        preferences.savePreferenceCalendar();
        require(!preferences.calendarCreateOpen.get() && local.calendars.get().size() == 1 && local.calendars.get().front().color == calendarColorIndex("red"),
                "The preference form did not create a red local calendar");
        const auto calendarId = local.calendars.get().front().id;
        preferences.openNewCalendarSet(); preferences.calendarSetNameEdited("Work set");
        preferences.calendarSetMemberAction(calendarId)(true);
        preferences.openSetTaskListPicker();
        require(preferences.taskListPickerTitle.get() == "Add task list to set", "The task-list chooser described the wrong action");
        preferences.choosePreferenceTaskAccount(0); preferences.choosePreferenceTaskList(1);
        preferences.confirmDefaultTaskList(); preferences.chooseSetDefaultCalendar(1); preferences.chooseSetDefaultTask(1);
        preferences.saveCalendarSet(); preferences.chooseCalendarSet(1);
        require(!preferences.calendarSetEditorOpen.get() && local.workspace->calendarSets().activeId == "set-1" &&
                local.workspace->calendarSets().sets.front().taskLists.front().listId == calendarId &&
                local.workspace->calendarSets().sets.front().defaultCalendarId == calendarId &&
                local.workspace->calendarSets().sets.front().defaultTaskListId == calendarId,
                "The calendar-set editor did not save and activate exact local identities");
        preferences.editCalendarSet(); preferences.calendarSetNameEdited("Discarded"); preferences.cancelCalendarSet();
        require(local.workspace->calendarSets().sets.front().name == "Work set", "Cancelling a calendar set changed its saved name");
        preferences.openCalendarSetSchedule(); preferences.scheduleEnabled(true); preferences.chooseScheduleDays(1);
        preferences.scheduleStartEdited("25:00"); preferences.saveCalendarSetSchedule();
        require(preferences.calendarSetScheduleOpen.get() && !preferences.preferenceError.get().empty() &&
                !local.workspace->calendarSets().sets.front().timeRule.enabled,
                "An invalid schedule changed the saved rule or discarded its draft");
        preferences.scheduleStartEdited("09:00"); preferences.scheduleEndEdited("18:00"); preferences.saveCalendarSetSchedule();
        require(!preferences.calendarSetScheduleOpen.get() && local.workspace->calendarSets().sets.front().timeRule.enabled &&
                local.workspace->calendarSets().sets.front().timeRule.weekdays == 31 &&
                local.workspace->calendarSets().sets.front().timeRule.startMinute == 540,
                "The calendar-set time rule was not saved");
        preferences.openCalendarSetSchedule(); preferences.scheduleStartEdited("25:00"); preferences.scheduleEnabled(false);
        preferences.saveCalendarSetSchedule();
        require(!preferences.calendarSetScheduleOpen.get() && !local.workspace->calendarSets().sets.front().timeRule.enabled &&
                local.workspace->calendarSets().sets.front().timeRule.startMinute == 540,
                "Turning off a schedule did not preserve its last valid time");
        auto emptySet = local.workspace->calendarSets(); emptySet.sets.push_back({"set-2", "Empty"}); emptySet.activeId = "set-2";
        require(local.applyCalendarSets(emptySet) && preferences.activeCalendarSetEmpty.get(), "An empty set did not show its empty state");
        preferences.deleteCalendarSet();
        require(local.workspace->calendarSets().sets.size() == 1 && local.calendars.get().size() == 1,
                "Removing an empty set changed its source calendar");
        preferences.openPreferenceCalendarCreate(); preferences.preferenceCalendarNameEdited("Work"); preferences.savePreferenceCalendar();
        require(preferences.calendarCreateOpen.get() && !preferences.preferenceError.get().empty() && local.calendars.get().size() == 1,
                "A duplicate calendar discarded the form or created a duplicate");
        preferences.cancelPreferenceCalendarCreate();
        local.openEventModal();
        preferences.openPreferenceCalendarCreate(); preferences.preferenceCalendarNameEdited("Other"); preferences.savePreferenceCalendar();
        require(preferences.calendarCreateOpen.get() && !preferences.preferenceError.get().empty() && local.calendars.get().size() == 1 && local.eventModalOpen.get(),
                "Creating a calendar while a draft was open changed its destination");
        preferences.cancelPreferenceCalendarCreate(); local.cancelEvent();
        preferences.calendarDetailAction(calendarId)();
        require(preferences.calendarDetailOpen.get() && preferences.calendarDetailEditable.get(),
                "A Daymark calendar could not be managed in Preferences");
        preferences.calendarDetailNameEdited("Renamed"); preferences.saveCalendarDetail();
        require(local.calendars.get().front().name == "Renamed", "Calendar rename did not update the workspace");
        preferences.requestCalendarDeletion();
        require(preferences.calendarDeleteConfirmation.get() && local.calendars.get().size() == 1,
                "Calendar deletion did not require confirmation");
        preferences.cancelCalendarDeletion();
        require(local.calendars.get().size() == 1, "Cancelling calendar deletion changed the workspace");
        preferences.requestCalendarDeletion(); preferences.confirmCalendarDeletion();
        require(local.calendars.get().empty() && !preferences.calendarDetailOpen.get(),
                "Confirmed empty calendar deletion did not update the workspace");
    }
    {
        LoginViewModel connected;
        connected.openExternalWorkspace({"example.daymark", "owner", "device"});
        const auto session = connected.externalSession;
        const auto account = session->connect({"shared-owner", "fixture", "Team"}, std::make_shared<ReadOnlyPreferenceProvider>());
        connected.publishExternal(session, account.id, session->calendars(account.id));
        const auto calendar = connected.calendars.get().front();
        PreferencesViewModel preferences(connected);
        preferences.openCalendars(); preferences.calendarDetailAction(calendar.id)();
        require(preferences.calendarDetailOpen.get() && preferences.calendarDetailName.get() == "Shared" &&
                preferences.calendarDetailAccess.get() == "Read only" && preferences.calendarDetailColor.get() == "#3377cc" &&
                preferences.calendarDetailOwner.get().find("Team") != std::string::npos,
                "The read-only detail did not use the provider's account and color metadata");
        auto detailTree = std::make_shared<State>([](ii::runtime::Task task) { task(); }, View::appearance());
        auto detailHost = take(detailTree->content_host({}, "preference-detail-host", {640, 480}));
        std::shared_ptr<View::Scope> detailScope;
        auto detailFactories = lvui::native::BackendFactories{}.with<PreferencesViewModel>([&] {
            return PreferencesViewModel(connected);
        });
        good(detailHost.set_content([&](auto& builder) { return View::build(builder, {}, {}, &detailScope, detailFactories); }));
        good(find(detailTree, "preference-calendars-lists").activate());
        good(find(detailTree, "preference-readonly-calendar", connected.calendarDestinationLabel(calendar)).activate());
        require(take(find(detailTree, "preference-calendar-detail-name").snapshot()).read_only &&
                take(find(detailTree, "preference-calendar-detail-owner").snapshot()).read_only &&
                take(find(detailTree, "preference-calendar-detail-color").snapshot()).read_only &&
                !take(find(detailTree, "preference-calendar-ignore-alerts").snapshot()).enabled,
                "The detail view did not protect provider metadata or disable unsupported alerts");
        connected.removeExternal(session, account.id);
        require(!preferences.calendarDetailOpen.get() && !preferences.preferenceError.get().empty(),
                "A disconnected read-only calendar left stale details visible");
        require(!detailScope->backend_0.calendarDetailOpen.get() &&
                take(find(detailTree, "preference-calendar-error").snapshot()).visible,
                "The detail view did not return to the calendar list after disconnect");
    }
    {
        using namespace iiCalendarIntegration;
        LoginViewModel connected;
        connected.openExternalWorkspace({"example.daymark", "owner", "device"});
        auto first = connected.externalSession;
        const auto a = first->connect({"a", "fixture", "Same"}, std::make_shared<ReadOnlyPreferenceProvider>());
        connected.publishExternal(first, a.id, first->calendars(a.id));
        connected.openExternalWorkspace({"example.daymark", "owner", "device"});
        auto second = connected.externalSession;
        const auto b = second->connect({"b", "fixture", "Same"}, std::make_shared<ReadOnlyPreferenceProvider>());
        connected.publishExternal(second, b.id, second->calendars(b.id));
        CalendarSetState sets; sets.sets.push_back({"set-1", "Work", {}, {{a.id,"same","Tasks"},{b.id,"same","Tasks"}}}); sets.activeId = "set-1";
        require(connected.applyCalendarSets(sets), "Could not create synthetic connected task-list set");
        PreferencesViewModel preferences(connected); preferences.openCalendars(); preferences.editCalendarSet();
        const auto rows = preferences.calendarSetTaskRows.get();
        require(rows.size() == 2 && rows[0].label != rows[1].label && rows[0].label.find(a.id) != std::string::npos &&
                rows[1].label.find(b.id) != std::string::npos,
                "Same-named task lists from different accounts were not distinguishable");
        connected.removeExternal(first, a.id);
        require(preferences.calendarSetTaskRows.get().front().label.find("Unavailable") != std::string::npos &&
                connected.workspace->calendarSets().sets.front().taskLists.size() == 2,
                "Disconnecting an account lost its selected list identity");
        preferences.chooseSetDefaultTask(1); preferences.saveCalendarSet();
        require(connected.workspace->calendarSets().sets.front().defaultTaskListId.empty(),
                "A retired task-list selection became the set default");
    }
    {
        using namespace iiCalendarIntegration;
        LoginViewModel connected;
        connected.openExternalWorkspace({"example.daymark", "owner", "device"});
        auto session = connected.externalSession;
        const auto account = session->connect({"device-account", "apple", "Device"}, std::make_shared<PreferenceTaskProvider>());
        connected.publishExternal(session, account.id, session->calendars(account.id));
        ExternalTaskListsCompletion pending;
        connected.setExternalTaskListsRequest([&](auto, auto, auto, auto done) { pending = std::move(done); });
        int settings = 0;
        connected.setRemindersSettingsRequest([&]() -> ii::core::Result<void> { ++settings; return {}; });
        PreferencesViewModel preferences(connected);
        preferences.openDefaultTaskList(); preferences.choosePreferenceTaskAccount(1);
        require(preferences.taskListLoading.get() && preferences.remindersReadUnavailable.get() && static_cast<bool>(pending),
                "Task list lookup or the device reminders display limitation was missing");
        const auto stale = pending;
        preferences.cancelDefaultTaskList(); preferences.openDefaultTaskList(); preferences.choosePreferenceTaskAccount(1);
        stale({}, {{"old", "Old list"}});
        require(preferences.taskListLoading.get(), "A retired task list result replaced the current request");
        pending(ExternalCalendarErrorCode::PermissionDenied, {});
        require(preferences.remindersPermissionDenied.get() && !preferences.taskListCanConfirm.get(),
                "Denied Reminders permission was not shown as a recoverable state");
        preferences.openRemindersSettings();
        require(settings == 1, "Reminders permission recovery did not call the host");
        connected.setExternalTaskListsRequest([](auto, auto, auto, auto done) {
            done({}, {{"chosen", "Personal", false, "source", "Device", true}});
        });
        std::function<void(std::optional<ExternalCalendarErrorCode>)> sourceCompletion;
        std::string linkedSource;
        connected.setExternalTaskSourceRequest([&](auto, const auto& accountId, const auto& sourceId, auto done) {
            require(accountId == account.id, "Wrong reminder account was linked"); linkedSource = sourceId;
            sourceCompletion = std::move(done);
        });
        preferences.retryPreferenceTaskLists(); preferences.choosePreferenceTaskList(1);
        require(!sourceCompletion && !connected.workspace->reminderSource("calendar-source") &&
                preferences.taskListConfirmText.get().find("Connect") != std::string::npos,
                "A candidate source was linked without explicit confirmation");
        preferences.confirmDefaultTaskList();
        require(static_cast<bool>(sourceCompletion) && linkedSource == "source" && preferences.taskListPickerOpen.get(), "Source confirmation was not dispatched");
        sourceCompletion({});
        require(connected.workspace->reminderSource("calendar-source") == std::optional(std::string("source")),
                "Confirmed reminder source was not persisted");
        require(!preferences.taskListPickerOpen.get() && connected.creationPreferences.get().defaultTaskAccountId == account.id &&
                connected.creationPreferences.get().defaultTaskListId == "chosen" &&
                connected.creationPreferences.get().defaultTaskListName == "Personal",
                "The explicitly chosen account and task list were not saved");
        preferences.openDefaultTaskList(); preferences.choosePreferenceTaskAccount(1);
        require(preferences.remindersSourceConnected.get(), "The confirmed source was not offered for disconnection");
        preferences.disconnectReminderSource();
        require(linkedSource.empty(), "Disconnect did not address the linked source");
        sourceCompletion({});
        require(!connected.workspace->reminderSource("calendar-source"), "Disconnect did not remove the saved link");
        connected.setExternalTaskListsRequest([](auto, auto, auto, auto done) {
            done({}, {{"readonly", "Read only", false, "read-source", "Shared", true, true}});
        });
        preferences.retryPreferenceTaskLists(); preferences.choosePreferenceTaskList(1); preferences.confirmDefaultTaskList();
        require(linkedSource == "read-source", "A read-only source could not be linked for viewing");
        sourceCompletion({});
        require(!preferences.taskListPickerOpen.get() && connected.workspace->reminderSource("calendar-source") == std::optional(std::string("read-source")) &&
                connected.creationPreferences.get().defaultTaskListId == "chosen", "A read-only source replaced the writable default list");
        CalendarSetState sets; sets.sets.push_back({"set-1", "Device", {}, {{account.id,"chosen","Personal"}}}); sets.activeId = "set-1";
        require(connected.applyCalendarSets(sets), "Could not create a device-list set");
        preferences.openCalendars(); preferences.editCalendarSet();
        require(preferences.calendarSetTaskRows.get().front().label.find("verify reminder source") != std::string::npos,
                "The set omitted the device reminder source verification requirement");
        preferences.cancelCalendarSet();
        require(session->disconnect(account.id), "Could not disconnect synthetic account");
        connected.removeExternal(session, account.id);
        require(preferences.defaultTaskListLabel.get().find("Unavailable") != std::string::npos,
                "A disconnected default task account did not remain visibly unavailable");
    }
    LoginViewModel model;
    model.edited("owner"); model.continueLocal();
    model.calendarEdited("Local"); model.createCalendar();
    CalendarProvider selected = CalendarProvider::ICloud;
    model.setProviderRequest([&](CalendarProvider value) { selected = value; });
    model.deviceAvailable.set(true);
    model.googleDirectAvailable.set(true);
    auto tree = std::make_shared<State>([](ii::runtime::Task task) { task(); }, View::appearance());
    auto host = take(tree->content_host({}, "preferences-host", {640, 480}));
    std::shared_ptr<View::Scope> scope;
    int closeRequests = 0;
    std::vector<std::function<void()>> deferred;
    auto factories = lvui::native::BackendFactories{}.with<PreferencesViewModel>([&] {
        return PreferencesViewModel(model, [&] { ++closeRequests; }, [&](std::function<void()> task) {
            deferred.push_back(std::move(task)); return true;
        });
    });
    good(host.set_content([&](auto& builder) { return View::build(builder, {}, {}, &scope, factories); }));
    require(take(find(tree, "preference-title").snapshot()).text == "Preferences", "Preferences title is missing");
    good(find(tree, "preference-general").activate());
    good(selector(tree, "Default calendar").focus());
    good(tree->input({.kind=ii::gui::WidgetInputKind::key_down,.key=ii::gui::WidgetKey::down}));
    good(selector(tree, "Default event duration").focus());
    good(tree->input({.kind=ii::gui::WidgetInputKind::key_down,.key=ii::gui::WidgetKey::down}));
    require(model.creationPreferences.get().defaultCalendarId == model.calendars.get().front().id &&
            model.creationPreferences.get().eventDurationMinutes == 90,
            "General selectors did not save the default calendar and event duration");
    good(find(tree, "preference-default-task-list").activate());
    good(selector(tree, "Default task list choice").focus());
    good(tree->input({.kind=ii::gui::WidgetInputKind::key_down,.key=ii::gui::WidgetKey::down}));
    good(find(tree, "preference-task-list-confirm").activate());
    require(model.creationPreferences.get().defaultTaskListId == model.calendars.get().front().id &&
            model.creationPreferences.get().defaultTaskAccountId.empty(),
            "The chosen local task list was not stored by identity");
    model.openTaskModal();
    require(model.eventCalendar.get() == "Local", "The selected local task list was not used for a new task");
    model.cancelEvent();
    good(find(tree, "preference-calendar-view").activate());
    require(take(find(tree, "preference-week-start").snapshot()).visible,
            "The general view preferences are not available");
    good(selector(tree, "Start week on").focus());
    good(tree->input({.kind=ii::gui::WidgetInputKind::key_down,.key=ii::gui::WidgetKey::down}));
    good(tree->input({.kind=ii::gui::WidgetInputKind::key_down,.key=ii::gui::WidgetKey::down}));
    require(model.viewPreferences.get().weekStart == 7 && model.weekdays.get().front().longLabel == "SUN" &&
            model.timeline.get().front().date.weekday() == 7,
            "Changing the week start did not update the calendar and weekday headers");
    require(model.datePicker.showDate("2026-11-01") && model.datePickerDays.get().front().id == "2026-11-01",
            "The date picker did not adopt the week start");
    good(selector(tree, "Weeks in month view").focus());
    good(tree->input({.kind=ii::gui::WidgetInputKind::key_down,.key=ii::gui::WidgetKey::up}));
    good(tree->input({.kind=ii::gui::WidgetInputKind::key_down,.key=ii::gui::WidgetKey::up}));
    require(model.mainMonthDays.get().size() == 28 && model.monthDays.get().size() == 42,
            "The month preference changed the mini calendar or did not update the main calendar");
    good(selector(tree, "Day starts at").focus());
    good(tree->input({.kind=ii::gui::WidgetInputKind::key_down,.key=ii::gui::WidgetKey::down}));
    require(model.viewPreferences.get().dayStartHour == 9 && model.workdayOffset.get() == 9 * model.hourHeight.get(),
            "Day start did not update the working-hours display");
    good(find(tree, "preferences-scroll").set_scroll_offset(1000));
    good(selector(tree, "Hours visible at a time").focus());
    good(tree->input({.kind=ii::gui::WidgetInputKind::key_down,.key=ii::gui::WidgetKey::down}));
    require(model.viewPreferences.get().visibleHours == 12 &&
            std::abs(model.hourHeight.get() * 12 - model.timelineViewportHeight()) < 0.01,
            "The visible-hours selection did not change the timeline scale");
    good(selector(tree, "Day ends at").focus());
    for (int i = 0; i < 9; ++i)
        good(tree->input({.kind=ii::gui::WidgetInputKind::key_down,.key=ii::gui::WidgetKey::up}));
    for (auto& task : deferred) task();
    deferred.clear();
    const auto displayedEnd = take(selector(tree, "Day ends at").action_options()).text;
    if (model.viewPreferences.get().dayEndHour != 10 || scope->backend_0.dayEndIndex.get() != 9 ||
        displayedEnd != "10:00" || scope->backend_0.preferenceError.get().empty())
        throw std::runtime_error("Invalid workday range: end=" + std::to_string(model.viewPreferences.get().dayEndHour) +
            ", index=" + std::to_string(scope->backend_0.dayEndIndex.get()) + ", displayed=" + displayedEnd +
            ", error=" + scope->backend_0.preferenceError.get());
    good(find(tree, "preference-events-tasks").activate());
    good(selector(tree, "Event text size").focus());
    good(tree->input({.kind=ii::gui::WidgetInputKind::key_down,.key=ii::gui::WidgetKey::down}));
    require(model.viewPreferences.get().eventTextSize == 2 && model.eventTextSize.get() == 2,
            "The event text-size selector did not update the calendar");
    good(find(tree, "preference-show-tasks").activate());
    require(!model.viewPreferences.get().showTasksInCalendar,
            "Changing a preference did not reach the live calendar model");
    good(find(tree, "preference-week-numbers").activate());
    require(model.viewPreferences.get().showWeekNumbers && model.showWeekNumbers.get(),
            "Week-number preference did not reach the month view");
    good(find(tree, "preference-week-number-options").activate());
    good(selector(tree, "First week numbering").focus());
    good(tree->input({.kind=ii::gui::WidgetInputKind::key_down,.key=ii::gui::WidgetKey::down}));
    good(selector(tree, "Custom first-week date").focus());
    good(tree->input({.kind=ii::gui::WidgetInputKind::key_down,.key=ii::gui::WidgetKey::down}));
    require(model.viewPreferences.get().customWeekNumberStart && model.viewPreferences.get().customWeekStartMonth == 1 &&
            model.viewPreferences.get().customWeekStartDay == 2,
            "The first-week rule and date selectors did not change saved calendar preferences");
    good(find(tree, "preference-week-number-back").activate());
    good(find(tree, "preference-dim-past").activate());
    require(model.viewPreferences.get().dimPastDays, "Past-day appearance preference was not saved");
    good(find(tree, "preferences-scroll").set_scroll_offset(1000));
    good(find(tree, "preference-multiday-all-day").activate());
    require(model.viewPreferences.get().multiDayInAllDayArea, "Multi-day display preference was not saved");
    good(find(tree, "preference-combine-events").activate());
    require(model.viewPreferences.get().combineIdenticalEvents, "Combining identical events was not saved");
    good(find(tree, "preferences-scroll").set_scroll_offset(1000));
    require(std::ranges::none_of(take(tree->snapshots()), [](const auto& item) { return item.id == "preference-show-declined" || item.id.ends_with("/preference-show-declined"); }),
            "A removed invitation preference remained in the view");
    good(find(tree, "preferences-scroll").set_scroll_offset(1000));
    good(find(tree, "preference-show-hidden").activate());
    require(model.viewPreferences.get().showHiddenItems, "Hidden item visibility was not saved");
    good(find(tree, "preferences-scroll").set_scroll_offset(1000));
    good(find(tree, "preference-show-emoji").activate());
    require(!model.viewPreferences.get().showEmojiBadges, "Turning off emoji badges was not saved");
    good(find(tree, "preference-show-emoji").activate());
    require(model.viewPreferences.get().showEmojiBadges, "Turning emoji badges back on was not saved");
    require(!take(find(tree, "preference-show-maps").snapshot()).enabled, "Maps were enabled without a platform adapter");
    model.setLocationMapRequest([](auto, auto complete) { complete({}); return CalendarMapCancel{}; }, true);
    good(find(tree, "preference-show-maps").activate());
    require(model.viewPreferences.get().showLocationMaps, "Location map visibility was not saved");
    good(find(tree, "preference-show-maps").activate());
    require(!model.viewPreferences.get().showLocationMaps, "Disabling location maps was not saved");
    good(find(tree, "preference-go-today-after-add").activate());
    require(model.creationPreferences.get().goTodayAfterAdding, "The after-creation navigation preference was not saved");
    good(find(tree, "preference-organize-tasks").activate());
    require(model.viewPreferences.get().organizeTasksByList, "Task grouping was not saved");
    good(find(tree, "preference-appearance").activate());
    good(find(tree, "preference-appearance-week-numbers").activate());
    require(!model.viewPreferences.get().showWeekNumbers, "Appearance did not change the shared week-number setting");
    good(find(tree, "preference-appearance-week-numbers").activate());
    const auto unsupportedDate = take(find(tree, "preference-appearance-icon-date").snapshot());
    require(model.viewPreferences.get().showWeekNumbers && model.viewPreferences.get().iconDate &&
            !unsupportedDate.enabled && !unsupportedDate.checked,
            "An unsupported icon date was shown as enabled or checked, or its saved preference was lost");
    {
        std::vector<CalendarIndicatorPresentation> published;
        model.setIndicatorSink([&](CalendarIndicatorPresentation value) -> ii::core::Result<void> {
            published.push_back(std::move(value)); return {};
        }, {true,true,true,true,true}, "UTC");
        model.updateIndicator(iiCalendarIntegration::Instant::parse("2026-11-27T10:00:00Z"));
        require(!published.empty() && published.back().showIconDate &&
                take(find(tree, "preference-appearance-icon-date").snapshot()).checked,
                "Supported app icon did not publish its date or display the saved setting");
        good(find(tree, "preference-appearance-icon-date").activate());
        require(!model.viewPreferences.get().iconDate && !published.back().showIconDate,"App icon date control did not update the host state");
        good(find(tree, "preference-appearance-icon-date").activate());
        good(find(tree, "preference-indicator-options").activate());
        good(find(tree, "preference-status-visible").activate());
        require(!model.viewPreferences.get().statusVisible && !published.back().statusVisible &&
                !take(find(tree,"preference-status-upcoming").snapshot()).enabled,
                "Disabling the status item did not hide it and disable dependent controls");
        good(find(tree, "preference-status-visible").activate());
        good(find(tree, "preference-status-remaining").activate());
        require(model.viewPreferences.get().statusRemaining,"Remaining-time control did not persist");
        good(find(tree, "preferences-scroll").set_scroll_offset(1000));
        good(selector(tree, "App icon badge").focus());
        good(tree->input({.kind=ii::gui::WidgetInputKind::key_down,.key=ii::gui::WidgetKey::up}));
        require(!model.viewPreferences.get().badgeUpcoming && published.back().badge.empty(),"Badge selector did not clear the badge");
        // A Windows-like host exposes status text through a tooltip.
        model.setIndicatorSink([&](CalendarIndicatorPresentation value) -> ii::core::Result<void> {
            published.push_back(std::move(value)); return {};
        }, {true,true,true,true,true,true}, "UTC");
        require(take(find(tree,"preference-status-visible").snapshot()).enabled &&
                take(selector(tree,"App icon badge").snapshot()).enabled &&
                take(find(tree,"preference-indicator-tooltip").snapshot()).visible,
                "Windows tooltip and badge capabilities were not shown");
        model.setIndicatorSink([&](CalendarIndicatorPresentation value) -> ii::core::Result<void> {
            published.push_back(std::move(value)); return {};
        }, {true,false,true,true,true,true}, "UTC");
        require(!take(selector(tree,"App icon badge").snapshot()).enabled &&
                take(find(tree,"preference-indicator-badge-unavailable").snapshot()).visible,
                "A host without badges did not explain the unavailable setting");
        good(find(tree, "preference-indicator-back").activate());
        require(take(find(tree,"preference-appearance-icon-date").snapshot()).enabled,
                "Supported app icon date was disabled");
        model.setIndicatorSink([&](CalendarIndicatorPresentation value) -> ii::core::Result<void> {
            published.push_back(std::move(value)); return {};
        }, {false,true,true,true,true,false}, "UTC");
        const auto macDate = take(find(tree,"preference-appearance-icon-date").snapshot());
        require(!macDate.enabled && !macDate.checked && model.viewPreferences.get().iconDate &&
                model.indicatorBadgeSupported.get() && model.indicatorStatusSupported.get(),
                "A host without icon dates changed the saved value, showed it checked, or hid other indicators");
        model.setIndicatorSink({}, {}, "UTC");
    }
    {
        const auto sharedWorkspace = model.workspace;
        LoginViewModel reopened;
        reopened.setWorkspaceFactory([sharedWorkspace](std::string) { return sharedWorkspace; });
        reopened.edited("owner"); reopened.continueLocal();
        require(reopened.viewPreferences.get() == model.viewPreferences.get() &&
                reopened.weekdays.get().front().longLabel == "SUN" && reopened.showWeekNumbers.get() &&
                reopened.creationPreferences.get() == model.creationPreferences.get(),
                "A reopened workspace did not publish its saved view preferences");
    }
    good(find(tree, "preference-calendars-lists").activate());
    good(find(tree, "preference-new-calendar").activate());
    require(take(find(tree, "preference-calendar-name").snapshot()).visible &&
            take(selector(tree, "Local calendar color").action_options()).text == "Red",
            "The local calendar form did not show its Figma color choice");
    good(find(tree, "preference-calendar-cancel").activate());
    good(find(tree, "preference-new-set").activate());
    require(take(find(tree, "preference-set-name").snapshot()).visible, "The calendar-set editor did not open");
    good(find(tree, "preferences-scroll").set_scroll_offset(1000));
    good(find(tree, "preference-set-cancel").activate());
    good(find(tree, "preferences-scroll").set_scroll_offset(0));
    good(find(tree, "preference-new-set").activate());
    scope->backend_0.calendarSetNameEdited("UI set");
    good(find(tree, "preference-set-calendar").activate());
    good(find(tree, "preferences-scroll").set_scroll_offset(1000));
    good(find(tree, "preference-set-save").activate());
    good(find(tree, "preferences-scroll").set_scroll_offset(0));
    good(selector(tree, "Active calendar set").focus());
    good(tree->input({.kind=ii::gui::WidgetInputKind::key_down,.key=ii::gui::WidgetKey::down}));
    require(!model.workspace->calendarSets().activeId.empty(), "The active-set selector did not activate the saved set");
    good(find(tree, "preferences-scroll").set_scroll_offset(1000));
    require(take(find(tree, "preference-set-active-member").snapshot()).visible,
            "The active calendar set did not show its included source");
    good(find(tree, "preferences-scroll").set_scroll_offset(0));
    good(find(tree, "preference-set-activation").activate());
    good(find(tree, "preference-set-schedule-enabled").activate());
    good(find(tree, "preferences-scroll").set_scroll_offset(1000));
    good(find(tree, "preference-set-schedule-save").activate());
    require(model.workspace->calendarSets().sets.front().timeRule.enabled,
            "The time-rule controls did not save the active set's rule");
    good(find(tree, "preferences-scroll").set_scroll_offset(0));
    good(find(tree, "preference-delete-set").activate());
    require(model.workspace->calendarSets().sets.empty() && model.calendars.get().size() == 1,
            "Deleting a set removed source calendars or kept the set");
    good(find(tree, "preference-availability").activate());
    require(take(find(tree, "preference-free-time-description").snapshot()).visible,
            "The personal free-time explanation was not shown");
    good(find(tree, "preference-advanced").activate());
    {
        const auto& masks = scope->backend_0.weekendDayMasks;
        const auto fridaySaturday = std::find(masks.begin(), masks.end(), 48);
        require(fridaySaturday == masks.begin() + 1 && model.viewPreferences.get().weekendDays == 96,
                "The weekend selector did not place Friday and Saturday after the default");
        (void)find(tree, "preference-weekend-days");
        good(selector(tree, "Weekend days").focus());
        good(tree->input({.kind = ii::gui::WidgetInputKind::key_down, .key = ii::gui::WidgetKey::down}));
        require(model.viewPreferences.get().weekendDays == 48 &&
                std::ranges::any_of(model.weekdays.get(), [](const auto& day) { return day.longLabel == "FRI" && day.weekend; }) &&
                std::ranges::any_of(model.weekdays.get(), [](const auto& day) { return day.longLabel == "SUN" && !day.weekend; }),
                "The weekend selector did not update the shared calendar headers");
    }
    good(find(tree, "preference-override-time-zone").activate());
    scope->backend_0.searchTimeZones("America/New_York");
    const auto choices = scope->backend_0.displayTimeZoneChoices.get();
    const auto newYork = std::find_if(choices.options.begin(), choices.options.end(), [](const auto& option) {
        return option.text == "America/New_York";
    });
    require(newYork != choices.options.end(), "The native time-zone database did not provide New York");
    scope->backend_0.chooseDisplayTimeZone(static_cast<int>(newYork - choices.options.begin()));
    require(model.zoneName.get() == "America/New_York" && model.viewPreferences.get().overrideDisplayTimeZone,
            "Display time-zone controls did not update the calendar");
    good(find(tree, "preference-override-time-zone").activate());
    require(!model.viewPreferences.get().overrideDisplayTimeZone && model.viewPreferences.get().displayTimeZone == "America/New_York" &&
            !take(selector(tree, "Display time zone").snapshot()).enabled,
            "Disabling the display override did not preserve its choice and disable the selector");
    const auto primaryZone = model.zoneName.get();
    good(find(tree, "preferences-scroll").set_scroll_offset(1000));
    good(find(tree, "preference-additional-time-zone").activate());
    scope->backend_0.searchAdditionalTimeZones("America/New_York");
    const auto additionalChoices = scope->backend_0.additionalTimeZoneChoices.get();
    const auto additional = std::find_if(additionalChoices.options.begin(), additionalChoices.options.end(), [](const auto& option) {
        return option.text == "America/New_York";
    });
    require(additional != additionalChoices.options.end(), "The additional time-zone search omitted New York");
    scope->backend_0.chooseAdditionalTimeZone(static_cast<int>(additional - additionalChoices.options.begin()));
    require(model.viewPreferences.get().showAdditionalTimeZone && model.viewPreferences.get().additionalTimeZone == "America/New_York" &&
            model.zoneName.get() == primaryZone && model.showAdditionalTimeZone.get(),
            "The additional time zone changed the primary zone or failed to update the calendar");
    good(find(tree, "preference-additional-time-zone").activate());
    require(!model.viewPreferences.get().showAdditionalTimeZone && model.viewPreferences.get().additionalTimeZone == "America/New_York" &&
            !model.showAdditionalTimeZone.get(), "Disabling the additional zone discarded its saved choice");
    good(find(tree, "preferences-scroll").set_scroll_offset(1000));
    good(find(tree, "preference-favorite-time-zones").activate());
    good(find(tree, "preference-manage-time-zones").activate());
    scope->backend_0.searchFavoriteTimeZones("America/New_York");
    auto favoriteChoices = scope->backend_0.favoriteTimeZoneChoices.get();
    const auto favoriteNewYork = std::find_if(favoriteChoices.options.begin(), favoriteChoices.options.end(), [](const auto& option) {
        return option.text == "America/New_York";
    });
    require(favoriteNewYork != favoriteChoices.options.end(), "The favorite time-zone search omitted New York");
    scope->backend_0.chooseFavoriteTimeZone(static_cast<int>(favoriteNewYork - favoriteChoices.options.begin()));
    good(find(tree, "preferences-scroll").set_scroll_offset(1000));
    good(find(tree, "preference-add-favorite-time-zone").activate());
    require(model.viewPreferences.get().showFavoriteTimeZones && model.viewPreferences.get().favoriteTimeZones == std::vector<std::string>{"America/New_York"},
            "The favorite time zone was not saved");
    good(find(tree, "preference-add-favorite-time-zone").activate());
    require(model.viewPreferences.get().favoriteTimeZones.size() == 1 && !scope->backend_0.preferenceError.get().empty(),
            "A duplicate favorite was silently added");
    scope->backend_0.searchFavoriteTimeZones("Asia/Seoul");
    favoriteChoices = scope->backend_0.favoriteTimeZoneChoices.get();
    const auto favoriteSeoul = std::find_if(favoriteChoices.options.begin(), favoriteChoices.options.end(), [](const auto& option) {
        return option.text == "Asia/Seoul";
    });
    require(favoriteSeoul != favoriteChoices.options.end(), "The favorite time-zone search omitted Seoul");
    scope->backend_0.chooseFavoriteTimeZone(static_cast<int>(favoriteSeoul - favoriteChoices.options.begin()));
    good(find(tree, "preference-add-favorite-time-zone").activate());
    good(find(tree, "preferences-scroll").set_scroll_offset(1000));
    good(find(tree, "preference-remove-favorite-time-zone", "America/New_York").activate());
    require(model.viewPreferences.get().favoriteTimeZones == std::vector<std::string>{"Asia/Seoul"}, "Removing one favorite changed another zone");
    good(find(tree, "preference-close-time-zones").activate());
    good(find(tree, "preferences-scroll").set_scroll_offset(1000));
    good(find(tree, "preference-favorite-time-zones").activate());
    require(!model.viewPreferences.get().showFavoriteTimeZones && model.viewPreferences.get().favoriteTimeZones.size() == 1,
            "Hiding favorite time zones discarded the saved list");
    good(find(tree, "preferences-scroll").set_scroll_offset(0));
    good(find(tree, "preference-privacy-updates").activate());
    std::vector<std::string> policyRequests;
    bool policyFails = false;
    model.setPrivacyPolicyOpener([&](std::string_view url) -> ii::core::Result<void> {
        policyRequests.emplace_back(url);
        if (policyFails) return ii::core::fail(ii::core::ErrorCode::failed, "Fixture browser failed");
        return {};
    });
    model.deviceAccessNeedsSettings.set(true);
    const auto beforeCalendars = model.calendars.get();
    good(find(tree, "preference-privacy-policy").activate());
    require(policyRequests == std::vector<std::string>{"https://iisacc.com/BuisnessInfo/PrivacyPolicy"} &&
            model.deviceAccessNeedsSettings.get() && model.localActive.get() && model.calendars.get() == beforeCalendars,
            "Preferences did not open the requested privacy policy with calendar access denied");
    policyFails = true;
    good(find(tree, "preference-privacy-policy").activate());
    const auto policyError = find(tree, "preference-privacy-policy-error").text_content({0, model.privacyPolicyError.get().size()});
    require(policyError && policyError->text.find("https://iisacc.com/BuisnessInfo/PrivacyPolicy") != std::string::npos,
            "Preferences did not display an actionable browser error");
    policyFails = false;
    good(find(tree, "preference-privacy-policy").activate());
    require(model.privacyPolicyError.get().empty(), "A successful policy retry did not clear the error");
    model.deviceAccessNeedsSettings.set(false);
    good(find(tree, "preference-restore-defaults").activate());
    require(take(find(tree, "preference-reset-confirmation").snapshot()).opened,
            "Restore defaults did not open a confirmation");
    good(find(tree, "preference-reset-cancel").activate());
    require(model.viewPreferences.get().weekStart == 7 && model.creationPreferences.get().eventDurationMinutes == 90,
            "Cancelling restore defaults changed saved settings");
    good(find(tree, "preference-restore-defaults").activate());
    good(find(tree, "preference-reset-confirm").activate());
    require(model.viewPreferences.get() == CalendarViewPreferences{} &&
            model.creationPreferences.get() == CalendarCreationPreferences{} &&
            model.calendars.get().size() == 1,
            "Restoring defaults did not reset both settings while retaining calendars");
    good(find(tree, "preference-accounts").activate());
    std::string iCloudUser, iCloudSecret;
    model.setICloudRequest([&](std::string user, std::string secret) { iCloudUser = std::move(user); iCloudSecret = std::move(secret); });
    int cancelledDevice = 0;
    model.cancelAuthorization = [&] { ++cancelledDevice; };
    require(!model.accountPickerOpen.get(), "Accounts began selection before a provider was chosen");
    model.deviceAccessNeedsSettings.set(true);
    good(find(tree, "preference-connect-icloud").activate());
    require(model.accountPickerOpen.get() && cancelledDevice == 1 && !model.deviceAccessNeedsSettings.get(),
            "Opening iCloud did not start selection and retire device permission recovery");
    require(take(find(tree, "preference-icloud-password").snapshot()).password, "The iCloud password field was not masked");
    scope->backend_0.iCloudAccountEdited("fixture@example.test");
    scope->backend_0.iCloudPasswordEdited("fixture-app-password");
    good(find(tree, "preference-icloud-submit").activate());
    require(iCloudUser == "fixture@example.test" && iCloudSecret == "fixture-app-password" &&
            scope->backend_0.iCloudPassword.get().empty() && take(find(tree, "preference-icloud-password").snapshot()).text_length == 0 && model.localActive.get(),
            "The iCloud form did not clear its password or preserve the local workspace");
    scope->backend_0.iCloudPasswordEdited("cancelled-password");
    good(find(tree, "preference-icloud-back").activate());
    require(scope->backend_0.iCloudPassword.get().empty(), "Cancelling iCloud retained the entered password");
    model.cancelAuthorization = {};
    good(find(tree, "preference-connect-google").activate());
    require(selected == CalendarProvider::Google && model.localActive.get() && model.calendars.get().size() == 1,
            "Preference provider selection replaced the existing workspace");
    int settingsRequests = 0;
    model.setCalendarSettingsRequest([&](CalendarSettingsCompletion completion) { ++settingsRequests; completion({}); });
    model.deviceAccessNeedsSettings.set(true);
    good(find(tree, "preference-open-calendar-settings").activate());
    good(find(tree, "preference-open-calendar-settings").activate());
    good(find(tree, "preference-retry-device").activate());
    require(settingsRequests == 2 && selected == CalendarProvider::Device && model.localActive.get(),
            "Preferences did not offer permission settings and retry without losing the workspace");
    model.deviceAccessNeedsSettings.set(false);
    std::string chosen;
    model.offerDeviceSources(CalendarProvider::ICloud, {{"a", "Personal"}, {"b", "Work"}},
                             [&](const DeviceCalendarSource& source) { chosen = source.id; });
    good(find(tree, "preference-device-source", "Work").activate());
    require(chosen == "b" && !model.deviceSourcePickerOpen.get(), "Preference source selection lost its account");
    std::vector<DeviceCalendarSource> manySources;
    for (int index = 0; index < 9; ++index) manySources.push_back({"source-" + std::to_string(index), "Source " + std::to_string(index)});
    chosen.clear();
    model.offerDeviceSources(CalendarProvider::Device, manySources,
                             [&](const DeviceCalendarSource& source) { chosen = source.id; });
    (void)take(tree->drawing_snapshot({640, 480}));
    const auto sourceScroll = find(tree, "preferences-scroll");
    const auto sourceViewport = take(sourceScroll.snapshot());
    require(sourceViewport.content_height > sourceViewport.bounds.height, "A long device source list did not make Preferences scrollable");
    good(sourceScroll.set_scroll_offset(sourceViewport.content_height));
    (void)take(tree->drawing_snapshot({640, 480}));
    good(find(tree, "preference-device-source", "Source 8").activate());
    require(chosen == "source-8" && !model.deviceSourcePickerOpen.get(), "The last device source could not be selected in Preferences");
    good(sourceScroll.set_scroll_offset(0));
    good(find(tree, "preference-cancel-account").activate());
    require(!model.accountPickerOpen.get() && model.localActive.get(), "Cancelling selection lost the workspace");
    int menuCalls = 0;
    const auto menu = daymarkPreferencesMenu([&] { ++menuCalls; });
    require(menu.size() == 1 && menu[0].children.size() == 1 && menu[0].children[0].shortcut.has_value(),
            "Preferences has no native application menu or shortcut");
    menu[0].children[0].triggered();
    require(menuCalls == 1, "Preferences menu did not invoke its window action");
    auto unopenedHost = std::make_shared<ii::gui::Host>();
    DaymarkPreferencesWindow unavailable(unopenedHost, model);
    unavailable.open();
    require(model.workspaceMessage.get().find("Could not open Preferences") != std::string::npos,
            "A failed window request was not visible in the workspace");
    good(host.clear_content());
    scope.reset();
    good(host.set_content([&](auto& builder) { return View::build(builder, {}, {}, &scope, factories); }));
    require(model.localActive.get() && model.calendars.get().size() == 1,
            "Reopening preferences lost the shared workspace");
    require(take(find(tree, "preference-account.row").snapshot()).accessibility_name == "On this device",
            "Preference account has no accessible name");
    const auto drawing = take(tree->drawing_snapshot({640, 480}));
    const auto containsAccount = [](const auto& values) {
        return std::ranges::any_of(values, [](const auto& value) { return value.text == "On this device"; });
    };
    require(containsAccount(drawing.texts) || std::ranges::any_of(drawing.overlays, [&](const auto& layer) { return containsAccount(layer.texts); }),
            "Reopened preference row did not render the shared account label");
    const auto retainedWorkspace = model.workspace;
    const auto retainedDate = model.presentation->anchor();
    const auto localCalendar = model.calendars.get().front().id;
    CalendarEventDraft localDraft;
    localDraft.calendarId = localCalendar; localDraft.title = "Local item survives sign out";
    localDraft.start = "2026-11-29T01:00:00Z"; localDraft.end = "2026-11-29T02:00:00Z"; localDraft.zone = "UTC";
    const auto localEvent = retainedWorkspace->createEvent(localDraft);
    model.openExternalWorkspace({"example.daymark", "owner", "device"});
    const auto connectedSession = model.externalSession;
    const auto connectedAccount = connectedSession->connect({"external", "fixture", "Remote"}, std::make_shared<ReadOnlyPreferenceProvider>());
    model.publishExternal(connectedSession, connectedAccount.id, connectedSession->calendars(connectedAccount.id));
    int forgotten = 0;
    model.setForgetCredentialsRequest([&] { ++forgotten; });
    good(find(tree, "preference-sign-out").activate());
    require(model.localActive.get() && take(find(tree, "preference-sign-out-confirmation").snapshot()).opened,
            "Sign out changed the workspace before confirmation");
    good(find(tree, "preference-sign-out-cancel").activate());
    require(model.localActive.get() && closeRequests == 0, "Cancelling sign out changed the workspace");
    good(find(tree, "preference-sign-out").activate());
    good(find(tree, "preference-sign-out-confirm").activate());
    require(model.localActive.get() && model.workspace == retainedWorkspace && model.presentation->anchor() == retainedDate &&
            model.workspace->event(localEvent.id).has_value() && model.calendars.get().size() == 1 &&
            !connectedSession->isOpen() && forgotten == 1 && closeRequests == 1,
            "Preference sign out did not preserve the local workspace while removing the connected account");
    unavailable.open();
    require(model.workspaceMessage.get().find("Could not open Preferences") != std::string::npos,
            "The local workspace could not report a failed Preferences window request");
}
