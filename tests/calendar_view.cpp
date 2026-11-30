#include "CalendarView.generated.h"
#include "../../../../SDK/iiGUI/src/Widgets/WidgetState.h"
#include <LVUI/StyleTokens.h>
#include <iiGUI/Text.h>
#include <algorithm>
#include <cmath>
#include <memory>
#include <stdexcept>
#include <string>

using ii::gui::detail::WidgetState;

// A provider with no events makes the sidebar structure test independent of
// the rest of the calendar projection and of any live account.
class SidebarFixture final : public iiCalendarIntegration::ExternalCalendarProvider {
public:
    std::string id() const override { return "fixture"; }
    std::vector<iiCalendarIntegration::RemoteCalendar> calendars() override {
        return {{"remote", "Remote calendar", {}, {}, "UTC"}};
    }
    std::vector<iiCalendarIntegration::Event> events(const iiCalendarIntegration::RemoteCalendar&,
                                                       iiCalendarIntegration::TimeRange) override { return {}; }
};
template<class T> T take(ii::core::Result<T> result) {
    if (!result) throw std::runtime_error(result.error().message);
    return std::move(*result);
}
void good(ii::core::Result<void> result) {
    if (!result) throw std::runtime_error(result.error().message);
}
ii::gui::Widget find(const std::shared_ptr<WidgetState>& tree, const std::string& id) {
    for (const auto& item : take(tree->snapshots()))
        if ((item.visible || id != "timeline-event") && (item.id == id || item.id.ends_with("/" + id)))
            return take(tree->find(item.id));
    throw std::runtime_error("Missing widget: " + id);
}
// The calendar window never presents an account-connection modal.
void requireNoOnboarding(const std::shared_ptr<WidgetState>& tree) {
    for (const auto& item : take(tree->snapshots())) {
        if (item.visible && (item.id == "onboarding-modal" || item.id.ends_with("/onboarding-modal") ||
                             item.id.ends_with("/provider-selection") || item.id.ends_with("/device-source-selection")))
            throw std::runtime_error("The calendar window displayed an onboarding account flow");
    }
}
// Include the failing control and its bounds in headless interaction failures.
void activate(const std::shared_ptr<WidgetState>& tree, const std::string& id) {
    const auto widget = find(tree, id);
    const auto before = take(widget.snapshot());
    const auto result = widget.activate();
    if (!result) throw std::runtime_error(id + ": " + result.error().message +
        " visible=" + std::to_string(before.visible) + " blocked=" + std::to_string(before.input_blocked) +
        " y=" + std::to_string(before.bounds.y) + " height=" + std::to_string(before.bounds.height));
}

// Measure generated iiGUI widgets against the Figma content coordinates.
void expectRect(const std::shared_ptr<WidgetState>& tree, const std::string& id, ii::gui::Rect expected) {
    const auto actual = take(find(tree, id).snapshot()).bounds;
    const auto near = [](double left, double right) { return std::abs(left - right) <= 1; };
    if (!near(actual.x, expected.x) || !near(actual.y, expected.y) ||
        !near(actual.width, expected.width) || !near(actual.height, expected.height)) {
        throw std::runtime_error(id + " bounds: " + std::to_string(actual.x) + ", " + std::to_string(actual.y) +
                                 ", " + std::to_string(actual.width) + ", " + std::to_string(actual.height));
    }
}

// All six weeks must fit in the mini calendar even when the surrounding
// workspace is resized; the last row remains selectable without scrolling.
void testMiniCalendarFits() {
    using View = lvui_generated::CalendarView;
    auto tree = std::make_shared<WidgetState>([](ii::runtime::Task task) { task(); }, View::appearance());
    auto host = take(tree->content_host({}, "mini-calendar-host", {1600, 960}));
    std::shared_ptr<View::Scope> scope;
    good(host.set_content([&](auto& builder) { return View::build(builder, {}, {}, &scope); }));
    auto& model = scope->backend_0;
    model.requireServerAccounts(); model.startLocalWorkspace(); model.selectDate("2026-11-30");
    const auto check = [&](ii::gui::Size size) {
        good(host.set_extent(size));
        // The resize callback closes auxiliary panels when entering compact
        // layout. Process it before explicitly reopening the agenda panel.
        (void)take(tree->drawing_snapshot(size));
        model.resizeWorkspace(size.width, size.height);
        if (!model.showAgendaPanel.get()) model.toggleAgendaPanel();
        (void)take(tree->drawing_snapshot(size));
        auto viewport = find(tree, "mini-days/viewport");
        auto bounds = take(viewport.snapshot());
        if (bounds.content_height > bounds.bounds.height || bounds.content_width > bounds.bounds.width)
            throw std::runtime_error("Mini calendar overflows its viewport: content=" + std::to_string(bounds.content_height) +
                                     " height=" + std::to_string(bounds.bounds.height));
        good(viewport.set_scroll_offset(10000));
        if (take(viewport.snapshot()).scroll_offset != 0)
            throw std::runtime_error("Mini calendar can scroll despite having a fixed six-week layout");
        std::size_t dates = 0;
        bool lastRowVisible = false;
        std::string sample;
        for (const auto& item : take(tree->snapshots())) {
            if (!item.id.ends_with("/mini-date")) continue;
            if (sample.size() < 200) sample += " [" + item.accessibility_name + ":" + (item.visible ? "visible" : "hidden") + "]";
            if (!item.visible) continue;
            ++dates;
            if (item.bounds.x < bounds.bounds.x - 0.1 || item.bounds.y < bounds.bounds.y - 0.1 ||
                item.bounds.x + item.bounds.width > bounds.bounds.x + bounds.bounds.width + 0.1 ||
                item.bounds.y + item.bounds.height > bounds.bounds.y + bounds.bounds.height + 0.1)
                throw std::runtime_error("A mini calendar date extends outside its viewport");
            if (item.accessibility_name == "2026-11-30") {
                lastRowVisible = true;
                good(take(tree->find(item.id)).activate());
            }
        }
        if (dates != 42 || !lastRowVisible)
            throw std::runtime_error("The six-week mini calendar did not expose all 42 dates: count=" +
                                     std::to_string(dates) + " last-row=" + std::to_string(lastRowVisible) +
                                     " window-width=" + std::to_string(size.width) +
                                     " agenda=" + std::to_string(model.showAgendaPanel.get()) +
                                     " viewport-visible=" + std::to_string(bounds.visible) + sample);
    };
    check({1600, 960});
    check({1024, 720});
    good(host.clear_content()); scope.reset(); tree->close();
}

// A fresh host opens its local workspace without a provider or modal, while
// a loaded calendar remains available through the same workspace instance.
void testLocalStartup() {
    using View = lvui_generated::CalendarView;
    auto tree = std::make_shared<WidgetState>([](ii::runtime::Task task) { task(); }, View::appearance());
    auto host = take(tree->content_host({}, "startup-host", {1600, 960}));
    std::shared_ptr<View::Scope> scope;
    good(host.set_content([&](auto& builder) { return View::build(builder, {}, {}, &scope); }));
    auto& model = scope->backend_0;
    int workspaceOpens = 0, providerRequests = 0, preferencesOpened = 0;
    std::string eventId;
    model.setWorkspaceFactory([&](std::string owner) {
        ++workspaceOpens;
        auto workspace = std::make_shared<CalendarWorkspace>(std::move(owner));
        const auto calendar = workspace->createCalendar("Existing local calendar");
        CalendarEventDraft draft; draft.calendarId = calendar.id; draft.title = "Existing local event";
        draft.start = "2026-11-29T01:00:00Z"; draft.end = "2026-11-29T02:00:00Z"; draft.zone = "UTC";
        eventId = workspace->createEvent(draft).id;
        return workspace;
    });
    model.setProviderRequest([&](CalendarProvider) { ++providerRequests; });
    model.setPreferencesRequest([&] { ++preferencesOpened; });
    model.startLocalWorkspace();
    if (!model.localActive.get() || !model.workspace || !model.presentation || workspaceOpens != 1 ||
        providerRequests != 0 || !model.workspace->event(eventId) || model.calendars.get().size() != 1 ||
        model.viewHeading.get().empty() || model.monthDays.get().size() != 42 || model.timeline.get().size() != 7)
        throw std::runtime_error("Local startup did not restore a usable calendar without a provider");
    const auto workspace = model.workspace;
    model.startLocalWorkspace();
    if (model.workspace != workspace || workspaceOpens != 1)
        throw std::runtime_error("A repeated local start replaced the active workspace");
    (void)take(tree->drawing_snapshot({1600, 960}));
    requireNoOnboarding(tree);
    if (take(find(tree, "calendar-root").snapshot()).input_blocked ||
        take(find(tree, "window-preferences").snapshot()).input_blocked)
        throw std::runtime_error("The local calendar was blocked after startup");
    good(find(tree, "window-preferences").activate());
    if (preferencesOpened != 1) throw std::runtime_error("Preferences was unavailable after local startup");
    good(host.clear_content()); scope.reset(); tree->close();
}

// External accounts use service connections, while Daymark's own calendars
// and editing remain available without an operating-system calendar account.
void testSidebarAccountEntry() {
    using View = lvui_generated::CalendarView;
    auto tree = std::make_shared<WidgetState>([](ii::runtime::Task task) { task(); }, View::appearance());
    auto host = take(tree->content_host({}, "sidebar-account-host", {1600, 960}));
    std::shared_ptr<View::Scope> scope;
    good(host.set_content([&](auto& builder) { return View::build(builder, {}, {}, &scope); }));
    auto& model = scope->backend_0;
    model.requireServerAccounts(); model.startLocalWorkspace();
    model.calendarEdited("Existing calendar"); model.createCalendar();
    const auto workspace = model.workspace;
    int preferencesRequests = 0;
    model.setPreferencesRequest([&] { ++preferencesRequests; model.openAccountPicker(); });
    model.resizeWorkspace(1600, 960);
    if (!model.showAccountsPanel.get()) model.toggleAccountsPanel();
    (void)take(tree->drawing_snapshot({1600, 960}));
    good(find(tree, "add-calendar-account").activate());
    if (preferencesRequests != 1 || !model.accountPickerOpen.get() || model.calendarModalOpen.get() ||
        model.workspace != workspace || model.calendars.get().size() != 1)
        throw std::runtime_error("Accounts plus did not open account selection while preserving existing calendars");
    model.cancelAccountPicker();
    good(find(tree, "add-calendar-account").activate());
    if (preferencesRequests != 2 || !model.accountPickerOpen.get() || model.calendarModalOpen.get())
        throw std::runtime_error("Accounts plus did not reopen account selection");
    good(host.clear_content()); scope.reset(); tree->close();
}

