#include "CalendarView.generated.h"
#include <iiGUI>
#include <iiGUI/FontDatabase.h>
#include <iiGUI/Graphics.h>
#include <iiGUI/MaterialGradient.h>
#include <LVUI/NativeMaterialGradient.h>
#include <algorithm>
#ifdef CALENDAR_FONT_RESOURCES
#include "FontResources.h"
#if defined(__APPLE__)
#include <CoreFoundation/CoreFoundation.h>
#include <array>
#include <limits.h>
#endif
#endif

// The picker material requires both SDKs to support accent-colored edges.
#if !defined(IIGUI_MATERIAL_DYNAMIC_EDGE_API) || !defined(LVUI_MATERIAL_DYNAMIC_EDGE_API)
#error "Daymark requires iiGUI and LVUI with dynamic material edge colors"
#endif
// The twelve-month view can compose more than 512 retained layers. A build
// against an older iiGUI must fail here rather than terminate at runtime.
static_assert(ii::gui::maximum_canvas_overlays >= 1024,
              "Daymark requires iiGUI's 1024-layer canvas capacity");
#ifdef CALENDAR_BROWSER_AUTH
#include "BrowserConnection.h"
#endif
#include <memory>
#include "PreferencesWindow.h"
#include "CalendarLocationMapNative.h"
#include "CalendarIndicatorNative.h"
#include "CalendarNotificationsNative.h"
#include "CalendarLaunchOptions.h"
#ifdef CALENDAR_RESIDENT_CLIENT
#include "ResidentCommand.h"
#include <iostream>
#endif

#ifdef CALENDAR_FONT_RESOURCES
namespace {
// Resolve the active app bundle's resource directory without opening a window.
[[nodiscard]] std::filesystem::path bundleResources() {
#if defined(__APPLE__)
    const auto bundle = CFBundleGetMainBundle();
    if (!bundle) return {};
    const auto url = CFBundleCopyResourcesDirectoryURL(bundle);
    if (!url) return {};
    std::array<UInt8, PATH_MAX> path{};
    const auto found = CFURLGetFileSystemRepresentation(url, true, path.data(), path.size());
    CFRelease(url);
    if (found) return std::filesystem::path(reinterpret_cast<const char*>(path.data()));
#endif
    return {};
}
}
#endif

