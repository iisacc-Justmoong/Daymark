#pragma once

#include <iiGUI>
#include <string>
#include <vector>

// A grid repeats the Figma window's 256 px grain over 128 logical px tiles.
struct CalendarBackgroundGrid final {
    int columns = 0;
    double width = 0, height = 0;
    std::vector<std::string> tiles;
    bool operator==(const CalendarBackgroundGrid&) const = default;
};

// Decode and combine the two signed grain layers with the LVUI window color.
[[nodiscard]] std::shared_ptr<const ii::gui::RasterImage> calendarBackgroundTile();

// Round outward so the edge tiles extend to the window's clipping boundary.
[[nodiscard]] CalendarBackgroundGrid calendarBackgroundGrid(double width, double height);