void testServerOnlyStartup() {
    using View = lvui_generated::CalendarView;
    auto tree = std::make_shared<WidgetState>([](ii::runtime::Task task) { task(); }, View::appearance());
    auto host = take(tree->content_host({}, "server-only-host", {1600, 960}));
    std::shared_ptr<View::Scope> scope;
    good(host.set_content([&](auto& builder) { return View::build(builder, {}, {}, &scope); }));
    auto& model = scope->backend_0;
    model.requireServerAccounts();
    std::string legacyEvent;
    model.setWorkspaceFactory([&](std::string owner) {
        auto workspace = std::make_shared<CalendarWorkspace>(std::move(owner));
        const auto calendar = workspace->createCalendar("Legacy local calendar");
        CalendarEventDraft draft; draft.calendarId = calendar.id; draft.title = "Legacy local event";
        draft.start = "2026-11-29T01:00:00Z"; draft.end = "2026-11-29T02:00:00Z"; draft.zone = "UTC";
        legacyEvent = workspace->createEvent(draft).id;
        return workspace;
    });
    int requests = 0;
    model.setProviderRequest([&](CalendarProvider) { ++requests; });
    model.startLocalWorkspace();
    if (!model.localActive.get() || !model.workspace->event(legacyEvent) || model.calendars.get().size() != 1 ||
        model.sidebarRows.get().empty() || model.sidebarRows.get().front().name != "Daymark" || model.timeline.get().size() != 7)
        throw std::runtime_error("Server account mode did not retain the Daymark calendar without a device account");
    model.connectDevice(); model.connectICloud();
    if (requests) throw std::runtime_error("Server-only startup requested a device account");
    model.calendarEdited("Daymark calendar"); model.createCalendar();
    if (model.workspace->calendars().size() != 2)
        throw std::runtime_error("Daymark calendar creation required an external account");
    model.openEventModal();
    if (!model.eventModalOpen.get()) throw std::runtime_error("Daymark event creation required an external account");
    model.eventTitleEdited("Independent event"); model.createEvent();
    if (model.eventModalOpen.get() || model.workspace->allEvents().size() != 2)
        throw std::runtime_error("Daymark event creation failed without an external account");
    model.openTaskModal(); model.eventTitleEdited("Independent task"); model.createEvent();
    const auto entries = model.workspace->allEvents();
    if (model.eventModalOpen.get() || entries.size() != 3 ||
        std::ranges::none_of(entries, [](const auto& entry) { return entry.kind == iiCalendarIntegration::EventKind::Task && entry.title == "Independent task"; }))
        throw std::runtime_error("Daymark task creation failed without an external account");
    model.openExternalWorkspace({"fixture", "owner", "device"});
    const auto session = model.externalSession;
    const auto account = session->connect({"user", "fixture", "Web account"}, std::make_shared<SidebarFixture>());
    model.publishExternal(session, account.id, session->calendars(account.id));
    if (model.calendars.get().size() != 3 || model.sidebarRows.get().size() != 5 ||
        !model.workspace->event(legacyEvent) || model.sidebarRows.get().front().name != "Daymark")
        throw std::runtime_error("A web account displaced the Daymark calendars or used a device account");
    good(host.clear_content()); scope.reset(); tree->close();
}

// A failed durable open stays visible in the calendar and can be retried without
// launching a provider or replacing existing data with an in-memory workspace.
void testLocalStartupFailure() {
    using View = lvui_generated::CalendarView;
    auto tree = std::make_shared<WidgetState>([](ii::runtime::Task task) { task(); }, View::appearance());
    auto host = take(tree->content_host({}, "failure-host", {1024, 720}));
    std::shared_ptr<View::Scope> scope;
    good(host.set_content([&](auto& builder) { return View::build(builder, {}, {}, &scope); }));
    auto& model = scope->backend_0;
    model.initializeCalendarPreview(iiCalendarIntegration::Instant::parse("2026-11-29T00:00:00Z"), "UTC");
    model.setWorkspaceFactory([](std::string) -> std::shared_ptr<CalendarWorkspace> { throw std::runtime_error("fixture storage failure"); });
    model.startLocalWorkspace();
    if (model.localActive.get() || model.workspace || model.workspaceMessage.get().find("Could not start") == std::string::npos)
        throw std::runtime_error("A local storage failure was hidden or treated as success");
    (void)take(tree->drawing_snapshot({1024, 720}));
    requireNoOnboarding(tree);
    model.setWorkspaceFactory([](std::string owner) { return std::make_shared<CalendarWorkspace>(std::move(owner)); });
    good(find(tree, "retry-local-workspace").activate());
    if (!model.localActive.get() || !model.workspace) throw std::runtime_error("Local storage retry did not open the workspace");
    good(host.clear_content()); scope.reset(); tree->close();
}

