#pragma once
#include <iiSDKCore>
#include <iiGUI>
#include <LVUI/ListItemSelector.h>
#include "CalendarBackground.h"
#include "CalendarAvailability.h"
#include "CalendarDrag.h"
#include "CalendarProvider.h"
#include "CalendarSession.h"
#include "CalendarSettings.h"
#include "CalendarPresentation.h"
#include "CalendarAdditionalTimeZone.h"
#include "CalendarPickers.h"
#include "CalendarWorkspace.h"
#include "CalendarLocationMap.h"
#include "CalendarIndicator.h"
#include "CalendarNotifications.h"
#include <algorithm>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <tuple>
#include <utility>
#include <vector>

struct CalendarEventRow final {
    std::string id, calendar, title, start, end;
    bool operator==(const CalendarEventRow&) const = default;
};

// Search rows are a bounded projection of local items and already-loaded
// connected snapshots. The identifier is resolved again before navigation.
struct CalendarSearchRow final {
    std::string id, title, detail;
    bool operator==(const CalendarSearchRow&) const = default;
};

struct CalendarYearRow final {
    std::string id;
    std::vector<CalendarMonthGrid> months;
    bool operator==(const CalendarYearRow&) const = default;
};

struct CalendarHour final {
    std::string id, label;
    bool operator==(const CalendarHour&) const = default;
};

// The three calendar grids and date picker share this ordered weekday label.
struct CalendarWeekdayLabel final {
    std::string id, shortLabel, longLabel;
    bool weekend = false;
    bool operator==(const CalendarWeekdayLabel&) const = default;
};

// A vertical row is either a selectable candidate or spacing in one day.
struct CalendarFreeSegment final {
    std::string id, label, accessibility;
    double height = 0;
    bool available = false;
    bool operator==(const CalendarFreeSegment&) const = default;
};
struct CalendarFreeColumn final {
    std::string id;
    double width = 0;
    std::vector<CalendarFreeSegment> segments;
    bool operator==(const CalendarFreeColumn&) const = default;
};

// One non-interactive outline and its status text, owned by the active gesture.
struct CalendarDragPreview final {
    bool visible = false, valid = false, allDay = false;
    double left = 0, top = 0, width = 0, height = 0;
    std::string label, message;
    bool operator==(const CalendarDragPreview&) const = default;
};

// Parsed chips stay together when a manual edit invalidates the description.
struct CalendarQuickPreview final {
    std::string date, time, location;
    [[nodiscard]] bool empty() const noexcept { return date.empty(); }
    bool operator==(const CalendarQuickPreview&) const = default;
};

// The inspector uses the selected occurrence's schedule and the event's metadata.
struct CalendarInspector final {
    std::string date, duration, calendar, location, notes, availability, repeat, alert;
    std::string priority, tags, progress, deadline, callUrl, linkedName, linkedUrl, updated, taskAction;
    int color = 0;
    bool operator==(const CalendarInspector&) const = default;
};

// A row identifies one source occurrence in a combined display. The view
// model owns the row snapshot; the action resolves the source again on click.
struct CalendarEventCopyRow final {
    std::string key, id, occurrenceStart, label;
    bool operator==(const CalendarEventCopyRow&) const = default;
};

// A sidebar entry is either an account heading or one calendar belonging to it.
// Calendar entries keep their original identifier for visibility actions.
struct CalendarSidebarRow final {
    std::string id, name, calendarId;
    int color = 0;
    bool account = false, visible = true;
    // The accessible name includes the permission; the visible label keeps a
    // dedicated, non-elided permission indicator next to the calendar name.
    std::string displayName;
    bool readOnly = false;
    bool operator==(const CalendarSidebarRow&) const = default;
};

// Read-only task row from a connected provider; key remains account-scoped.
struct CalendarConnectedTaskRow final {
    std::string key, title, detail;
    std::string groupId, groupTitle;
    std::optional<iiCalendarIntegration::Instant> date;
    // The verified account and list delimit a stable provider task identity.
    std::string accountId, listId;
    bool hidden = false, canHide = false, completed = false, canWrite = false, canEdit = false;
    bool operator==(const CalendarConnectedTaskRow&) const = default;
};

// A visual group owns copies of rows; its ID includes the actual source
// identity so same-named accounts and lists never collapse into one group.
struct CalendarTaskGroup final {
    std::string id, title;
    std::vector<CalendarDisplayItem> local;
    std::vector<CalendarConnectedTaskRow> connected;
    bool operator==(const CalendarTaskGroup&) const = default;
};

// One OS calendar source displayed for an explicit account-selection action.
struct DeviceCalendarSource final {
    std::string id, name;
    // EventKit supplies an opaque source ID, not a verified email address.
    std::string identity, calendarNames, calendarSummary;
    std::size_t calendarCount = 0;
    bool operator==(const DeviceCalendarSource&) const = default;
};

// Window operations are routed through the host without exposing it to LVUI.
enum class CalendarWindowAction { minimize, toggleMaximize, close };

// One write belongs to a specific published session, account and calendar.
struct ExternalCreationRequest final {
    std::shared_ptr<CalendarSession> session;
    std::string accountId, calendarId, taskListId;
    iiCalendarIntegration::Event draft;
    // Set only after the user confirms an unverified device source in the chooser.
    bool confirmUnverifiedSource = false;
};
using ExternalCreationCompletion = std::function<void(std::optional<iiCalendarIntegration::ExternalCalendarErrorCode>,
    iiCalendarIntegration::Event, std::vector<iiCalendarIntegration::CalendarObject>)>;
// A single-occurrence write is scoped to the account attachment that produced it.
struct ExternalUpdateRequest final {
    std::shared_ptr<CalendarSession> session;
    std::string accountId, calendarId, eventId;
    iiCalendarIntegration::EventOccurrenceUpdate change;
    // The account compares this snapshot immediately before the provider write.
    iiCalendarIntegration::Event expected;
};
using ExternalUpdateCompletion = ExternalCreationCompletion;
// The selected account and immutable event snapshot travel together to the worker.
struct ExternalDeleteRequest final {
    std::shared_ptr<CalendarSession> session;
    std::string accountId, calendarId, eventId;
    iiCalendarIntegration::Event expected;
};
using ExternalDeleteCompletion = std::function<void(std::optional<iiCalendarIntegration::ExternalCalendarErrorCode>,
    std::vector<iiCalendarIntegration::CalendarObject>)>;
struct ExternalTaskMutationRequest final {
    std::shared_ptr<CalendarSession> session;
    std::string accountId;
    iiCalendarIntegration::RemoteTask expected;
    iiCalendarIntegration::RemoteTaskUpdate change;
    bool deleting = false;
};
using ExternalTaskMutationCompletion = std::function<void(std::optional<iiCalendarIntegration::ExternalCalendarErrorCode>,
    std::optional<iiCalendarIntegration::RemoteTask>)>;
using ExternalTaskListsCompletion = std::function<void(std::optional<iiCalendarIntegration::ExternalCalendarErrorCode>,
    std::vector<iiCalendarIntegration::RemoteTaskList>)>;
using ExternalTaskSourceCompletion = std::function<void(std::optional<iiCalendarIntegration::ExternalCalendarErrorCode>)>;
// A refresh returns one complete calendar snapshot and, when requested, tasks.
using ExternalRefreshCompletion = std::function<void(std::optional<iiCalendarIntegration::ExternalCalendarErrorCode>,
    std::vector<iiCalendarIntegration::CalendarObject>, std::optional<std::vector<iiCalendarIntegration::RemoteTask>>, bool)>;

