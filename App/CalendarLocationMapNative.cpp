#include "CalendarLocationMapNative.h"
#include "LoginViewModel.h"

// No system map adapter is provided on this platform; no request is started.
void configureCalendarLocationMap(LoginViewModel& model, ii::runtime::Application&) {
    model.setLocationMapRequest({}, false);
}
