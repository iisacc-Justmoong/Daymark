#include "CalendarBackground.h"

#include "CalendarGrain.generated.h"
#include <LVUI/StyleTokens.h>
#include <algorithm>
#include <array>
#include <cmath>

namespace {
constexpr double logicalTileExtent = 128.0;
constexpr std::uint32_t assetExtent = 256;

// The Figma add layer encodes delta 0 as black. The subtract layer uses white.
std::shared_ptr<const ii::gui::RasterImage> composeTile() {
    const auto add = ii::gui::png_image(calendar_assets::window_grain_add);
    const auto subtract = ii::gui::png_image(calendar_assets::window_grain_subtract);
    const auto valid = [](const auto& input) {
        return input && (*input)->width() == assetExtent && (*input)->height() == assetExtent;
    };
    if (!valid(add) || !valid(subtract)) return {};
    const auto positive = (*add)->rgba();
    const auto negative = (*subtract)->rgba();
    const auto base = lvui::figma_defaults::panel_window;
    const std::array channels{base.red, base.green, base.blue};
    std::vector<std::uint8_t> pixels(positive.size(), 255);
    for (std::size_t i = 0; i < pixels.size(); i += 4) {
        for (std::size_t channel = 0; channel < channels.size(); ++channel) {
            const auto background = static_cast<int>(std::lround(channels[channel] * 255));
            const auto delta = positive[i + channel] + negative[i + channel] - 255;
            pixels[i + channel] = static_cast<std::uint8_t>(std::clamp(background + delta, 0, 255));
        }
    }
    return ii::gui::rgba_image(assetExtent, assetExtent, std::move(pixels)).value_or(nullptr);
}
}

std::shared_ptr<const ii::gui::RasterImage> calendarBackgroundTile() {
    static const auto tile = composeTile();
    return tile;
}

CalendarBackgroundGrid calendarBackgroundGrid(double width, double height) {
    const auto tilesFor = [](double extent) {
        return static_cast<int>(std::ceil(std::clamp(extent, logicalTileExtent, 8192.0) / logicalTileExtent));
    };
    const auto columns = tilesFor(width);
    const auto rows = tilesFor(height);
    CalendarBackgroundGrid result{columns, columns * logicalTileExtent, rows * logicalTileExtent, {}};
    result.tiles.reserve(static_cast<std::size_t>(columns) * rows);
    for (int index = 0; index < columns * rows; ++index) result.tiles.push_back(std::to_string(index));
    return result;
}
