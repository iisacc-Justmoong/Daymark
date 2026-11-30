#pragma once
#include <iiGUI/Appearance.h>
#include <iiGUI/Image.h>
#include <memory>
#include <string_view>

// Render only a transparent date overlay. The caller supplies LVUI-derived
// typography and owns all native application and image lifetime decisions.
[[nodiscard]] ii::core::Result<std::shared_ptr<const ii::gui::RasterImage>> calendarDateIconOverlay(
    unsigned day, const ii::gui::WidgetAppearance& appearance);

// Draw an independent numeric OS badge with injected LVUI text and accent
// colors. The returned pixels own their storage and require no window.
[[nodiscard]] ii::core::Result<std::shared_ptr<const ii::gui::RasterImage>> calendarIndicatorBadge(
    std::string_view count, const ii::gui::WidgetAppearance& appearance, ii::gui::WidgetColor accent);
