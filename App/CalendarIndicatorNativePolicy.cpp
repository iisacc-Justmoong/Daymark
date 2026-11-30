#include "CalendarIndicatorNativePolicy.h"

CalendarIndicatorNativePlan calendarIndicatorNativePlan(
    ii::gui::HostBackend backend, const ii::gui::DesktopIndicatorCapabilities& native,
    bool iconDateRequested) noexcept {
    // The Dock always keeps its original artwork even when a workspace carries
    // a date preference from a platform that supports an icon overlay.
    const CalendarIndicatorCapabilities capabilities{
        native.icon_overlay && backend != ii::gui::HostBackend::cocoa,
        native.badge, native.status_icon, native.status_text, native.action_icon,
        backend == ii::gui::HostBackend::win32};
    return {capabilities, capabilities.iconDate && iconDateRequested};
}
