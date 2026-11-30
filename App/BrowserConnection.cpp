#include "BrowserConnection.h"
#include "BrowserOAuth.h"
#include "LoginViewModel.h"
#include "OAuthConfiguration.h"
#include "CalendarSettings.h"
#include <iiGUI>
#include <algorithm>
#include <atomic>
#include <cstdlib>
#include <memory>
#include <mutex>
#include <set>
#include <utility>

namespace {
// A new authorization is provisional until the UI accepts its complete snapshot.
// Refresh tokens are retained in memory while cancellation is still possible.
class PendingCredential final {
public:
    PendingCredential(std::shared_ptr<daymark::OAuthCredentialStore> store, daymark::OAuthStoredWorkspace workspace,
                      std::uint64_t generation)
        : store_(std::move(store)), workspace_(std::move(workspace)), generation_(generation) {}
    // Bind only the identity returned by the authenticated provider.
    void bind(daymark::OAuthStoredAccount account) {
        std::lock_guard lock(mutex_);
        if (cancelled_) throw std::runtime_error("Calendar authorization was cancelled");
        account_ = std::move(account);
    }
    // Stage before publication; later rotations update the committed account.
    void update(std::string_view refresh) {
        std::lock_guard lock(mutex_);
        if (cancelled_ || !account_) throw std::runtime_error("Calendar authorization was cancelled");
        if (!committed_) { pending_ = refresh; return; }
        auto value = *account_; value.refreshToken = std::string(refresh);
        store_->upsertIfCurrent(generation_, workspace_, value);
    }
    // Persist the provisional credential exactly once before showing success.
    void commit() {
        std::lock_guard lock(mutex_);
        if (cancelled_ || !account_ || pending_.empty()) throw std::runtime_error("Calendar authorization was cancelled");
        auto value = *account_; value.refreshToken = pending_;
        store_->upsertIfCurrent(generation_, workspace_, value);
        pending_.clear(); committed_ = true;
    }
    // A cancelled, unpublished attempt never enters the durable store.
    void cancel() {
        std::lock_guard lock(mutex_);
        if (!committed_) { cancelled_ = true; pending_.clear(); }
    }
private:
    std::shared_ptr<daymark::OAuthCredentialStore> store_;
    daymark::OAuthStoredWorkspace workspace_;
    std::optional<daymark::OAuthStoredAccount> account_;
    std::uint64_t generation_;
    std::string pending_;
    bool committed_ = false, cancelled_ = false;
    std::mutex mutex_;
};

// Cancel the UI-owned deadline without retiring its associated connection
// attempt. The caller owns the token and invokes this only on the UI loop;
// cancellation prevents future wakes even when called from its own callback.
void stopPermissionWatch(ii::runtime::TaskToken& token) {
    (void)token.cancel();
    token = {};
}

// The UI thread owns the current attempt; workers use only shared captures.
struct AuthorizationState {
    std::atomic_uint64_t revision{0};
    std::shared_ptr<daymark::BrowserOAuth> attempt;
    std::shared_ptr<PendingCredential> pendingCredential;
    // This UI-loop token belongs to the current device recovery attempt.
    ii::runtime::TaskToken permissionWatch;
    void cancel() {
        stopPermissionWatch(permissionWatch);
        ++revision;
        if (attempt) attempt->cancel();
        if (pendingCredential) pendingCredential->cancel();
        pendingCredential.reset();
        attempt.reset();
    }
};
std::string environment(const char* name) {
    const char* value = std::getenv(name);
    return value ? std::string(value) : std::string{};
}

// Select one complete public-client registration without mixing providers.
daymark::OAuthConfig providerConfig(bool google, const BrowserConnectionServices& services, bool readClientFile) {
    const auto idKey = google ? "DAYMARK_GOOGLE_CLIENT_ID" : "DAYMARK_MICROSOFT_CLIENT_ID";
    daymark::OAuthConfig config{google ? daymark::OAuthProvider::Google : daymark::OAuthProvider::Microsoft, {}, {}};
    if (readClientFile) {
        auto settings = daymark::bundledOAuthClientSettings();
        const bool bundled = google ? !settings.googleClientId.empty() : !settings.microsoftClientId.empty();
        if (!bundled && services.configuration(idKey).empty())
            settings = daymark::loadOAuthClientSettings(daymark::oauthClientSettingsPath(services.configuration));
        config.clientId = daymark::oauthClientSetting(settings, idKey, services.configuration);
        if (google) config.clientSecret = daymark::oauthClientSetting(settings, "DAYMARK_GOOGLE_CLIENT_SECRET", services.configuration);
    } else {
        config.clientId = services.configuration(idKey);
        if (google) config.clientSecret = services.configuration("DAYMARK_GOOGLE_CLIENT_SECRET");
    }
    return config;
}

// A configured public client can be tried without claiming provider or release
// verification. An explicit host override may still disable a route in tests
// or other embeddings. The provider remains the authority on authorization.
bool directProviderEnabled(bool google, const BrowserConnectionServices& services, const daymark::OAuthConfig& config) {
    const auto& override = google ? services.googleDirectVerified : services.outlookDirectVerified;
    return !config.clientId.empty() && override.value_or(true);
}

// The app owns a single EventKit bridge while the SDK retains source filtering
// and fetches calendar data only after a source ID has been chosen.
class EventKitDeviceAccess final : public DeviceCalendarAccess {
public:
    EventKitDeviceAccess() {
        if (available()) source_ = std::make_shared<iiCalendarIntegration::AppleCalendarProvider>();
    }
    bool available() const noexcept override { return iiCalendarIntegration::AppleCalendarProvider::available(); }
    iiCalendarIntegration::AppleCalendarAuthorization authorization() override {
        return iiCalendarIntegration::AppleCalendarProvider::authorization();
    }
    void requestAccess(std::function<void(bool)> completion) override { source_->requestAccess(std::move(completion)); }
    iiCalendarIntegration::AppleCalendarAuthorization remindersAuthorization() override {
        return iiCalendarIntegration::AppleCalendarProvider::remindersAuthorization();
    }
    void requestRemindersAccess(std::function<void(bool)> completion) override { source_->requestRemindersAccess(std::move(completion)); }
    std::vector<iiCalendarIntegration::AppleCalendarSource> sources() override { return source_->sources(); }
    std::vector<iiCalendarIntegration::RemoteCalendar> sourceCalendars() override { return source_->calendars(); }
    iiCalendarIntegration::CalendarAccount connect(CalendarSession& session, const std::string& sourceId,
                                                    iiCalendarIntegration::TimeRange window) override {
        return session.connectApple({sourceId}, window);
    }
private:
    std::shared_ptr<iiCalendarIntegration::AppleCalendarProvider> source_;
};

// EventKit permits at most 366 days per request. Use local day boundaries and
// leave room for daylight-saving and other local offset changes.
iiCalendarIntegration::TimeRange initialWindow(bool apple) {
    const auto zone = iiCalendarIntegration::TimeZone::system();
    const auto today = zone.at(iiCalendarIntegration::Clock::sample().wallTime).local.date;
    return {zone.dayRange(today.addDays(-42)).start, zone.dayRange(today.addDays(apple ? 320 : 400)).end};
}

// Translate typed SDK results into UI text without including provider messages or credentials.
const char* providerMessage(iiCalendarIntegration::ExternalCalendarErrorCode code, bool apple) {
    using Code = iiCalendarIntegration::ExternalCalendarErrorCode;
    switch (code) {
        case Code::AuthenticationRequired:
        case Code::PermissionDenied:
            return apple ? "Allow Daymark full access in System Settings > Privacy & Security > Calendars." : "Calendar access was declined or expired. Connect the account again.";
        case Code::NotFound:
            if (apple) return "The selected device calendar account is unavailable. Check system account settings.";
            break;
        case Code::RateLimited: return "The calendar provider is limiting requests. Try again later.";
        case Code::LimitExceeded: return "This account has too many calendars or events for the selected period.";
        case Code::InvalidResponse: return "The provider returned calendar data that Daymark cannot read.";
        case Code::Transport: return apple ? "Could not read the device calendar. Try again." : "Could not reach the calendar provider. Try again.";
        case Code::Unsupported: return "This calendar operation is not supported by the provider.";
        default: break;
    }
    return "Could not connect the calendar. Check the provider and try again.";
}
}
ii::core::Result<void> prepareCalendarWorker(ii::runtime::Application& app) {
    if (app.workers().stats().workers != 0) return {};
    if (app.workers().resize_workers(1)) return {};
    return ii::core::fail(ii::core::ErrorCode::failed, "Could not prepare the calendar worker");
}

