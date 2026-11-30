#pragma once
#include "LoginViewModel.h"
#include <LVUI/MenuItem.h>
#include <cstdint>

// A row carries an opaque calendar ID; its display label is never used to
// identify or mutate a provider resource.
struct PreferenceCalendarDetailRow final {
    std::string id, label;
    bool operator==(const PreferenceCalendarDetailRow&) const = default;
};
struct PreferenceSetCalendarRow final {
    std::string id, label;
    bool selected = false;
    bool operator==(const PreferenceSetCalendarRow&) const = default;
};
struct PreferenceSetTaskRow final {
    std::string id, accountId, listId, label;
    bool operator==(const PreferenceSetTaskRow&) const = default;
};
struct PreferenceSetActiveRow final {
    std::string id, label;
    bool operator==(const PreferenceSetActiveRow&) const = default;
};
// A favorite is identified by its IANA ID, not its localized display name.
struct PreferenceFavoriteZoneRow final {
    std::string id;
    bool operator==(const PreferenceFavoriteZoneRow&) const = default;
};

// A preferences window borrows the live workspace model; the host keeps the
// owner alive until this window's widget tree has been detached.
class PreferencesViewModel final {
public:
    using FilePicker = std::function<ii::core::Result<void>(bool, ii::gui::FileDialogCompletion)>;
    using IcsWorker = std::function<bool(std::function<void()>)>;
    // Observe the account model and request window closure after a sign-out.
    // The host schedules UI recovery after a native selector callback returns.
    explicit PreferencesViewModel(LoginViewModel& workspace, std::function<void()> closeWindow = {},
                                  std::function<bool(std::function<void()>)> defer = {}, FilePicker filePicker = {}, FilePicker icsFilePicker = {},
                                  IcsWorker icsWorker = {});
    // Map the existing page state to LVUI's menu presentation without storing
    // a second selection. This pure query does not access the workspace.
    [[nodiscard]] lvui::MenuEntryState navigationMenuState(bool selected) const noexcept;
    // Immutable window policy copied from the host before the workspace opens.
    const bool serverAccountsOnly;
    ii::core::Observable<std::vector<CalendarSidebarRow>>& sidebarRows;
    ii::core::Observable<bool>& accountPickerOpen;
    ii::core::Observable<bool>& deviceSourcePickerOpen;
    ii::core::Observable<bool>& localActive;
    ii::core::Observable<bool>& deviceAvailable;
    ii::core::Observable<bool>& iCloudDirectAvailable;
    ii::core::Observable<bool>& googleDirectAvailable;
    ii::core::Observable<bool>& outlookDirectAvailable;
    ii::core::Observable<bool> hasConnectedAccounts{false};
    ii::core::Observable<bool>& deviceAccessNeedsSettings;
    ii::core::Observable<std::vector<DeviceCalendarSource>>& deviceSources;
    ii::core::Observable<std::string>& deviceSourcePrompt;
    ii::core::Observable<std::string>& status;
    ii::core::Observable<std::string>& privacyPolicyError;
    ii::core::Observable<CalendarViewPreferences>& viewPreferences;
    ii::core::Observable<CalendarCreationPreferences>& creationPreferences;
    ii::core::Observable<bool>& locationMapsSupported;
    ii::core::Observable<bool>& indicatorDateSupported;
    ii::core::Observable<bool>& indicatorBadgeSupported;
    ii::core::Observable<bool>& indicatorStatusSupported;
    ii::core::Observable<bool>& indicatorTextSupported;
    ii::core::Observable<bool>& indicatorActionSupported;
    ii::core::Observable<bool>& indicatorTextInTooltip;
    ii::core::Observable<std::string>& indicatorStatus;
    const std::vector<std::string>& calendarColorLabels;
    ii::core::Observable<bool> showGeneral{false}, showAppearance{false}, showEventsTasks{false}, showAccounts{true}, showAdvanced{false};
    ii::core::Observable<bool> showAvailability{false};
    ii::core::Observable<bool> showCalendars{false}, calendarCreateOpen{false};
    ii::core::Observable<bool> calendarDetailOpen{false};
    ii::core::Observable<bool> calendarDetailEditable{false}, calendarDeleteConfirmation{false};
    ii::core::Observable<bool> backupRestoreConfirmation{false};
    ii::core::Observable<bool> icsTransferOpen{false}, icsExporting{false}, icsPreviewReady{false}, icsHasDestination{false}, icsWorking{false};
    ii::core::Observable<std::string> icsPreviewMessage{""};
    ii::core::Observable<lvui::ListItemSelectorConfiguration> icsCalendarChoices{};
    ii::core::Observable<int> icsCalendarIndex{0};
    ii::core::Observable<bool> calendarSetEditorOpen{false}, hasActiveCalendarSet{false}, activeCalendarSetEmpty{false}, calendarSetChoicesLimited{false};
    ii::core::Observable<bool> calendarSetScheduleOpen{false}, scheduleEnabledChoice{false};
    ii::core::Observable<std::string> scheduleSetName{""}, scheduleStart{"09:00"}, scheduleEnd{"18:00"};
    ii::core::Observable<int> scheduleDaysIndex{1};
    ii::core::Observable<std::string> calendarSetName{""};
    ii::core::Observable<lvui::ListItemSelectorConfiguration> calendarSetChoices{}, setDefaultCalendarChoices{}, setDefaultTaskChoices{};
    ii::core::Observable<std::vector<PreferenceSetCalendarRow>> calendarSetCalendarRows{};
    ii::core::Observable<std::vector<PreferenceSetTaskRow>> calendarSetTaskRows{};
    ii::core::Observable<std::vector<PreferenceSetActiveRow>> calendarSetActiveRows{};
    ii::core::Observable<std::string> preferenceCalendarName{""};
    ii::core::Observable<std::string> calendarDetailName{""}, calendarDetailOwner{""}, calendarDetailAccess{""}, calendarDetailColor{""};
    ii::core::Observable<std::vector<PreferenceCalendarDetailRow>> readOnlyCalendars{};
    ii::core::Observable<std::vector<PreferenceCalendarDetailRow>> localCalendars{};
    ii::core::Observable<std::string> calendarDeleteMessage{""};
    ii::core::Observable<std::string> backupRestoreMessage{""};
    ii::core::Observable<int> preferenceCalendarColor{calendarColorIndex("red")};
    ii::core::Observable<bool> showGeneralCalendar{false}, hasWritableCalendar{false}, signOutConfirmation{false};
    ii::core::Observable<bool> showWeekNumberOptions{false};
    ii::core::Observable<bool> showAppearanceIndicators{false};
    ii::core::Observable<bool> showAdvancedPrivacy{false}, resetConfirmation{false};
    ii::core::Observable<bool> taskListPickerOpen{false}, taskListLoading{false}, taskListCanConfirm{false}, remindersPermissionDenied{false};
    ii::core::Observable<bool> remindersReadUnavailable{false}, remindersSourceConnected{false};
    ii::core::Observable<bool> goTodayChoice{false};
    ii::core::Observable<bool> organizeTasksChoice{false};
    ii::core::Observable<bool> overrideTimeZoneChoice{false}, additionalTimeZoneChoice{false};
    ii::core::Observable<bool> showFavoriteTimeZonesChoice{false}, favoriteTimeZoneManagerOpen{false};
    ii::core::Observable<std::string> timeZoneSearch{""}, additionalTimeZoneSearch{""}, favoriteTimeZoneSearch{""};
    ii::core::Observable<std::string> defaultTaskListLabel{"Automatic"}, preferenceTaskListMessage{""};
    ii::core::Observable<std::string> taskListPickerTitle{"Choose default task list"}, taskListChoiceAccessibility{"Default task list choice"}, taskListConfirmText{"Use list"};
    ii::core::Observable<lvui::ListItemSelectorConfiguration> preferenceTaskAccounts{}, preferenceTaskLists{};
    ii::core::Observable<lvui::ListItemSelectorConfiguration> displayTimeZoneChoices{}, additionalTimeZoneChoices{}, favoriteTimeZoneChoices{};
    ii::core::Observable<std::vector<PreferenceFavoriteZoneRow>> favoriteTimeZoneRows{};
    ii::core::Observable<double> contentWidth{432.0};
    ii::core::Observable<double> contentHeight{384.0};
    ii::core::Observable<std::string> preferenceError{""};
    // These form values exist only while Preferences is open; the password is
    // cleared on submission and cancellation and is never written to settings.
    ii::core::Observable<bool> iCloudFormOpen{false};
    ii::core::Observable<std::string> iCloudAccount{""}, iCloudPassword{""};
    void openICloudForm();
    void cancelICloudForm();
    void iCloudAccountEdited(std::string value);
    void iCloudPasswordEdited(std::string value);
    void submitICloud();
    const std::vector<std::string> weekStarts{"Monday", "Saturday", "Sunday"};
    const std::vector<std::string> weekStartModes{"Start of week", "Selected day"};
    const std::vector<std::string> weekDayCounts{"5 days", "7 days"};
    const std::vector<std::string> monthWeekCounts{"4 weeks", "5 weeks", "6 weeks"};
    const std::vector<int> weekendDayMasks;
    const std::vector<std::string> weekendDayLabels;
    const std::vector<int> scheduleDayMasks;
    const std::vector<std::string> scheduleDayLabels;
    const std::vector<std::string> weekNumberRules{"ISO 8601", "Custom start date"};
    const std::vector<std::string> customWeekDates;
    const std::vector<std::string> agendaRanges{"7 days", "14 days", "30 days", "90 days"};
    const std::vector<std::string> eventTextSizes{"Small", "Medium", "Large"};
    const std::vector<std::string> indicatorBadgeChoices{"None", "Upcoming"};
    const std::vector<std::string> visibleHourCounts;
    const std::vector<std::string> eventDurations;
    const std::vector<std::string> startHours;
    const std::vector<std::string> endHours;
    ii::core::Observable<int> weekStartIndex{0}, weekStartModeIndex{0}, weekDayCountIndex{1};
    ii::core::Observable<int> monthWeekCountIndex{2}, agendaRangeIndex{2}, eventTextSizeIndex{1};
    ii::core::Observable<int> weekendDaysIndex{0};
    ii::core::Observable<int> indicatorBadgeIndex{1};
    ii::core::Observable<int> weekNumberRuleIndex{0}, customWeekDateIndex{0};
    ii::core::Observable<int> dayStartIndex{8}, dayEndIndex{17}, visibleHoursIndex{2};
    ii::core::Observable<int> eventDurationIndex{2};
    ii::core::Observable<lvui::ListItemSelectorConfiguration> defaultCalendarChoices{};
    // Control-local echoes allow a rejected change to restore the visible value.
    ii::core::Observable<bool> showEndChoice{true}, showTasksChoice{true}, showCompletedChoice{true}, showWeekNumbersChoice{false}, dimPastChoice{false}, multiDayChoice{false};
    ii::core::Observable<bool> combineIdenticalChoice{false}, showHiddenChoice{false}, showEmojiChoice{true}, showMapsChoice{false};
    ii::core::Observable<bool> iconDateChoice{true}, statusVisibleChoice{true}, statusUpcomingChoice{true};
    ii::core::Observable<bool> statusRemainingChoice{false}, statusConferenceChoice{true};
    ii::core::Observable<CalendarBackgroundGrid> backgroundGrid{calendarBackgroundGrid(640, 480)};
    const std::shared_ptr<const ii::gui::RasterImage> backgroundTile;
    // Rebuild only the local background geometry after a native resize.
    void resizeWindow(double width, double height);
    // Switch sections without discarding pending account selection or changing data.
    void openGeneral();
    // Navigate between the general overview and its calendar-view details.
    void openGeneralCalendar();
    void openGeneralDefaults();
    // Appearance reuses the same saved LVUI text and week-number choices.
    void openAppearance();
    // Navigate to system indicators without changing the saved choices.
    void openIndicatorOptions();
    void closeIndicatorOptions();
    // Ignore controls that the injected host cannot provide. Accepted changes
    // use the workspace's ordinary transactional preference persistence.
    void showIconDate(bool value);
    void showStatusIcon(bool value);
    void showStatusUpcoming(bool value);
    void showStatusRemaining(bool value);
    void showStatusConference(bool value);
    void chooseIndicatorBadge(int index);
    // Show list and task display controls; existing workspace data is untouched.
    void openEventsTasks();
    void openWeekNumberOptions();
    // Return to the existing account flow without restarting authorization.
    void openAccounts();
    // Opens the explanation of the on-device free-time finder.
    void openAvailability();
    // The form owns an isolated draft until an explicitly confirmed local save.
    void openCalendars();
    void openPreferenceCalendarCreate();
    void cancelPreferenceCalendarCreate();
    void preferenceCalendarNameEdited(const std::string& value);
    void preferenceCalendarColorChosen(int index);
    void savePreferenceCalendar();
    // Re-resolve the exact identifier before opening provider metadata or a
    // Daymark-owned calendar; destructive confirmation captures revisions.
    [[nodiscard]] std::function<void()> calendarDetailAction(std::string id);
    void closeCalendarDetail();
    void calendarDetailNameEdited(std::string value);
    void saveCalendarDetail();
    void requestCalendarDeletion();
    void cancelCalendarDeletion();
    void confirmCalendarDeletion();
    // The host supplies the native picker; only an explicitly confirmed
    // restore replaces local data, and it carries the captured revision.
    void chooseBackupDestination();
    void chooseBackupToRestore();
    void cancelBackupRestore();
    void confirmBackupRestore();
    // File content is parsed before confirmation and imported atomically into
    // an explicitly selected Daymark calendar. The host owns the native picker.
    void openIcsImport();
    void openIcsExport();
    void cancelIcsTransfer();
    void chooseIcsCalendar(int index);
    void chooseIcsFile();
    void confirmIcsImport();
    // Edit set metadata as an isolated draft; provider identities are explicit.
    void openNewCalendarSet();
    void editCalendarSet();
    void cancelCalendarSet();
    void calendarSetNameEdited(const std::string& value);
    [[nodiscard]] std::function<void(bool)> calendarSetMemberAction(std::string id);
    [[nodiscard]] std::function<void()> removeSetTaskAction(std::string accountId, std::string listId);
    void openSetTaskListPicker();
    void chooseSetDefaultCalendar(int index);
    void chooseSetDefaultTask(int index);
    void saveCalendarSet();
    void chooseCalendarSet(int index);
    void deleteCalendarSet();
    // Schedule editing is isolated until a validated time rule is saved.
    void openCalendarSetSchedule();
    void cancelCalendarSetSchedule();
    void scheduleEnabled(bool value);
    void chooseScheduleDays(int index);
    void scheduleStartEdited(const std::string& value);
    void scheduleEndEdited(const std::string& value);
    void saveCalendarSetSchedule();
    // Advanced pages expose only host-supported operations and explicit recovery.
    void openAdvanced();
    void openPrivacyUpdates();
    // Reuse the host's policy opener without checking calendar permission.
    void openPrivacyPolicy();
    void openAdvancedTimeZones();
    // Change only the display zone; an open draft keeps its original zone.
    void overrideDisplayTimeZone(bool value);
    void chooseDisplayTimeZone(int index);
    void searchTimeZones(const std::string& value);
    // The extra axis uses its own saved zone and never changes the primary zone.
    void showAdditionalTimeZone(bool value);
    void chooseAdditionalTimeZone(int index);
    void searchAdditionalTimeZones(const std::string& value);
    // Manage the ordered saved IDs independently of whether details are shown.
    void showFavoriteTimeZones(bool value);
    void openFavoriteTimeZoneManager();
    void closeFavoriteTimeZoneManager();
    void searchFavoriteTimeZones(const std::string& value);
    void chooseFavoriteTimeZone(int index);
    void addFavoriteTimeZone();
    [[nodiscard]] std::function<void()> removeFavoriteTimeZoneAction(std::string id);
    void requestReset();
    void cancelReset();
    void confirmReset();
    // Each selection ignores invalid indices and submits a complete saved snapshot.
    void chooseWeekStart(int index);
    // Select an aligned week or a range beginning on the selected date.
    void chooseWeekStartMode(int index);
    // Select the number of visible days in the weekly calendar.
    void chooseWeekDays(int index);
    // Persist one explicit set of highlighted weekend weekdays.
    void chooseWeekendDays(int index);
    // Select the number of rows in the main month, preserving six mini-calendar rows.
    void chooseMonthWeeks(int index);
    // Select the horizon for upcoming items without changing stored events.
    void chooseAgendaRange(int index);
    // Persist a validated writable destination or automatic selection.
    void chooseDefaultCalendar(int index);
    // Persist the default duration for subsequently created events.
    void chooseEventDuration(int index);
    // List discovery begins only after this chooser is explicitly opened.
    void openDefaultTaskList();
    void choosePreferenceTaskAccount(int index);
    void choosePreferenceTaskList(int index);
    void confirmDefaultTaskList();
    void cancelDefaultTaskList();
    void retryPreferenceTaskLists();
    void openRemindersSettings();
    void disconnectReminderSource();
    // Offer the existing local-calendar workflow or account connection.
    void createLocalCalendar();
    void addAccountFromDefaults();
    // Choose the LVUI typography scale for event and task labels.
    void chooseEventTextSize(int index);
    // Reject a start that is not earlier than the currently saved end.
    void chooseDayStart(int index);
    // Reject an end that is not later than the currently saved start.
    void chooseDayEnd(int index);
    // Fit the selected number of hours to the current timeline viewport.
    void chooseVisibleHours(int index);
    // Change the list label only; the event's stored end remains intact.
    void showEventEndTimes(bool value);
    // Hide or show task occurrences in the calendar, leaving alarms and availability intact.
    void showTasksInCalendar(bool value);
    // Hide or show completed tasks in local and connected task lists.
    void showCompletedTasks(bool value);
    // Group visible task rows by verified list identity without editing tasks.
    void organizeTasks(bool value);
    // Toggle ISO week numbers in the main monthly calendar.
    void showCalendarWeekNumbers(bool value);
    // Set the numbering rule and annual reference without altering event dates.
    void chooseWeekNumberRule(int index);
    void chooseCustomWeekDate(int index);
    // De-emphasize occurrences on dates before today using LVUI palette roles.
    void dimPastDays(bool value);
    // Show timed events spanning dates in the all-day row without converting them.
    void showMultiDayInAllDayArea(bool value);
    // Combine matching occurrences only in the presentation; writes remain source-specific.
    void combineIdenticalEvents(bool value);
    // Hide only a response verified as belonging to the connected account.
    // Reveal local hide markers without changing their provider-owned items.
    void showHiddenItems(bool value);
    // Display only badges explicitly stored for event occurrences.
    void showEmojiBadges(bool value);
    // The host exposes this only when an OS map adapter exists.
    void showLocationMaps(bool value);
    // Navigate only after a newly created item has actually been confirmed.
    void goTodayAfterAdding(bool value);
    // Start or cancel adding an account without retiring existing connections.
    void openAccountPicker();
    void cancelAccountPicker();
    // Forward the chosen provider to the existing authorization integration.
    void connectICloud();
    void connectDevice();
    void openCalendarSettings();
    void connectGoogle();
    void connectOutlook();
    // Return a source-bound callback which rejects retired selections.
    [[nodiscard]] std::function<void()> deviceSourceAction(std::string id);
    // Return from device source selection without affecting published accounts.
    void cancelDeviceSourceSelection();
    // Sign-out requires the confirmation state shown in the Figma flow.
    void signOut();
    void cancelSignOut();
    void confirmSignOut();
private:
    // Consume one sidebar navigation request on the UI thread. Preserve a
    // chooser or iCloud form that is already in progress.
    void applyAccountConnectionRequest();
    // Start selection only for an explicit provider action and only when no
    // calendar dialog conflicts. Preserve the existing workspace on failure.
    [[nodiscard]] bool beginAccountSelection();
    // Mirror a candidate or committed snapshot into only this window's controls.
    void setControlChoices(const CalendarViewPreferences& preferences);
    // Mirror the currently committed snapshot after success or rejection.
    void syncViewChoices();
    // Save first, then publish; rejected values leave the committed snapshot intact.
    void submitViewPreferences(const CalendarViewPreferences& preferences);
    // Restore a rejected control after its native callback has finished.
    void recoverControlChoices(const CalendarViewPreferences& attempted);
    void rebuildTimeZoneChoices(const CalendarViewPreferences& preferences);
    void refreshCalendarDetails();
    void chooseBackupFile(bool save);
    void openIcsTransfer(bool exporting);
    void refreshCalendarSetChoices();
    void refreshCalendarSetEditor();
    [[nodiscard]] std::string calendarSetTaskLabel(const CalendarSetTaskList& task, const std::vector<CalendarSetTaskList>& lists) const;
    // Rebuild ID-backed destinations from the current account snapshot.
    void setCreationChoices(const CalendarCreationPreferences& preferences);
    void submitCreationPreferences(const CalendarCreationPreferences& preferences);
    void recoverCreationChoices(const CalendarCreationPreferences& attempted);
    // Publish one bounded, identity-preserving list for the currently selected source.
    void setPreferenceTaskLists(std::vector<iiCalendarIntegration::RemoteTaskList> lists);
    std::vector<std::string> defaultCalendarIds_;
    std::vector<std::string> preferenceTaskAccountIds_;
    std::vector<std::string> preferenceTaskListIds_;
    std::string calendarDetailId_;
    std::vector<std::pair<std::string, std::uint64_t>> calendarDeleteSnapshot_;
    std::filesystem::path backupRestorePath_;
    CalendarWorkspaceRevision backupRestoreRevision_{};
    std::weak_ptr<CalendarWorkspace> backupRestoreWorkspace_;
    std::vector<std::string> icsCalendarIds_;
    std::vector<iiCalendarIntegration::Event> icsPendingEvents_;
    std::weak_ptr<CalendarWorkspace> icsWorkspace_;
    std::uint64_t icsGeneration_ = 0;
    CalendarSet calendarSetDraft_;
    std::optional<CalendarSet> calendarSetOriginal_;
    std::optional<CalendarSet> calendarScheduleOriginal_;
    bool addingSetTask_ = false;
    std::vector<std::string> calendarSetIds_, setDefaultCalendarIds_;
    std::vector<CalendarSetTaskList> setDefaultTaskIds_;
    std::vector<std::string> timeZoneIds_;
    std::vector<std::string> timeZoneOptionIds_;
    std::vector<std::string> additionalTimeZoneOptionIds_;
    std::vector<std::string> favoriteTimeZoneOptionIds_;
    std::string favoriteTimeZoneCandidate_;
    std::vector<iiCalendarIntegration::RemoteTaskList> preferenceTaskListRows_;
    std::string approvedTaskSourceId_;
    std::string preferenceTaskAccount_, preferenceTaskListId_;
    std::uint64_t preferenceTaskGeneration_ = 0;
    LoginViewModel& workspace_;
    // The native host owns window lifetime; this action is optional in tests.
    std::function<void()> closeWindow_;
    std::function<bool(std::function<void()>)> defer_;
    FilePicker filePicker_;
    FilePicker icsFilePicker_;
    IcsWorker icsWorker_;
    // Deferred callbacks check this lifetime before accessing the view model.
    std::shared_ptr<int> lifetime_ = std::make_shared<int>(0);
    // Leases detach before the borrowed workspace or this window is destroyed.
    ii::core::ObservableSubscription calendarsObserver_, creationObserver_, sidebarObserver_, calendarSetsObserver_, accountConnectionObserver_;
};
