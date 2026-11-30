#pragma once
#include <iiGUI>
#include <functional>
#include <memory>
#include <vector>

class LoginViewModel;

// Construct the desktop menu entry and its standard preferences shortcut.
[[nodiscard]] std::vector<ii::gui::AppMenuItem> daymarkPreferencesMenu(std::function<void()> open);

// Own one native secondary window while it is open. The primary host owns the
// application loop and closes this window before retiring its account model.
class DaymarkPreferencesWindow final {
public:
    // Borrow the model only while its authorization lifetime remains active.
    DaymarkPreferencesWindow(std::shared_ptr<ii::gui::Host> parent, LoginViewModel& model,
                             std::function<bool(std::function<void()>)> icsWorker = {});
    // Open a new window or raise the existing one on the UI thread.
    void open();
private:
    struct State;
    std::shared_ptr<State> state_;
};
