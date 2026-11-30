#pragma once

#include <iiGUI/Image.h>
#include <functional>
#include <memory>
#include <string>

// A request owns only a selected event's explicit location and the actual
// preview extent supplied by LVUI. It never requests the device's location.
struct CalendarMapRequest final {
    std::string location;
    unsigned width = 0, height = 0;
};

// Results own a transient raster and the map provider's visible attribution.
// A missing image or attribution denotes failure, never fabricated map data.
struct CalendarMapResponse final {
    std::shared_ptr<const ii::gui::RasterImage> image;
    std::string resolvedLocation, attributionURL;
};

// The host dispatches the completion on the view-model owner thread. A
// request handler may finish asynchronously; the caller rejects stale results.
using CalendarMapCompletion = std::function<void(CalendarMapResponse)>;
// Cancellation is idempotent and stops outstanding provider work. It remains
// valid until completion and never mutates the event or workspace.
using CalendarMapCancel = std::function<void()>;
using CalendarMapRequestHandler = std::function<CalendarMapCancel(CalendarMapRequest, CalendarMapCompletion)>;
