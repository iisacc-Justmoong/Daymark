#pragma once
#include <iiSDKCore>
class LoginViewModel;

// Install a platform-owned scheduler; permission and completion are reported
// back through the view model rather than being inferred from a request.
void configureCalendarNotifications(LoginViewModel& model, ii::runtime::Application& app);