int main() {
    testMiniCalendarFits();
    testLocalStartup();
    testSidebarAccountEntry();
    testServerOnlyStartup();
    testLocalStartupFailure();
    using View = lvui_generated::CalendarView;
    if (View::options().title != "Daymark") throw std::runtime_error("Incorrect application name");
    if (View::options().chrome != ii::gui::WindowChrome::custom)
        throw std::runtime_error("The system title bar was not disabled");
    // The window palette drives primary controls, focus and checked states.
    // Category colors remain independently assigned by the view model.
    const auto appearance = View::appearance();
    const auto sameColor = [](ii::gui::WidgetColor actual, lvui::StyleColor expected) {
        const auto near = [](double a, double b) { return std::abs(a - b) < 1e-6; };
        return near(actual.red, expected.red) && near(actual.green, expected.green) &&
               near(actual.blue, expected.blue) && near(actual.alpha, expected.alpha);
    };
    if (!sameColor(appearance.primary, lvui::figma_defaults::accent_red_default) ||
        !sameColor(appearance.hover, lvui::figma_defaults::accent_red_hover) ||
        !sameColor(appearance.pressed, lvui::figma_defaults::accent_red_pressed))
        throw std::runtime_error("Daymark must use the LVUI red accent palette");
    auto tree = std::make_shared<WidgetState>([](ii::runtime::Task task) { task(); }, View::appearance());
    auto host = take(tree->content_host({}, "host", {1024, 720}));
    std::shared_ptr<View::Scope> scope;
    good(host.set_content([&](auto& builder) { return View::build(builder, {}, {}, &scope); }));
    auto& model = scope->backend_0;
    int openedPreferences = 0;
    model.setPreferencesRequest([&] { ++openedPreferences; });
    model.startLocalWorkspace();
    if (!model.localActive.get()) throw std::runtime_error("Local session failed: " + model.status.get());
    (void)take(tree->drawing_snapshot({1024, 720}));
    requireNoOnboarding(tree);
    if (!take(find(tree, "calendar-root").snapshot()).visible ||
        take(find(tree, "window-preferences").snapshot()).input_blocked)
        throw std::runtime_error("The local calendar or Preferences was blocked at startup");
    if (!sameColor(model.categoryColor(0), lvui::figma_defaults::accent_green_default))
        throw std::runtime_error("Changing the app accent altered calendar category colors");
    if (!sameColor(model.categoryColor(calendarColorIndex("red")), lvui::figma_defaults::accent_red_default))
        throw std::runtime_error("The red calendar color did not use the LVUI token");
    model.setWidgetLookup([weak = std::weak_ptr{tree}](std::string_view id) -> ii::core::Result<ii::gui::Widget> {
        const auto owner = weak.lock();
        if (!owner) return ii::core::fail(ii::core::ErrorCode::closed, "Test host closed");
        try { return find(owner, std::string(id)); }
        catch (const std::exception& reason) { return ii::core::fail(ii::core::ErrorCode::not_found, reason.what()); }
    });
    CalendarProvider selected = CalendarProvider::ICloud;
    model.setProviderRequest([&](CalendarProvider value) { selected = value; });
    model.deviceAvailable.set(true);
    model.googleDirectAvailable.set(true);
    model.outlookDirectAvailable.set(true);
    {
        const auto fridayColor = [&] {
            for (const auto& item : take(tree->snapshots()))
                if (item.id.ends_with("/calendar-weekday-label") && item.text == "F" && item.foreground_color)
                    return *item.foreground_color;
            throw std::runtime_error("Friday calendar heading was not rendered");
        };
        const auto before = fridayColor();
        const auto original = model.viewPreferences.get();
        auto changed = original; changed.weekendDays = 48;
        if (!model.applyViewPreferences(changed) || fridayColor() == before)
            throw std::runtime_error("Changing weekend days did not update the rendered heading");
        if (!model.applyViewPreferences(original) || fridayColor() != before)
            throw std::runtime_error("Restoring weekend days did not restore the rendered heading");
    }
    model.nativeWindowControls.set(true);
    const auto settings = find(tree, "window-preferences");
    const auto settingsSnapshot = take(settings.snapshot());
    if (settingsSnapshot.accessibility_name != "Preferences")
        throw std::runtime_error("The preferences action has no accessible name");
    const auto settingsScene = take(settings.snapshot_scene());
    const auto expectedGear = take(lvui::native::design_icon_image_for_logical_size<ii::gui::CachedSvgDecoder>("generalsettings", 18));
    const auto hasGear = [&](const auto& layer) {
        return std::ranges::any_of(layer.images, [&](const auto& image) {
            return image.image && image.image->width() == expectedGear->width() &&
                   image.image->height() == expectedGear->height() &&
                   std::ranges::equal(image.image->rgba(), expectedGear->rgba());
        });
    };
    if (std::ranges::none_of(settingsScene.layers, hasGear))
        throw std::runtime_error("The preferences button did not draw the LVUI settings gear");
    good(settings.activate());
    if (openedPreferences != 1) throw std::runtime_error("Preferences was unavailable in the workspace");
    int drags = 0;
    std::vector<CalendarWindowAction> windowActions;
    model.setWindowActions([&]() -> ii::core::Result<void> { ++drags; return {}; },
        [&](CalendarWindowAction action) -> ii::core::Result<void> { windowActions.push_back(action); return {}; });
    good(tree->input({.kind = ii::gui::WidgetInputKind::pointer_down, .x = 300, .y = 18, .buttons = 1}));
    good(tree->input({.kind = ii::gui::WidgetInputKind::pointer_up, .x = 300, .y = 18}));
    good(tree->input({.kind = ii::gui::WidgetInputKind::pointer_down, .x = 300, .y = 18, .buttons = 2}));
    good(tree->input({.kind = ii::gui::WidgetInputKind::pointer_up, .x = 300, .y = 18}));
    if (drags != 1) throw std::runtime_error("Window dragging must start only on a primary press in the empty area");
    const auto iconBounds = take(find(tree, "window-preferences").snapshot()).bounds;
    good(tree->input({.kind = ii::gui::WidgetInputKind::pointer_down, .x = iconBounds.x + 11, .y = iconBounds.y + 11, .buttons = 1}));
    good(tree->input({.kind = ii::gui::WidgetInputKind::pointer_up, .x = iconBounds.x + 11, .y = iconBounds.y + 11}));
    if (drags != 1 || openedPreferences != 2)
        throw std::runtime_error("A preferences click was intercepted by window dragging");
    model.nativeWindowControls.set(false);
    model.clientWindowControls.set(true);
    good(find(tree, "window-preferences-client").activate());
    if (openedPreferences != 3) throw std::runtime_error("Client-side Preferences control did not open the window");
    good(find(tree, "window-minimize").activate());
    good(find(tree, "window-maximize").activate());
    good(find(tree, "window-close").activate());
    if (windowActions != std::vector{CalendarWindowAction::minimize, CalendarWindowAction::toggleMaximize,
                                    CalendarWindowAction::close})
        throw std::runtime_error("Client window controls did not route their actions");
    if (take(find(tree, "window-preferences-client").snapshot()).bounds.x >= take(find(tree, "window-minimize").snapshot()).bounds.x)
        throw std::runtime_error("Preferences is not opposite the client window controls");
    model.clientWindowControls.set(false);
    model.nativeWindowControls.set(true);
    if (take(find(tree, "accounts-heading").snapshot()).text != "Accounts")
        throw std::runtime_error("The account sidebar heading does not match the design");
    for (const auto& item : take(tree->snapshots()))
        if (item.visible && (item.id.ends_with("/add-account") || item.id.ends_with("/sign-out") ||
                             item.id.ends_with("/sidebar-connect-google")))
            throw std::runtime_error("Account settings remained in the calendar sidebar");
    good(find(tree, "window-preferences").activate());
    if (openedPreferences != 4) throw std::runtime_error("Preferences was unavailable in the workspace");
    model.openAccountPicker();
    model.connectGoogle();
    if (selected != CalendarProvider::Google || !model.localActive.get())
        throw std::runtime_error("Provider selection replaced the current workspace");
    model.offerDeviceSources(CalendarProvider::ICloud, {{"cloud", "iCloud"}}, [](const DeviceCalendarSource&) {});
    if (!take(find(tree, "calendar-root").snapshot()).visible || !model.localActive.get())
        throw std::runtime_error("Adding an account hid the existing workspace");
    model.cancelDeviceSourceSelection();
    if (model.deviceSourcePickerOpen.get() || !model.localActive.get())
        throw std::runtime_error("Cancelling device source selection lost the current workspace");
    model.cancelAccountPicker();
    if (model.accountPickerOpen.get()) throw std::runtime_error("Account picker did not close");
    const auto initialFailures = take(scope->binding_failures());
    if (!initialFailures.empty()) throw std::runtime_error("Calendar mount failed: " + initialFailures.front().failure.error.message);
    auto columns = find(tree, "workspace-columns-scroll");
    const auto beforeScroll = take(columns.snapshot());
    if (beforeScroll.content_width > beforeScroll.bounds.width + 1 || !model.compactLayout.get())
        throw std::runtime_error("Narrow window required horizontal scrolling to see the timeline");
    const auto narrowTimeline = find(tree, "timeline-scroll");
    good(narrowTimeline.set_scroll_offset(384));
    good(find(tree, "toggle-agenda").activate());
    (void)take(tree->drawing_snapshot({1024, 720}));
    if (!model.showAgendaPanel.get() || model.showAccountsPanel.get() || model.showInspectorPanel.get() ||
        take(columns.snapshot()).content_width > take(columns.snapshot()).bounds.width + 1 ||
        std::abs(take(narrowTimeline.snapshot()).scroll_offset - 384) > 1)
        throw std::runtime_error("Opening the agenda displaced the narrow timeline");
    good(find(tree, "toggle-inspector").activate());
    (void)take(tree->drawing_snapshot({1024, 720}));
    if (!model.showInspectorPanel.get() || model.showAgendaPanel.get() ||
        take(columns.snapshot()).content_width > take(columns.snapshot()).bounds.width + 1 ||
        std::abs(take(narrowTimeline.snapshot()).scroll_offset - 384) > 1)
        throw std::runtime_error("Opening details displaced the narrow timeline");
    good(narrowTimeline.set_scroll_offset(8 * model.hourHeight.get()));
    good(host.set_extent({1600, 960}));
    (void)take(tree->drawing_snapshot({1600, 960}));
    good(columns.set_horizontal_scroll_offset(0));
    // A rendered primary action must inherit the window accent, not merely
    // declare the correct palette in the generated window configuration.
    const auto frame = take(tree->drawing_snapshot({1600, 960}));
    // Verify the actual shaped labels fit, rather than only checking that an
    // accessible name exists on a visually truncated button.
    std::size_t completeToolbarLabels = 0;
    const auto inspectToolbar = [&](const auto& texts) {
        for (const auto& text : texts) {
            if (text.text != "Calendars" && text.text != "Agenda" && text.text != "Details") continue;
            const auto intrinsic = take(ii::gui::measure_text_layout(text));
            if (text.bounds.width + 0.5 < intrinsic.width)
                throw std::runtime_error("Truncated toolbar label: " + text.text);
            ++completeToolbarLabels;
        }
    };
    inspectToolbar(frame.texts);
    for (const auto& layer : frame.overlays) inspectToolbar(layer.texts);
    if (completeToolbarLabels != 3) throw std::runtime_error("Missing toolbar text in the rendered canvas");
    const auto addAccount = take(find(tree, "add-calendar-account").snapshot());
    if (addAccount.text != "+" || addAccount.accessibility_name != "Add calendar account")
        throw std::runtime_error("The account add action lost its label or accessibility name");
    const auto buttonBounds = take(find(tree, "open-event").snapshot()).bounds;
    const auto red = lvui::figma_defaults::accent_red_default;
    const auto linear = [](double value) {
        return value <= 0.04045 ? value / 12.92 : std::pow((value + 0.055) / 1.055, 2.4);
    };
    const auto isRedButton = [&](const auto& panels) {
        return std::any_of(panels.begin(), panels.end(), [&](const auto& panel) {
            const auto near = [](double a, double b) { return std::abs(a - b) < 1e-5; };
            return panel.bounds == buttonBounds && panel.stroke_width == 0 &&
                   near(panel.top.red, linear(red.red)) && near(panel.top.green, linear(red.green)) &&
                   near(panel.top.blue, linear(red.blue)) && near(panel.top.alpha, red.alpha);
        });
    };
    if (!isRedButton(frame.panels) &&
        std::none_of(frame.overlays.begin(), frame.overlays.end(), [&](const auto& layer) {
            return isRedButton(layer.panels);
        }))
        throw std::runtime_error("The primary event button did not inherit the red accent");
    const auto isRedLabel = [&](const auto& texts) {
        return std::any_of(texts.begin(), texts.end(), [&](const auto& text) {
            const auto near = [](double a, double b) { return std::abs(a - b) < 1e-5; };
            return text.text == "+" && near(text.color.red, linear(red.red)) &&
                   near(text.color.green, linear(red.green)) && near(text.color.blue, linear(red.blue)) &&
                   near(text.color.alpha, red.alpha);
        });
    };
    if (!isRedLabel(frame.texts) &&
        std::none_of(frame.overlays.begin(), frame.overlays.end(), [&](const auto& layer) {
            return isRedLabel(layer.texts);
        }))
        throw std::runtime_error("The account add action did not inherit the red accent");
    expectRect(tree, "window-controls", {0, 0, 1600, 36});
    expectRect(tree, "window-preferences", {1566, 7, 22, 22});
    expectRect(tree, "account-sidebar", {0, 36, 204, 924});
    expectRect(tree, "calendar-toolbar", {220, 36, 1380, 64});
    expectRect(tree, "mode-segment-frame", {1167, 57, 193, 22});
    expectRect(tree, "mini-and-agenda", {220, 100, 248, 860});
    expectRect(tree, "calendar-status", {484, 920, 810, 24});
    expectRect(tree, "timeline-scroll", {484, 252, 810, 640});
    const auto timeline = find(tree, "timeline-scroll");
    model.timelineAppeared(810, 640);
    if (std::abs(take(timeline.snapshot()).scroll_offset - 8 * model.hourHeight.get()) > 0.01)
        throw std::runtime_error("Timeline did not start at 08:00: offset=" +
                                 std::to_string(take(timeline.snapshot()).scroll_offset) +
                                 ", hour height=" + std::to_string(model.hourHeight.get()));
    if (!model.backgroundTile || model.backgroundTile->width() != 256 || model.backgroundTile->height() != 256)
        throw std::runtime_error("Figma grain asset did not load");
    model.presentation = std::make_unique<CalendarPresentation>(iiCalendarIntegration::Date(2026, 10, 23), "UTC");
    model.selectDate("2026-10-23");
    model.openCalendarModal();
    if (!model.calendarModalOpen.get()) throw std::runtime_error("Calendar add action did not open the dialog");
    model.calendarEdited("Work"); model.createCalendar();
    model.openEventModal(); model.eventTitleEdited("Planning");
    model.eventStartEdited("2026-10-23T10:00:00Z");
    model.eventEndEdited("2026-10-23T11:00:00Z");
    model.eventTagsEdited("planning, personal");
    model.eventAlertChosen(3);
    model.eventLocationEdited("https://example.com/meeting");
    model.createEvent();
    const auto postCreationFailures = take(scope->binding_failures());
    if (!postCreationFailures.empty()) throw std::runtime_error("Calendar update failed: " + postCreationFailures.front().failure.error.message);
    const auto status = take(find(tree, "calendar-status").snapshot());
    if (status.bounds.width != 810) throw std::runtime_error("Calendar status must span the design canvas");
    const auto planningId = model.selectedEventId.get();
    const auto pastFixture = model.workspace->createEvent(model.calendars.get().front().id, "Past fixture",
                                                            "2026-10-22T10:00:00Z", "2026-10-22T11:00:00Z");
    model.refreshCalendar();
    const auto pastTextAlpha = [&] {
        const auto drawing = take(tree->drawing_snapshot({1600, 960}));
        for (const auto& text : drawing.texts) if (text.text == "Past fixture") return text.color.alpha;
        for (const auto& layer : drawing.overlays)
            for (const auto& text : layer.texts) if (text.text == "Past fixture") return text.color.alpha;
        throw std::runtime_error("Past timeline fixture was not rendered");
    };
    const auto normalPastAlpha = pastTextAlpha();
    const auto pastTextSize = [&] {
        const auto drawing = take(tree->drawing_snapshot({1600, 960}));
        for (const auto& text : drawing.texts) if (text.text == "Past fixture") return text.font_size;
        for (const auto& layer : drawing.overlays)
            for (const auto& text : layer.texts) if (text.text == "Past fixture") return text.font_size;
        throw std::runtime_error("Past timeline text was not rendered");
    };
    const auto normalTextSize = pastTextSize();
    auto sizePreferences = model.viewPreferences.get(); sizePreferences.eventTextSize = 2;
    if (!model.applyViewPreferences(sizePreferences) || !(pastTextSize() > normalTextSize))
        throw std::runtime_error("The larger text option did not change the timeline label size");
    sizePreferences.eventTextSize = 1;
    if (!model.applyViewPreferences(sizePreferences) || std::abs(pastTextSize() - normalTextSize) > 0.001)
        throw std::runtime_error("Restoring the text option did not restore the timeline label size");
    auto visualPreferences = model.viewPreferences.get(); visualPreferences.dimPastDays = true;
    if (!model.applyViewPreferences(visualPreferences)) throw std::runtime_error("Could not dim past items");
    if (!(pastTextAlpha() < normalPastAlpha)) throw std::runtime_error("The past item did not use the subdued LVUI text color");
    visualPreferences.dimPastDays = false;
    if (!model.applyViewPreferences(visualPreferences) || std::abs(pastTextAlpha() - normalPastAlpha) > 0.001)
        throw std::runtime_error("Disabling past-item dimming did not restore the normal color");
    CalendarEventDraft movedFixture; movedFixture.calendarId = pastFixture.calendarId; movedFixture.title = pastFixture.title;
    movedFixture.start = "2040-10-22T10:00:00Z"; movedFixture.end = "2040-10-22T11:00:00Z";
    model.workspace->updateEvent(pastFixture.id, movedFixture); model.refreshCalendar();
    const auto multiFixture = model.workspace->createEvent(model.calendars.get().front().id, "Overnight fixture",
                                                             "2026-10-22T23:00:00Z", "2026-10-23T02:00:00Z");
    visualPreferences.multiDayInAllDayArea = true;
    if (!model.applyViewPreferences(visualPreferences)) throw std::runtime_error("Could not show multi-day items in the all-day area");
    (void)take(tree->drawing_snapshot({1600, 960}));
    const auto widgetsWithMultiDay = take(tree->snapshots());
    const auto multiDayWidget = std::ranges::find_if(widgetsWithMultiDay, [](const auto& item) {
        return item.visible && item.id.ends_with("/all-day-event") &&
               item.accessibility_name.find("Overnight fixture") != std::string::npos &&
               item.accessibility_name.find("23:00") != std::string::npos;
    });
    if (multiDayWidget == widgetsWithMultiDay.end())
        throw std::runtime_error("The all-day area did not render the timed multi-day item and its time");
    const auto dayWidth = model.timeline.get().front().width;
    good(tree->input({.kind=ii::gui::WidgetInputKind::pointer_down,.x=multiDayWidget->bounds.x+8,.y=multiDayWidget->bounds.y+8,.buttons=1}));
    good(tree->input({.kind=ii::gui::WidgetInputKind::pointer_move,.x=multiDayWidget->bounds.x+8+dayWidth,.y=multiDayWidget->bounds.y+8,.buttons=1}));
    if (!model.dragPreview.get().visible || !model.dragPreview.get().valid || !model.dragPreview.get().allDay)
        throw std::runtime_error("The multi-day item did not offer a valid horizontal preview");
    good(tree->input({.kind=ii::gui::WidgetInputKind::pointer_up,.x=multiDayWidget->bounds.x+8+dayWidth,.y=multiDayWidget->bounds.y+8}));
    const auto movedMulti = model.workspace->event(multiFixture.id);
    if (!movedMulti || movedMulti->range()->start != iiCalendarIntegration::Instant::parse("2026-10-23T23:00:00Z") ||
        movedMulti->range()->end != iiCalendarIntegration::Instant::parse("2026-10-24T02:00:00Z"))
        throw std::runtime_error("The rendered multi-day item did not retain its timed schedule when dragged");
    visualPreferences.multiDayInAllDayArea = false;
    if (!model.applyViewPreferences(visualPreferences)) throw std::runtime_error("Could not restore multi-day display");
    movedFixture.title = multiFixture.title; movedFixture.start = "2040-10-22T23:00:00Z"; movedFixture.end = "2040-10-23T02:00:00Z";
    model.workspace->updateEvent(multiFixture.id, movedFixture); model.refreshCalendar(); model.selectEvent(planningId);
    good(find(tree, "mode-day").activate());
    if (!model.showDay.get() || model.timeline.get().size() != 1)
        throw std::runtime_error("Day mode did not update the view model");
    model.checkClock(iiCalendarIntegration::Instant::parse("2026-10-23T09:49:00Z"));
    model.checkClock(iiCalendarIntegration::Instant::parse("2026-10-23T09:50:00Z"));
    if (model.workspaceMessage.get() != "Reminder · Planning" || !model.showNow.get())
        throw std::runtime_error("Current-time and reminder state did not update");
    (void)find(tree, "open-event-link");
    for (int index = 0; index < 5; ++index) {
        CalendarEventDraft draft;
        draft.calendarId = model.calendars.get().front().id;
        draft.title = "All day " + std::to_string(index);
        draft.start = "2026-10-23"; draft.end = "2026-10-24";
        draft.zone = model.zoneName.get(); draft.allDay = true;
        model.workspace->createEvent(draft);
    }
    model.refreshCalendar();
    auto allDay = find(tree, "all-day-scroll");
    const auto allDayBounds = take(allDay.snapshot());
    if (allDayBounds.content_height <= allDayBounds.bounds.height)
        throw std::runtime_error("Multiple all-day events did not produce a scrollable area");
    good(allDay.set_scroll_offset(allDayBounds.content_height));
    if (take(allDay.snapshot()).scroll_offset <= 0) throw std::runtime_error("All-day events could not scroll");
    good(find(tree, "timeline-event").activate());
    if (model.selectedTitle.get() != "Planning") throw std::runtime_error("Event selection did not update the inspector");
    good(find(tree, "event-more").activate());
    const auto actions = find(tree, "event-actions");
    if (!take(actions.snapshot()).opened) throw std::runtime_error("Event actions did not open the inspector menu");
    good(actions.close_popup());
    good(find(tree, "edit-event").activate());
    if (!model.eventModalOpen.get() || model.eventEditingId.get().empty())
        throw std::runtime_error("Edit action did not open the selected event");
    model.cancelEvent();
    good(find(tree, "mode-week").activate());
    (void)take(tree->drawing_snapshot({1600, 960}));
    const auto movingId = model.selectedEventId.get();
    const auto beforeMove = model.workspace->event(movingId).value();
    const auto movingBounds = take(find(tree, "timeline-event").snapshot()).bounds;
    good(tree->input({.kind = ii::gui::WidgetInputKind::pointer_down, .x = movingBounds.x + 8, .y = movingBounds.y + 8, .buttons = 1}));
    good(tree->input({.kind = ii::gui::WidgetInputKind::pointer_move, .x = movingBounds.x + 8, .y = movingBounds.y + 24, .buttons = 1}));
    const auto preview = take(find(tree, "drag-preview-outline").snapshot());
    const auto previewText = take(find(tree, "drag-preview-text").snapshot());
    const auto hasOutline = [](const auto& scene, bool valid) {
        return std::ranges::any_of(scene.layers, [&](const auto& layer) {
            return std::ranges::any_of(layer.panels, [&](const auto& panel) {
                return panel.stroke_width >= 2 && (valid ? panel.top.green > panel.top.red : panel.top.red > panel.top.green);
            });
        });
    };
    if (!preview.visible || previewText.text.find("10:15") == std::string::npos ||
        std::abs(preview.bounds.y - movingBounds.y - 16) > 1 ||
        !hasOutline(take(find(tree, "drag-preview-outline").snapshot_scene()), true) ||
        model.workspace->event(movingId)->range() != beforeMove.range())
        throw std::runtime_error("The in-progress drag did not show the snapped target without writing");
    good(tree->input({.kind = ii::gui::WidgetInputKind::pointer_up, .x = movingBounds.x + 8, .y = movingBounds.y + 24}));
    const auto afterMove = model.workspace->event(movingId).value();
    if (afterMove.range()->start != beforeMove.range()->start + iiCalendarIntegration::Duration(15 * 60) ||
        afterMove.alarms != beforeMove.alarms || afterMove.participants != beforeMove.participants || model.dragPreview.get().visible)
        throw std::runtime_error("Generated week-view pointer drag did not move the event safely");
    (void)take(tree->drawing_snapshot({1600, 960}));
    const auto movedBounds = take(find(tree, "timeline-event").snapshot()).bounds;
    good(tree->input({.kind = ii::gui::WidgetInputKind::pointer_down, .x = movedBounds.x + 8, .y = movedBounds.y + 8, .buttons = 1}));
    good(tree->input({.kind = ii::gui::WidgetInputKind::pointer_move, .x = movedBounds.x - 1000, .y = movedBounds.y + 8, .buttons = 1}));
    if (!model.dragPreview.get().visible || model.dragPreview.get().valid ||
        model.dragPreview.get().message.find("displayed week") == std::string::npos ||
        !take(find(tree, "drag-preview-outline").snapshot()).visible ||
        !hasOutline(take(find(tree, "drag-preview-outline").snapshot_scene()), false))
        throw std::runtime_error("An invalid drop did not show its reason and edge outline during the drag");
    good(tree->input({.kind = ii::gui::WidgetInputKind::pointer_up, .x = movedBounds.x - 1000, .y = movedBounds.y + 8}));
    if (model.dragPreview.get().visible || model.workspace->event(movingId)->range() != afterMove.range())
        throw std::runtime_error("Dropping outside the displayed week changed the event");
    // Route an all-day gesture through the generated native listener as well.
    const auto allDayViewport = take(find(tree, "all-day-scroll").snapshot()).bounds;
    std::optional<ii::gui::WidgetSnapshot> dayChip;
    for (const auto& item : take(tree->snapshots())) {
        if (item.visible && item.id.ends_with("/all-day-event") && item.bounds.y >= allDayViewport.y &&
            item.bounds.y + 12 < allDayViewport.y + allDayViewport.height) { dayChip = item; break; }
    }
    if (!dayChip) throw std::runtime_error("No visible all-day event was available for dragging");
    const auto allBefore = model.workspace->allEvents();
    const auto movingAll = std::find_if(allBefore.begin(), allBefore.end(), [&](const auto& event) { return event.title == dayChip->accessibility_name; });
    if (movingAll == allBefore.end()) throw std::runtime_error("All-day event identity was not exposed");
    const auto oldAllDay = std::get<iiCalendarIntegration::AllDaySchedule>(movingAll->schedule);
    const auto width = model.timeline.get().front().width;
    good(tree->input({.kind = ii::gui::WidgetInputKind::pointer_down, .x = dayChip->bounds.x + 8, .y = dayChip->bounds.y + 8, .buttons = 1}));
    good(tree->input({.kind = ii::gui::WidgetInputKind::pointer_move, .x = dayChip->bounds.x + 8 + width, .y = dayChip->bounds.y + 8, .buttons = 1}));
    if (!model.dragPreview.get().visible || !model.dragPreview.get().valid || !model.dragPreview.get().allDay ||
        !take(find(tree, "all-day-preview-outline").snapshot()).visible ||
        model.dragPreview.get().message.find("All-day") == std::string::npos)
        throw std::runtime_error("An all-day move did not show its target in the all-day area");
    good(tree->input({.kind = ii::gui::WidgetInputKind::pointer_up, .x = dayChip->bounds.x + 8 + width, .y = dayChip->bounds.y + 8}));
    const auto newAllDay = std::get<iiCalendarIntegration::AllDaySchedule>(model.workspace->event(movingAll->id)->schedule);
    if (newAllDay.start != oldAllDay.start.addDays(1) || newAllDay.end != oldAllDay.end.addDays(1))
        throw std::runtime_error("Generated all-day gesture did not move the date span: " + oldAllDay.start.toString() + " -> " +
            newAllDay.start.toString() + "; expected=" + movingAll->id + "/" + movingAll->title + "; selected=" + model.selectedEventId.get() +
            "; status=" + model.workspaceMessage.get() + "; chip=" +
            std::to_string(dayChip->bounds.x) + "," + std::to_string(dayChip->bounds.y) + "; viewport=" +
            std::to_string(allDayViewport.x) + "," + std::to_string(allDayViewport.y) + "," + std::to_string(allDayViewport.height));
    good(find(tree, "mode-month").activate());
    expectRect(tree, "month-days", {484, 188, 810, 696});
    (void)find(tree, "month-event");
    good(find(tree, "month-more").activate());
    if (!model.showDay.get())
        throw std::runtime_error("Month overflow did not open the day");
    good(find(tree, "calendar-check").activate());
    if (!model.agenda.get().empty() || model.hasSelectedEvent.get())
        throw std::runtime_error("Calendar visibility did not update the displayed events");
    good(find(tree, "mode-month").activate());
    if (!model.showMonth.get() || model.monthWeeks.get().size() != 6)
        throw std::runtime_error("Month view did not show its six-week grid");
    expectRect(tree, "month-days", {484, 188, 810, 696});
    good(find(tree, "mode-year").activate());
    if (!model.showYear.get() || model.yearRows.get().size() != 4)
        throw std::runtime_error("Year view did not show four rows of months");
    expectRect(tree, "year-months", {484, 164, 810, 736});
    // A laid-out widget tree is insufficient: the native host validates the
    // composed drawing before presenting it, including every visible overlay.
    auto yearFrame = take(tree->drawing_snapshot({1600, 960}));
    yearFrame.background.alpha = 1.0f;
    if (!ii::gui::valid_canvas(yearFrame))
        throw std::runtime_error("Year view produced an invalid native canvas; overlays=" +
                                 std::to_string(yearFrame.overlays.size()));
    const auto yearAccessible = take(tree->accessibility_snapshots());
    const auto yearModeSnapshot = take(find(tree, "mode-year").snapshot());
    const auto dateControls = std::ranges::count_if(yearAccessible, [](const auto& item) {
        return item.visible && item.id.ends_with("/year-date");
    });
    if (!yearModeSnapshot.visible || (yearModeSnapshot.accessibility_name != "Year" && yearModeSnapshot.text != "Year") || dateControls == 0)
        throw std::runtime_error("The year view lost its accessible mode or date controls; snapshots=" +
            std::to_string(yearAccessible.size()) + ", dates=" + std::to_string(dateControls) +
            ", mode=" + yearModeSnapshot.text + "/" + yearModeSnapshot.accessibility_name);
    good(find(tree, "year-month").activate());
    if (!model.showMonth.get()) throw std::runtime_error("Year month did not open its month grid");
    const std::string longTitle = "Quarterly strategy and planning with product, design, operations and the whole team";
    const auto longEvent = model.workspace->createEvent(model.calendars.get().front().id, longTitle,
        "2026-10-23T10:00:00Z", "2026-10-23T11:00:00Z");
    model.toggleCalendar(model.calendars.get().front().id);
    model.selectDate("2026-10-23"); model.selectEvent(longEvent.id);
    const auto fullTitle = find(tree, "selected-title").text_content({0, longTitle.size()});
    if (!fullTitle || fullTitle->text != longTitle) throw std::runtime_error("The inspector did not expose the complete event title");
    // Exercise a candidate through the generated weekly grid and real pointer routing.
    model.weekMode(); model.selectDate("2032-04-05");
    model.workspace->createEvent(model.calendars.get().front().id, "Busy in finder",
        "2032-04-05T09:00:00Z", "2032-04-05T12:00:00Z");
    CalendarEventDraft optional; optional.calendarId = model.calendars.get().front().id; optional.title = "Optional in finder";
    optional.start = "2032-04-05T12:00:00Z"; optional.end = "2032-04-05T12:30:00Z"; optional.busy = false;
    model.workspace->createEvent(optional);
    model.refreshCalendar();
    good(find(tree, "find-free-time").activate());
    (void)take(tree->drawing_snapshot({1600, 960}));
    const auto timelineBounds = take(find(tree, "timeline-scroll").snapshot()).bounds;
    std::optional<ii::gui::WidgetSnapshot> candidate;
    std::optional<ii::gui::WidgetSnapshot> busyInFinder;
    std::optional<ii::gui::WidgetSnapshot> optionalInFinder;
    for (const auto& item : take(tree->snapshots())) {
        if (item.visible && item.id.ends_with("/timeline-event") && item.accessibility_name == "Busy in finder")
            busyInFinder = item;
        if (item.visible && item.id.ends_with("/timeline-event") && item.accessibility_name == "Optional in finder")
            optionalInFinder = item;
        if (item.visible && item.id.ends_with("/free-slot") && item.accessibility_name == "2032-04-05 · 12:00–13:30" &&
            item.bounds.y >= timelineBounds.y && item.bounds.y + 10 < timelineBounds.y + timelineBounds.height) {
            candidate = item;
        }
    }
    if (!busyInFinder) throw std::runtime_error("The busy event was missing while finding time");
    good(tree->input({.kind=ii::gui::WidgetInputKind::pointer_down,.x=busyInFinder->bounds.x+8,.y=busyInFinder->bounds.y+8,.buttons=1}));
    good(tree->input({.kind=ii::gui::WidgetInputKind::pointer_up,.x=busyInFinder->bounds.x+8,.y=busyInFinder->bounds.y+8}));
    if (model.selectedTitle.get() != "Busy in finder") throw std::runtime_error("Free-time highlighting blocked a busy event");
    if (!optionalInFinder) throw std::runtime_error("The optional event disappeared while finding time");
    good(tree->input({.kind=ii::gui::WidgetInputKind::pointer_down,.x=optionalInFinder->bounds.x+8,.y=optionalInFinder->bounds.y+8,.buttons=1}));
    good(tree->input({.kind=ii::gui::WidgetInputKind::pointer_up,.x=optionalInFinder->bounds.x+8,.y=optionalInFinder->bounds.y+8}));
    if (model.selectedTitle.get() != "Optional in finder") throw std::runtime_error("A free-time candidate blocked an optional event");
    if (!candidate) throw std::runtime_error("A visible 90-minute candidate was not drawn in the week grid");
    good(tree->input({.kind=ii::gui::WidgetInputKind::pointer_down,.x=candidate->bounds.x+8,.y=candidate->bounds.y+8,.buttons=1}));
    good(tree->input({.kind=ii::gui::WidgetInputKind::pointer_up,.x=candidate->bounds.x+8,.y=candidate->bounds.y+8}));
    if (!model.eventModalOpen.get() || model.eventCalendar.get() != "Work" ||
        model.eventStart.get().substr(11) != "12:00" || model.eventEnd.get().substr(11) != "13:30")
        throw std::runtime_error("Clicking a free slot failed: modal=" + std::to_string(model.eventModalOpen.get()) +
            " calendar=" + model.eventCalendar.get() + " start=" + model.eventStart.get() + " end=" + model.eventEnd.get() +
            " finder=" + model.freeTimeMessage.get());
    model.cancelEvent(); model.toggleFreeTime();
    CalendarEventDraft repeating; repeating.calendarId = model.calendars.get().front().id; repeating.title = "Weekly check-in";
    repeating.start = "2032-04-05T14:00:00Z"; repeating.end = "2032-04-05T15:00:00Z";
    repeating.zone = "UTC"; repeating.repeat = iiCalendarIntegration::Frequency::Weekly;
    const auto series = model.workspace->createEvent(repeating); model.refreshCalendar();
    (void)take(tree->drawing_snapshot({1600, 960}));
    std::optional<ii::gui::WidgetSnapshot> weekly;
    for (const auto& item : take(tree->snapshots()))
        if (item.visible && item.id.ends_with("/timeline-event") && item.accessibility_name == "Weekly check-in") weekly = item;
    if (!weekly) throw std::runtime_error("The recurring event was not visible for dragging");
    const auto dragWeekly = [&] {
        good(tree->input({.kind=ii::gui::WidgetInputKind::pointer_down,.x=weekly->bounds.x+8,.y=weekly->bounds.y+8,.buttons=1}));
        good(tree->input({.kind=ii::gui::WidgetInputKind::pointer_move,.x=weekly->bounds.x+8,.y=weekly->bounds.y+24,.buttons=1}));
        if (!model.dragPreview.get().valid || model.dragPreview.get().message.find("This event only") == std::string::npos)
            throw std::runtime_error("Recurring drag preview did not show its scope");
        good(tree->input({.kind=ii::gui::WidgetInputKind::pointer_up,.x=weekly->bounds.x+8,.y=weekly->bounds.y+24}));
    };
    dragWeekly();
    if (!model.moveConfirmOpen.get() || !take(find(tree,"move-confirm-modal").snapshot()).opened ||
        model.workspace->event(series.id)->recurrence.excluded.size() != 0)
        throw std::runtime_error("Recurring move was not confirmed before changing the series");
    const auto moveDetails = find(tree,"move-confirm-detail").text_content({0,model.moveConfirmDetail.get().size()});
    if (!moveDetails || moveDetails->text.find("This event only") == std::string::npos ||
        moveDetails->text.find("14:15") == std::string::npos)
        throw std::runtime_error("Move confirmation omitted the target or occurrence scope");
    good(find(tree,"cancel-timeline-move").activate());
    if (model.moveConfirmOpen.get() || model.workspace->event(series.id)->recurrence.excluded.size() != 0)
        throw std::runtime_error("Cancelling a recurring move changed the series");
    dragWeekly(); good(find(tree,"confirm-timeline-move").activate());
    if (model.moveConfirmOpen.get() || model.workspace->event(series.id)->recurrence.excluded.size() != 1)
        throw std::runtime_error("Confirming a recurring move did not detach only its occurrence");
    model.selectDate("2026-10-23"); model.monthMode();
    model.openExternalWorkspace({"example.daymark", "owner", "device"});
    const auto session = model.externalSession;
    const auto window = iiCalendarIntegration::TimeRange{iiCalendarIntegration::Instant::parse("2026-10-01T00:00:00Z"),
                                                          iiCalendarIntegration::Instant::parse("2026-12-01T00:00:00Z")};
    const auto first = session->connect({"first", "fixture", "First"}, std::make_shared<SidebarFixture>(), window);
    const auto second = session->connect({"second", "fixture", "Second"}, std::make_shared<SidebarFixture>(), window);
    model.publishExternal(session, first.id, session->calendars(first.id));
    model.publishExternal(session, second.id, session->calendars(second.id));
    iiCalendarIntegration::RemoteTask task;
    task.id = "external-task-fixture"; task.accountId = first.id; task.listId = "task-list-fixture"; task.title = "Visible undated task"; task.listTitle = "Tasks";
    model.publishExternalTasks(session, first.id, {task});
    if (take(find(tree, "connected-task-title").snapshot()).text != "Visible undated task" ||
        take(find(tree, "connected-task-detail").snapshot()).text.find("No date") == std::string::npos)
        throw std::runtime_error("The connected task section did not render an undated task");
    good(find(tree, "agenda-scroll").set_scroll_offset(10000));
    activate(tree, "connected-task-hide");
    if (!model.connectedTasks.get().empty() || !model.workspace->isConnectedTaskHidden(first.id, task.listId, task.id))
        throw std::runtime_error("Hiding a connected task changed its provider or left it visible");
    auto showHiddenTasks = model.viewPreferences.get(); showHiddenTasks.showHiddenItems = true;
    if (!model.applyViewPreferences(showHiddenTasks) || model.connectedTasks.get().size() != 1 ||
        model.connectedTasks.get()[0].title.find("[Hidden]") == std::string::npos)
        throw std::runtime_error("The connected task was not revealed as hidden");
    good(find(tree, "agenda-scroll").set_scroll_offset(10000));
    activate(tree, "connected-task-hide");
    if (model.workspace->isConnectedTaskHidden(first.id, task.listId, task.id))
        throw std::runtime_error("The connected task did not restore its visible state");
    showHiddenTasks.showHiddenItems = false;
    if (!model.applyViewPreferences(showHiddenTasks)) throw std::runtime_error("Could not restore hidden task preference");
    auto groupedPreferences = model.viewPreferences.get(); groupedPreferences.organizeTasksByList = true;
    if (!model.applyViewPreferences(groupedPreferences)) throw std::runtime_error("Could not group tasks");
    (void)take(tree->drawing_snapshot({1600, 960}));
    if (!take(find(tree, "tasks-by-list").snapshot()).visible || !take(find(tree, "task-list-heading").snapshot()).visible ||
        take(find(tree, "connected-task-title").snapshot()).text != task.title)
        throw std::runtime_error("Grouped task rows or their list headings were not rendered");
    groupedPreferences.organizeTasksByList = false;
    if (!model.applyViewPreferences(groupedPreferences)) throw std::runtime_error("Could not restore ungrouped tasks");
    const auto sidebarWidgets = take(tree->snapshots());
    const auto countVisible = [&](std::string_view name) {
        return std::count_if(sidebarWidgets.begin(), sidebarWidgets.end(), [&](const auto& item) {
            return item.visible && (item.id == name || item.id.ends_with("/" + std::string(name)));
        });
    };
    if (countVisible("calendar-account") != 3 || countVisible("calendar-check") != 3)
        throw std::runtime_error("The sidebar did not render each account and its calendar");
    if (countVisible("calendar-read-only") != 2)
        throw std::runtime_error("Read-only indicators were not visible for both connected calendars");
    auto completedTask = task; completedTask.id = "completed-task-fixture"; completedTask.completed = true;
    model.publishExternalTasks(session, first.id, {task, completedTask});
    auto preferences = model.viewPreferences.get();
    preferences.showWeekNumbers = true; preferences.showCompletedTasks = false;
    preferences.dayStartHour = 9; preferences.dayEndHour = 17;
    if (!model.applyViewPreferences(preferences)) throw std::runtime_error("Could not apply view preferences");
    if (model.connectedTasks.get().size() != 1 || model.connectedTasks.get()[0].title != task.title)
        throw std::runtime_error("Completed connected tasks ignored the display preference");
    (void)take(tree->drawing_snapshot({1600, 960}));
    if (!take(find(tree, "month-week-number").snapshot()).visible || model.mainMonthWeeks.get().size() != 6)
        throw std::runtime_error("The month view did not draw ISO week numbers");
    model.dayMode();
    (void)take(tree->drawing_snapshot({1600, 960}));
    const auto working = take(find(tree, "workday-highlight").snapshot());
    if (std::abs(working.bounds.height - 8 * model.hourHeight.get()) > 0.01)
        throw std::runtime_error("The working-hours band did not match the selected hours");
    if (take(find(tree, "timeline-scroll").snapshot()).scroll_offset != 9 * model.hourHeight.get())
        throw std::runtime_error("The timeline did not open at the configured day start");
    preferences.visibleHours = 12;
    if (!model.applyViewPreferences(preferences)) throw std::runtime_error("Could not change visible hours");
    (void)take(tree->drawing_snapshot({1600, 960}));
    const auto scaledHours = model.hourHeight.get();
    if (std::abs(scaledHours * 12 - model.timelineViewportHeight()) > 0.01 ||
        std::abs(take(find(tree, "workday-highlight").snapshot()).bounds.height - 8 * scaledHours) > 0.01)
        throw std::runtime_error("Visible hours did not scale the timeline and working-hours band together");
    const auto priorTopHour = take(find(tree, "timeline-scroll").snapshot()).scroll_offset / scaledHours;
    model.resizeWorkspace(1600, 800);
    (void)take(tree->drawing_snapshot({1600, 800}));
    const auto resizedTimeline = take(find(tree, "timeline-scroll").snapshot());
    if (std::abs(model.hourHeight.get() * 12 - model.timelineViewportHeight()) > 0.01 ||
        std::abs(model.hourHeight.get() - scaledHours) < 0.01 ||
        std::abs(resizedTimeline.bounds.height - model.timelineViewportHeight()) > 1 ||
        std::abs(resizedTimeline.content_height - model.dayHeight.get()) > 1 ||
        std::abs(resizedTimeline.scroll_offset / model.hourHeight.get() - priorTopHour) > 0.01)
        throw std::runtime_error("Visible hours were not retained when the window height changed");
    auto invalid = preferences; invalid.dayStartHour = 17;
    if (model.applyViewPreferences(invalid) || model.viewPreferences.get() != preferences || model.workspace->viewPreferences() != preferences)
        throw std::runtime_error("An invalid day range changed the saved or displayed settings");
    for (const auto& item : take(tree->snapshots())) {
        if (item.id.find("weather") != std::string::npos)
            throw std::runtime_error("Calendar still exposes a removed weather control");
    }
    model.monthMode();
    (void)take(tree->drawing_snapshot({1600, 800}));
    for (const auto& item : take(tree->snapshots())) {
        if (item.id.find("weather") != std::string::npos)
            throw std::runtime_error("Month view still exposes a removed weather control");
    }
    if (!take(scope->binding_failures()).empty()) throw std::runtime_error("Calendar view reported a binding failure");
    good(host.clear_content()); scope.reset(); tree->close();
    {
        auto copyTree = std::make_shared<WidgetState>([](ii::runtime::Task task) { task(); }, View::appearance());
        auto copyHost = take(copyTree->content_host({}, "copy-host", {1600, 960}));
        std::shared_ptr<View::Scope> copyScope;
        good(copyHost.set_content([&](auto& builder) { return View::build(builder, {}, {}, &copyScope); }));
        auto& copyModel = copyScope->backend_0;
        // Match the native host's widget lookup so the inspector menu can open.
        copyModel.setWidgetLookup([weak = std::weak_ptr{copyTree}](std::string_view id) -> ii::core::Result<ii::gui::Widget> {
            const auto owner = weak.lock();
            if (!owner) return ii::core::fail(ii::core::ErrorCode::closed, "Test host closed");
            try { return find(owner, std::string(id)); }
            catch (const std::exception& reason) { return ii::core::fail(ii::core::ErrorCode::not_found, reason.what()); }
        });
        copyModel.edited("owner"); copyModel.continueLocal();
        copyModel.calendarEdited("Work"); copyModel.createCalendar();
        const auto calendarId = copyModel.calendars.get().front().id;
        const auto first = copyModel.workspace->createEvent(calendarId, "Same event", "2026-10-23T10:00:00Z", "2026-10-23T11:00:00Z");
        const auto second = copyModel.workspace->createEvent(calendarId, "Same event", "2026-10-23T10:00:00Z", "2026-10-23T11:00:00Z");
        copyModel.presentation = std::make_unique<CalendarPresentation>(iiCalendarIntegration::Date(2026, 10, 23), "UTC");
        auto copyPreferences = copyModel.viewPreferences.get(); copyPreferences.combineIdenticalEvents = true;
        if (!copyModel.applyViewPreferences(copyPreferences)) throw std::runtime_error("Could not enable event combining");
        copyModel.dayMode();
        copyModel.selectEvent(first.id);
        const auto copies = copyModel.selectedEventCopies.get();
        if (!copyModel.hasSelectedEventCopies.get() || copies.size() != 2 || copies[0].label == copies[1].label)
            throw std::runtime_error("Combined copies did not expose distinct source identities");
        bool activated = false;
        for (const auto& item : take(copyTree->snapshots())) {
            if (item.visible && item.id.ends_with("/event-copy") && item.accessibility_name == copies[1].label) {
                good(take(copyTree->find(item.id)).activate()); activated = true; break;
            }
        }
        if (!activated || copyModel.selectedEventId.get() != copies[1].id)
            throw std::runtime_error("The rendered copy selector did not select the requested source");
        const auto days = copyModel.timeline.get();
        const auto segment = std::ranges::find_if(days.front().lanes.front().segments, [](const auto& item) { return !item.gap; });
        if (segment == days.front().lanes.front().segments.end() || !segment->combined)
            throw std::runtime_error("The combined source was not represented in the timeline");
        const auto drag = copyModel.eventDragAction(segment->eventId, segment->occurrenceStart, days.front().lanes.front().id);
        const auto accepted = take(drag({.kind=ii::gui::WidgetInputKind::pointer_down, .buttons=1, .local_position=ii::gui::WidgetPoint{4, 4}}));
        if (accepted || copyModel.dragPreview.get().visible) throw std::runtime_error("A combined item accepted an ambiguous drag");
        const auto editedId = copyModel.selectedEventId.get();
        copyModel.editSelectedEvent(); copyModel.eventTitleEdited("Only this copy"); copyModel.createEvent();
        const auto untouchedId = editedId == first.id ? second.id : first.id;
        if (copyModel.workspace->event(editedId)->title != "Only this copy" || copyModel.workspace->event(untouchedId)->title != "Same event")
            throw std::runtime_error("Editing a selected copy changed another source");
        copyModel.selectEvent(editedId);
        activate(copyTree, "event-more");
        activate(copyTree, "toggle-hidden-item");
        if (!copyModel.workspace->isEventHidden(editedId, "") || copyModel.hasSelectedEvent.get() ||
            copyModel.workspace->event(editedId)->title != "Only this copy" || copyModel.workspace->isEventHidden(untouchedId, ""))
            throw std::runtime_error("Hiding one event changed the source or another copy");
        auto revealed = copyModel.viewPreferences.get(); revealed.showHiddenItems = true;
        if (!copyModel.applyViewPreferences(revealed)) throw std::runtime_error("Could not reveal hidden items");
        copyModel.selectEvent(editedId);
        if (!copyModel.selectedHidden.get() || !take(find(copyTree, "selected-hidden-note").snapshot()).visible)
            throw std::runtime_error("The revealed event was not identified as hidden");
        activate(copyTree, "event-more");
        activate(copyTree, "toggle-hidden-item");
        if (copyModel.workspace->isEventHidden(editedId, "") || copyModel.selectedHidden.get())
            throw std::runtime_error("Unhiding did not restore the selected event");
        revealed.showHiddenItems = false;
        if (!copyModel.applyViewPreferences(revealed)) throw std::runtime_error("Could not restore the hidden-items choice");
        copyModel.selectEvent(editedId);
        activate(copyTree, "edit-event-badge");
        copyModel.eventBadgeEdited("👩‍💻");
        activate(copyTree, "save-event-badge");
        if (copyModel.workspace->eventBadge(editedId, "") != "👩‍💻" || copyModel.workspace->event(editedId)->title != "Only this copy" ||
            std::ranges::none_of(copyModel.agenda.get(), [&](const auto& item) { return item.id == editedId && item.displayTitle.starts_with("👩‍💻 "); }))
            throw std::runtime_error("The event badge was not saved independently and shown in the agenda");
        auto noBadge = copyModel.viewPreferences.get(); noBadge.showEmojiBadges = false;
        if (!copyModel.applyViewPreferences(noBadge) || copyModel.selectedBadgeVisible.get() || copyModel.workspace->eventBadge(editedId, "") != "👩‍💻" ||
            std::ranges::none_of(copyModel.agenda.get(), [&](const auto& item) { return item.id == editedId && item.badge.empty(); }))
            throw std::runtime_error("Hiding badge display changed the saved badge");
        noBadge.showEmojiBadges = true;
        if (!copyModel.applyViewPreferences(noBadge)) throw std::runtime_error("Could not restore badge display");
        activate(copyTree, "edit-event-badge"); copyModel.eventBadgeEdited(""); activate(copyTree, "save-event-badge");
        if (!copyModel.workspace->eventBadge(editedId, "").empty()) throw std::runtime_error("The badge could not be cleared");
        activate(copyTree, "edit-event-badge"); copyModel.eventBadgeEdited("🚀"); copyModel.selectEvent(untouchedId);
        if (copyModel.eventBadgeEditorOpen.get() || !copyModel.workspace->eventBadge(editedId, "").empty() ||
            !copyModel.workspace->eventBadge(untouchedId, "").empty())
            throw std::runtime_error("Changing selection applied an unsaved badge to another event");
        copyModel.selectEvent(editedId);
        std::vector<CalendarMapCompletion> mapCompletions;
        std::vector<CalendarMapRequest> mapRequests;
        int cancelledMaps = 0;
        copyModel.setLocationMapRequest([&](CalendarMapRequest request, CalendarMapCompletion complete) {
            mapRequests.push_back(std::move(request)); mapCompletions.push_back(std::move(complete));
            return [&] { ++cancelledMaps; };
        }, true);
        std::string mapAttribution;
        copyModel.setMapAttributionOpener([&](std::string_view url) -> ii::core::Result<void> { mapAttribution = url; return {}; });
        auto maps = copyModel.viewPreferences.get(); maps.showLocationMaps = true;
        if (!copyModel.applyViewPreferences(maps) || !mapRequests.empty())
            throw std::runtime_error("An event without a location started a map request");
        CalendarEventDraft mapDraft; mapDraft.calendarId = calendarId; mapDraft.title = "Map A";
        mapDraft.start = "2026-10-23T13:00:00Z"; mapDraft.end = "2026-10-23T14:00:00Z"; mapDraft.location = "First location";
        const auto mapA = copyModel.workspace->createEvent(mapDraft);
        mapDraft.title = "Map B"; mapDraft.location = "Second location";
        const auto mapB = copyModel.workspace->createEvent(mapDraft);
        copyModel.refreshCalendar(); copyModel.selectEvent(mapA.id);
        (void)take(copyTree->drawing_snapshot({1600, 960}));
        copyModel.selectEvent(mapB.id);
        if (mapRequests.size() != 2 || cancelledMaps != 1 || mapRequests[0].location != "First location" || mapRequests[1].location != "Second location" ||
            mapRequests[0].width == 0 || mapRequests[0].height == 0)
            throw std::runtime_error("Map requests did not follow the selected event location");
        CalendarMapResponse oldMap; oldMap.image = copyModel.backgroundTile; oldMap.resolvedLocation = "Old result";
        oldMap.attributionURL = "https://www.apple.com/legal/internet-services/maps/legal-en.html";
        mapCompletions[0](oldMap);
        if (copyModel.hasLocationMap.get()) throw std::runtime_error("An old map result replaced the selected event");
        auto currentMap = oldMap; currentMap.resolvedLocation = "Second result"; mapCompletions[1](currentMap);
        if (!copyModel.hasLocationMap.get() || copyModel.locationMapResolved.get() != "Second result" ||
            !take(find(copyTree, "event-location-map").snapshot()).visible)
            throw std::runtime_error("The current map or its resolved location was not displayed");
        activate(copyTree, "map-data-sources");
        if (mapAttribution != currentMap.attributionURL) throw std::runtime_error("The map attribution link was lost");
        copyModel.selectEvent(mapA.id);
        if (mapRequests.size() != 3) throw std::runtime_error("Changing location did not request the selected map");
        copyModel.toggleInspectorPanel();
        if (copyModel.showInspectorPanel.get() || cancelledMaps != 2 || copyModel.hasLocationMap.get())
            throw std::runtime_error("Closing the inspector did not cancel its map request");
        copyModel.toggleInspectorPanel();
        if (!copyModel.showInspectorPanel.get() || mapRequests.size() != 4)
            throw std::runtime_error("Reopening the inspector did not request its selected map");
        auto invalidMap = oldMap; invalidMap.attributionURL = "http://unverified.example";
        mapCompletions[3](invalidMap);
        if (copyModel.hasLocationMap.get() || copyModel.locationMapStatus.get().find("unavailable") == std::string::npos)
            throw std::runtime_error("A map without valid attribution was displayed");
        copyModel.retryLocationMap();
        if (mapRequests.size() != 5) throw std::runtime_error("A failed map could not be retried");
        maps.showLocationMaps = false;
        if (!copyModel.applyViewPreferences(maps) || copyModel.hasLocationMap.get() || cancelledMaps != 3)
            throw std::runtime_error("Turning off maps retained the previous map");
        mapCompletions[2](oldMap); mapCompletions[4](oldMap);
        if (copyModel.hasLocationMap.get()) throw std::runtime_error("A late result restored a disabled map");
        copyModel.selectEvent(mapB.id);
        if (mapRequests.size() != 5) throw std::runtime_error("A disabled map started another request");
        copyModel.selectEvent(editedId);
        auto favorites = copyModel.viewPreferences.get();
        favorites.showFavoriteTimeZones = true; favorites.favoriteTimeZones = {"America/New_York", "Asia/Seoul"};
        if (!copyModel.applyViewPreferences(favorites)) throw std::runtime_error("Could not enable favorite time zones");
        copyModel.selectEvent(editedId);
        if (!copyModel.hasSelectedFavoriteTimes.get() || copyModel.selectedFavoriteTimes.get().size() != 2 ||
            copyModel.selectedFavoriteTimes.get()[0].start.find("2026-10-23 06:00") == std::string::npos ||
            !take(find(copyTree, "favorite-event-zone").snapshot()).visible ||
            take(find(copyTree, "favorite-event-start").snapshot()).text.find("2026-10-23 06:00") == std::string::npos)
            throw std::runtime_error("The selected event did not render its favorite-zone times");
        CalendarEventDraft favoriteSeries; favoriteSeries.calendarId = calendarId; favoriteSeries.title = "DST series";
        favoriteSeries.start = "2026-10-31T05:30:00Z"; favoriteSeries.end = "2026-10-31T06:30:00Z";
        favoriteSeries.zone = "UTC"; favoriteSeries.repeat = iiCalendarIntegration::Frequency::Daily;
        const auto dstSeries = copyModel.workspace->createEvent(favoriteSeries);
        copyModel.selectDate("2026-11-01"); copyModel.selectEvent(dstSeries.id, "2026-11-01T05:30:00Z");
        const auto dstTimes = copyModel.selectedFavoriteTimes.get();
        if (dstTimes.size() != 2 || dstTimes[0].start.find("2026-11-01 01:30:00 GMT-4") == std::string::npos ||
            dstTimes[0].end.find("2026-11-01 01:30:00 GMT-5") == std::string::npos)
            throw std::runtime_error("Favorite times did not use the selected occurrence and both DST offsets");
        copyModel.toggleSelectedHidden();
        if (!copyModel.workspace->isEventHidden(dstSeries.id, "2026-11-01T05:30:00Z") ||
            copyModel.workspace->isEventHidden(dstSeries.id, "2026-11-02T05:30:00Z"))
            throw std::runtime_error("Hiding a recurring selection affected the wrong occurrence");
        favorites.showHiddenItems = true;
        if (!copyModel.applyViewPreferences(favorites)) throw std::runtime_error("Could not reveal the hidden occurrence");
        copyModel.selectEvent(dstSeries.id, "2026-11-01T05:30:00Z"); copyModel.toggleSelectedHidden();
        favorites.showHiddenItems = false;
        if (!copyModel.applyViewPreferences(favorites)) throw std::runtime_error("Could not restore hidden-item preference");
        CalendarEventDraft favoriteAllDay; favoriteAllDay.calendarId = calendarId; favoriteAllDay.title = "All day favorite";
        favoriteAllDay.start = "2026-10-23"; favoriteAllDay.end = "2026-10-24";
        favoriteAllDay.zone = "UTC"; favoriteAllDay.allDay = true;
        const auto allDayFavorite = copyModel.workspace->createEvent(favoriteAllDay);
        copyModel.selectDate("2026-10-23"); copyModel.selectEvent(allDayFavorite.id);
        if (!copyModel.favoriteAllDayNote.get() || copyModel.hasSelectedFavoriteTimes.get() ||
            !copyModel.selectedFavoriteTimes.get().empty() || !take(find(copyTree, "favorite-all-day-note").snapshot()).visible)
            throw std::runtime_error("An all-day event was converted to invented clock times");
        favorites.showFavoriteTimeZones = false;
        if (!copyModel.applyViewPreferences(favorites) || copyModel.favoriteAllDayNote.get() ||
            copyModel.viewPreferences.get().favoriteTimeZones.size() != 2)
            throw std::runtime_error("Hiding favorite times discarded the saved zones or retained their detail");
        auto extra = copyModel.viewPreferences.get(); extra.showAdditionalTimeZone = true; extra.additionalTimeZone = "America/New_York";
        if (!copyModel.applyViewPreferences(extra)) throw std::runtime_error("Could not enable the additional time zone");
        copyModel.selectDate("2026-11-01");
        (void)take(copyTree->drawing_snapshot({1600, 960}));
        const auto extraBounds = take(find(copyTree, "additional-zone-hours").snapshot()).bounds;
        const auto timelineBounds = take(find(copyTree, "timeline-scroll").snapshot()).bounds;
        if (!copyModel.showAdditionalTimeZone.get() || copyModel.additionalTimeZoneHours.get().size() != 24 ||
            copyModel.additionalTimeZoneHours.get()[5].label.find("GMT-4") == std::string::npos ||
            copyModel.additionalTimeZoneHours.get()[6].label.find("GMT-5") == std::string::npos ||
            std::abs(copyModel.timeline.get().front().width + copyModel.timeGutterWidth + copyModel.additionalTimeZoneWidth.get() - copyModel.gridWidth.get()) > 0.01 ||
            std::abs(extraBounds.x + extraBounds.width - timelineBounds.x - timelineBounds.width) > 1 ||
            !take(find(copyTree, "additional-zone-heading").snapshot()).visible ||
            take(find(copyTree, "additional-zone-date").snapshot()).text != "2026-11-01")
            throw std::runtime_error("The extra axis did not render the selected day without covering the timeline");
        copyModel.weekMode(); copyModel.selectDate("2026-11-02");
        if (take(find(copyTree, "additional-zone-date").snapshot()).text != "2026-11-02")
            throw std::runtime_error("The extra week-view axis did not follow the selected date");
        good(copyHost.set_extent({800, 700}));
        (void)take(copyTree->drawing_snapshot({800, 700}));
        const auto narrowExtra = take(find(copyTree, "additional-zone-hours").snapshot()).bounds;
        const auto narrowGrid = take(find(copyTree, "timeline-scroll").snapshot()).bounds;
        if (std::abs(narrowExtra.x + narrowExtra.width - narrowGrid.x - narrowGrid.width) > 1 ||
            std::ranges::any_of(copyModel.timeline.get(), [](const auto& day) { return day.width <= 0; }))
            throw std::runtime_error("The extra axis overlapped or removed event space in a narrow window");
        copyModel.monthMode();
        if (copyModel.showAdditionalTimeZone.get() || copyModel.additionalTimeZoneWidth.get() != 0)
            throw std::runtime_error("The extra day/week axis displaced the month view");
        if (!take(copyScope->binding_failures()).empty()) throw std::runtime_error("Combined copy view reported a binding failure");
        good(copyHost.clear_content()); copyScope.reset(); copyTree->close();
    }
}
