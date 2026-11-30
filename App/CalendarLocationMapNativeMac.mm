#import <Foundation/Foundation.h>
#include "CalendarLocationMapNative.h"
#include "CalendarLocationMap.h"
#include "CalendarMapOperation.h"
#include "LoginViewModel.h"
#include <iiGUI/Image.h>
#include <cstring>
#include <memory>
#include <span>
#include <utility>

extern "C" {
using DaymarkMapCallback = void (*)(void*, const char*);
void* daymark_map_preview(const char*, int, int, void*, DaymarkMapCallback);
void daymark_map_cancel(void*);
void daymark_map_release(void*);
}

namespace {
// The native callback transfers one bounded JSON response. Invalid images or
// source information become an unavailable result, never a fabricated map.
CalendarMapResponse parseMapResponse(const char* payload) {
    CalendarMapResponse result;
    if (!payload || std::strlen(payload) > 1'500'000) return result;
    @autoreleasepool {
        NSData* data = [NSData dataWithBytes:payload length:std::strlen(payload)];
        id object = [NSJSONSerialization JSONObjectWithData:data options:0 error:nil];
        if (![object isKindOfClass:[NSDictionary class]]) return result;
        NSDictionary* row = (NSDictionary*)object;
        if (![row[@"status"] isKindOfClass:[NSNumber class]] || [row[@"status"] intValue] != 0 ||
            ![row[@"resolved"] isKindOfClass:[NSString class]] || ![row[@"legal"] isKindOfClass:[NSString class]] ||
            ![row[@"image"] isKindOfClass:[NSString class]] || [(NSString*)row[@"image"] length] > 1'400'000) return result;
        const char* location = [(NSString*)row[@"resolved"] UTF8String];
        const char* legal = [(NSString*)row[@"legal"] UTF8String];
        if (!location || !legal) return result;
        result.resolvedLocation = location; result.attributionURL = legal;
        NSData* image = [[[NSData alloc] initWithBase64EncodedString:(NSString*)row[@"image"] options:0] autorelease];
        if (image && image.length <= 1'000'000) {
            const auto bytes = std::span(static_cast<const std::uint8_t*>(image.bytes), static_cast<std::size_t>(image.length));
            if (auto decoded = ii::gui::png_image(bytes)) result.image = *decoded;
        }
    }
    return result;
}

// The context holds one shared owner until the sole Swift completion; native
// handle effects are injected into the separately tested operation state.
struct Pending final {
    CalendarMapCompletion complete;
    CalendarMapOperation operation;
};
void completed(void* context, const char* payload) {
    std::unique_ptr<std::shared_ptr<Pending>> owner(static_cast<std::shared_ptr<Pending>*>(context));
    const auto pending = *owner; finishMapOperation(pending->operation);
    CalendarMapResponse response;
    try { response = parseMapResponse(payload); } catch (...) {}
    // C++ exceptions must never cross the Swift callback boundary.
    try { pending->complete(std::move(response)); } catch (...) {}
}
}

void configureCalendarLocationMap(LoginViewModel& model, ii::runtime::Application& app) {
    const auto sender = app.event_loop().sender();
    model.setMapAttributionOpener([](std::string_view url) { return ii::gui::open_external_url(url); });
    model.setLocationMapRequest([sender](CalendarMapRequest request, CalendarMapCompletion completion) {
        auto pending = std::make_shared<Pending>();
        pending->operation.cancel = daymark_map_cancel; pending->operation.release = daymark_map_release;
        pending->complete = [sender, completion = std::move(completion)](CalendarMapResponse response) mutable {
            (void)sender.post([completion = std::move(completion), response = std::move(response)]() mutable { completion(std::move(response)); });
        };
        auto* context = new std::shared_ptr<Pending>(pending);
        auto* handle = daymark_map_preview(request.location.c_str(), static_cast<int>(request.width), static_cast<int>(request.height), context, completed);
        installMapHandle(pending->operation, handle);
        return [weak = std::weak_ptr(pending)] { if (const auto value = weak.lock()) cancelMapOperation(value->operation); };
    }, true);
}
