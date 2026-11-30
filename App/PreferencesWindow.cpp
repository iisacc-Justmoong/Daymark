#include "PreferencesWindow.h"
#include "PreferencesView.generated.h"
#include "PreferencesViewModel.h"
#include <utility>

namespace {
// Report host errors in the active calendar workspace.
void reportPreferencesError(LoginViewModel& model, const char* message) {
    model.accountConnectionRequested.set(false);
    model.status.set(message);
    model.workspaceMessage.set(message);
}
}

std::vector<ii::gui::AppMenuItem> daymarkPreferencesMenu(std::function<void()> open) {
    ii::gui::AppMenuItem preferences;
    preferences.id = "preferences"; preferences.title = "Preferences…";
    preferences.shortcut = ii::gui::AppShortcut{.key = ",", .meta = true};
    preferences.triggered = std::move(open);
    ii::gui::AppMenuItem settings;
    settings.id = "settings"; settings.title = "Settings"; settings.children.push_back(std::move(preferences));
    return {std::move(settings)};
}

// Host and view are retained until iiGUI delivers its deferred close callback.
struct DaymarkPreferencesWindow::State final {
    std::weak_ptr<ii::gui::Host> parent;
    std::weak_ptr<int> lifetime;
    LoginViewModel* model = nullptr;
    std::shared_ptr<ii::gui::Host> child;
    std::shared_ptr<lvui_generated::PreferencesView> view;
    std::function<bool(std::function<void()>)> icsWorker;
};

DaymarkPreferencesWindow::DaymarkPreferencesWindow(std::shared_ptr<ii::gui::Host> parent, LoginViewModel& model,
                                                   std::function<bool(std::function<void()>)> icsWorker)
    : state_(std::make_shared<State>()) {
    state_->parent = std::move(parent);
    state_->lifetime = model.authorizationLifetime;
    state_->model = &model;
    state_->icsWorker = std::move(icsWorker);
}

void DaymarkPreferencesWindow::open() {
    const auto state = state_;
    if (state->lifetime.expired()) return;
    if (!state->model->localActive.get()) return;
    const auto parent = state->parent.lock();
    if (!parent) {
        reportPreferencesError(*state->model, "Could not open Preferences.");
        return;
    }
    if (state->child) {
        auto snapshot = state->child->snapshot();
        if (snapshot && !snapshot->closed) {
            if (!state->child->window_action(ii::gui::WindowAction::raise))
                reportPreferencesError(*state->model, "Could not open Preferences.");
            return;
        }
    }
    auto child = std::make_shared<ii::gui::Host>(lvui_generated::PreferencesView::options());
    auto view = std::make_shared<lvui_generated::PreferencesView>();
    state->child = child; state->view = view;
    ii::gui::HostCallbacks callbacks;
    callbacks.opened = [state, child, view] {
        if (state->lifetime.expired()) { (void)child->request_close(); return; }
        const bool accountRequested = state->model->accountConnectionRequested.get();
        const bool pickerAlreadyOpen = state->model->accountPickerOpen.get();
        auto factories = lvui::native::BackendFactories{}.with<PreferencesViewModel>(
            [model = state->model, weakChild = std::weak_ptr(child), worker = state->icsWorker] {
                return PreferencesViewModel(*model, [weakChild] {
                    if (const auto current = weakChild.lock()) (void)current->request_close();
                }, [weakChild](std::function<void()> task) {
                    if (const auto current = weakChild.lock()) return static_cast<bool>(current->executor().post(std::move(task)));
                    return false;
                }, [weakChild](bool save, ii::gui::FileDialogCompletion completion) -> ii::core::Result<void> {
                    const auto current = weakChild.lock();
                    if (!current) return ii::core::fail(ii::core::ErrorCode::closed, "Preferences has closed");
                    ii::gui::FileDialogOptions options;
                    options.mode = save ? ii::gui::FileDialogMode::save : ii::gui::FileDialogMode::open;
                    options.title = save ? "Create Daymark backup" : "Choose Daymark backup";
                    if (save) {
#ifdef __APPLE__
                        // NSSavePanel adds the allowed extension itself.
                        options.filename = "Daymark";
#else
                        options.filename = "Daymark.daymark";
#endif
                    }
                    options.filters = {{"Daymark backup", {"daymark"}}};
                    return current->choose_file(std::move(options), std::move(completion));
                }, [weakChild](bool save, ii::gui::FileDialogCompletion completion) -> ii::core::Result<void> {
                    const auto current = weakChild.lock();
                    if (!current) return ii::core::fail(ii::core::ErrorCode::closed, "Preferences has closed");
                    ii::gui::FileDialogOptions options;
                    options.mode = save ? ii::gui::FileDialogMode::save : ii::gui::FileDialogMode::open;
                    options.title = save ? "Export calendar file" : "Choose calendar file";
                    if (save) {
#ifdef __APPLE__
                        options.filename = "Calendar";
#else
                        options.filename = "Calendar.ics";
#endif
                    }
                    options.filters = {{"iCalendar", {"ics"}}};
                    return current->choose_file(std::move(options), std::move(completion));
                }, worker);
            });
        if (auto mounted = view->attach(*child, {}, factories); !mounted) {
            if (accountRequested && !pickerAlreadyOpen && state->model->accountPickerOpen.get())
                state->model->cancelAccountPicker();
            reportPreferencesError(*state->model, "Could not display Preferences.");
            (void)child->request_close();
        }
    };
    callbacks.closed = [state, child, view] {
        (void)view;
        if (state->child == child) { state->view.reset(); state->child.reset(); }
    };
    if (auto shown = child->show(*parent, std::move(callbacks)); !shown) {
        state->child.reset(); state->view.reset();
        reportPreferencesError(*state->model, "Could not open Preferences on this device.");
    }
}