// Attach the generated window and give its view model a weak native widget lookup.
ii::core::Result<void> ii::runtime::configure_application(Application& app){
#ifdef CALENDAR_RESIDENT_CLIENT
    const auto command=calendar::configureResidentCommand(app,std::cin,std::cout,std::cerr);
    if(!command)return std::unexpected(command.error());
    if(*command)return {};
#endif
    const auto launch = calendarLaunchOptions(app.arguments());
#ifdef CALENDAR_BROWSER_AUTH
    // Worker startup may block, so it must precede the native host loop.
    if (auto prepared = prepareCalendarWorker(app); !prepared) return prepared;
#else
    if (app.workers().stats().workers == 0 && !app.workers().resize_workers(1))
        return ii::core::fail(ii::core::ErrorCode::failed, "Could not prepare the calendar worker");
#endif
#ifdef CALENDAR_FONT_RESOURCES
    // Installed apps use bundled fonts; development builds retain the source link.
    const auto directory = calendar::fontResourceDirectory(bundleResources(), CALENDAR_FONT_RESOURCES);
    const auto fonts = ii::gui::FontDatabase::native(directory.string());
    if (auto loaded = fonts->load_bundled_fonts(); !loaded) return std::unexpected(loaded.error());
    if (auto refreshed = ii::gui::FontDatabase::application()->refresh(); !refreshed)
        return std::unexpected(refreshed.error());
#endif
    using View=lvui_generated::CalendarView;
    auto host=ii::gui::attach_application(app,View::options());
    if(!host)return std::unexpected(host.error());
    auto view = std::make_shared<View>();
    std::function<void(View::Scope&)> configure = [&app, launch, weak = std::weak_ptr{view}, weakHost = std::weak_ptr{*host}](View::Scope& scope) {
        scope.backend_0.requireServerAccounts();
        scope.backend_0.setWorkspaceFactory([launch](std::string owner) {
            return launch.isolatedWorkspace ? std::make_shared<CalendarWorkspace>(std::move(owner), *launch.isolatedWorkspace)
                                            : openPersistentCalendarWorkspace(std::move(owner));
        });
        scope.backend_0.setPrivacyPolicyOpener([](std::string_view url) { return ii::gui::open_external_url(url); });
        scope.backend_0.setWidgetLookup([weak](std::string_view id) -> ii::core::Result<ii::gui::Widget> {
            const auto view = weak.lock();
            if (!view) return ii::core::fail(ii::core::ErrorCode::closed, "Calendar view has closed");
            const auto mount = view->widgets();
            auto widgets = mount.snapshot();
            if (!widgets) return std::unexpected(widgets.error());
            const auto suffix = "/" + std::string(id);
            const auto match = std::ranges::find_if(*widgets, [&](const auto& item) {
                return item.id == id || item.id.ends_with(suffix);
            });
            if (match == widgets->end()) return ii::core::fail(ii::core::ErrorCode::out_of_range, "Calendar control is unavailable");
            return mount.find(match->id);
        });
        const auto previewTimeSource = [] {
            return std::pair{iiCalendarIntegration::Clock::sample().wallTime,
                             iiCalendarIntegration::TimeZone::system().id()};
        };
        scope.backend_0.setPreviewTimeSource(previewTimeSource);
        scope.backend_0.initialize(app.event_loop());
        const auto [previewNow, previewZone] = previewTimeSource();
        scope.backend_0.initializeCalendarPreview(previewNow, previewZone);
        configureCalendarLocationMap(scope.backend_0, app);
        if (!launch.isolatedWorkspace) configureCalendarNotifications(scope.backend_0, app);
        // Local storage opens before account restoration so the calendar is
        // usable without an account or an operating-system permission prompt.
        scope.backend_0.startLocalWorkspace();
#ifdef CALENDAR_BROWSER_AUTH
        if (!launch.isolatedWorkspace) configureBrowserConnection(scope.backend_0, app);
#endif
        // Keep account management in a separate LVUI window reached from its gear or menu.
        if (auto native = weakHost.lock()) {
            configureCalendarIndicators(scope.backend_0, native, View::appearance(), iiCalendarIntegration::TimeZone::system().id());
            auto preferences = std::make_shared<DaymarkPreferencesWindow>(native, scope.backend_0, [&app](std::function<void()> task) {
                return static_cast<bool>(app.workers().post(std::move(task)));
            });
            scope.backend_0.setPreferencesRequest([preferences] { preferences->open(); });
            (void)native->set_app_menu(daymarkPreferencesMenu([preferences] { preferences->open(); }));
            const auto controls = ii::gui::window_chrome_presentation(ii::gui::host_capabilities().backend);
            scope.backend_0.nativeWindowControls.set(controls.native_controls);
            scope.backend_0.clientWindowControls.set(controls.client_controls);
            scope.backend_0.setWindowActions(
                [weakHost]() -> ii::core::Result<void> {
                    if (const auto host = weakHost.lock()) return host->begin_window_drag();
                    return ii::core::fail(ii::core::ErrorCode::closed, "Window has closed");
                },
                [weakHost](CalendarWindowAction action) -> ii::core::Result<void> {
                    const auto host = weakHost.lock();
                    if (!host) return ii::core::fail(ii::core::ErrorCode::closed, "Window has closed");
                    switch (action) {
                    case CalendarWindowAction::minimize: return host->window_action(ii::gui::WindowAction::minimize);
                    case CalendarWindowAction::toggleMaximize: return host->window_action(ii::gui::WindowAction::toggle_maximize);
                    case CalendarWindowAction::close: return host->request_close();
                    }
                    return ii::core::fail(ii::core::ErrorCode::invalid_argument, "Unknown window action");
                });
        }
    };
    return app.attach(ii::gui::view_attachment("calendar", *host, std::move(view), std::move(configure)));
}