struct LoginViewModel final {
    using WidgetLookup = std::function<ii::core::Result<ii::gui::Widget>(std::string_view)>;

    struct State final { ii::core::Observable<std::string> status{"Preparing local calendars."}; };
    std::shared_ptr<State> state = std::make_shared<State>();
    ii::core::Observable<std::string>& status = state->status;
    ii::core::Observable<std::string> identifier{""}, localIdentity{""};
    // Preferences shows browser failures; the host supplies URL opening and
    // calendar authorization is not required.
    ii::core::Observable<std::string> privacyPolicyError{""};
    ii::core::Observable<std::string> calendarSearch{""}, calendarSearchMessage{""};
    ii::core::Observable<bool> calendarSearchActive{false};
    ii::core::Observable<std::vector<CalendarSearchRow>> calendarSearchResults{};
    ii::core::Observable<bool> localActive{false}, calendarModalOpen{false}, eventModalOpen{false};
    ii::core::Observable<bool> accountPickerOpen{false};
    // Transient UI-thread navigation request, consumed by the Preferences view.
    // It holds no credentials and is cleared if that window cannot be opened.
    ii::core::Observable<bool> accountConnectionRequested{false};
    ii::core::Observable<bool> deviceAvailable{false}, googleDirectAvailable{false}, outlookDirectAvailable{false};
    ii::core::Observable<bool> iCloudDirectAvailable{false};
    ii::core::Observable<bool> deviceAccessNeedsSettings{false};
    // Native controls occupy the leading area on macOS; client controls trail elsewhere.
    ii::core::Observable<bool> nativeWindowControls{false}, clientWindowControls{false};
    ii::core::Observable<bool> eventSaving{false}, taskListModalOpen{false}, eventExternalEditing{false}, eventOccurrenceEditing{false};
    ii::core::Observable<std::string> taskListMessage{""};
    ii::core::Observable<lvui::ListItemSelectorConfiguration> taskListChoices{};
    ii::core::Observable<bool> deviceSourcePickerOpen{false};
    ii::core::Observable<std::string> deviceSourcePrompt{""};
    ii::core::Observable<std::vector<DeviceCalendarSource>> deviceSources{};
    ii::core::Observable<std::string> modalMessage{""};
    ii::core::Observable<std::string> calendarName{""}, eventCalendar{""}, eventTitle{""}, eventStart{""}, eventEnd{""};
    ii::core::Observable<int> calendarColorChoice{calendarColorIndex("red")};
    const std::vector<std::string> calendarColorLabels = [] {
        std::vector<std::string> labels;
        for (const auto& option : calendarColorOptions) labels.emplace_back(option.label);
        return labels;
    }();
    // Separate projections keep picker controls synchronized with the canonical draft.
    ii::core::Observable<std::string> eventStartDate{""}, eventStartTime{""}, eventEndDate{""}, eventEndTime{""};
    CalendarDatePickerViewModel datePicker;
    CalendarTimePickerViewModel timePicker;
    ii::core::Observable<std::string>& datePickerHeading = datePicker.heading;
    ii::core::Observable<std::vector<CalendarPickerDay>>& datePickerDays = datePicker.days;
    ii::core::Observable<int>& timePickerHour = timePicker.hour;
    ii::core::Observable<int>& timePickerMinute = timePicker.minute;
    const std::vector<std::string>& timePickerHours = timePicker.hours;
    const std::vector<std::string>& timePickerMinutes = timePicker.minutes;
    ii::core::Observable<std::string> eventQuickInput{""};
    ii::core::Observable<CalendarQuickPreview> eventQuickPreview{};
    // A malformed apparent schedule must be corrected or explicitly accepted as a title.
    ii::core::Observable<std::string> eventQuickMessage{""};
    ii::core::Observable<bool> eventQuickNeedsReview{false}, eventQuickTitleVisible{false}, eventDetailsOpen{false};
    ii::core::Observable<std::string> eventLocation{""}, eventNotes{""}, eventEditingId{""};
    // Optional personal details stay in the draft while Details is folded.
    ii::core::Observable<std::string> eventPriority{"0"}, eventProgress{"0"}, eventDeadline{""}, eventTags{""}, eventReferenceURL{""};
    ii::core::Observable<std::string> eventRepeatInterval{"1"}, eventRepeatCount{""}, eventRepeatHint{""}, eventAlertHint{""};
    ii::core::Observable<bool> eventPersonalEnabled{true}, eventProgressEditable{true};
    ii::core::Observable<std::string> eventModalTitle{"New event"}, eventModalAction{"Add event"};
    ii::core::Observable<std::string> eventStartLabel{"Starts"}, eventEndLabel{"Ends"};
    ii::core::Observable<std::string> eventZoneLabel{""};
    ii::core::Observable<bool> eventAllDay{false}, eventTask{false}, eventIsEvent{true}, eventBusy{true};
    // A provider task has no calendar availability field to edit or persist.
    ii::core::Observable<bool> eventAvailabilityEnabled{true};
    ii::core::Observable<int> availabilityIndex{0}, repeatIndex{0};
    ii::core::Observable<lvui::ListItemSelectorConfiguration> calendarChoices{}, alertChoices{};
    ii::core::Observable<bool> useCalendarNameField{false};
    const std::vector<std::string> availabilityOptions{"Busy", "Free"};
    const std::vector<std::string> repeatOptions{"Does not repeat", "Daily", "Weekly", "Monthly", "Yearly"};
    ii::core::Observable<std::vector<LocalCalendar>> calendars{std::vector<LocalCalendar>{}};
    ii::core::Observable<std::vector<CalendarEventRow>> events{std::vector<CalendarEventRow>{}};
    ii::core::Observable<bool> showDay{false}, showWeek{true}, showMonth{false}, showYear{false}, showTimeline{true};
    ii::core::Observable<bool> hasSelectedEvent{false}, hasTasks{false}, selectedEventEditable{false}, hasSelectedEventCopies{false}, selectedHidden{false};
    ii::core::Observable<double> allDayHeight{32.0};
    ii::core::Observable<double> columnHeight{860.0};
    ii::core::Observable<CalendarBackgroundGrid> backgroundGrid{calendarBackgroundGrid(1600, 960)};
    const std::shared_ptr<const ii::gui::RasterImage> backgroundTile = calendarBackgroundTile();
    ii::core::Observable<std::string> viewHeading{""}, monthHeading{""}, zoneName{""}, zoneOffset{""}, zoneLabel{""};
    // The optional secondary axis is scoped to the selected date and owns its labels.
    ii::core::Observable<bool> showAdditionalTimeZone{false};
    ii::core::Observable<double> additionalTimeZoneWidth{0};
    ii::core::Observable<std::string> additionalTimeZoneHeading{""}, additionalTimeZoneDate{""};
    ii::core::Observable<std::vector<CalendarAdditionalHour>> additionalTimeZoneHours{};
    ii::core::Observable<std::string> calendarSummary{""}, tasksSummary{""};
    ii::core::Observable<std::string> workspaceMessage{"Local workspace"};
    ii::core::Observable<CalendarDragPreview> dragPreview{};
    ii::core::Observable<std::string> dragFeedback{""}, moveConfirmDetail{""};
    ii::core::Observable<bool> moveConfirmOpen{false};
    // Confirmation state belongs to the exact local snapshot captured on open.
    ii::core::Observable<bool> deleteConfirmOpen{false};
    ii::core::Observable<bool> deleteCanChooseSeries{false};
    ii::core::Observable<bool> deleteConfirmCanSubmit{true};
    ii::core::Observable<bool> connectedTaskDialogOpen{false}, connectedTaskDeleting{false}, connectedTaskSaving{false}, connectedTaskCanSubmit{true};
    // Local overrides never change the provider snapshot or imply sync.
    ii::core::Observable<bool> personalDialogOpen{false}, personalDialogIsTask{false}, selectedConnected{false};
    ii::core::Observable<std::string> personalPriority{""}, personalProgress{""}, personalDeadline{""}, personalTags{""}, personalURL{""}, personalError{""};
    ii::core::Observable<std::string> connectedTaskTitle{""}, connectedTaskNotes{""}, connectedTaskError{""}, connectedTaskDeleteNotice{""};
    ii::core::Observable<std::string> connectedTaskStart{""}, connectedTaskDue{""}, connectedTaskScheduleNotice{""};
    ii::core::Observable<int> connectedTaskRepeatIndex{0};
    ii::core::Observable<bool> connectedTaskRepeatEnabled{false}, connectedTaskStartEnabled{true};
    const std::vector<std::string> connectedTaskRepeatOptions{"Does not repeat", "Daily", "Weekly", "Monthly", "Yearly", "Custom (keep existing)"};
    ii::core::Observable<std::string> deleteConfirmTitle{""}, deleteConfirmDetail{""}, deleteConfirmDetailSecondary{""}, deleteConfirmAction{""}, deleteConfirmError{""};
    // The receipt is published only after a local or provider-confirmed write.
    ii::core::Observable<std::string> saveReceipt{""};
    ii::core::Observable<double> canvasBodyHeight{756};
    ii::core::Observable<std::string> selectedEventId{""}, selectedTitle{""};
    ii::core::Observable<std::string> selectedHideAction{"Hide item"};
    ii::core::Observable<CalendarInspector> inspector{};
    ii::core::Observable<std::vector<CalendarEventCopyRow>> selectedEventCopies{};
    ii::core::Observable<std::vector<CalendarFavoriteTimeZone>> selectedFavoriteTimes{};
    ii::core::Observable<bool> hasSelectedFavoriteTimes{false}, favoriteAllDayNote{false};
    ii::core::Observable<bool> selectedCanBadge{false}, selectedBadgeVisible{false}, eventBadgeEditorOpen{false};
    ii::core::Observable<std::string> selectedBadge{""}, eventBadgeDraft{""}, eventBadgeError{""};
    ii::core::Observable<std::vector<CalendarVisibilityRow>> calendarRows{std::vector<CalendarVisibilityRow>{}};
    ii::core::Observable<std::vector<CalendarSidebarRow>> sidebarRows{};
    ii::core::Observable<std::vector<CalendarWeekRow>> monthWeeks{std::vector<CalendarWeekRow>{}};
    ii::core::Observable<std::vector<CalendarWeekRow>> mainMonthWeeks{};
    ii::core::Observable<std::vector<CalendarDayCell>> monthDays{std::vector<CalendarDayCell>{}};
    ii::core::Observable<std::vector<CalendarDayCell>> mainMonthDays{};
    ii::core::Observable<std::vector<CalendarWeekdayLabel>> weekdays{};
    ii::core::Observable<double> mainMonthHeight{696.0};
    ii::core::Observable<double> monthGridWidth{CalendarGrid::width};
    ii::core::Observable<double> workdayOffset{8.0 * CalendarGrid::hourHeight}, workdayHeight{10.0 * CalendarGrid::hourHeight};
    ii::core::Observable<bool> showWeekNumbers{false};
    ii::core::Observable<bool> organizeTasksByList{false};
    // Selects among the LVUI typography roles used for event and task text.
    ii::core::Observable<int> eventTextSize{1};
    ii::core::Observable<CalendarViewPreferences> viewPreferences{};
    ii::core::Observable<CalendarCreationPreferences> creationPreferences{};
    ii::core::Observable<CalendarSetState> calendarSets{};
    // The map adapter is supplied by the host; no location or network request
    // begins until the user enables maps for a selected event with a location.
    ii::core::Observable<bool> locationMapsSupported{false}, locationMapEligible{false}, locationMapLoading{false}, hasLocationMap{false};
    ii::core::Observable<std::string> locationMapResolved{""}, locationMapStatus{""}, locationMapAttributionURL{""};
    ii::core::Observable<std::shared_ptr<const ii::gui::RasterImage>> locationMapImage{};
    // The host supplies the native effect and its distinct platform capabilities.
    ii::core::Observable<bool> indicatorDateSupported{false}, indicatorBadgeSupported{false}, indicatorStatusSupported{false};
    ii::core::Observable<bool> indicatorTextSupported{false}, indicatorActionSupported{false}, indicatorTextInTooltip{false};
    ii::core::Observable<std::string> indicatorStatus{""};
    ii::core::Observable<std::vector<CalendarMonthGrid>> yearMonths{std::vector<CalendarMonthGrid>{}};
    ii::core::Observable<std::vector<CalendarYearRow>> yearRows{std::vector<CalendarYearRow>{}};
    ii::core::Observable<std::vector<CalendarTimelineDay>> timeline{std::vector<CalendarTimelineDay>{}};
    ii::core::Observable<std::vector<CalendarLane>> timelineLanes{};
    ii::core::Observable<bool> findingFreeTime{false};
    ii::core::Observable<std::string> freeTimeMessage{""};
    ii::core::Observable<std::vector<CalendarFreeColumn>> freeTimeColumns{};
    ii::core::Observable<std::vector<CalendarDisplayItem>> agenda{std::vector<CalendarDisplayItem>{}};
    ii::core::Observable<std::vector<CalendarAgendaGroup>> agendaGroups{};
    ii::core::Observable<std::vector<CalendarDisplayItem>> tasksToday{};
    ii::core::Observable<std::vector<CalendarConnectedTaskRow>> connectedTasks{};
    ii::core::Observable<std::vector<CalendarTaskGroup>> taskGroups{};
    ii::core::Observable<bool> hasTasksToday{false}, hasConnectedTasks{false};
    ii::core::Observable<double> nowOffset{0.0};
    ii::core::Observable<bool> showNow{false};
    // The auxiliary panels collapse when their full-width layout no longer fits.
    ii::core::Observable<bool> compactLayout{false}, showAccountsPanel{true}, showAgendaPanel{true}, showInspectorPanel{true};
    ii::core::Observable<double> gridWidth{CalendarGrid::width}, monthColumnWidth{CalendarGrid::width / 7};
    ii::core::Observable<double> yearMonthWidth{254}, canvasWidth{842}, columnsWidth{1380};
    const double timeGutterWidth = CalendarGrid::timeGutter;
    // Both values follow the measured viewport and the persisted visible-hour count.
    ii::core::Observable<double> hourHeight{CalendarGrid::hourHeight};
    ii::core::Observable<double> dayHeight{CalendarGrid::dayHeight};
    std::vector<CalendarHour> hours;
    std::string eventDraftZone;
    std::unique_ptr<CalendarPresentation> presentation;
    std::shared_ptr<CalendarWorkspace> workspace;
    // Host selects durable storage; tests and the independent agent may stay in memory.
    void setWorkspaceFactory(std::function<std::shared_ptr<CalendarWorkspace>(std::string)> factory) {
        if (!factory || workspace || localActive.get()) throw std::invalid_argument("Workspace factory cannot be changed now");
        workspaceFactory_ = std::move(factory);
    }
    // Persist a complete validated change before updating the active calendar.
    [[nodiscard]] bool applyViewPreferences(const CalendarViewPreferences& preferences);
    // Replacing a sink retires its prior presentation. The host supplies a
    // fallback zone; updateIndicator consumes an explicit clock sample.
    void setIndicatorSink(std::function<ii::core::Result<void>(CalendarIndicatorPresentation)> sink,
                          CalendarIndicatorCapabilities capabilities, std::string fallbackZone);
    void updateIndicator(iiCalendarIntegration::Instant now);
    // Invalidate the last publication after an asynchronous native failure so
    // the next externally scheduled tick can retry the unchanged state.
    void indicatorEffectFailed();
    // Confirm that a clicked conference still belongs to the current visible
    // snapshot at the explicitly supplied time before opening any URL.
    [[nodiscard]] bool indicatorConferenceCurrent(std::string_view expected, iiCalendarIntegration::Instant now) const;
    // Commit defaults without mutating the current draft or any saved item.
    [[nodiscard]] bool applyCreationPreferences(const CalendarCreationPreferences& preferences);
    // Persist the complete catalog before applying it to the current display.
    [[nodiscard]] bool applyCalendarSets(const CalendarSetState& state);
    // Reset preference groups together while retaining all calendar and account data.
    [[nodiscard]] bool resetPreferences();
    // Name a concrete destination with its owning account for unambiguous selection.
    [[nodiscard]] std::string calendarDestinationLabel(const LocalCalendar& calendar) const;
    // Return the verified connected-account label or the local-device label.
    [[nodiscard]] std::string calendarOwnerLabel(const LocalCalendar& calendar) const { return calendarAccountLabel(calendar.accountId); }
    std::shared_ptr<CalendarSession> externalSession;
    // UI-thread lifetime sentinel and cancellation hook for pending authorization.
    std::shared_ptr<int> authorizationLifetime = std::make_shared<int>(0);
    std::function<void()> cancelAuthorization;
    // The host installs an authorization entry point, which must return promptly.
    void setProviderRequest(std::function<void(CalendarProvider)> request) { providerRequest_ = std::move(request); }
    // Set before the host opens its workspace. Built-in storage stays visible
    // and editable; only operating-system calendar account routes are excluded.
    void requireServerAccounts();
    [[nodiscard]] bool serverAccountsOnly() const noexcept { return serverAccountsOnly_; }
    // The host runs CalDAV authentication on its worker and owns the secret.
    void setICloudRequest(std::function<void(std::string, std::string)> request) { iCloudRequest_ = std::move(request); iCloudDirectAvailable.set(static_cast<bool>(iCloudRequest_)); }
    void connectICloudDirect(std::string account, std::string appPassword);
    // The host owns native window creation and supplies this nonblocking action.
    void setPreferencesRequest(std::function<void()> request) { preferencesRequest_ = std::move(request); }
    // Preferences requires a successfully opened local workspace.
    void openPreferences() { if (localActive.get() && preferencesRequest_) preferencesRequest_(); }
    // Ask the host to show the Preferences account chooser; never create or
    // mutate a calendar. An unavailable host is reported in the workspace.
    void openAccountConnection();
    // The host supplies synchronous window movement and the three desktop actions.
    void setWindowActions(std::function<ii::core::Result<void>()> drag,
                          std::function<ii::core::Result<void>(CalendarWindowAction)> action);
    // Only a primary mouse press on the dedicated empty surface starts a drag.
    [[nodiscard]] ii::core::Result<bool> windowDragInput(const ii::gui::WidgetInput& input);
    // Ask the owning host to minimize the application window.
    void minimizeWindow();
    // Ask the owning host to toggle between maximized and restored geometry.
    void toggleMaximizeWindow();
    // Request closing through the host's existing close-approval path.
    void closeWindow();
    // The host dispatches provider work away from the UI and invokes completions on the UI thread.
    void setExternalWriteRequest(std::function<void(ExternalCreationRequest, ExternalCreationCompletion)> request) { externalWriteRequest_ = std::move(request); }
    // Host runs this write off the UI thread and completes on the owner thread.
    void setExternalUpdateRequest(std::function<void(ExternalUpdateRequest, ExternalUpdateCompletion)> request) { externalUpdateRequest_ = std::move(request); }
    void setExternalDeleteRequest(std::function<void(ExternalDeleteRequest, ExternalDeleteCompletion)> request) { externalDeleteRequest_ = std::move(request); }
    void setExternalTaskMutationRequest(std::function<void(ExternalTaskMutationRequest, ExternalTaskMutationCompletion)> request) { externalTaskMutationRequest_ = std::move(request); }
    // The host schedules an owning plan and reports completion on the UI thread.
    void setNotificationRequest(std::function<void(CalendarNotificationPlan, std::function<void(bool, std::string)>)> request,
                                CalendarNotificationPolicy policy = {}) { notificationRequest_ = std::move(request); notificationPolicy_ = policy; }
    [[nodiscard]] std::function<void()> connectedTaskCompletionAction(std::string account, std::string list, std::string id);
    [[nodiscard]] std::function<void()> connectedTaskEditAction(std::string account, std::string list, std::string id);
    [[nodiscard]] std::function<void()> connectedTaskDeleteAction(std::string account, std::string list, std::string id);
    [[nodiscard]] std::function<void()> connectedTaskPersonalAction(std::string account, std::string list, std::string id);
    void openSelectedPersonalDetails();
    void savePersonalDetails();
    void cancelPersonalDetails();
    void personalPriorityEdited(std::string value) { personalPriority.set(std::move(value)); }
    void personalProgressEdited(std::string value) { personalProgress.set(std::move(value)); }
    void personalDeadlineEdited(std::string value) { personalDeadline.set(std::move(value)); }
    void personalTagsEdited(std::string value) { personalTags.set(std::move(value)); }
    void personalURLEdited(std::string value) { personalURL.set(std::move(value)); }
    void beginConnectedTaskEdit(const std::string& account, const std::string& list, const std::string& id);
    void beginConnectedTaskDelete(const std::string& account, const std::string& list, const std::string& id);
    void connectedTaskTitleEdited(std::string value) { connectedTaskTitle.set(std::move(value)); }
    void connectedTaskNotesEdited(std::string value) { connectedTaskNotes.set(std::move(value)); }
    void connectedTaskStartEdited(std::string value) { connectedTaskStart.set(std::move(value)); }
    void connectedTaskDueEdited(std::string value) { connectedTaskDue.set(std::move(value)); }
    void connectedTaskRepeatChosen(int index) { if (connectedTaskRepeatEnabled.get() && index >= 0 && index < 6) connectedTaskRepeatIndex.set(index); }
    void confirmConnectedTask();
    void cancelConnectedTask();
    // Schedule provider reads off the UI thread and deliver their result on it.
    void setExternalRefreshRequest(std::function<void(std::shared_ptr<CalendarSession>, std::string,
        iiCalendarIntegration::TimeRange, bool, ExternalRefreshCompletion)> request) { externalRefreshRequest_ = std::move(request); }
    void setExternalTaskListsRequest(std::function<void(std::shared_ptr<CalendarSession>, std::string, std::string, ExternalTaskListsCompletion)> request) { externalTaskListsRequest_ = std::move(request); }
    void setExternalTaskSourceRequest(std::function<void(std::shared_ptr<CalendarSession>, std::string, std::string, ExternalTaskSourceCompletion)> request) { externalTaskSourceRequest_ = std::move(request); }
    // Persist an explicitly approved source only after the current provider accepts it.
    void linkPreferenceReminderSource(std::string accountId, std::string sourceId, ExternalTaskSourceCompletion completion, bool persist = true);
    [[nodiscard]] bool hasLinkedReminderSource(const std::string& accountId) const;
    // An explicit preference action can enumerate one still-current account's writable lists.
    void requestPreferenceTaskLists(std::string accountId, ExternalTaskListsCompletion completion);
    // Identify the device Reminders permission route without inferring account identity.
    [[nodiscard]] bool taskAccountUsesReminders(const std::string& accountId) const;
    void taskListChosen(int index);
    void confirmTaskList();
    void cancelTaskList();
    // The host injects the operating-system action; errors stay on this screen.
    void setCalendarSettingsRequest(CalendarSettingsRequest request) {
        ++calendarSettingsGeneration_;
        calendarSettingsRequest_ = std::move(request);
    }
    void openCalendarSettings();
    void setPrivacyPolicyOpener(std::function<ii::core::Result<void>(std::string_view)> opener) {
        privacyPolicyOpener_ = std::move(opener);
    }
    void openPrivacyPolicy();
    // The separate Reminders permission action is injected by the host.
    void setRemindersSettingsRequest(std::function<ii::core::Result<void>()> request) { remindersSettingsRequest_ = std::move(request); }
    void openRemindersSettings();
    void connectDevice() { requestProvider(CalendarProvider::Device); }
    void connectICloud() { requestProvider(CalendarProvider::ICloud); }
    void connectOutlook() { requestProvider(CalendarProvider::Outlook); }
    void connectGoogle() { requestProvider(CalendarProvider::Google); }
    // Open the device's persistent local workspace without requiring a provider.
    // A failed open is reported to the caller-facing view and can be retried.
    void startLocalWorkspace();
    // Show source metadata; invoke the callback only after an explicit selection.
    void offerDeviceSources(CalendarProvider provider, std::vector<DeviceCalendarSource> sources,
                            std::function<void(const DeviceCalendarSource&)> selected);
    // A retained row callback is invalidated when its selection is cancelled or replaced.
    [[nodiscard]] std::function<void()> deviceSourceAction(std::string id);
    void cancelDeviceSourceSelection();
    // Start an isolated connection attempt using the current workspace identity.
    void openExternalWorkspace(iiCalendarIntegration::CalendarWorkspaceIdentity identity);
    // A stored workspace identity scopes all restored provider connections.
    [[nodiscard]] std::optional<iiCalendarIntegration::CalendarWorkspaceIdentity> externalWorkspaceIdentity() const { return externalIdentity_; }
    // Keep the saved workspace available for a later reconnect after an offline start.
    void reserveRestoredWorkspace(const iiCalendarIntegration::CalendarWorkspaceIdentity& identity);
    // If remote accounts are offline, reopen existing local calendars safely.
    void restoreLocalWorkspace(const iiCalendarIntegration::CalendarWorkspaceIdentity& identity);
    // Adopt a complete restored attachment only while the workspace remains current.
    void publishRestoredExternal(const iiCalendarIntegration::CalendarWorkspaceIdentity& identity,
                                 const std::shared_ptr<CalendarSession>& session, const std::string& accountId,
                                 std::vector<iiCalendarIntegration::CalendarObject> objects,
                                 std::string deviceSourceId = {}, bool systemGoogle = false);
    // Host clears persisted credentials on explicit user sign-out, not app exit.
    void setForgetCredentialsRequest(std::function<void()> request) { forgetCredentialsRequest_ = std::move(request); }
    // Publish a worker-produced snapshot on the UI thread after successful connection.
    void publishExternal(const std::shared_ptr<CalendarSession>& expectedSession, const std::string& accountId,
                         std::vector<iiCalendarIntegration::CalendarObject> objects, std::string deviceSourceId = {},
                         bool systemGoogle = false);
    // Commit a complete task read only if its account/session is still current.
    void publishExternalTasks(const std::shared_ptr<CalendarSession>& expectedSession, const std::string& accountId,
                              std::vector<iiCalendarIntegration::RemoteTask> tasks);
    // Remove one retired or disabled account from the visible workspace.
    void removeExternal(const std::shared_ptr<CalendarSession>& expectedSession, const std::string& accountId);
    // The picker never removes accounts that were already published.
    void openAccountPicker();
    // Distinguish a pending connection from published accounts when switching forms.
    [[nodiscard]] bool accountConnectionPending() const { return externalSession && !isConnectedSession(externalSession); }
    void cancelAccountPicker();
    // Retire connected accounts and credentials while retaining the local workspace.
    void disconnectAccounts();
    // Close every attached and pending session when the workspace is retired.
    void signOut();
    LoginViewModel();
    ~LoginViewModel();
    // Inject the native mount's public control lookup for viewport and menu actions.
    void setWidgetLookup(WidgetLookup lookup);
    void timelineAppeared(double width, double height);
    void resizeWorkspace(double width, double height);
    // Compact layout opens at most one secondary panel and keeps the grid visible.
    void toggleAccountsPanel();
    void toggleAgendaPanel();
    void toggleInspectorPanel();
    // Search only after current external snapshots have been refreshed.
    void toggleFreeTime();
    [[nodiscard]] std::function<void()> freeSlotAction(std::string id);
    [[nodiscard]] double timelineViewportHeight() const;
    void showTasks();
    [[nodiscard]] ii::gui::WidgetColor categoryColor(int index) const;
    [[nodiscard]] ii::gui::WidgetColor categorySurface(int index) const;
    [[nodiscard]] ii::gui::WidgetColor categoryInk(int index) const;
    // Use LVUI's green and red semantic accents for valid and rejected drops.
    [[nodiscard]] ii::gui::WidgetColor dragOutlineColor(bool valid) const;
    [[nodiscard]] ii::gui::WidgetColor quickAddBackdrop(ii::gui::WidgetColor color) const;
    void openSelectedActions();
    // Toggle local display metadata for the selected, exact occurrence.
    void toggleSelectedHidden();
    // Capture the local selection before opening a cancellable confirmation;
    // unsupported connected sources report an error without writing.
    void beginDeleteSelected();
    // Change only the pending confirmation scope; no item is modified here.
    void chooseDeleteSeries();
    // Revalidate workspace, selection and revision before committing deletion.
    // A stale selection or storage failure leaves the confirmation open.
    void confirmDeleteSelected();
    // Retire the pending confirmation without modifying calendar data.
    void cancelDeleteSelected();
    // Badge edits are bound to the selected occurrence and committed locally.
    void openSelectedBadgeEditor();
    void eventBadgeEdited(const std::string& value);
    void saveSelectedBadge();
    void cancelSelectedBadge();
    void openSelectedCall();
    void openSelectedWork();
    void checkClock(iiCalendarIntegration::Instant now);
    // Publish durable changes made by another Daymark process when no draft is active.
    void synchronizeWorkspace();
    void refreshCalendar();
    void selectDate(const std::string& date);
    void previous();
    void next();
    void previousMonth();
    void nextMonth();
    void goToday();
    void dayMode();
    void weekMode();
    void monthMode();
    void yearMode();
    void selectEvent(const std::string& id, const std::string& occurrenceStart = {});
    void toggleCalendar(const std::string& id);
    void editSelectedEvent();
    void createEvent();
    void eventAllDayEdited(bool value);
    void eventBusyEdited(bool value) { eventBusy.set(value); availabilityIndex.set(value ? 0 : 1); }
    void eventAvailabilityChosen(int index) { eventBusyEdited(index == 0); }
    void eventCalendarChosen(int index);
    void eventAlertChosen(int index);
    void eventRepeatChosen(int index);
    void eventPriorityEdited(std::string value) { eventPriority.set(std::move(value)); priorityEdited_ = true; }
    void eventProgressEdited(std::string value) { eventProgress.set(std::move(value)); progressEdited_ = true; }
    void eventDeadlineEdited(std::string value) { eventDeadline.set(std::move(value)); deadlineEdited_ = true; }
    void eventTagsEdited(std::string value) { eventTags.set(std::move(value)); tagsEdited_ = true; }
    void eventReferenceURLEdited(std::string value) { eventReferenceURL.set(std::move(value)); urlEdited_ = true; }
    void eventRepeatIntervalEdited(std::string value) { eventRepeatInterval.set(std::move(value)); intervalEdited_ = true; }
    void eventRepeatCountEdited(std::string value) { eventRepeatCount.set(std::move(value)); countEdited_ = true; }
    // Keep the draft type and its create/edit labels in sync when the segment changes.
    void eventTaskMode();
    void eventEventMode();
    [[nodiscard]] std::function<void()> dateAction(std::string date);
    [[nodiscard]] std::function<void()> eventAction(std::string id, std::string occurrenceStart);
    void calendarSearchEdited(std::string value);
    [[nodiscard]] std::function<void()> calendarSearchResultAction(std::string id);
    // Pointer coordinates are local to the captured timeline event surface.
    [[nodiscard]] std::function<ii::core::Result<bool>(const ii::gui::WidgetInput&)> eventDragAction(
        std::string id, std::string occurrenceStart, std::string laneId);
    // All-day chips use the same captured gesture with a date column as origin.
    [[nodiscard]] std::function<ii::core::Result<bool>(const ii::gui::WidgetInput&)> allDayDragAction(
        std::string id, std::string occurrenceStart, std::string dayId);
    // Confirm or discard a scoped occurrence move; neither method bypasses
    // the current workspace, calendar permission, or account-session checks.
    void confirmTimelineMove();
    void cancelTimelineMove();
    [[nodiscard]] std::function<void()> showDayAction(std::string date);
    [[nodiscard]] std::function<void()> showMonthAction(std::string date);
    // Bind a checkbox to its exact occurrence; the model owns the returned
    // callback and publishes storage failures on its owning UI thread.
    [[nodiscard]] std::function<void(bool)> taskAction(std::string id, std::string occurrence = {});
    // A callback is revalidated against the current connected-task snapshot.
    [[nodiscard]] std::function<void()> connectedTaskHiddenAction(std::string account, std::string list, std::string id);
    void toggleSelectedTask();
    [[nodiscard]] std::function<void(bool)> visibilityAction(std::string id);
    // The host supplies the clock and zone for the display-only startup calendar.
    // This does not open storage, authorize a provider, or schedule notifications.
    void initializeCalendarPreview(iiCalendarIntegration::Instant now, std::string timeZone);
    // The host retains ownership of clock/zone access. It is sampled again on
    // failed startup and while local storage is unavailable, including after a zone change.
    void setPreviewTimeSource(std::function<std::pair<iiCalendarIntegration::Instant, std::string>()> source) {
        previewTimeSource_ = std::move(source);
    }
    void initialize(ii::runtime::EventLoop& loop) {
        clockSender_ = loop.sender();
        (void)clockTick_.cancel();
        (void)workspaceSyncTick_.cancel();
        workspaceSyncTick_ = loop.every(std::chrono::seconds(2), [this] { synchronizeWorkspace(); }).token;
        clockTick_ = loop.every(std::chrono::seconds(30), [this] {
            if (!localActive.get() && previewTimeSource_) {
                const auto [now, zone] = previewTimeSource_();
                if (!presentation || zone != zoneName.get()) initializeCalendarPreview(now, zone);
                else checkClock(now);
            } else {
                const auto now = iiCalendarIntegration::Clock::sample().wallTime;
                if (localActive.get()) checkClock(now); else updateIndicator(now);
            }
        }).token;
    }
    void edited(std::string value){identifier.set(std::move(value));}
    void calendarEdited(std::string value){calendarName.set(std::move(value));}
    void eventCalendarEdited(std::string value);
    // A direct title edit accepts the visible schedule after a failed parse.
    void eventTitleEdited(std::string value);
    // The draft owns parsed values; failed apparent schedules require review.
    void eventQuickEdited(std::string value);
    // Accept the unparsed text explicitly without changing the displayed times.
    void useQuickTextAsTitle();
    // Fold only the controls, retaining all detailed draft values in the model.
    void toggleEventDetails();
    // Remove a confirmed-write receipt and return its space to the calendar.
    void dismissSaveReceipt();
    // Preserve the full API value while projecting the date and local time for the form.
    void eventStartEdited(std::string value);
    void eventEndEdited(std::string value);
    // Open the appropriate independent picker for a start or end control.
    void openStartDatePicker();
    void openEndDatePicker();
    void openStartTimePicker();
    void openEndTimePicker();
    // Navigate and choose a calendar date without changing the main calendar view.
    void previousPickerMonth();
    void nextPickerMonth();
    [[nodiscard]] std::function<void()> pickerDateAction(std::string date);
    // Stage a precise time, committing it only when Apply is activated.
    void pickerHourChosen(int index);
    void pickerMinuteChosen(int index);
    void applyTimePicker();
    void cancelTimePicker();
    // A manual location edit is no longer owned by the quick-entry parser.
    void eventLocationEdited(std::string value);
    void eventNotesEdited(std::string value){eventNotes.set(std::move(value));}
    void cancelCalendar(){calendarModalOpen.set(false);calendarName.set("");modalMessage.set("");}
    void cancelEvent();
    // Escape returns from list selection before discarding the underlying draft.
    void cancelEventDialog() { if (taskListModalOpen.get()) cancelTaskList(); else cancelEvent(); }
    void openCalendarModal(){if(!localActive.get()||!workspace||eventModalOpen.get()||moveConfirmOpen.get()||deleteConfirmOpen.get()||connectedTaskDialogOpen.get()||connectedTaskSaving.get())return;modalMessage.set("");calendarColorChoice.set(calendarColorIndex("red"));calendarModalOpen.set(true);}
    void openEventModal();
    // Open a new task using the same draft and calendar safeguards as a new event.
    void openTaskModal();
    void clearWorkspace();
    void calendarColorChosen(int index) { if (index >= 0 && static_cast<std::size_t>(index) < calendarColorOptions.size()) calendarColorChoice.set(index); }
    void createCalendar();
    // Preferences can create a calendar only while no other draft is open.
    [[nodiscard]] bool createCalendarFromPreferences(std::string name, int color);
    // Apply only Daymark-owned calendar changes after excluding open drafts.
    [[nodiscard]] bool renameCalendarFromPreferences(const std::string& id, std::string name);
    [[nodiscard]] bool deleteCalendarFromPreferences(const std::string& id,
        const std::vector<std::pair<std::string, std::uint64_t>>& confirmedItems);
    [[nodiscard]] bool restoreBackupFromPreferences(const std::filesystem::path& file, CalendarWorkspaceRevision confirmed);
    // Open a host-provided local workspace and publish its persisted calendars.
    void continueLocal();
    // The host owns the OS map service and dispatches completions on this thread.
    void setLocationMapRequest(CalendarMapRequestHandler handler, bool supported);
    void setMapAttributionOpener(std::function<ii::core::Result<void>(std::string_view)> opener);
    void locationMapViewportChanged(double width, double height);
    void retryLocationMap();
    void openMapAttribution();
private:
    // Publish one saved preference snapshot to the calendar and date picker.
    void publishViewPreferences(const CalendarViewPreferences& preferences);
    void refreshCalendarSearch();
    [[nodiscard]] bool saveLocalCalendar(std::string name, int color);
    void clearLocationMap();
    void cancelLocationMapRequest();
    void updateLocationMap(const std::optional<CalendarDisplayItem>& selected, const iiCalendarIntegration::Event* source);
    void requestLocationMap();
    CalendarMapRequestHandler locationMapRequest_;
    CalendarMapCancel locationMapCancel_;
    std::function<ii::core::Result<void>(std::string_view)> mapAttributionOpener_;
    std::optional<std::tuple<std::string, std::string, std::string>> locationMapKey_;
    std::uint64_t locationMapRevision_ = 0;
    unsigned locationMapWidth_ = 0, locationMapHeight_ = 0;
    bool locationMapRequested_ = false;
    bool quickOwnsTitle_ = false, quickOwnsLocation_ = false;
    // Dirty flags prevent unrelated edits from rewriting legacy metadata.
    bool priorityEdited_ = false, progressEdited_ = false, deadlineEdited_ = false, tagsEdited_ = false, urlEdited_ = false;
    bool intervalEdited_ = false, countEdited_ = false, alertEdited_ = false;
    // Clear only a quick-entry validation message, preserving task notices.
    void clearQuickValidationMessage();
    void publishSaveReceipt(std::string message);
    void updateCanvasBodyHeight();
    enum class SupportingPanel { Accounts, Agenda, Inspector };
    double workspaceWidth_ = 1600;
    void reflowWorkspace();
    void togglePanel(SupportingPanel panel);
    CalendarSettingsRequest calendarSettingsRequest_;
    // The user-selected iisacc policy is shared by every in-app entry point.
    const std::string privacyPolicyURL_{"https://iisacc.com/BuisnessInfo/PrivacyPolicy"};
    std::function<ii::core::Result<void>(std::string_view)> privacyPolicyOpener_;
    // A later click, retry or dismissal retires earlier asynchronous outcomes.
    std::uint64_t calendarSettingsGeneration_ = 0;
    std::function<ii::core::Result<void>()> remindersSettingsRequest_;
    // Seed a new event or task only after the workspace and calendar are valid.
    void openNewEntry(bool task);
    void updateEventDialogLabels();
    // The popup target is local to the current modal and never owns the draft.
    enum class PickerTarget { Start, End };
    PickerTarget datePickerTarget_ = PickerTarget::Start;
    PickerTarget timePickerTarget_ = PickerTarget::Start;
    void openDatePicker(PickerTarget target);
    void openTimePicker(PickerTarget target);
    void choosePickerDate(const std::string& date);
    [[nodiscard]] bool updatePickerDraft(PickerTarget target, const std::string& date, const std::string& time);
    void closePicker(std::string_view id);
    void updateDraftProjection(const std::string& value, ii::core::Observable<std::string>& date,
                               ii::core::Observable<std::string>& time);
    struct ConnectedCalendarSession final {
        std::shared_ptr<CalendarSession> session;
        iiCalendarIntegration::CalendarAccount account;
        std::optional<iiCalendarIntegration::TimeRange> loadedWindow;
        std::optional<iiCalendarIntegration::Instant> nextRefresh;
        // A failed account is held independently of periodic and explicit
        // refresh triggers. Other accounts remain eligible for synchronization.
        std::optional<iiCalendarIntegration::Instant> retryNotBefore;
        std::uint64_t refreshRequest = 0;
        bool availabilityRefreshFailed = false;
        std::string deviceSourceId;
        // EventKit is the transport; this explicit choice never authenticates
        // the source as Google or grants access to its Reminders data.
        bool systemGoogle = false;
        bool reminderRestoreStarted = false, taskSourceRefreshPending = false;
    };
    // Only successfully published attempts enter this map. A pending session is
    // isolated so cancellation or replacement cannot retire an existing account.
    std::map<std::string, ConnectedCalendarSession, std::less<>> connectedSessions_;
    std::map<std::string, std::vector<iiCalendarIntegration::RemoteTask>, std::less<>> externalTasks_;
    std::optional<iiCalendarIntegration::CalendarWorkspaceIdentity> externalIdentity_;
    [[nodiscard]] bool isConnectedSession(const std::shared_ptr<CalendarSession>& session) const;
    void closeExternalSessions();
    [[nodiscard]] std::vector<CalendarSidebarRow> makeSidebarRows(const std::vector<LocalCalendar>& calendars,
                                                                  const std::vector<CalendarVisibilityRow>& rows) const;
    void requestProvider(CalendarProvider provider);
    std::function<void(CalendarProvider)> providerRequest_;
    bool serverAccountsOnly_ = false;
    std::function<void(std::string, std::string)> iCloudRequest_;
    std::function<void()> preferencesRequest_;
    // Callbacks are copied before invocation because closing may retire this model.
    std::function<ii::core::Result<void>()> windowDrag_;
    std::function<ii::core::Result<void>(CalendarWindowAction)> windowAction_;
    // Report a failed host operation only while the model remains alive.
    void requestWindowAction(CalendarWindowAction action);
    std::function<std::shared_ptr<CalendarWorkspace>(std::string)> workspaceFactory_;
    // Only the startup workspace may accept a previously saved external
    // identity with a different legacy owner; this reference does not own it.
    std::weak_ptr<CalendarWorkspace> startupLocalWorkspace_;
    // Only the host can supply the current instant and system display zone.
    std::function<std::pair<iiCalendarIntegration::Instant, std::string>()> previewTimeSource_;
    void restoreCalendarPreview();
    std::function<void(std::shared_ptr<CalendarSession>, std::string, iiCalendarIntegration::TimeRange,
                       bool, ExternalRefreshCompletion)> externalRefreshRequest_;
    std::uint64_t refreshSequence_ = 0;
    std::vector<CalendarFreeSlot> currentFreeSlots_;
    bool freeTimeDraft_ = false;
    std::optional<iiCalendarIntegration::TimeRange> freeTimeDraftRange_;
    void refreshFreeTime(const std::vector<LocalCalendar>& calendars,
                         const std::vector<iiCalendarIntegration::Event>& events,
                         const std::vector<CalendarTimelineDay>& days);
    void chooseFreeSlot(const std::string& id);
    // Coalesce a running account read and retire results from replaced sessions.
    void refreshExternal(bool periodic, iiCalendarIntegration::Instant now, bool explicitRetry = false);
    // Construct through the selected host adapter, rejecting an empty result.
    [[nodiscard]] std::shared_ptr<CalendarWorkspace> makeWorkspace(std::string owner) const;
    std::function<void()> forgetCredentialsRequest_;
    // A token and callback belong to exactly one offered set of device sources.
    std::shared_ptr<int> deviceSourceSelection_;
    std::function<void(const DeviceCalendarSource&)> deviceSourceSelected_;
    void setViewMode(CalendarMode mode);
    // Capture and restore the top visible wall-clock hour when geometry changes.
    [[nodiscard]] std::optional<double> timelineScrollHour() const;
    void positionTimelineAtHour(double hour);
    void updateClockMarker(iiCalendarIntegration::Instant now);
    // Snapshot only already-visible events, preserving verified conference identity.
    void updateIndicatorEvents(const std::vector<CalendarDisplayItem>& items);
    std::function<ii::core::Result<void>(CalendarIndicatorPresentation)> indicatorSink_;
    std::vector<CalendarIndicatorEvent> indicatorEvents_;
    std::optional<CalendarIndicatorPresentation> publishedIndicator_;
    std::optional<iiCalendarIntegration::Instant> indicatorTime_;
    std::string indicatorFallbackZone_;
    // The host supplies time; automation never reads a clock or location itself.
    void updateCalendarSetSchedule(iiCalendarIntegration::Instant now);
    void refreshCalendarChoices();
    [[nodiscard]] CalendarCreationPreferences effectiveCreationPreferences() const;
    // Retain the actual destination even when multiple calendars share a name.
    void selectDraftCalendar(const LocalCalendar& calendar);
    [[nodiscard]] std::string calendarAccountLabel(const std::string& accountId) const;
    std::string eventCalendarId_, selectedOccurrenceStart_, eventEditingOccurrence_;
    // Editing owns an immutable baseline; the workspace and session remain owned
    // by the application and can invalidate the draft without losing its text.
    std::optional<iiCalendarIntegration::Event> eventEditingSnapshot_;
    std::weak_ptr<CalendarWorkspace> eventEditingWorkspace_;
    std::weak_ptr<CalendarSession> eventEditingSession_;
    struct PendingLocalDeletion final {
        std::weak_ptr<CalendarWorkspace> workspace;
        iiCalendarIntegration::Event event;
        std::string occurrence;
        bool series = false;
        std::weak_ptr<CalendarSession> session;
        std::string accountId;
    };
    std::optional<PendingLocalDeletion> pendingLocalDeletion_;
    std::uint64_t deleteGeneration_ = 0;
    std::function<void(ExternalDeleteRequest, ExternalDeleteCompletion)> externalDeleteRequest_;
    std::function<void(ExternalTaskMutationRequest, ExternalTaskMutationCompletion)> externalTaskMutationRequest_;
    std::function<void(CalendarNotificationPlan, std::function<void(bool, std::string)>)> notificationRequest_;
    CalendarNotificationPolicy notificationPolicy_;
    std::optional<CalendarNotificationPlan> notificationDesired_, notificationApplied_;
    std::optional<iiCalendarIntegration::Instant> nextNotificationPlan_;
    bool notificationPending_ = false;
    void publishNotificationPlan(CalendarNotificationPlan plan);
    std::optional<iiCalendarIntegration::RemoteTask> pendingConnectedTask_;
    struct PendingPersonalDetails final {
        CalendarHiddenItem key;
        CalendarPersonalDetails original;
        std::weak_ptr<CalendarWorkspace> workspace;
        std::optional<iiCalendarIntegration::Event> event;
        std::optional<iiCalendarIntegration::RemoteTask> task;
    };
    std::optional<PendingPersonalDetails> pendingPersonalDetails_;
    void beginPersonalDetails(CalendarHiddenItem key, std::optional<iiCalendarIntegration::Event> event,
                              std::optional<iiCalendarIntegration::RemoteTask> task);
    std::weak_ptr<CalendarSession> pendingConnectedTaskSession_;
    std::uint64_t connectedTaskGeneration_ = 0;
    std::string initialConnectedTaskStart_, initialConnectedTaskDue_;
    int initialConnectedTaskRepeat_ = 0;
    std::string activeConnectedTaskAccount_;
    [[nodiscard]] std::optional<iiCalendarIntegration::RemoteTask> connectedTask(const std::string& account, const std::string& list, const std::string& id) const;
    void submitConnectedTask(const iiCalendarIntegration::RemoteTask& task, iiCalendarIntegration::RemoteTaskUpdate change, bool deleting, bool dialog);
    void retireConnectedTaskRequest(const std::string& account);
    // A rejected native checkbox action must recreate only its row from the
    // unchanged source, since the widget owns its immediate pointer state.
    struct TaskCheckboxReset final { std::string id, occurrence; std::uint64_t generation = 0; };
    std::optional<TaskCheckboxReset> taskCheckboxReset_;
    std::uint64_t taskCheckboxGeneration_ = 0;
    std::string badgeEditorId_, badgeEditorOccurrence_;
    CalendarCreationPreferences draftCreationPreferences_;
    struct PendingExternalCreation final {
        ExternalCreationRequest request;
        std::shared_ptr<CalendarWorkspace> workspace;
        std::uint64_t generation = 0;
        // Capture the confirmed destination for a receipt even if the view refresh changes.
        std::string accountLabel, calendarLabel, taskListTitle;
    };
    std::optional<PendingExternalCreation> pendingExternalCreation_;
    struct PendingExternalUpdate final {
        ExternalUpdateRequest request;
        std::shared_ptr<CalendarWorkspace> workspace;
        std::uint64_t generation = 0;
        bool modal = false;
        std::string destinationLabel;
    };
    std::optional<PendingExternalUpdate> pendingExternalUpdate_;
    std::function<void(ExternalUpdateRequest, ExternalUpdateCompletion)> externalUpdateRequest_;
    void requestExternalUpdate(const LocalCalendar& calendar, const std::string& eventId,
                               iiCalendarIntegration::EventOccurrenceUpdate change,
                               const iiCalendarIntegration::Event& expected, bool modal);
    void cancelExternalUpdate(const std::string& accountId);
    std::vector<iiCalendarIntegration::RemoteTaskList> availableTaskLists_;
    std::string selectedTaskListId_;
    std::uint64_t externalCreationGeneration_ = 0;
    std::function<void(ExternalCreationRequest, ExternalCreationCompletion)> externalWriteRequest_;
    std::function<void(std::shared_ptr<CalendarSession>, std::string, std::string, ExternalTaskListsCompletion)> externalTaskListsRequest_;
    std::function<void(std::shared_ptr<CalendarSession>, std::string, std::string, ExternalTaskSourceCompletion)> externalTaskSourceRequest_;
    [[nodiscard]] bool externalCreationCurrent(const PendingExternalCreation& pending) const;
    void requestExternalCreation(const LocalCalendar& calendar, const CalendarEventDraft& draft);
    void sendExternalCreation(PendingExternalCreation pending);
    void updateTaskNotice();
    void refreshAlertChoices(int minutes);
    // Coordinate one local completion and refresh; the workspace owns storage
    // and recurring occurrence mutation is revision-checked and atomic.
    void completeTask(const std::string& id, const std::string& occurrence, bool completed);
    void openWebLink(const std::string& url);
    struct TimelineDrag final {
        std::string id, occurrenceStart, laneId;
        std::uint64_t deviceId = 0;
        double x = 0, y = 0;
        CalendarDragContext context;
        LocalCalendar calendar;
        std::weak_ptr<CalendarWorkspace> workspace;
        std::weak_ptr<CalendarSession> session;
        // A weak, generation-specific widget handle avoids scanning the tree on every motion.
        std::optional<ii::gui::Widget> viewport;
    };
    std::optional<TimelineDrag> timelineDrag_;
    struct PendingTimelineMove final {
        TimelineDrag source;
        CalendarDragPlan plan;
    };
    std::optional<PendingTimelineMove> pendingTimelineMove_;
    // Revalidate the captured event, calendar, and session before any write.
    [[nodiscard]] bool timelineMoveCurrent(const TimelineDrag& source) const;
    void executeTimelineMove(PendingTimelineMove move);
    void reportTimelineMove(const std::string& message);
    // Read the injected viewport again if scrolling occurred during capture.
    void refreshTimelineDragViewport();
    [[nodiscard]] ii::core::Result<bool> timelineEventInput(const std::string& id, const std::string& occurrenceStart,
        const std::string& laneId, const ii::gui::WidgetInput& input);
    WidgetLookup widgets_;
    ii::runtime::EventLoop::Sender clockSender_;
    ii::runtime::TaskToken clockTick_, workspaceSyncTick_, scrollRequest_;
    bool timelinePositioned_ = false;
    int alertMinutes_ = -1;
    std::vector<CalendarReminder> reminders_;
    std::optional<iiCalendarIntegration::Instant> previousTick_;
};