void configureBrowserConnection(LoginViewModel& model, ii::runtime::Application& app, BrowserConnectionServices services) {
    if (!services.device) services.device = std::make_shared<EventKitDeviceAccess>();
    const bool readClientFile = !services.configuration;
    if (!services.configuration) services.configuration = environment;
    if (!services.openBrowser) services.openBrowser = [](std::string_view url) { return ii::gui::open_external_url(url); };
    if (!services.openCalendarSettings) services.openCalendarSettings = openNativeCalendarPrivacySettings;
    if (!services.openRemindersSettings) services.openRemindersSettings = openNativeRemindersPrivacySettings;
    model.setCalendarSettingsRequest(services.openCalendarSettings);
    model.setRemindersSettingsRequest(services.openRemindersSettings);
    model.deviceAvailable.set(services.device->available());
    const auto availableDirect = [&](bool google) {
        try { return directProviderEnabled(google, services, providerConfig(google, services, readClientFile)); }
        catch (...) { return false; }
    };
    model.googleDirectAvailable.set(!model.serverAccountsOnly() && availableDirect(true));
    model.outlookDirectAvailable.set(availableDirect(false));
    if (!services.credentials && readClientFile)
        services.credentials = std::make_shared<daymark::OAuthCredentialStore>(daymark::nativeCredentialStore());
    auto state = std::make_shared<AuthorizationState>();
    const auto lifetime = std::weak_ptr(model.authorizationLifetime);
    auto* target = &model;
    auto sender = app.event_loop().sender();
    const auto deviceForWrites = services.device;
    const auto credentials = services.credentials;
    const auto iCloudStartupZone = model.zoneName.get();
    const bool systemPolicy = model.serverAccountsOnly();
    std::set<std::string, std::less<>> systemSources;
    try { if (systemPolicy && model.workspace) systemSources = model.workspace->systemGoogleSources(); }
    catch (...) { model.status.set("Could not read saved system calendar selections."); }
    const auto startupOwner = model.workspace ? model.workspace->owner() : std::string("daymark-local");
    const std::weak_ptr<CalendarWorkspace> selectionWorkspace = model.workspace;
    // Explicit sign-out clears both OAuth credentials and device-local source
    // selections. The system account itself and its calendars are untouched.
    model.setForgetCredentialsRequest([credentials, selectionWorkspace, systemPolicy] {
        bool failed = false;
        try { if (credentials) { credentials->invalidate(); credentials->clear(); } } catch (...) { failed = true; }
        try {
            if (systemPolicy) if (const auto workspace = selectionWorkspace.lock())
                for (const auto& id : workspace->systemGoogleSources()) workspace->setSystemGoogleSource(id, false);
        } catch (...) { failed = true; }
        if (failed) throw std::runtime_error("Could not clear saved account connections");
    });
    if (credentials || !systemSources.empty()) {

        // Read and refresh saved accounts without touching the UI or showing a browser.
        const auto startupRevision = state->revision.load();
        const auto credentialGeneration = credentials ? credentials->generation() : 0;
        const auto submitted = app.workers().post([credentials, services, readClientFile, state, startupRevision, credentialGeneration, lifetime, target, sender, iCloudStartupZone, systemPolicy, systemSources, startupOwner] {
            struct Snapshot {
                std::shared_ptr<CalendarSession> session;
                std::string accountId;
                std::vector<iiCalendarIntegration::CalendarObject> calendars;
                std::optional<std::vector<iiCalendarIntegration::RemoteTask>> tasks;
                std::string systemSource;
            };
            try {
                std::optional<daymark::OAuthStoredWorkspace> saved;
                bool credentialFailure = false;
                try { if (credentials) saved = credentials->load(); }
                catch (...) { credentialFailure = true; }
                if (state->revision.load() != startupRevision) return;
                if (!saved && systemSources.empty()) {
                    if (credentialFailure) (void)sender.post([state, startupRevision, lifetime, target] {
                        if (!lifetime.expired() && state->revision.load() == startupRevision) {
                            target->status.set("Could not access saved calendar credentials.");
                            target->workspaceMessage.set(target->status.get());
                        }
                    });
                    return;
                }
                const iiCalendarIntegration::CalendarWorkspaceIdentity identity = saved ?
                    iiCalendarIntegration::CalendarWorkspaceIdentity{saved->nameSpace, saved->ownerId, saved->deviceId} :
                    iiCalendarIntegration::CalendarWorkspaceIdentity{"com.iisacc.daymark", startupOwner, "daymark-system-calendar"};
                std::vector<Snapshot> restored;
                bool failed = credentialFailure;
                if (saved) for (const auto& record : saved->accounts) {
                    if (state->revision.load() != startupRevision) return;
                    try {
                        // Preserve legacy credentials in secure storage, but never
                        // contact Google with them under the system-calendar policy.
                        if (systemPolicy && record.provider == daymark::OAuthProvider::Google) {
                            if (systemSources.empty()) failed = true;
                            continue;
                        }
                        if (record.provider == daymark::OAuthProvider::ICloudCalDAV) {
                            auto provider = std::make_shared<daymark::ICloudCalendarProvider>(record.clientId, record.refreshToken,
                                services.iCloudTransport ? services.iCloudTransport : daymark::iCloudHttpsTransport(), iCloudStartupZone);
                            if (provider->principal() != record.subject) throw std::runtime_error("Saved iCloud identity changed");
                            auto session = std::make_shared<CalendarSession>(); session->openWorkspace(identity);
                            auto account = session->connect({record.subject, "icloud", record.clientId}, provider, initialWindow(false));
                            if (state->revision.load() != startupRevision) return;
                            restored.push_back({session, account.id, session->calendars(account.id), {}});
                            continue;
                        }
                        const bool google = record.provider == daymark::OAuthProvider::Google;
                        auto config = providerConfig(google, services, readClientFile);
                        if (config.clientId != record.clientId) throw std::runtime_error("Saved client no longer matches");
                        // A rotated token stays in memory until its provider identity
                        // has been compared with the saved subject.
                        auto pendingRefresh = std::make_shared<std::string>();
                        auto tokens = daymark::OAuthTokens::restore(config, record.refreshToken,
                            [pendingRefresh](std::string_view refresh) { *pendingRefresh = refresh; }, services.oauthPost);
                        auto session = std::make_shared<CalendarSession>(); session->openWorkspace(identity);
                        auto token = [tokens] { return tokens->accessToken(); };
                        auto account = google ? session->restoreGoogle(record.subject, token, services.calendarTransport, initialWindow(false))
                                              : session->restoreMicrosoft(record.subject, token, services.calendarTransport, initialWindow(false));
                        if (state->revision.load() != startupRevision) return;
                        daymark::OAuthStoredWorkspace workspace{saved->nameSpace, saved->ownerId, saved->deviceId, {}};
                        daymark::OAuthStoredAccount identityRecord{record.provider, record.subject, record.clientId, {}};
                        tokens->retainRefreshToken([credentials, credentialGeneration, workspace, record = std::move(identityRecord)](std::string_view refresh) {
                            auto updated = record; updated.refreshToken = std::string(refresh); credentials->upsertIfCurrent(credentialGeneration, workspace, updated);
                        });
                        Snapshot result{session, account.id, session->calendars(account.id), {}};
                        try { result.tasks = session->readTasks(account.id); } catch (...) { failed = true; }
                        restored.push_back(std::move(result));
                    } catch (...) { failed = true; }
                }
                if (!systemSources.empty()) {
                    try {
                        if (!services.device->available() || services.device->authorization() != iiCalendarIntegration::AppleCalendarAuthorization::FullAccess)
                            throw std::runtime_error("System calendar access is unavailable");
                        const auto available = services.device->sources();
                        for (const auto& id : systemSources) {
                            if (state->revision.load() != startupRevision) return;
                            try {
                                if (std::none_of(available.begin(), available.end(), [&](const auto& source) { return source.id == id; }))
                                    throw std::runtime_error("Selected system calendar source is unavailable");
                                auto session = std::make_shared<CalendarSession>(); session->openWorkspace(identity);
                                auto account = services.device->connect(*session, id, initialWindow(true));
                                restored.push_back({session, account.id, session->calendars(account.id), {}, id});
                            } catch (...) { failed = true; }
                        }
                    } catch (...) { failed = true; }
                }
                (void)sender.post([state, startupRevision, lifetime, target, identity, restored = std::move(restored), failed]() mutable {
                    if (lifetime.expired() || state->revision.load() != startupRevision) return;
                    try {
                        target->reserveRestoredWorkspace(identity);
                        if (restored.empty() && failed) target->restoreLocalWorkspace(identity);
                        for (auto& item : restored) {
                            target->publishRestoredExternal(identity, item.session, item.accountId, std::move(item.calendars),
                                                            item.systemSource, !item.systemSource.empty());
                            if (item.tasks) target->publishExternalTasks(item.session, item.accountId, std::move(*item.tasks));
                        }
                        if (failed) {
                            target->status.set("Some saved accounts or tasks could not be restored. Reconnect to retry.");
                            target->workspaceMessage.set(target->status.get());
                        }
                    } catch (...) {
                        target->status.set("Could not restore the saved calendar workspace.");
                        target->workspaceMessage.set(target->status.get());
                    }
                });
            } catch (...) {
                (void)sender.post([state, startupRevision, lifetime, target] {
                    if (!lifetime.expired() && state->revision.load() == startupRevision) {
                        target->status.set("Could not access saved calendar credentials.");
                        target->workspaceMessage.set(target->status.get());
                    }
                });
            }
        });
        if (!submitted) {
            target->status.set("Could not start calendar account restoration.");
            target->workspaceMessage.set(target->status.get());
        }
    }
    // Synchronization reads one complete account snapshot on the existing worker.
    model.setExternalRefreshRequest([&app, sender, deviceForWrites](std::shared_ptr<CalendarSession> session, std::string account,
                                                   iiCalendarIntegration::TimeRange window, bool readTasks,
                                                   ExternalRefreshCompletion done) {
        auto completion = std::make_shared<ExternalRefreshCompletion>(std::move(done));
        if (app.workers().stats().workers == 0) {
            (*completion)(iiCalendarIntegration::ExternalCalendarErrorCode::Busy, {}, {}, false); return;
        }
        const auto submitted = app.workers().post([sender, session = std::move(session), account = std::move(account),
                                                    window, readTasks, completion, deviceForWrites] {
            try {
                auto objects = session->synchronize(account, window);
                std::optional<std::vector<iiCalendarIntegration::RemoteTask>> tasks;
                bool taskFailure = false;
                if (readTasks) {
                    bool isDevice = false;
                    for (const auto& connected : session->accounts())
                        if (connected.id == account) { isDevice = connected.providerId == "apple"; break; }
                    if (isDevice && deviceForWrites->remindersAuthorization() != iiCalendarIntegration::AppleCalendarAuthorization::FullAccess)
                        taskFailure = true;
                    else try { tasks = session->readTasks(account); } catch (...) { taskFailure = true; }
                }
                (void)sender.post([completion, objects = std::move(objects), tasks = std::move(tasks), taskFailure]() mutable {
                    (*completion)({}, std::move(objects), std::move(tasks), taskFailure);
                });
            } catch (const iiCalendarIntegration::ExternalCalendarError& error) {
                (void)sender.post([completion, code = error.code()] { (*completion)(code, {}, {}, false); });
            } catch (...) {
                (void)sender.post([completion] { (*completion)(iiCalendarIntegration::ExternalCalendarErrorCode::Transport, {}, {}, false); });
            }
        });
        if (!submitted) (*completion)(iiCalendarIntegration::ExternalCalendarErrorCode::Busy, {}, {}, false);
    });
    // A user-selected source is attached on the provider worker; restore never
    // opens a permission prompt and fails visibly if access was revoked.
    model.setExternalTaskSourceRequest([&app, sender](std::shared_ptr<CalendarSession> session, std::string account,
                                                     std::string source, ExternalTaskSourceCompletion done) {
        auto completion = std::make_shared<ExternalTaskSourceCompletion>(std::move(done));
        if (app.workers().stats().workers == 0) { (*completion)(iiCalendarIntegration::ExternalCalendarErrorCode::Busy); return; }
        const auto submitted = app.workers().post([sender, session = std::move(session), account = std::move(account), source = std::move(source), completion] {
            std::optional<iiCalendarIntegration::ExternalCalendarErrorCode> error;
            try { session->linkTaskSource(account, source); }
            catch (const iiCalendarIntegration::ExternalCalendarError& failure) { error = failure.code(); }
            catch (...) { error = iiCalendarIntegration::ExternalCalendarErrorCode::Transport; }
            (void)sender.post([completion, error] { (*completion)(error); });
        });
        if (!submitted) (*completion)(iiCalendarIntegration::ExternalCalendarErrorCode::Busy);
    });
    // A write performs only the selected provider operation. The returned event
    // snapshot is an owning in-memory copy, not another provider refresh.
    model.setExternalWriteRequest([&app, sender](ExternalCreationRequest request, ExternalCreationCompletion done) {
        auto completion = std::make_shared<ExternalCreationCompletion>(std::move(done));
        if (app.workers().stats().workers == 0) {
            (*completion)(iiCalendarIntegration::ExternalCalendarErrorCode::Busy, {}, {}); return;
        }
        auto submitted = app.workers().post([sender, request = std::move(request), completion]() mutable {
            try {
                const bool task = request.draft.kind == iiCalendarIntegration::EventKind::Task;
                auto saved = task ? request.session->createTask(request.accountId, request.calendarId, request.taskListId, request.draft,
                                                                request.confirmUnverifiedSource)
                                  : request.session->createEvent(request.accountId, request.calendarId, request.draft);
                auto objects = task ? std::vector<iiCalendarIntegration::CalendarObject>{} : request.session->calendars(request.accountId);
                (void)sender.post([completion, saved = std::move(saved), objects = std::move(objects)]() mutable {
                    (*completion)({}, std::move(saved), std::move(objects));
                });
            } catch (const iiCalendarIntegration::ExternalCalendarError& error) {
                (void)sender.post([completion, code = error.code()]() mutable { (*completion)(code, {}, {}); });
            } catch (const std::invalid_argument&) {
                (void)sender.post([completion]() mutable { (*completion)(iiCalendarIntegration::ExternalCalendarErrorCode::Unsupported, {}, {}); });
            } catch (...) {
                (void)sender.post([completion]() mutable { (*completion)(iiCalendarIntegration::ExternalCalendarErrorCode::Transport, {}, {}); });
            }
        });
        if (!submitted) (*completion)(iiCalendarIntegration::ExternalCalendarErrorCode::Busy, {}, {});
    });
    // One occurrence write runs on the same worker as provider reads and posts
    // only the owning snapshot back to the UI thread.
    model.setExternalUpdateRequest([&app, sender](ExternalUpdateRequest request, ExternalUpdateCompletion done) {
        auto completion = std::make_shared<ExternalUpdateCompletion>(std::move(done));
        if (app.workers().stats().workers == 0) { (*completion)(iiCalendarIntegration::ExternalCalendarErrorCode::Busy, {}, {}); return; }
        auto submitted = app.workers().post([sender, request = std::move(request), completion]() mutable {
            try {
                auto saved = request.session->updateOccurrenceIfUnchanged(request.accountId, request.calendarId, request.eventId, request.expected, request.change);
                auto objects = request.session->calendars(request.accountId);
                (void)sender.post([completion, saved = std::move(saved), objects = std::move(objects)]() mutable {
                    (*completion)({}, std::move(saved), std::move(objects));
                });
            } catch (const iiCalendarIntegration::ExternalCalendarError& error) {
                (void)sender.post([completion, code = error.code()]() mutable { (*completion)(code, {}, {}); });
            } catch (const std::invalid_argument&) {
                (void)sender.post([completion]() mutable { (*completion)(iiCalendarIntegration::ExternalCalendarErrorCode::Unsupported, {}, {}); });
            } catch (...) {
                (void)sender.post([completion]() mutable { (*completion)(iiCalendarIntegration::ExternalCalendarErrorCode::Transport, {}, {}); });
            }
        });
        if (!submitted) (*completion)(iiCalendarIntegration::ExternalCalendarErrorCode::Busy, {}, {});
    });
    // A provider deletion runs on the worker and publishes only its confirmed snapshot.
    model.setExternalDeleteRequest([&app, sender](ExternalDeleteRequest request, ExternalDeleteCompletion done) {
        auto completion = std::make_shared<ExternalDeleteCompletion>(std::move(done));
        if (app.workers().stats().workers == 0) { (*completion)(iiCalendarIntegration::ExternalCalendarErrorCode::Busy, {}); return; }
        auto submitted = app.workers().post([sender, request = std::move(request), completion]() mutable {
            try {
                request.session->deleteOccurrenceIfUnchanged(request.accountId, request.calendarId, request.eventId, request.expected);
                auto objects = request.session->calendars(request.accountId);
                (void)sender.post([completion, objects = std::move(objects)]() mutable { (*completion)({}, std::move(objects)); });
            } catch (const iiCalendarIntegration::ExternalCalendarError& error) {
                (void)sender.post([completion, code = error.code()] { (*completion)(code, {}); });
            } catch (const std::invalid_argument&) {
                (void)sender.post([completion] { (*completion)(iiCalendarIntegration::ExternalCalendarErrorCode::Unsupported, {}); });
            } catch (...) {
                (void)sender.post([completion] { (*completion)(iiCalendarIntegration::ExternalCalendarErrorCode::Transport, {}); });
            }
        });
        if (!submitted) (*completion)(iiCalendarIntegration::ExternalCalendarErrorCode::Busy, {});
    });
    model.setExternalTaskMutationRequest([&app, sender](ExternalTaskMutationRequest request, ExternalTaskMutationCompletion done) {
        auto completion = std::make_shared<ExternalTaskMutationCompletion>(std::move(done));
        if (app.workers().stats().workers == 0) { (*completion)(iiCalendarIntegration::ExternalCalendarErrorCode::Busy, {}); return; }
        auto submitted = app.workers().post([sender, request = std::move(request), completion]() mutable {
            try {
                std::optional<iiCalendarIntegration::RemoteTask> saved;
                if (request.deleting) request.session->deleteTask(request.accountId, request.expected);
                else saved = request.session->updateTask(request.accountId, request.expected, request.change);
                (void)sender.post([completion, saved = std::move(saved)]() mutable { (*completion)({}, std::move(saved)); });
            } catch (const iiCalendarIntegration::ExternalCalendarError& error) {
                (void)sender.post([completion, code = error.code()] { (*completion)(code, {}); });
            } catch (const std::invalid_argument&) {
                (void)sender.post([completion] { (*completion)(iiCalendarIntegration::ExternalCalendarErrorCode::Unsupported, {}); });
            } catch (...) {
                (void)sender.post([completion] { (*completion)(iiCalendarIntegration::ExternalCalendarErrorCode::Transport, {}); });
            }
        });
        if (!submitted) (*completion)(iiCalendarIntegration::ExternalCalendarErrorCode::Busy, {});
    });
    model.setExternalTaskListsRequest([&app, sender, deviceForWrites, lifetime](std::shared_ptr<CalendarSession> session, std::string account,
                                                                      std::string provider, ExternalTaskListsCompletion done) {
        auto completion = std::make_shared<ExternalTaskListsCompletion>(std::move(done));
        auto submit = [&app, sender, session = std::move(session), account = std::move(account), completion, lifetime]() mutable {
            if (lifetime.expired()) return;
            if (!session->isOpen()) { (*completion)(iiCalendarIntegration::ExternalCalendarErrorCode::StaleSession, {}); return; }
            if (app.workers().stats().workers == 0) {
                (*completion)(iiCalendarIntegration::ExternalCalendarErrorCode::Busy, {}); return;
            }
            auto submitted = app.workers().post([sender, session, account, completion]() mutable {
                try {
                    auto lists = session->taskLists(account);
                    (void)sender.post([completion, lists = std::move(lists)]() mutable { (*completion)({}, std::move(lists)); });
                } catch (const iiCalendarIntegration::ExternalCalendarError& error) {
                    (void)sender.post([completion, code = error.code()]() mutable { (*completion)(code, {}); });
                } catch (...) {
                    (void)sender.post([completion]() mutable { (*completion)(iiCalendarIntegration::ExternalCalendarErrorCode::Transport, {}); });
                }
            });
            if (!submitted) (*completion)(iiCalendarIntegration::ExternalCalendarErrorCode::Busy, {});
        };
        if (provider != "apple") { submit(); return; }
        using Permission = iiCalendarIntegration::AppleCalendarAuthorization;
        const auto permission = deviceForWrites->remindersAuthorization();
        if (permission == Permission::FullAccess) { submit(); return; }
        if (permission != Permission::NotDetermined) {
            (*completion)(iiCalendarIntegration::ExternalCalendarErrorCode::PermissionDenied, {});
            return;
        }
        deviceForWrites->requestRemindersAccess([sender, submit = std::move(submit), completion, lifetime](bool granted) mutable {
            if (lifetime.expired()) return;
            (void)sender.post([submit = std::move(submit), completion, granted, lifetime]() mutable {
                if (lifetime.expired()) return;
                if (granted) submit(); else (*completion)(iiCalendarIntegration::ExternalCalendarErrorCode::PermissionDenied, {});
            });
        });
    });
    model.cancelAuthorization = [state] { state->cancel(); };
    // CalDAV uses an app-specific password and does not request EventKit access.
    // All network work and the tentative credential remain outside the UI thread.
    model.setICloudRequest([state, lifetime, target, sender, credentials, transport = services.iCloudTransport, &app](std::string account, std::string password) {
        state->cancel();
        if (!credentials) { target->status.set("Secure credential storage is unavailable; iCloud cannot be connected."); return; }
        try {
            target->openExternalWorkspace({"com.iisacc.daymark", daymark::oauthRandom(), daymark::oauthRandom()});
            const auto identity = *target->externalWorkspaceIdentity();
            const auto session = target->externalSession;
            const auto displayZone = target->zoneName.get();
            const auto revision = state->revision.load();
            auto pending = std::make_shared<PendingCredential>(credentials,
                daymark::OAuthStoredWorkspace{identity.nameSpace, identity.ownerId, identity.deviceId, {}}, credentials->generation());
            state->pendingCredential = pending;
            if (app.workers().stats().workers == 0) { state->cancel(); target->status.set("Could not start the calendar worker."); return; }
            const auto submitted = app.workers().post([state, lifetime, target, sender, revision, session, pending,
                                                       account = std::move(account), password = std::move(password), transport, displayZone]() mutable {
                try {
                    auto provider = std::make_shared<daymark::ICloudCalendarProvider>(account, password,
                        transport ? transport : daymark::iCloudHttpsTransport(), displayZone);
                    const auto subject = provider->principal();
                    if (state->revision.load() != revision) return;
                    pending->bind({daymark::OAuthProvider::ICloudCalDAV, subject, account, {}});
                    pending->update(password);
                    auto attached = session->connect({subject, "icloud", account}, provider, initialWindow(false));
                    auto objects = session->calendars(attached.id);
                    (void)sender.post([state, lifetime, target, revision, session, pending, id = std::move(attached.id), objects = std::move(objects)]() mutable {
                        if (lifetime.expired() || state->revision.load() != revision) return;
                        try {
                            pending->commit();
                            state->pendingCredential.reset();
                            target->publishExternal(session, id, std::move(objects));
                            target->status.set("iCloud Calendar connected. Events are read-only; reminders and event alerts are not imported.");
                            target->workspaceMessage.set(target->status.get());
                        } catch (...) { target->status.set("Could not protect or publish the iCloud connection. Try again."); }
                    });
                } catch (const iiCalendarIntegration::ExternalCalendarError& error) {
                    (void)sender.post([state, lifetime, target, revision, code = error.code()] {
                        if (lifetime.expired() || state->revision.load() != revision) return;
                        if (state->pendingCredential) state->pendingCredential->cancel();
                        state->pendingCredential.reset();
                        target->status.set(code == iiCalendarIntegration::ExternalCalendarErrorCode::AuthenticationRequired ?
                            "iCloud did not accept the Apple Account or app-specific password." : providerMessage(code, false));
                    });
                } catch (...) {
                    (void)sender.post([state, lifetime, target, revision] {
                        if (lifetime.expired() || state->revision.load() != revision) return;
                        if (state->pendingCredential) state->pendingCredential->cancel();
                        state->pendingCredential.reset();
                        target->status.set("Could not connect to iCloud Calendar. Check the account and try again.");
                    });
                }
            });
            if (!submitted) { state->cancel(); target->status.set("Could not start the calendar worker."); }
        } catch (...) { state->cancel(); target->status.set("Could not start the iCloud connection."); }
    });
    model.setProviderRequest([state, lifetime, target, sender, services = std::move(services), readClientFile, &app](CalendarProvider provider) {
        state->cancel();
        target->deviceAccessNeedsSettings.set(false);
        const bool google = provider == CalendarProvider::Google;
        const bool systemGoogle = google && target->serverAccountsOnly();
        const bool apple = provider == CalendarProvider::ICloud || provider == CalendarProvider::Device || systemGoogle;
        daymark::OAuthConfig config{google ? daymark::OAuthProvider::Google : daymark::OAuthProvider::Microsoft, {}, {}};
        try {
            if (!apple) {
                // Re-read registration at the explicit attempt; it may have
                // appeared or been removed since the app was started.
                config = providerConfig(google, services, readClientFile);
                const bool enabled = directProviderEnabled(google, services, config);
                if (google) target->googleDirectAvailable.set(enabled); else target->outlookDirectAvailable.set(enabled);
                if (!enabled) {
                    target->status.set(std::string(calendarProviderName(provider)) + (target->serverAccountsOnly() ?
                        (config.clientId.empty() ? " sign-in needs a registered OAuth client configured for Daymark." :
                                                   " sign-in is disabled by the application host.") :
                        " direct sign-in is not available in this build."));
                    return;
                }
            }
        } catch (...) {
            if (google) target->googleDirectAvailable.set(false); else if (!apple) target->outlookDirectAvailable.set(false);
            target->status.set("Could not read Daymark OAuth settings. Check the configuration file."); return;
        }
        const auto route = systemGoogle ? (services.device->available() ? CalendarConnectionRoute::Device : CalendarConnectionRoute::Unsupported) :
            calendarConnectionRoute(provider, services.device->available(), !config.clientId.empty());
        if (route == CalendarConnectionRoute::Unsupported) {
            target->status.set(systemGoogle ? "Google system calendars require macOS. Add the account in Internet Accounts." :
                                              "iCloud Calendar through EventKit requires an Apple device."); return;
        }
        if (route == CalendarConnectionRoute::RegistrationRequired) {
            target->status.set(std::string(calendarProviderName(provider)) + " sign-in settings are missing in Daymark."); return;
        }
        const bool device = route == CalendarConnectionRoute::Device;
        try {
            // An attempt is isolated from published accounts. The view model
            // preserves the active workspace and retires only an older attempt.
            target->openExternalWorkspace({"com.iisacc.daymark", daymark::oauthRandom(),
                                           systemGoogle ? "daymark-system-calendar" : daymark::oauthRandom()});
            const auto revision = state->revision.load();
            const auto session = target->externalSession;
            // A permission page does not notify this view model when a user
            // changes its switch. Observe only an active, explicitly started
            // device recovery; restarting the existing route keeps all source
            // selection and cancellation checks in one place.
            auto startPermissionWatch = [state, lifetime, target, sender, source = services.device, revision, provider,
                                         interval = services.permissionRecheckInterval](bool afterProviderError = false) {
                if (lifetime.expired() || state->revision.load() != revision ||
                    !target->deviceAccessNeedsSettings.get() || state->permissionWatch.pending()) return;
                // A provider can reject access even while EventKit reports full
                // access. Retrying that same request on every tick would hide
                // the failure and never wait for an actual permission change.
                if (afterProviderError) {
                    try {
                        if (source->authorization() == iiCalendarIntegration::AppleCalendarAuthorization::FullAccess) {
                            target->status.set("Calendar access is allowed, but the calendar request failed. Use Try again.");
                            return;
                        }
                    } catch (...) {
                        target->status.set("Could not check calendar access automatically. Use Try again.");
                        return;
                    }
                }
                const auto scheduled = sender.every(interval, [weakState = std::weak_ptr(state), lifetime, target, source, revision, provider] {
                    const auto current = weakState.lock();
                    if (!current) return;
                    if (lifetime.expired() || current->revision.load() != revision) { stopPermissionWatch(current->permissionWatch); return; }
                    if (!target->deviceAccessNeedsSettings.get()) { stopPermissionWatch(current->permissionWatch); return; }
                    try {
                        if (source->authorization() != iiCalendarIntegration::AppleCalendarAuthorization::FullAccess) return;
                        stopPermissionWatch(current->permissionWatch);
                        if (provider == CalendarProvider::ICloud) target->connectICloud();
                        else if (provider == CalendarProvider::Google) target->connectGoogle();
                        else target->connectDevice();
                    } catch (...) {
                        stopPermissionWatch(current->permissionWatch);
                        target->status.set("Could not check calendar access automatically. Use Try again.");
                    }
                });
                if (scheduled) state->permissionWatch = scheduled.token;
                else target->status.set("Automatic permission check unavailable. After allowing access, use Try again.");
            };
            // Provider work starts after permission/authorization selection and
            // publishes on the UI loop only for the current attempt.
            auto submit = [state, lifetime, target, sender, revision, session, device, systemGoogle, deviceAccess = services.device, startPermissionWatch, &app](auto connect, std::string selectedDeviceSource = {}) {
                if (lifetime.expired() || state->revision.load() != revision) return;
                if (app.workers().stats().workers == 0) {
                    state->cancel(); target->status.set("Could not start the calendar worker."); return;
                }
                const auto submitted = app.workers().post([state, lifetime, target, sender, revision, session, device, systemGoogle, deviceAccess, startPermissionWatch, selectedDeviceSource = std::move(selectedDeviceSource),
                                                           connect = std::move(connect)]() mutable {
                    auto showFailure = [&](const char* message, bool permission = false) {
                        (void)sender.post([state, revision, lifetime, target, message, permission, startPermissionWatch] {
                            if (lifetime.expired() || state->revision.load() != revision) return;
                            if (state->pendingCredential) state->pendingCredential->cancel();
                            state->pendingCredential.reset();
                            state->attempt.reset();
                            target->deviceAccessNeedsSettings.set(permission);
                            target->status.set(message);
                            if (permission) startPermissionWatch(true);
                        });
                    };
                    try {
                        if (state->revision.load() != revision) return;
                        auto account = connect(*session, initialWindow(device));
                        auto calendars = session->calendars(account.id);
                        std::optional<std::vector<iiCalendarIntegration::RemoteTask>> tasks;
                        bool taskFailure = false;
                        if (systemGoogle) { /* This route contains calendar events only. */ }
                        else if (device && deviceAccess->remindersAuthorization() != iiCalendarIntegration::AppleCalendarAuthorization::FullAccess)
                            taskFailure = true;
                        else try { tasks = session->readTasks(account.id); }
                        catch (...) { taskFailure = true; }
                        (void)sender.post([state, revision, lifetime, target, session, id = std::move(account.id),
                                           calendars = std::move(calendars), tasks = std::move(tasks), taskFailure, device, systemGoogle, selectedDeviceSource]() mutable {
                            if (lifetime.expired() || state->revision.load() != revision) return;
                            try {
                                if (!device && state->pendingCredential) state->pendingCredential->commit();
                                state->pendingCredential.reset(); state->attempt.reset();
                                target->publishExternal(session, id, std::move(calendars), selectedDeviceSource, systemGoogle);
                                if (systemGoogle) {
                                    try { target->workspace->setSystemGoogleSource(selectedDeviceSource, true); }
                                    catch (...) { target->status.set("Calendar connected, but its source could not be saved for next time."); }
                                }
                                if (tasks) target->publishExternalTasks(session, id, std::move(*tasks));
                                if (taskFailure) target->status.set(device ? "Calendar connected. Allow Reminders access and verify the task source in Preferences to load tasks." :
                                                                            "Calendar connected, but tasks could not be loaded. Reconnect to retry.");
                            }
                            catch (...) {
                                if (state->pendingCredential) state->pendingCredential->cancel();
                                state->pendingCredential.reset(); state->attempt.reset();
                                target->status.set("Could not securely save or display the connected calendar.");
                            }
                        });
                    } catch (const daymark::OAuthDenied&) { showFailure("Calendar authorization was declined."); }
                    catch (const daymark::OAuthProviderError& error) { showFailure(daymark::oauthProviderIssueMessage(error.issue())); }
                    catch (const iiCalendarIntegration::ExternalCalendarError& error) {
                        const bool permission = device && (error.code() == iiCalendarIntegration::ExternalCalendarErrorCode::PermissionDenied ||
                            error.code() == iiCalendarIntegration::ExternalCalendarErrorCode::AuthenticationRequired);
                        showFailure(providerMessage(error.code(), device), permission);
                    }
                    catch (...) { showFailure("Could not connect the calendar. Check authorization and try again."); }
                });
                if (!submitted) { state->cancel(); target->status.set("Could not start the calendar worker."); }
            };

            if (device) {
                using Permission = iiCalendarIntegration::AppleCalendarAuthorization;
                const auto authorization = services.device->authorization();
                if (authorization == Permission::Denied || authorization == Permission::Restricted || authorization == Permission::WriteOnly) {
                    target->deviceAccessNeedsSettings.set(true);
                    target->status.set("Allow Daymark full access in System Settings > Privacy & Security > Calendars.");
                    startPermissionWatch();
                    return;
                }
                const auto source = services.device;
                const auto configuredId = provider == CalendarProvider::ICloud ? services.configuration("DAYMARK_APPLE_SOURCE_ID") : std::string{};
                auto enumerate = [state, revision, lifetime, target, sender, submit, source, configuredId, provider, startPermissionWatch, &app] {
                    if (lifetime.expired() || state->revision.load() != revision) return;
                    target->status.set("Finding calendar accounts on this device.");
                    if (app.workers().stats().workers == 0) {
                        state->cancel(); target->status.set("Could not start the calendar worker."); return;
                    }
                    const auto submitted = app.workers().post([state, revision, lifetime, target, sender, submit,
                                                               source, configuredId, provider, startPermissionWatch] {
                        try {
                            if (state->revision.load() != revision) return;
                            const auto sources = source->sources();
                            if (!configuredId.empty()) {
                                const auto id = chooseAppleCalendarSource(sources, configuredId);
                                (void)sender.post([state, revision, lifetime, submit, source, id] {
                                    if (lifetime.expired() || state->revision.load() != revision) return;
                                    submit([source, id](CalendarSession& current, iiCalendarIntegration::TimeRange window) {
                                        return source->connect(current, id, window);
                                    }, id);
                                });
                                return;
                            }
                            const auto calendars = source->sourceCalendars();
                            std::vector<DeviceCalendarSource> choices;
                            choices.reserve(sources.size());
                            for (const auto& item : sources) if (!item.id.empty()) {
                                DeviceCalendarSource choice{item.id, item.title};
                                choice.identity = "Source ID: " + item.id;
                                for (const auto& calendar : calendars) if (calendar.sourceId == item.id) {
                                    ++choice.calendarCount;
                                    if (!choice.calendarNames.empty()) choice.calendarNames += "\n";
                                    choice.calendarNames += calendar.title.empty() ? "Untitled calendar" : calendar.title;
                                }
                                choice.calendarSummary = std::to_string(choice.calendarCount) +
                                    (choice.calendarCount == 1 ? " calendar" : " calendars");
                                if (choice.calendarNames.empty()) choice.calendarNames = "No calendars";
                                choices.push_back(std::move(choice));
                            }
                            (void)sender.post([state, revision, lifetime, target, submit, source, provider, choices = std::move(choices)]() mutable {
                                if (lifetime.expired() || state->revision.load() != revision) return;
                                target->offerDeviceSources(provider, std::move(choices), [state, revision, submit, source](const DeviceCalendarSource& selected) {
                                    if (state->revision.load() != revision) return;
                                    const auto id = selected.id;
                                    submit([source, id](CalendarSession& current, iiCalendarIntegration::TimeRange window) {
                                        return source->connect(current, id, window);
                                    }, id);
                                });
                            });
                        } catch (const iiCalendarIntegration::ExternalCalendarError& error) {
                            const auto message = providerMessage(error.code(), true);
                            const bool permission = error.code() == iiCalendarIntegration::ExternalCalendarErrorCode::PermissionDenied ||
                                error.code() == iiCalendarIntegration::ExternalCalendarErrorCode::AuthenticationRequired;
                            (void)sender.post([state, revision, lifetime, target, message, permission, startPermissionWatch] {
                                if (!lifetime.expired() && state->revision.load() == revision) {
                                    target->deviceAccessNeedsSettings.set(permission);
                                    target->status.set(message);
                                    if (permission) startPermissionWatch(true);
                                }
                            });
                        } catch (...) {
                            (void)sender.post([state, revision, lifetime, target] {
                                if (!lifetime.expired() && state->revision.load() == revision)
                                    target->status.set("Could not find calendar accounts on this device.");
                            });
                        }
                    });
                    if (!submitted) { state->cancel(); target->status.set("Could not start the calendar worker."); }
                };
                if (authorization == Permission::FullAccess) {
                    enumerate();
                } else {
                    target->status.set("Allow calendar access to select an account on this device.");
                    source->requestAccess([state, revision, lifetime, target, sender, enumerate, startPermissionWatch](bool granted) mutable {
                        (void)sender.post([state, revision, lifetime, target, enumerate, granted, startPermissionWatch]() mutable {
                            if (lifetime.expired() || state->revision.load() != revision) return;
                            if (!granted) {
                                target->deviceAccessNeedsSettings.set(true);
                                target->status.set("Allow Daymark full access in System Settings > Privacy & Security > Calendars.");
                                startPermissionWatch();
                                return;
                            }
                            enumerate();
                        });
                    });
                }
                return;
            }

            auto attempt = std::make_shared<daymark::BrowserOAuth>(config, services.oauthPost);
            state->attempt = attempt;
            if (auto opened = services.openBrowser(attempt->url()); !opened) {
                state->cancel(); target->status.set("Could not open the sign-in page."); return;
            }
            target->status.set("Complete sign-in in your browser, then return to Daymark.");
            const auto identity = *target->externalWorkspaceIdentity();
            const auto credentialGeneration = services.credentials ? services.credentials->generation() : 0;
            std::shared_ptr<PendingCredential> provisional;
            if (services.credentials) {
                provisional = std::make_shared<PendingCredential>(services.credentials,
                    daymark::OAuthStoredWorkspace{identity.nameSpace, identity.ownerId, identity.deviceId, {}}, credentialGeneration);
                state->pendingCredential = provisional;
            }
            submit([state, revision, attempt, google, config, provisional,
                    transport = services.calendarTransport](CalendarSession& current, iiCalendarIntegration::TimeRange window) {
                const auto tokens = attempt->complete();
                if (state->revision.load() != revision)
                    throw iiCalendarIntegration::ExternalCalendarError(iiCalendarIntegration::ExternalCalendarErrorCode::StaleSession, "Authorization was replaced");
                auto credential = [tokens] { return tokens->accessToken(); };
                auto account = google ? current.connectGoogle(credential, transport, window) : current.connectMicrosoft(credential, transport, window);
                if (state->revision.load() != revision)
                    throw iiCalendarIntegration::ExternalCalendarError(iiCalendarIntegration::ExternalCalendarErrorCode::StaleSession, "Authorization was replaced");
                if (provisional) {
                    provisional->bind({config.provider, account.subject, config.clientId, {}});
                    tokens->retainRefreshToken([provisional](std::string_view refresh) { provisional->update(refresh); });
                }
                return account;
            });
        } catch (...) {
            state->cancel(); target->status.set("Could not start calendar authorization.");
        }
    });
}
