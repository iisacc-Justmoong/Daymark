#pragma once
#include <memory>
#include <string>

namespace ii::gui { class Host; struct WidgetAppearance; }
class LoginViewModel;

// The host owns OS effects and the view model owns calendar data. This adapter
// only composes explicitly supplied values on their shared owner thread.
void configureCalendarIndicators(LoginViewModel&, const std::shared_ptr<ii::gui::Host>&,
                                 const ii::gui::WidgetAppearance&, std::string fallbackZone);
