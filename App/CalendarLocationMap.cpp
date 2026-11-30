#include "LoginViewModel.h"
#include <cmath>
#include <utility>

namespace {
// Reject malformed provider data before publishing it to the LVUI surface.
// The raster is owned by iiGUI and is never persisted in the workspace.
bool validMapResponse(const CalendarMapResponse& result) {
    if (!result.image || result.image->width() == 0 || result.image->height() == 0 ||
        result.image->width() > 2048 || result.image->height() > 2048 || result.resolvedLocation.empty() ||
        result.resolvedLocation.find_first_not_of(" \t") == std::string::npos ||
        result.resolvedLocation.size() > 1024 || !ii::core::valid_utf8(result.resolvedLocation) ||
        !result.attributionURL.starts_with("https://") || !calendarWebLink(result.attributionURL)) return false;
    return std::ranges::none_of(result.resolvedLocation, [](unsigned char c) { return c < 0x20 || c == 0x7f; });
}
}

// The injected handler owns native resources and delivers on this model's
// thread. Replacing it invalidates every earlier asynchronous completion.
void LoginViewModel::setLocationMapRequest(CalendarMapRequestHandler handler, bool supported) {
    clearLocationMap(); locationMapRequest_ = std::move(handler);
    locationMapsSupported.set(supported && static_cast<bool>(locationMapRequest_));
    if (workspace && presentation) refreshCalendar();
}
void LoginViewModel::setMapAttributionOpener(std::function<ii::core::Result<void>(std::string_view)> opener) {
    mapAttributionOpener_ = std::move(opener);
}

// Cancellation may synchronously invoke a completion. Callers advance the
// generation first so that completion cannot publish into a retired view.
void LoginViewModel::cancelLocationMapRequest() {
    auto cancel = std::move(locationMapCancel_); locationMapCancel_ = {};
    if (cancel) { try { cancel(); } catch (...) {} }
}

// Retiring a selection clears its transient data and revokes old callbacks.
void LoginViewModel::clearLocationMap() {
    ++locationMapRevision_; cancelLocationMapRequest(); locationMapKey_.reset(); locationMapRequested_ = false;
    locationMapEligible.set(false); locationMapLoading.set(false); hasLocationMap.set(false);
    locationMapResolved.set(""); locationMapStatus.set(""); locationMapAttributionURL.set(""); locationMapImage.set({});
}

// Only explicitly enabled maps for the selected event may request location
// data. Queries are formed from that event's supplied address or location.
void LoginViewModel::updateLocationMap(const std::optional<CalendarDisplayItem>& selected,
                                       const iiCalendarIntegration::Event* source) {
    if (!workspace || !viewPreferences.get().showLocationMaps || !showInspectorPanel.get() || !selected || selected->task || !source) {
        if (locationMapKey_ || locationMapEligible.get()) clearLocationMap();
        return;
    }
    const auto& location = source->location.address.empty() ? source->location.name : source->location.address;
    if (location.empty() || location.size() > 1024 || location.find_first_not_of(" \t") == std::string::npos ||
        !ii::core::valid_utf8(location) || calendarWebLink(location)) {
        if (locationMapKey_ || locationMapEligible.get()) clearLocationMap();
        return;
    }
    const auto next = std::tuple{selected->id, selected->occurrenceStart, location};
    if (locationMapKey_ != next) {
        clearLocationMap(); locationMapKey_ = next; locationMapEligible.set(true);
    } else locationMapEligible.set(true);
    if (!locationMapsSupported.get() || !locationMapRequest_) {
        locationMapStatus.set("Maps are unavailable on this platform."); return;
    }
    requestLocationMap();
}

// Use the measured LVUI preview extent. A resize invalidates the previous
// result rather than stretching a bitmap beyond the provider's supplied size.
void LoginViewModel::locationMapViewportChanged(double width, double height) {
    if (!std::isfinite(width) || !std::isfinite(height) || width < 1 || height < 1 || width > 2048 || height > 2048) return;
    const auto w = static_cast<unsigned>(std::lround(width)); const auto h = static_cast<unsigned>(std::lround(height));
    if (w == locationMapWidth_ && h == locationMapHeight_) return;
    locationMapWidth_ = w; locationMapHeight_ = h;
    if (locationMapKey_ && locationMapRequested_) {
        ++locationMapRevision_; cancelLocationMapRequest(); locationMapRequested_ = false; locationMapLoading.set(false); hasLocationMap.set(false);
        locationMapImage.set({}); locationMapResolved.set(""); locationMapAttributionURL.set("");
    }
    requestLocationMap();
}

// One request is retained per selected location and size. The weak sentinel,
// workspace identity and generation jointly prevent late or duplicate writes.
void LoginViewModel::requestLocationMap() {
    if (!workspace || !viewPreferences.get().showLocationMaps || !locationMapsSupported.get() || !locationMapRequest_ ||
        !locationMapKey_ || locationMapRequested_ || !locationMapWidth_ || !locationMapHeight_) return;
    const auto revision = ++locationMapRevision_; const auto expected = workspace; const auto key = *locationMapKey_;
    const auto lifetime = std::weak_ptr(authorizationLifetime);
    const auto completed = std::make_shared<bool>(false);
    locationMapRequested_ = true; locationMapLoading.set(true); locationMapStatus.set("Loading map.");
    try {
        auto cancel = locationMapRequest_({std::get<2>(key), locationMapWidth_, locationMapHeight_},
            [this, lifetime, expected, key, revision, completed](CalendarMapResponse result) {
                *completed = true;
                if (lifetime.expired() || workspace != expected || revision != locationMapRevision_ ||
                    !viewPreferences.get().showLocationMaps || locationMapKey_ != key) return;
                ++locationMapRevision_; locationMapCancel_ = {}; locationMapLoading.set(false);
                if (!validMapResponse(result)) { locationMapStatus.set("Map is unavailable for this location."); return; }
                locationMapResolved.set(std::move(result.resolvedLocation)); locationMapAttributionURL.set(std::move(result.attributionURL));
                locationMapImage.set(std::move(result.image)); hasLocationMap.set(true); locationMapStatus.set("");
            });
        if (lifetime.expired()) { if (!*completed && cancel) { try { cancel(); } catch (...) {} } return; }
        if (!*completed && revision == locationMapRevision_ && locationMapKey_ == key) locationMapCancel_ = std::move(cancel);
        else if (!*completed && cancel) { try { cancel(); } catch (...) {} }
    } catch (...) { if (!lifetime.expired()) { locationMapLoading.set(false); locationMapStatus.set("Could not start the map request."); } }
}
void LoginViewModel::retryLocationMap() {
    if (!locationMapKey_ || locationMapLoading.get()) return;
    ++locationMapRevision_; cancelLocationMapRequest(); locationMapRequested_ = false; locationMapStatus.set(""); requestLocationMap();
}
void LoginViewModel::openMapAttribution() {
    const auto url = locationMapAttributionURL.get();
    if (!hasLocationMap.get() || !mapAttributionOpener_ || !calendarWebLink(url)) return;
    try { if (!mapAttributionOpener_(url)) workspaceMessage.set("Could not open map data sources."); }
    catch (...) { workspaceMessage.set("Could not open map data sources."); }
}
