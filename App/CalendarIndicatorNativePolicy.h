#pragma once
#include "CalendarIndicator.h"
#include <iiGUI/Host.h>

// A pure plan for the explicitly supplied OS capabilities and current date
// preference. It owns no host, image or calendar data and performs no I/O.
struct CalendarIndicatorNativePlan final {
    CalendarIndicatorCapabilities capabilities;
    bool drawIconDate = false;
};

// The caller publishes the resulting capabilities and uses drawIconDate to
// decide whether to supply an image. Other indicator surfaces remain independent.
[[nodiscard]] CalendarIndicatorNativePlan calendarIndicatorNativePlan(
    ii::gui::HostBackend backend, const ii::gui::DesktopIndicatorCapabilities& native,
    bool iconDateRequested) noexcept;
