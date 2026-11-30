#pragma once
#include <iiSDKCore>
class LoginViewModel;

// Inject a native map adapter and owner-thread dispatch. Unsupported platforms
// expose an unavailable state instead of silently using another map provider.
void configureCalendarLocationMap(LoginViewModel& model, ii::runtime::Application& app);
