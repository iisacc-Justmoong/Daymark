#include "CalendarIndicatorNative.h"
#include "CalendarIndicatorNativePolicy.h"
#include "CalendarIndicatorIcon.h"
#include "LoginViewModel.h"
#include <iiGUI/Host.h>
#include <iiGUI/Image.h>
#include <iiGUI/SvgImageCache.h>
#include <LVUI/NativeAuthoredIcons.h>
#include <LVUI/StyleTokens.h>
#include <algorithm>
#include <utility>

void configureCalendarIndicators(LoginViewModel& model,const std::shared_ptr<ii::gui::Host>& host,
                                 const ii::gui::WidgetAppearance& appearance,std::string fallbackZone) {
    if(!host)return;
    const auto backend=ii::gui::host_capabilities().backend;
    const auto native=ii::gui::desktop_indicator_capabilities(backend);
    const auto supported=calendarIndicatorNativePlan(backend,native,false).capabilities;
    if(!supported.iconDate && !supported.badge && !supported.statusIcon) {model.setIndicatorSink({},supported,std::move(fallbackZone));return;}
    struct DateImage final {
        unsigned day=0;
        std::shared_ptr<const ii::gui::RasterImage> image;
        std::string badgeCount;
        std::shared_ptr<const ii::gui::RasterImage> badgeImage;
    };
    const auto dateImage=std::make_shared<DateImage>();
    const auto weakHost=std::weak_ptr(host);const auto lifetime=std::weak_ptr(model.authorizationLifetime);auto* owner=&model;
    model.setIndicatorSink([weakHost,lifetime,owner,appearance,native,backend,dateImage](CalendarIndicatorPresentation value) -> ii::core::Result<void> {
        const auto host=weakHost.lock();
        if(!host || lifetime.expired())return ii::core::fail(ii::core::ErrorCode::closed,"System indicator host has closed");
        ii::gui::DesktopIndicatorState state;
        if(calendarIndicatorNativePlan(backend,native,value.showIconDate).drawIconDate) {
            if(!dateImage->image || dateImage->day!=value.day) {
                auto overlay=calendarDateIconOverlay(value.day,appearance);if(!overlay)return std::unexpected(overlay.error());
                dateImage->day=value.day;dateImage->image=std::move(*overlay);
            }
            state.icon_overlay=dateImage->image;
        }
        state.icon_overlay_bounds={0,0,1,.2f};state.badge=native.badge?value.badge:std::string{};state.status_visible=native.status_icon&&value.statusVisible;
        if(backend==ii::gui::HostBackend::win32 && !state.badge.empty()) {
            if(!dateImage->badgeImage || dateImage->badgeCount!=state.badge) {
                const auto color=lvui::figma_defaults::accent_red_default;
                auto badge=calendarIndicatorBadge(state.badge,appearance,{color.red,color.green,color.blue,color.alpha});
                if(!badge)return std::unexpected(badge.error());
                dateImage->badgeCount=state.badge;dateImage->badgeImage=std::move(*badge);
            }
            state.badge_image=dateImage->badgeImage;
            state.badge_accessibility="Upcoming events: "+state.badge;
        }
        state.failed=[lifetime,owner] {if(!lifetime.expired())owner->indicatorEffectFailed();};
        state.status_text=value.statusText;state.status_accessibility=value.statusText.empty()?"Daymark":"Daymark · "+value.statusText;
        state.activated=[weakHost] {if(const auto host=weakHost.lock())(void)host->window_action(ii::gui::WindowAction::raise);};
        if(native.action_icon && !value.conferenceUrl.empty()) {
            auto icon=lvui::native::design_icon_image_for_logical_size<ii::gui::CachedSvgDecoder>("link-layers",18);
            if(!icon)return std::unexpected(icon.error());state.action_icon=std::move(*icon);
            state.action_accessibility=value.conferenceTitle.empty()?"Open event link":"Open event link · "+value.conferenceTitle;
            state.action_activated=[lifetime,owner,url=std::move(value.conferenceUrl)] {
                if(lifetime.expired() || !owner->indicatorConferenceCurrent(url,iiCalendarIntegration::Clock::sample().wallTime))return;
                try {if(!ii::gui::open_external_url(url))owner->indicatorStatus.set("Could not open the event link.");}
                catch (...) {owner->indicatorStatus.set("Could not open the event link.");}
            };
        }
        return host->set_desktop_indicator(std::move(state));
    },supported,std::move(fallbackZone));
    model.updateIndicator(iiCalendarIntegration::Clock::sample().wallTime);
}
