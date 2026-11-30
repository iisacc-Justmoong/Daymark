#include "PreferencesViewModel.h"
#include "CalendarIcs.h"
#include <algorithm>
#include <array>
#include <cctype>
#include <iomanip>
#include <map>
#include <set>
#include <sstream>
#include <utility>

namespace {
// Keep selector labels aligned with the same supported values used by storage.
std::vector<std::string> visibleHourLabels() {
    std::vector<std::string> result;
    for (const auto hours : CalendarViewPreferences::visibleHourCounts) result.push_back(std::to_string(hours) + " hours");
    return result;
}
// Selector labels are derived from the workspace's supported duration domain.
std::vector<std::string> eventDurationLabels() {
    std::vector<std::string> result;
    for (const auto minutes : CalendarCreationPreferences::eventDurations)
        result.push_back(minutes == 60 ? "1 hour" : minutes == 120 ? "2 hours" : std::to_string(minutes) + " minutes");
    return result;
}
// Common weekends lead; every seven-bit combination, including none, remains
// selectable without inferring regional preferences from system settings.
std::vector<int> weekendMasks() {
    std::vector<int> result{96, 48, 0, 127};
    for (int mask = 1; mask < 127; ++mask) if (mask != 96 && mask != 48) result.push_back(mask);
    return result;
}
std::vector<std::string> weekendLabels(const std::vector<int>& masks) {
    static constexpr std::array names{"Mon", "Tue", "Wed", "Thu", "Fri", "Sat", "Sun"};
    std::vector<std::string> result;
    for (const int mask : masks) {
        if (mask == 0) { result.emplace_back("None"); continue; }
        if (mask == 127) { result.emplace_back("Every day"); continue; }
        std::string label;
        for (std::size_t day = 0; day < names.size(); ++day) if (mask & (1 << day)) {
            if (!label.empty()) label += ", ";
            label += names[day];
        }
        if (const auto last = label.rfind(", "); last != std::string::npos) label.replace(last, 2, " & ");
        result.push_back(std::move(label));
    }
    return result;
}
// Every nonempty weekday combination is reachable; common choices lead.
std::vector<int> scheduleMasks() {
    std::vector<int> result{127, 31, 96};
    for (int mask = 1; mask < 127; ++mask) if (mask != 31 && mask != 96) result.push_back(mask);
    return result;
}
std::vector<std::string> scheduleLabels() {
    const std::array<const char*, 7> days{"Mon", "Tue", "Wed", "Thu", "Fri", "Sat", "Sun"};
    std::vector<std::string> result;
    for (const auto mask : scheduleMasks()) {
        if (mask == 127) { result.push_back("Every day"); continue; }
        if (mask == 31) { result.push_back("Weekdays"); continue; }
        if (mask == 96) { result.push_back("Weekends"); continue; }
        std::string label;
        for (std::size_t day=0; day<days.size(); ++day) if (mask & (1 << day)) {
            if (!label.empty()) label += ", ";
            label += days[day];
        }
        result.push_back(std::move(label));
    }
    return result;
}
// Reject partial or out-of-range wall-clock input without applying a rule.
std::optional<int> scheduleMinute(const std::string& value) {
    if (value.size() != 5 || value[2] != ':' || !std::isdigit(static_cast<unsigned char>(value[0])) ||
        !std::isdigit(static_cast<unsigned char>(value[1])) || !std::isdigit(static_cast<unsigned char>(value[3])) ||
        !std::isdigit(static_cast<unsigned char>(value[4]))) return std::nullopt;
    const int hour = (value[0]-'0')*10 + value[1]-'0', minute = (value[3]-'0')*10 + value[4]-'0';
    if (hour > 23 || minute > 59) return std::nullopt;
    return hour*60 + minute;
}
// Every selectable date occurs in every Gregorian year, avoiding an implicit
// leap-day substitution when a saved preference is used in a common year.
std::vector<std::string> customWeekDateLabels() {
    static constexpr std::array months{"January", "February", "March", "April", "May", "June",
                                       "July", "August", "September", "October", "November", "December"};
    std::vector<std::string> result;
    for (auto date = iiCalendarIntegration::Date(2001, 1, 1); date.year() == 2001; date = date.addDays(1))
        result.push_back(std::string(months[date.month() - 1]) + " " + std::to_string(date.day()));
    return result;
}
// Build clock labels from the bounded hour domain; index maps directly to an hour.
std::vector<std::string> preferenceHours(int first) {
    std::vector<std::string> result;
    for (int hour = first; hour < first + 24; ++hour) {
        std::ostringstream value; value << std::setfill('0') << std::setw(2) << hour << ":00";
        result.push_back(value.str());
    }
    return result;
}
// Keep the selected ID reachable while limiting each searchable native list.
lvui::ListItemSelectorConfiguration timeZoneChoices(const std::vector<std::string>& all, const std::string& selected,
                                                     std::string query, const std::string& firstLabel,
                                                     std::vector<std::string>& ids) {
    lvui::ListItemSelectorConfiguration result; result.placeholder = "Choose a time zone";
    ids.clear(); result.options.push_back({firstLabel}); ids.push_back(selected);
    std::transform(query.begin(), query.end(), query.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    for (const auto& id : all) {
        auto folded = id;
        std::transform(folded.begin(), folded.end(), folded.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
        if (id == selected || folded.find(query) == std::string::npos) continue;
        if (result.options.size() >= 200) break;
        result.options.push_back({id}); ids.push_back(id);
    }
    return result;
}
}

// Both windows observe the same account model rather than copying its state.
PreferencesViewModel::PreferencesViewModel(LoginViewModel& workspace, std::function<void()> closeWindow,
                                           std::function<bool(std::function<void()>)> defer, FilePicker filePicker, FilePicker icsFilePicker, IcsWorker icsWorker)
    : serverAccountsOnly(workspace.serverAccountsOnly()), sidebarRows(workspace.sidebarRows), accountPickerOpen(workspace.accountPickerOpen),
      deviceSourcePickerOpen(workspace.deviceSourcePickerOpen), localActive(workspace.localActive),
      deviceAvailable(workspace.deviceAvailable), iCloudDirectAvailable(workspace.iCloudDirectAvailable), googleDirectAvailable(workspace.googleDirectAvailable),
      outlookDirectAvailable(workspace.outlookDirectAvailable), deviceAccessNeedsSettings(workspace.deviceAccessNeedsSettings),
      deviceSources(workspace.deviceSources), deviceSourcePrompt(workspace.deviceSourcePrompt),
      status(workspace.status), privacyPolicyError(workspace.privacyPolicyError), viewPreferences(workspace.viewPreferences), creationPreferences(workspace.creationPreferences),
      locationMapsSupported(workspace.locationMapsSupported),
      indicatorDateSupported(workspace.indicatorDateSupported), indicatorBadgeSupported(workspace.indicatorBadgeSupported),
      indicatorStatusSupported(workspace.indicatorStatusSupported), indicatorTextSupported(workspace.indicatorTextSupported),
      indicatorActionSupported(workspace.indicatorActionSupported), indicatorTextInTooltip(workspace.indicatorTextInTooltip),
      indicatorStatus(workspace.indicatorStatus),
      calendarColorLabels(workspace.calendarColorLabels),
      weekendDayMasks(weekendMasks()), weekendDayLabels(weekendLabels(weekendDayMasks)),
      scheduleDayMasks(scheduleMasks()), scheduleDayLabels(scheduleLabels()), customWeekDates(customWeekDateLabels()),
      visibleHourCounts(visibleHourLabels()), eventDurations(eventDurationLabels()),
      startHours(preferenceHours(0)), endHours(preferenceHours(1)), backgroundTile(workspace.backgroundTile),
      workspace_(workspace), closeWindow_(std::move(closeWindow)), defer_(std::move(defer)), filePicker_(std::move(filePicker)), icsFilePicker_(std::move(icsFilePicker)), icsWorker_(std::move(icsWorker)) {
    timeZoneIds_ = iiCalendarIntegration::TimeZone::available();
    std::sort(timeZoneIds_.begin(), timeZoneIds_.end());
    timeZoneIds_.erase(std::unique(timeZoneIds_.begin(), timeZoneIds_.end()), timeZoneIds_.end());
    syncViewChoices(); setCreationChoices(creationPreferences.get());
    calendarsObserver_ = workspace_.calendars.observe([this](const auto&, auto) { setCreationChoices(creationPreferences.get()); refreshCalendarDetails(); refreshCalendarSetEditor(); refreshCalendarSetChoices(); });
    creationObserver_ = creationPreferences.observe([this](const auto& value, auto) { setCreationChoices(value); });
    const auto hasConnected = [](const auto& rows) {
        return std::ranges::any_of(rows, [](const auto& row) { return row.account && row.id.starts_with("account:") && row.id.size() > 8; });
    };
    hasConnectedAccounts.set(hasConnected(sidebarRows.get()));
    sidebarObserver_ = sidebarRows.observe([this, hasConnected](const auto& rows, auto) {
        hasConnectedAccounts.set(hasConnected(rows));
        setCreationChoices(creationPreferences.get()); refreshCalendarDetails(); refreshCalendarSetEditor(); refreshCalendarSetChoices();
    });
    calendarSetsObserver_ = workspace_.calendarSets.observe([this](const auto&, auto) { refreshCalendarSetChoices(); });
    refreshCalendarDetails();
    refreshCalendarSetChoices();
    accountConnectionObserver_ = workspace_.accountConnectionRequested.observe([this](const auto& requested, auto) {
        if (requested) applyAccountConnectionRequest();
    });
    applyAccountConnectionRequest();
}

lvui::MenuEntryState PreferencesViewModel::navigationMenuState(bool selected) const noexcept {
    return selected ? lvui::MenuEntryState::selected : lvui::MenuEntryState::normal;
}

void PreferencesViewModel::applyAccountConnectionRequest() {
    if (!workspace_.accountConnectionRequested.get()) return;
    workspace_.accountConnectionRequested.set(false);
    openAccounts();
    if (!accountPickerOpen.get()) openAccountPicker();
    if (!accountPickerOpen.get()) {
        status.set("Close the current calendar dialog before adding an account.");
        workspace_.workspaceMessage.set(status.get());
    }
}
void PreferencesViewModel::resizeWindow(double width, double height) {
    if (width > 0 && height > 0) {
        backgroundGrid.set(calendarBackgroundGrid(width, height));
        contentWidth.set(std::max(400.0, width - 208.0));
        contentHeight.set(std::max(300.0, height - 96.0));
    }
}
void PreferencesViewModel::openGeneral() {
    showGeneralCalendar.set(false); setCreationChoices(creationPreferences.get());
    showGeneral.set(true); showAppearance.set(false); showEventsTasks.set(false); showAccounts.set(false); showAdvanced.set(false); showAvailability.set(false); showCalendars.set(false);
}
void PreferencesViewModel::openGeneralCalendar() { showGeneralCalendar.set(true); }
void PreferencesViewModel::openGeneralDefaults() { setCreationChoices(creationPreferences.get()); showGeneralCalendar.set(false); }
void PreferencesViewModel::openAppearance() {
    showGeneral.set(false); showAppearance.set(true); showEventsTasks.set(false); showAccounts.set(false); showAdvanced.set(false); showAvailability.set(false); showCalendars.set(false);
    showAppearanceIndicators.set(false); syncViewChoices();
}
void PreferencesViewModel::openIndicatorOptions() { syncViewChoices(); showAppearanceIndicators.set(true); }
void PreferencesViewModel::closeIndicatorOptions() { syncViewChoices(); showAppearanceIndicators.set(false); }
void PreferencesViewModel::showIconDate(bool value) {
    if (!indicatorDateSupported.get()) return;
    iconDateChoice.set(value);
    auto preferences = viewPreferences.get(); preferences.iconDate = value;
    submitViewPreferences(preferences);
}
void PreferencesViewModel::showStatusIcon(bool value) {
    if (!indicatorStatusSupported.get()) return;
    statusVisibleChoice.set(value);
    auto preferences = viewPreferences.get(); preferences.statusVisible = value;
    submitViewPreferences(preferences);
}
void PreferencesViewModel::showStatusUpcoming(bool value) {
    if (!indicatorTextSupported.get() || !viewPreferences.get().statusVisible) return;
    statusUpcomingChoice.set(value);
    auto preferences = viewPreferences.get(); preferences.statusUpcoming = value;
    submitViewPreferences(preferences);
}
void PreferencesViewModel::showStatusRemaining(bool value) {
    if (!indicatorTextSupported.get() || !viewPreferences.get().statusVisible || !viewPreferences.get().statusUpcoming) return;
    statusRemainingChoice.set(value);
    auto preferences = viewPreferences.get(); preferences.statusRemaining = value;
    submitViewPreferences(preferences);
}
void PreferencesViewModel::showStatusConference(bool value) {
    if (!indicatorActionSupported.get() || !viewPreferences.get().statusVisible) return;
    statusConferenceChoice.set(value);
    auto preferences = viewPreferences.get(); preferences.statusConference = value;
    submitViewPreferences(preferences);
}
void PreferencesViewModel::chooseIndicatorBadge(int index) {
    if (!indicatorBadgeSupported.get() || index < 0 || index > 1) return;
    indicatorBadgeIndex.set(index);
    auto preferences = viewPreferences.get(); preferences.badgeUpcoming = index == 1;
    submitViewPreferences(preferences);
}
void PreferencesViewModel::openEventsTasks() {
    showWeekNumberOptions.set(false);
    showGeneral.set(false); showAppearance.set(false); showEventsTasks.set(true); showAccounts.set(false); showAdvanced.set(false); showAvailability.set(false); showCalendars.set(false);
}
void PreferencesViewModel::openWeekNumberOptions() { showWeekNumberOptions.set(true); }
void PreferencesViewModel::openAccounts() {
    // A status from a different preference flow must not be presented as an
    // account failure. Keep a current account operation's status on re-entry.
    if (!showAccounts.get()) status.set("");
    showGeneral.set(false); showAppearance.set(false); showEventsTasks.set(false); showAccounts.set(true); showAdvanced.set(false); showAvailability.set(false); showCalendars.set(false);
}
void PreferencesViewModel::openAvailability() {
    showGeneral.set(false); showAppearance.set(false); showEventsTasks.set(false); showAccounts.set(false);
    showAdvanced.set(false); showAvailability.set(true); showCalendars.set(false);
}
void PreferencesViewModel::openCalendars() {
    showGeneral.set(false); showAppearance.set(false); showEventsTasks.set(false); showAccounts.set(false);
    showAdvanced.set(false); showAvailability.set(false); showCalendars.set(true);
    cancelIcsTransfer(); calendarCreateOpen.set(false); calendarDetailOpen.set(false); calendarDeleteConfirmation.set(false); backupRestoreConfirmation.set(false); calendarSetEditorOpen.set(false); calendarSetScheduleOpen.set(false); calendarDetailId_.clear(); preferenceError.set(""); refreshCalendarDetails(); refreshCalendarSetChoices();
}
void PreferencesViewModel::openPreferenceCalendarCreate() {
    if (!localActive.get()) return;
    preferenceCalendarName.set(""); preferenceCalendarColor.set(calendarColorIndex("red")); preferenceError.set(""); calendarCreateOpen.set(true);
}
void PreferencesViewModel::cancelPreferenceCalendarCreate() { calendarCreateOpen.set(false); preferenceCalendarName.set(""); preferenceError.set(""); }
void PreferencesViewModel::preferenceCalendarNameEdited(const std::string& value) { preferenceCalendarName.set(value); }
void PreferencesViewModel::preferenceCalendarColorChosen(int index) {
    if (index >= 0 && static_cast<std::size_t>(index) < calendarColorOptions.size()) preferenceCalendarColor.set(index);
}
void PreferencesViewModel::savePreferenceCalendar() {
    if (!calendarCreateOpen.get()) return;
    if (!workspace_.createCalendarFromPreferences(preferenceCalendarName.get(), preferenceCalendarColor.get())) {
        preferenceError.set(workspace_.modalMessage.get().empty() ? workspace_.status.get() : workspace_.modalMessage.get()); return;
    }
    cancelPreferenceCalendarCreate();
}
// Rebuild only from the current snapshot. If an account is retired while its
// details are open, close them instead of showing a stale provider permission.
void PreferencesViewModel::refreshCalendarDetails() {
    const auto calendars = workspace_.calendars.get();
    std::vector<PreferenceCalendarDetailRow> rows, owned;
    const LocalCalendar* selected = nullptr;
    for (const auto& calendar : calendars) {
        if (calendar.accountId.empty()) owned.push_back({calendar.id, workspace_.calendarDestinationLabel(calendar)});
        else if (calendar.readOnly) rows.push_back({calendar.id, workspace_.calendarDestinationLabel(calendar)});
        else continue;
        if (calendar.id == calendarDetailId_) selected = &calendar;
    }
    readOnlyCalendars.set(std::move(rows));
    localCalendars.set(std::move(owned));
    if (!calendarDetailOpen.get()) return;
    if (!selected) {
        calendarDetailId_.clear(); calendarDetailOpen.set(false); preferenceError.set("That calendar is no longer available."); return;
    }
    calendarDetailEditable.set(selected->accountId.empty() && !selected->readOnly);
    calendarDetailName.set(selected->name); calendarDetailOwner.set(workspace_.calendarOwnerLabel(*selected));
    calendarDetailAccess.set(calendarDetailEditable.get() ? "Stored in Daymark" : "Read only");
    calendarDetailColor.set(selected->providerColor.empty() ? "Unavailable" : selected->providerColor);
}
std::function<void()> PreferencesViewModel::calendarDetailAction(std::string id) {
    const auto lifetime = std::weak_ptr(lifetime_);
    return [this, lifetime, id = std::move(id)] {
        if (lifetime.expired() || !showCalendars.get()) return;
        const auto calendars = workspace_.calendars.get();
        const auto found = std::ranges::find_if(calendars, [&](const auto& item) { return item.id == id && (item.accountId.empty() || item.readOnly); });
        if (found == calendars.end()) { preferenceError.set("That calendar is no longer available."); return; }
        calendarCreateOpen.set(false); calendarDeleteConfirmation.set(false); calendarDetailId_ = id; calendarDetailOpen.set(true); preferenceError.set(""); refreshCalendarDetails();
    };
}
void PreferencesViewModel::closeCalendarDetail() { calendarDeleteConfirmation.set(false); calendarDeleteSnapshot_.clear(); calendarDetailId_.clear(); calendarDetailOpen.set(false); preferenceError.set(""); }
void PreferencesViewModel::calendarDetailNameEdited(std::string value) {
    if (calendarDetailEditable.get() && !calendarDeleteConfirmation.get()) calendarDetailName.set(std::move(value));
}
void PreferencesViewModel::saveCalendarDetail() {
    if (!calendarDetailOpen.get() || !calendarDetailEditable.get() || calendarDeleteConfirmation.get()) return;
    if (!workspace_.renameCalendarFromPreferences(calendarDetailId_, calendarDetailName.get())) {
        preferenceError.set(workspace_.modalMessage.get()); return;
    }
    preferenceError.set("");
}
void PreferencesViewModel::requestCalendarDeletion() {
    if (!calendarDetailOpen.get() || !calendarDetailEditable.get() || !workspace_.workspace) return;
    try {
        std::vector<std::pair<std::string, std::uint64_t>> snapshot;
        for (const auto& item : workspace_.workspace->events(calendarDetailId_)) snapshot.emplace_back(item.id, item.revision);
        calendarDeleteSnapshot_ = std::move(snapshot);
        calendarDeleteMessage.set("Delete this calendar and its " + std::to_string(calendarDeleteSnapshot_.size()) + " items?");
        preferenceError.set(""); calendarDeleteConfirmation.set(true);
    } catch (const std::exception& error) { preferenceError.set(error.what()); }
}
void PreferencesViewModel::cancelCalendarDeletion() { calendarDeleteConfirmation.set(false); calendarDeleteSnapshot_.clear(); preferenceError.set(""); }
void PreferencesViewModel::confirmCalendarDeletion() {
    if (!calendarDetailOpen.get() || !calendarDetailEditable.get() || !calendarDeleteConfirmation.get()) return;
    const auto id = calendarDetailId_;
    if (!workspace_.deleteCalendarFromPreferences(id, calendarDeleteSnapshot_)) {
        preferenceError.set(workspace_.modalMessage.get()); calendarDeleteConfirmation.set(false); calendarDeleteSnapshot_.clear(); return;
    }
    closeCalendarDetail();
}
void PreferencesViewModel::chooseBackupDestination() { chooseBackupFile(true); }
void PreferencesViewModel::chooseBackupToRestore() { chooseBackupFile(false); }
void PreferencesViewModel::chooseBackupFile(bool save) {
    if (!showCalendars.get() || !workspace_.workspace) return;
    if (!filePicker_) { preferenceError.set("File selection is unavailable on this device."); return; }
    const auto source = workspace_.workspace;
    const auto lifetime = std::weak_ptr(lifetime_);
    auto opened = filePicker_(save, [this, lifetime, source, save](ii::core::Result<ii::gui::FileDialogSelection> selection) {
        if (lifetime.expired() || !showCalendars.get() || workspace_.workspace != source) return;
        if (!selection) { preferenceError.set("Could not select a backup file."); return; }
        if (selection->canceled) return;
        if (selection->paths.size() != 1) { preferenceError.set("Choose one backup file."); return; }
        try {
            const auto& bytes = selection->paths.front();
            const auto file = std::filesystem::path(std::u8string(reinterpret_cast<const char8_t*>(bytes.data()), bytes.size()));
            if (save) {
                source->backupTo(file); preferenceError.set("Daymark backup created.");
            } else {
                backupRestorePath_ = file; backupRestoreRevision_ = source->backupRestoreRevision();
                const auto filename = file.filename().u8string();
                backupRestoreMessage.set("Restore " + std::string(reinterpret_cast<const char*>(filename.data()), filename.size()) + "?");
                backupRestoreWorkspace_ = source; backupRestoreConfirmation.set(true); preferenceError.set("");
            }
        } catch (const std::exception& error) { preferenceError.set(error.what()); }
    });
    if (!opened) preferenceError.set("Could not open the backup file picker.");
}
void PreferencesViewModel::cancelBackupRestore() {
    backupRestoreConfirmation.set(false); backupRestorePath_.clear(); backupRestoreWorkspace_.reset(); backupRestoreMessage.set(""); preferenceError.set("");
}
void PreferencesViewModel::confirmBackupRestore() {
    if (!showCalendars.get() || !backupRestoreConfirmation.get() || backupRestoreWorkspace_.lock() != workspace_.workspace) return;
    if (!workspace_.restoreBackupFromPreferences(backupRestorePath_, backupRestoreRevision_)) {
        preferenceError.set(workspace_.modalMessage.get()); backupRestoreConfirmation.set(false); return;
    }
    cancelBackupRestore(); preferenceError.set("Daymark backup restored.");
}

void PreferencesViewModel::openIcsImport() { openIcsTransfer(false); }
void PreferencesViewModel::openIcsExport() { openIcsTransfer(true); }
void PreferencesViewModel::openIcsTransfer(bool exporting) {
    if (!showCalendars.get() || !workspace_.workspace) return;
    cancelIcsTransfer(); icsExporting.set(exporting); icsWorkspace_ = workspace_.workspace;
    lvui::ListItemSelectorConfiguration choices; choices.placeholder = "Choose a Daymark calendar";
    for (const auto& calendar : workspace_.workspace->calendars()) {
        if (!calendar.accountId.empty()) continue;
        choices.options.push_back({calendar.name}); icsCalendarIds_.push_back(calendar.id);
    }
    icsHasDestination.set(!icsCalendarIds_.empty()); icsCalendarIndex.set(0); icsCalendarChoices.set(std::move(choices));
    icsPreviewMessage.set(icsCalendarIds_.empty() ? "Create a Daymark calendar first." :
        exporting ? "Choose a new filename. Some Daymark details may be ignored by other apps; unsupported data stops the export." :
                    "Choose an ICS file to review before importing.");
    preferenceError.set(""); icsTransferOpen.set(true);
}
void PreferencesViewModel::cancelIcsTransfer() {
    ++icsGeneration_; icsTransferOpen.set(false); icsPreviewReady.set(false); icsHasDestination.set(false); icsWorking.set(false);
    icsPendingEvents_.clear(); icsCalendarIds_.clear(); icsWorkspace_.reset(); icsPreviewMessage.set("");
}
void PreferencesViewModel::chooseIcsCalendar(int index) {
    if (!icsTransferOpen.get() || icsWorking.get() || index < 0 || static_cast<std::size_t>(index) >= icsCalendarIds_.size()) return;
    ++icsGeneration_; icsCalendarIndex.set(index); icsPreviewReady.set(false); icsPendingEvents_.clear();
    icsPreviewMessage.set(icsExporting.get() ? "Choose a new filename." : "Choose an ICS file to review before importing.");
}
void PreferencesViewModel::chooseIcsFile() {
    if (!icsTransferOpen.get() || icsWorking.get() || !icsHasDestination.get() || icsWorkspace_.lock() != workspace_.workspace) return;
    if (!icsFilePicker_) { preferenceError.set("Calendar file selection is unavailable on this device."); return; }
    const auto index=icsCalendarIndex.get();
    if(index<0 || static_cast<std::size_t>(index)>=icsCalendarIds_.size()) return;
    const auto destination=icsCalendarIds_[static_cast<std::size_t>(index)];
    const auto source=workspace_.workspace;const auto generation=++icsGeneration_;
    const auto lifetime=std::weak_ptr(lifetime_);const bool exporting=icsExporting.get();
    icsPreviewReady.set(false);icsPendingEvents_.clear();preferenceError.set("");
    const auto opened=icsFilePicker_(exporting,[this,lifetime,source,generation,destination,exporting](auto selection) {
        if(lifetime.expired() || !showCalendars.get() || !icsTransferOpen.get() || generation!=icsGeneration_ || source!=workspace_.workspace) return;
        if(!selection){preferenceError.set("Could not select a calendar file.");return;}
        if(selection->canceled)return;
        if(selection->paths.size()!=1){preferenceError.set("Choose one calendar file.");return;}
        try {
            const auto& bytes=selection->paths.front();const auto file=std::filesystem::path(std::u8string(reinterpret_cast<const char8_t*>(bytes.data()),bytes.size()));
            std::vector<iiCalendarIntegration::Event> snapshot;
            if(exporting) {
                (void)source->refreshFromDisk();
                const auto calendars=source->calendars();
                if(std::ranges::none_of(calendars,[&](const auto& calendar){return calendar.id==destination && calendar.accountId.empty();}))
                    throw std::invalid_argument("The selected Daymark calendar is no longer available");
                snapshot=source->events(destination);
            }
            if(icsWorker_ && !defer_)throw std::runtime_error("Calendar worker cannot return to the window");
            struct Output final { std::vector<iiCalendarIntegration::Event> items;std::string encoded,error; };
            auto output=std::make_shared<Output>();
            const auto zone=workspace_.zoneName.get().empty()?std::string("UTC"):workspace_.zoneName.get();
            const auto now=iiCalendarIntegration::Clock::sample().wallTime;const auto post=defer_;
            auto prepared=exporting?prepareCalendarIcsUids(snapshot,std::to_string(now.seconds())+"-"+std::to_string(now.fraction())):std::vector<iiCalendarIntegration::Event>{};
            auto job=[this,lifetime,source,generation,destination,exporting,file,zone,now,post,output,snapshot=std::move(snapshot),prepared=std::move(prepared)]() mutable {
                try {
                    if(exporting)output->encoded=writeCalendarIcs(prepared,now);
                    else output->items=parseCalendarIcs(readCalendarIcsFile(file),zone);
                } catch(const std::exception& error) { output->error=error.what(); }
                auto complete=[this,lifetime,source,generation,destination,exporting,file,zone,output,snapshot=std::move(snapshot),prepared=std::move(prepared)]() mutable {
                    if(lifetime.expired() || !showCalendars.get() || !icsTransferOpen.get() || generation!=icsGeneration_ || source!=workspace_.workspace) return;
                    icsWorking.set(false);
                    if(!output->error.empty()){preferenceError.set(output->error);return;}
                    try {
                        if(exporting) {
                            (void)source->refreshFromDisk();
                            const auto calendars=source->calendars();
                            if(std::ranges::none_of(calendars,[&](const auto& calendar){return calendar.id==destination && calendar.accountId.empty();}))
                                throw std::runtime_error("The selected Daymark calendar is no longer available.");
                            if(source->events(destination)!=snapshot)throw std::runtime_error("Calendar changed during export. Try again.");
                            source->commitIcsUids(snapshot,prepared);
                            writeCalendarIcsFile(file,output->encoded);cancelIcsTransfer();preferenceError.set("Calendar file exported.");
                        } else {
                            icsPreviewMessage.set("Ready to import " + std::to_string(output->items.size()) + (output->items.size()==1 ? " item." : " items.") + " Floating times use " + zone + ".");
                            icsPendingEvents_=std::move(output->items);icsPreviewReady.set(true);
                        }
                    } catch(const std::exception& error) { preferenceError.set(error.what()); }
                };
                if(post) (void)post(std::move(complete)); else complete();
            };
            icsWorking.set(true);icsPreviewMessage.set(exporting ? "Preparing calendar file…" : "Reading calendar file…");
            if(icsWorker_) { if(!icsWorker_(std::move(job))) { icsWorking.set(false);preferenceError.set("Could not start the calendar worker."); } }
            else job();
        } catch(const std::exception& error) { preferenceError.set(error.what()); }
    });
    if(!opened)preferenceError.set("Could not open the calendar file picker.");
}
void PreferencesViewModel::confirmIcsImport() {
    if(!showCalendars.get() || !icsTransferOpen.get() || icsExporting.get() || !icsPreviewReady.get() ||
       icsWorkspace_.lock()!=workspace_.workspace || !workspace_.workspace) return;
    const auto index=icsCalendarIndex.get();if(index<0 || static_cast<std::size_t>(index)>=icsCalendarIds_.size())return;
    std::size_t count=0;
    try { count=workspace_.workspace->importEvents(icsCalendarIds_[static_cast<std::size_t>(index)],icsPendingEvents_).size(); }
    catch(const std::exception& error) { preferenceError.set(error.what());return; }
    cancelIcsTransfer();
    try { workspace_.refreshCalendar();preferenceError.set("Imported " + std::to_string(count) + (count==1?" item.":" items.")); }
    catch(const std::exception&) { preferenceError.set("Import succeeded, but the calendar view could not refresh."); }
}

// Similar-looking lists are disambiguated by their actual identities. A
// connected account does not prove its previously selected list still exists.
std::string PreferencesViewModel::calendarSetTaskLabel(const CalendarSetTaskList& task, const std::vector<CalendarSetTaskList>& lists) const {
    const auto label = [&](const auto& item) {
        const auto owner = workspace_.calendarOwnerLabel(LocalCalendar{"", "", item.accountId});
        return owner + " · " + (item.name.empty() ? item.listId : item.name);
    };
    const auto calendars = workspace_.calendars.get();
    const bool available = task.accountId.empty() ? std::ranges::any_of(calendars, [&](const auto& c) { return c.accountId.empty() && c.id == task.listId; }) :
        std::ranges::any_of(sidebarRows.get(), [&](const auto& row) { return row.account && row.id == "account:" + task.accountId; });
    auto result = (available ? std::string() : std::string("Unavailable · ")) + label(task);
    if (std::ranges::count_if(lists, [&](const auto& item) { return label(item) == label(task); }) > 1)
        result += " · " + (task.accountId.empty() ? std::string("local") : task.accountId) + " / " + task.listId;
    if (available && !task.accountId.empty())
        result += workspace_.taskAccountUsesReminders(task.accountId) ? " (verify reminder source)" : " (verify on use)";
    return result;
}

// A selector row keeps the opaque set ID separate from its editable label.
void PreferencesViewModel::refreshCalendarSetChoices() {
    lvui::ListItemSelectorConfiguration choices; choices.options.push_back({"All calendars"});
    calendarSetIds_.clear(); calendarSetIds_.push_back("");
    const auto state = workspace_.calendarSets.get();
    std::vector<PreferenceSetActiveRow> activeRows;
    for (const auto& set : state.sets) {
        if (set.id == state.activeId) choices.selected_index = static_cast<int>(choices.options.size());
        choices.options.push_back({set.name}); calendarSetIds_.push_back(set.id);
        if (set.id != state.activeId) continue;
        const auto calendars = workspace_.calendars.get();
        for (const auto& id : set.calendarIds) {
            const auto found = std::ranges::find_if(calendars, [&](const auto& item) { return item.id == id; });
            activeRows.push_back({"calendar:" + id, found == calendars.end() ? "Unavailable · " + id : workspace_.calendarDestinationLabel(*found)});
        }
        for (const auto& task : set.taskLists) {
            activeRows.push_back({"task:" + std::to_string(task.accountId.size()) + ":" + task.accountId + ":" + task.listId,
                                  calendarSetTaskLabel(task, set.taskLists)});
        }
    }
    hasActiveCalendarSet.set(!state.activeId.empty());
    activeCalendarSetEmpty.set(!state.activeId.empty() && activeRows.empty());
    calendarSetActiveRows.set(std::move(activeRows));
    calendarSetChoices.set(std::move(choices));
}

// Rebuild labels from current snapshots without substituting an offline ID.
void PreferencesViewModel::refreshCalendarSetEditor() {
    if (!calendarSetEditorOpen.get()) return;
    const auto calendars = workspace_.calendars.get();
    std::vector<PreferenceSetCalendarRow> rows;
    lvui::ListItemSelectorConfiguration destinations; destinations.options.push_back({"Use general default"});
    setDefaultCalendarIds_.clear(); setDefaultCalendarIds_.push_back("");
    bool defaultFound = calendarSetDraft_.defaultCalendarId.empty();
    bool limited = false;
    for (const auto& calendar : calendars) {
        const bool selected = std::ranges::find(calendarSetDraft_.calendarIds, calendar.id) != calendarSetDraft_.calendarIds.end();
        rows.push_back({calendar.id, workspace_.calendarDestinationLabel(calendar), selected});
        if (selected && !calendar.readOnly) {
            if (destinations.options.size() >= 399 && calendar.id != calendarSetDraft_.defaultCalendarId) { limited = true; continue; }
            if (calendar.id == calendarSetDraft_.defaultCalendarId) { destinations.selected_index = static_cast<int>(destinations.options.size()); defaultFound = true; }
            destinations.options.push_back({workspace_.calendarDestinationLabel(calendar)}); setDefaultCalendarIds_.push_back(calendar.id);
        }
    }
    for (const auto& id : calendarSetDraft_.calendarIds)
        if (std::ranges::none_of(calendars, [&](const auto& c) { return c.id == id; })) rows.push_back({id, "Unavailable · " + id, true});
    if (!defaultFound) {
        destinations.selected_index = static_cast<int>(destinations.options.size());
        destinations.options.push_back({"Unavailable · " + calendarSetDraft_.defaultCalendarId, false});
        setDefaultCalendarIds_.push_back(calendarSetDraft_.defaultCalendarId);
    }
    calendarSetCalendarRows.set(std::move(rows)); setDefaultCalendarChoices.set(std::move(destinations));
    std::vector<PreferenceSetTaskRow> taskRows;
    lvui::ListItemSelectorConfiguration taskChoices; taskChoices.options.push_back({"Use general default"});
    setDefaultTaskIds_.clear(); setDefaultTaskIds_.push_back({});
    for (const auto& task : calendarSetDraft_.taskLists) {
        const auto sourceRows = sidebarRows.get();
        const bool available = task.accountId.empty() ? std::ranges::any_of(calendars, [&](const auto& c) { return c.accountId.empty() && c.id == task.listId; }) :
            std::ranges::any_of(sourceRows, [&](const auto& row) { return row.account && row.id == "account:" + task.accountId; });
        const auto label = calendarSetTaskLabel(task, calendarSetDraft_.taskLists);
        const auto id = std::to_string(task.accountId.size()) + ":" + task.accountId + ":" + task.listId;
        taskRows.push_back({id, task.accountId, task.listId, label});
        const bool isDefault = task.accountId == calendarSetDraft_.defaultTaskAccountId && task.listId == calendarSetDraft_.defaultTaskListId;
        if (taskChoices.options.size() >= 399 && !isDefault) { limited = true; continue; }
        if (isDefault)
            taskChoices.selected_index = static_cast<int>(taskChoices.options.size());
        taskChoices.options.push_back({label, available}); setDefaultTaskIds_.push_back(task);
    }
    calendarSetTaskRows.set(std::move(taskRows)); setDefaultTaskChoices.set(std::move(taskChoices)); calendarSetChoicesLimited.set(limited);
}

void PreferencesViewModel::openNewCalendarSet() {
    if (!workspace_.localActive.get()) return;
    const auto state = workspace_.calendarSets.get();
    unsigned candidate = 1;
    while (std::ranges::any_of(state.sets, [&](const auto& item) { return item.id == "set-" + std::to_string(candidate); })) ++candidate;
    calendarSetDraft_ = {}; calendarSetDraft_.id = "set-" + std::to_string(candidate); calendarSetOriginal_.reset();
    calendarSetName.set(""); calendarSetEditorOpen.set(true); preferenceError.set(""); refreshCalendarSetEditor();
}
void PreferencesViewModel::editCalendarSet() {
    const auto state = workspace_.calendarSets.get();
    const auto found = std::ranges::find_if(state.sets, [&](const auto& item) { return item.id == state.activeId; });
    if (state.activeId.empty() || found == state.sets.end()) return;
    calendarSetDraft_ = *found; calendarSetOriginal_ = *found; calendarSetName.set(found->name);
    calendarSetEditorOpen.set(true); preferenceError.set(""); refreshCalendarSetEditor();
}
void PreferencesViewModel::cancelCalendarSet() {
    if (taskListPickerOpen.get() && addingSetTask_) cancelDefaultTaskList();
    calendarSetEditorOpen.set(false); calendarSetDraft_ = {}; calendarSetOriginal_.reset(); preferenceError.set("");
}
void PreferencesViewModel::calendarSetNameEdited(const std::string& value) { calendarSetName.set(value); }
std::function<void(bool)> PreferencesViewModel::calendarSetMemberAction(std::string id) {
    const auto lifetime = std::weak_ptr(lifetime_);
    return [this, lifetime, id = std::move(id)](bool selected) {
        if (lifetime.expired() || !calendarSetEditorOpen.get()) return;
        auto& ids = calendarSetDraft_.calendarIds;
        const auto found = std::ranges::find(ids, id);
        if (selected && found == ids.end()) {
            if (std::ranges::none_of(workspace_.calendars.get(), [&](const auto& c) { return c.id == id; })) return;
            ids.push_back(id);
        } else if (!selected && found != ids.end()) {
            ids.erase(found);
            if (calendarSetDraft_.defaultCalendarId == id) { calendarSetDraft_.defaultCalendarId.clear(); preferenceError.set("Choose a new default calendar."); }
        }
        refreshCalendarSetEditor();
    };
}
std::function<void()> PreferencesViewModel::removeSetTaskAction(std::string accountId, std::string listId) {
    const auto lifetime = std::weak_ptr(lifetime_);
    return [this, lifetime, accountId = std::move(accountId), listId = std::move(listId)] {
        if (lifetime.expired() || !calendarSetEditorOpen.get()) return;
        std::erase_if(calendarSetDraft_.taskLists, [&](const auto& item) { return item.accountId == accountId && item.listId == listId; });
        if (calendarSetDraft_.defaultTaskAccountId == accountId && calendarSetDraft_.defaultTaskListId == listId) {
            calendarSetDraft_.defaultTaskAccountId.clear(); calendarSetDraft_.defaultTaskListId.clear(); preferenceError.set("Choose a new default task list.");
        }
        refreshCalendarSetEditor();
    };
}
void PreferencesViewModel::openSetTaskListPicker() {
    if (!calendarSetEditorOpen.get()) return;
    addingSetTask_ = true; openDefaultTaskList();
    if (!taskListPickerOpen.get()) addingSetTask_ = false;
}
void PreferencesViewModel::chooseSetDefaultCalendar(int index) {
    if (!calendarSetEditorOpen.get() || index < 0 || static_cast<std::size_t>(index) >= setDefaultCalendarIds_.size()) return;
    const auto& id = setDefaultCalendarIds_[static_cast<std::size_t>(index)];
    if (!id.empty() && std::ranges::none_of(workspace_.calendars.get(), [&](const auto& c) { return c.id == id && !c.readOnly; })) return;
    calendarSetDraft_.defaultCalendarId = id; refreshCalendarSetEditor();
}
void PreferencesViewModel::chooseSetDefaultTask(int index) {
    if (!calendarSetEditorOpen.get() || index < 0 || static_cast<std::size_t>(index) >= setDefaultTaskIds_.size()) return;
    const auto& item = setDefaultTaskIds_[static_cast<std::size_t>(index)];
    if (!item.listId.empty()) {
        const bool available = item.accountId.empty() ? std::ranges::any_of(workspace_.calendars.get(), [&](const auto& c) {
            return c.accountId.empty() && c.id == item.listId && !c.readOnly;
        }) : std::ranges::any_of(sidebarRows.get(), [&](const auto& row) { return row.account && row.id == "account:" + item.accountId; });
        if (!available) { preferenceError.set("That task list's account is unavailable."); refreshCalendarSetEditor(); return; }
    }
    calendarSetDraft_.defaultTaskAccountId = item.accountId; calendarSetDraft_.defaultTaskListId = item.listId; refreshCalendarSetEditor();
}
void PreferencesViewModel::saveCalendarSet() {
    if (!calendarSetEditorOpen.get()) return;
    auto state = workspace_.calendarSets.get(); auto candidate = calendarSetDraft_;
    auto name = calendarSetName.get(); const auto first = name.find_first_not_of(" \t"), last = name.find_last_not_of(" \t");
    candidate.name = first == std::string::npos ? std::string() : name.substr(first, last-first+1);
    const auto found = std::ranges::find_if(state.sets, [&](const auto& item) { return item.id == candidate.id; });
    if (calendarSetOriginal_) {
        if (found == state.sets.end() || *found != *calendarSetOriginal_) { preferenceError.set("This set changed. Reopen it to edit."); return; }
        *found = candidate;
    } else {
        if (found != state.sets.end()) { preferenceError.set("This set changed. Reopen it to create a new one."); return; }
        state.sets.push_back(candidate);
    }
    if (!workspace_.applyCalendarSets(state)) { preferenceError.set("Could not save this set. Check its name and current draft."); return; }
    cancelCalendarSet();
}
void PreferencesViewModel::chooseCalendarSet(int index) {
    if (index < 0 || static_cast<std::size_t>(index) >= calendarSetIds_.size()) return;
    auto state = workspace_.calendarSets.get(); state.activeId = calendarSetIds_[static_cast<std::size_t>(index)];
    if (!workspace_.applyCalendarSets(state)) preferenceError.set("Finish the open draft before changing sets.");
    else preferenceError.set("");
    refreshCalendarSetChoices();
}
void PreferencesViewModel::deleteCalendarSet() {
    auto state = workspace_.calendarSets.get(); if (state.activeId.empty()) return;
    const auto id = state.activeId; std::erase_if(state.sets, [&](const auto& item) { return item.id == id; }); state.activeId.clear();
    if (!workspace_.applyCalendarSets(state)) preferenceError.set("Could not remove this set. Finish the open draft first.");
    else preferenceError.set("");
}
void PreferencesViewModel::openCalendarSetSchedule() {
    const auto state = workspace_.calendarSets.get();
    const auto set = std::ranges::find_if(state.sets, [&](const auto& item) { return item.id == state.activeId; });
    if (state.activeId.empty() || set == state.sets.end()) return;
    calendarScheduleOriginal_ = *set; scheduleSetName.set(set->name); scheduleEnabledChoice.set(set->timeRule.enabled);
    const auto mask = std::ranges::find(scheduleDayMasks, set->timeRule.weekdays);
    scheduleDaysIndex.set(static_cast<int>(mask - scheduleDayMasks.begin()));
    const auto format = [](int minute) {
        return calendarTimeLabel(iiCalendarIntegration::Time(static_cast<unsigned>(minute/60), static_cast<unsigned>(minute%60)));
    };
    scheduleStart.set(format(set->timeRule.startMinute)); scheduleEnd.set(format(set->timeRule.endMinute));
    calendarSetScheduleOpen.set(true); preferenceError.set("");
}
void PreferencesViewModel::cancelCalendarSetSchedule() {
    calendarSetScheduleOpen.set(false); calendarScheduleOriginal_.reset(); preferenceError.set("");
}
void PreferencesViewModel::scheduleEnabled(bool value) { scheduleEnabledChoice.set(value); }
void PreferencesViewModel::chooseScheduleDays(int index) {
    if (index >= 0 && static_cast<std::size_t>(index) < scheduleDayMasks.size()) scheduleDaysIndex.set(index);
}
void PreferencesViewModel::scheduleStartEdited(const std::string& value) { scheduleStart.set(value); }
void PreferencesViewModel::scheduleEndEdited(const std::string& value) { scheduleEnd.set(value); }
void PreferencesViewModel::saveCalendarSetSchedule() {
    if (!calendarSetScheduleOpen.get() || !calendarScheduleOriginal_) return;
    auto rule = calendarScheduleOriginal_->timeRule;
    rule.enabled = scheduleEnabledChoice.get();
    if (rule.enabled) {
        const auto start = scheduleMinute(scheduleStart.get()), end = scheduleMinute(scheduleEnd.get());
        const auto index = scheduleDaysIndex.get();
        if (!start || !end || *start == *end || index < 0 || static_cast<std::size_t>(index) >= scheduleDayMasks.size()) {
            preferenceError.set("Enter different valid start and end times in HH:MM format."); return;
        }
        rule.weekdays = scheduleDayMasks[static_cast<std::size_t>(index)]; rule.startMinute = *start; rule.endMinute = *end;
    }
    auto state = workspace_.calendarSets.get();
    const auto set = std::ranges::find_if(state.sets, [&](const auto& item) { return item.id == calendarScheduleOriginal_->id; });
    if (set == state.sets.end() || *set != *calendarScheduleOriginal_) { preferenceError.set("This set changed. Reopen its schedule."); return; }
    set->timeRule = rule;
    if (!workspace_.applyCalendarSets(state)) { preferenceError.set("Could not save the schedule. Finish any open draft first."); return; }
    cancelCalendarSetSchedule();
}
void PreferencesViewModel::openAdvanced() {
    showGeneral.set(false); showAppearance.set(false); showEventsTasks.set(false); showAccounts.set(false); showAdvanced.set(true); showAvailability.set(false); showCalendars.set(false); showAdvancedPrivacy.set(false);
    syncViewChoices();
}
void PreferencesViewModel::openPrivacyUpdates() { showAdvancedPrivacy.set(true); }
void PreferencesViewModel::openPrivacyPolicy() { workspace_.openPrivacyPolicy(); }
void PreferencesViewModel::openAdvancedTimeZones() { syncViewChoices(); showAdvancedPrivacy.set(false); }
void PreferencesViewModel::overrideDisplayTimeZone(bool value) {
    overrideTimeZoneChoice.set(value);
    auto preferences = viewPreferences.get();
    preferences.overrideDisplayTimeZone = value;
    if (value && preferences.displayTimeZone.empty()) preferences.displayTimeZone = workspace_.zoneName.get();
    submitViewPreferences(preferences);
}
void PreferencesViewModel::chooseDisplayTimeZone(int index) {
    if (!viewPreferences.get().overrideDisplayTimeZone || index < 0 || static_cast<std::size_t>(index) >= timeZoneOptionIds_.size()) return;
    auto preferences = viewPreferences.get();
    preferences.displayTimeZone = timeZoneOptionIds_[static_cast<std::size_t>(index)];
    submitViewPreferences(preferences);
}
void PreferencesViewModel::searchTimeZones(const std::string& value) {
    timeZoneSearch.set(value);
    rebuildTimeZoneChoices(viewPreferences.get());
}
void PreferencesViewModel::showAdditionalTimeZone(bool value) {
    additionalTimeZoneChoice.set(value);
    auto preferences = viewPreferences.get(); preferences.showAdditionalTimeZone = value;
    if (value && preferences.additionalTimeZone.empty()) preferences.additionalTimeZone = workspace_.zoneName.get();
    submitViewPreferences(preferences);
}
void PreferencesViewModel::chooseAdditionalTimeZone(int index) {
    if (!viewPreferences.get().showAdditionalTimeZone || index < 0 || static_cast<std::size_t>(index) >= additionalTimeZoneOptionIds_.size()) return;
    auto preferences = viewPreferences.get(); preferences.additionalTimeZone = additionalTimeZoneOptionIds_[static_cast<std::size_t>(index)];
    submitViewPreferences(preferences);
}
void PreferencesViewModel::searchAdditionalTimeZones(const std::string& value) {
    additionalTimeZoneSearch.set(value); rebuildTimeZoneChoices(viewPreferences.get());
}
void PreferencesViewModel::showFavoriteTimeZones(bool value) {
    showFavoriteTimeZonesChoice.set(value); auto preferences = viewPreferences.get(); preferences.showFavoriteTimeZones = value;
    submitViewPreferences(preferences);
}
void PreferencesViewModel::openFavoriteTimeZoneManager() {
    if (favoriteTimeZoneCandidate_.empty()) favoriteTimeZoneCandidate_ = workspace_.zoneName.get();
    favoriteTimeZoneManagerOpen.set(true); preferenceError.set(""); rebuildTimeZoneChoices(viewPreferences.get());
}
void PreferencesViewModel::closeFavoriteTimeZoneManager() { favoriteTimeZoneManagerOpen.set(false); preferenceError.set(""); }
void PreferencesViewModel::searchFavoriteTimeZones(const std::string& value) {
    favoriteTimeZoneSearch.set(value); rebuildTimeZoneChoices(viewPreferences.get());
}
void PreferencesViewModel::chooseFavoriteTimeZone(int index) {
    if (index < 0 || static_cast<std::size_t>(index) >= favoriteTimeZoneOptionIds_.size()) return;
    favoriteTimeZoneCandidate_ = favoriteTimeZoneOptionIds_[static_cast<std::size_t>(index)]; rebuildTimeZoneChoices(viewPreferences.get());
}
void PreferencesViewModel::addFavoriteTimeZone() {
    if (!favoriteTimeZoneManagerOpen.get() || favoriteTimeZoneCandidate_.empty()) return;
    auto preferences = viewPreferences.get();
    if (std::ranges::find(preferences.favoriteTimeZones, favoriteTimeZoneCandidate_) != preferences.favoriteTimeZones.end()) {
        preferenceError.set("That time zone is already in favorites."); return;
    }
    if (preferences.favoriteTimeZones.size() >= CalendarViewPreferences::maxFavoriteTimeZones) {
        preferenceError.set("The favorite time-zone list is full."); return;
    }
    preferences.favoriteTimeZones.push_back(favoriteTimeZoneCandidate_); submitViewPreferences(preferences);
}
std::function<void()> PreferencesViewModel::removeFavoriteTimeZoneAction(std::string id) {
    return [this, id = std::move(id)] {
        if (!favoriteTimeZoneManagerOpen.get()) return;
        auto preferences = viewPreferences.get();
        const auto found = std::ranges::find(preferences.favoriteTimeZones, id);
        if (found == preferences.favoriteTimeZones.end()) return;
        preferences.favoriteTimeZones.erase(found); submitViewPreferences(preferences);
    };
}
void PreferencesViewModel::requestReset() { if (localActive.get()) resetConfirmation.set(true); }
void PreferencesViewModel::cancelReset() { resetConfirmation.set(false); }
void PreferencesViewModel::confirmReset() {
    if (!resetConfirmation.get()) return;
    resetConfirmation.set(false);
    if (!workspace_.resetPreferences()) { preferenceError.set("Could not restore defaults. Existing settings are retained."); return; }
    syncViewChoices(); setCreationChoices(creationPreferences.get()); preferenceError.set("");
}

void PreferencesViewModel::setControlChoices(const CalendarViewPreferences& value) {
    weekStartIndex.set(value.weekStart == 1 ? 0 : value.weekStart == 6 ? 1 : 2);
    weekStartModeIndex.set(value.weekStartsOnSelectedDay ? 1 : 0);
    weekDayCountIndex.set(value.weekDays == 5 ? 0 : 1);
    weekendDaysIndex.set(static_cast<int>(std::ranges::find(weekendDayMasks, value.weekendDays) - weekendDayMasks.begin()));
    monthWeekCountIndex.set(value.monthWeeks - 4);
    weekNumberRuleIndex.set(value.customWeekNumberStart ? 1 : 0);
    const iiCalendarIntegration::Date first(2001, 1, 1);
    const iiCalendarIntegration::Date custom(2001, static_cast<unsigned>(value.customWeekStartMonth), static_cast<unsigned>(value.customWeekStartDay));
    customWeekDateIndex.set(static_cast<int>(custom.epochDay() - first.epochDay()));
    const std::array ranges{7, 14, 30, 90};
    agendaRangeIndex.set(static_cast<int>(std::find(ranges.begin(), ranges.end(), value.agendaDays) - ranges.begin()));
    eventTextSizeIndex.set(value.eventTextSize);
    dayStartIndex.set(value.dayStartHour); dayEndIndex.set(value.dayEndHour - 1);
    const auto& visibleHours = CalendarViewPreferences::visibleHourCounts;
    visibleHoursIndex.set(static_cast<int>(std::find(visibleHours.begin(), visibleHours.end(), value.visibleHours) - visibleHours.begin()));
    showEndChoice.set(value.showEventEndTimes); showTasksChoice.set(value.showTasksInCalendar);
    showCompletedChoice.set(value.showCompletedTasks); showWeekNumbersChoice.set(value.showWeekNumbers);
    dimPastChoice.set(value.dimPastDays);
    multiDayChoice.set(value.multiDayInAllDayArea);
    combineIdenticalChoice.set(value.combineIdenticalEvents);
    showHiddenChoice.set(value.showHiddenItems);
    showEmojiChoice.set(value.showEmojiBadges);
    showMapsChoice.set(value.showLocationMaps);
    iconDateChoice.set(value.iconDate);statusVisibleChoice.set(value.statusVisible);statusUpcomingChoice.set(value.statusUpcoming);
    statusRemainingChoice.set(value.statusRemaining);statusConferenceChoice.set(value.statusConference);indicatorBadgeIndex.set(value.badgeUpcoming?1:0);
    organizeTasksChoice.set(value.organizeTasksByList);
    overrideTimeZoneChoice.set(value.overrideDisplayTimeZone);
    additionalTimeZoneChoice.set(value.showAdditionalTimeZone);
    showFavoriteTimeZonesChoice.set(value.showFavoriteTimeZones);
    std::vector<PreferenceFavoriteZoneRow> favoriteRows;
    for (const auto& id : value.favoriteTimeZones) favoriteRows.push_back({id});
    favoriteTimeZoneRows.set(std::move(favoriteRows));
    rebuildTimeZoneChoices(value);
}
// The SDK selector is bounded to 400 entries; search keeps every supported
// IANA identifier reachable without truncating the actual zone database.
void PreferencesViewModel::rebuildTimeZoneChoices(const CalendarViewPreferences& value) {
    const auto selected = value.displayTimeZone.empty() ? workspace_.zoneName.get() : value.displayTimeZone;
    displayTimeZoneChoices.set(timeZoneChoices(timeZoneIds_, selected, timeZoneSearch.get(),
                                               value.overrideDisplayTimeZone ? selected : "System", timeZoneOptionIds_));
    const auto additional = value.additionalTimeZone.empty() ? workspace_.zoneName.get() : value.additionalTimeZone;
    additionalTimeZoneChoices.set(timeZoneChoices(timeZoneIds_, additional, additionalTimeZoneSearch.get(),
                                                  value.additionalTimeZone.empty() ? "Choose a time zone" : additional,
                                                  additionalTimeZoneOptionIds_));
    const auto favorite = favoriteTimeZoneCandidate_.empty() ? workspace_.zoneName.get() : favoriteTimeZoneCandidate_;
    favoriteTimeZoneChoices.set(timeZoneChoices(timeZoneIds_, favorite, favoriteTimeZoneSearch.get(), favorite,
                                                favoriteTimeZoneOptionIds_));
}
void PreferencesViewModel::syncViewChoices() { setControlChoices(viewPreferences.get()); }
void PreferencesViewModel::recoverControlChoices(const CalendarViewPreferences& attempted) {
    syncViewChoices();
    const auto lifetime = std::weak_ptr(lifetime_);
    if (!defer_ || !defer_([lifetime, this, attempted] {
            if (lifetime.expired()) return;
            // A selector can finish its native callback after the synchronous
            // model echo. Reapply the saved value on the next UI turn.
            setControlChoices(attempted);
            syncViewChoices();
        })) preferenceError.set(preferenceError.get() + " Reopen Preferences to refresh the control.");
}
void PreferencesViewModel::submitViewPreferences(const CalendarViewPreferences& preferences) {
    if (preferences.dayStartHour >= preferences.dayEndHour) {
        preferenceError.set("Day start must be earlier than day end."); recoverControlChoices(preferences); return;
    }
    const bool saved = workspace_.applyViewPreferences(preferences);
    preferenceError.set(saved ? "" : "Could not save view settings. The previous values are retained.");
    if (saved) syncViewChoices(); else recoverControlChoices(preferences);
}
// Preserve the exact destination identity even when names are identical. An
// unavailable saved destination remains visible but cannot be reselected.
void PreferencesViewModel::setCreationChoices(const CalendarCreationPreferences& value) {
    goTodayChoice.set(value.goTodayAfterAdding);
    const auto& durations = CalendarCreationPreferences::eventDurations;
    eventDurationIndex.set(static_cast<int>(std::find(durations.begin(), durations.end(), value.eventDurationMinutes) - durations.begin()));
    lvui::ListItemSelectorConfiguration choices;
    choices.placeholder = "Automatic";
    choices.options.push_back({"Automatic"});
    defaultCalendarIds_.clear(); defaultCalendarIds_.push_back("");
    bool found = value.defaultCalendarId.empty();
    bool writable = false;
    for (const auto& calendar : workspace_.calendars.get()) {
        if (calendar.readOnly) continue;
        writable = true;
        if (choices.options.size() >= 399) continue;
        if (calendar.id == value.defaultCalendarId) { choices.selected_index = static_cast<int>(choices.options.size()); found = true; }
        choices.options.push_back({workspace_.calendarDestinationLabel(calendar)});
        defaultCalendarIds_.push_back(calendar.id);
    }
    if (!found) {
        choices.selected_index = static_cast<int>(choices.options.size());
        choices.options.push_back({"Unavailable · " + value.defaultCalendarId, false});
        defaultCalendarIds_.push_back(value.defaultCalendarId);
    }
    hasWritableCalendar.set(writable);
    defaultCalendarChoices.set(std::move(choices));
    if (value.defaultTaskListId.empty()) defaultTaskListLabel.set("Automatic");
    else if (value.defaultTaskAccountId.empty()) {
        const auto calendars = workspace_.calendars.get();
        const auto foundCalendar = std::ranges::find_if(calendars, [&](const auto& calendar) {
            return calendar.accountId.empty() && calendar.id == value.defaultTaskListId && !calendar.readOnly;
        });
        defaultTaskListLabel.set(foundCalendar == calendars.end() ? "Unavailable · " + value.defaultTaskListId :
                                 foundCalendar->name + " · " + workspace_.calendarOwnerLabel(*foundCalendar));
    } else {
        const auto rows = sidebarRows.get();
        const auto account = std::ranges::find_if(rows, [&](const auto& row) { return row.account && row.id == "account:" + value.defaultTaskAccountId; });
        const auto listName = value.defaultTaskListName.empty() ? value.defaultTaskListId : value.defaultTaskListName;
        defaultTaskListLabel.set(account == rows.end() ? "Unavailable · " + listName : listName + " · " + account->name);
    }
}
void PreferencesViewModel::recoverCreationChoices(const CalendarCreationPreferences& attempted) {
    setCreationChoices(creationPreferences.get());
    const auto lifetime = std::weak_ptr(lifetime_);
    if (!defer_ || !defer_([lifetime, this, attempted] {
            if (lifetime.expired()) return;
            setCreationChoices(attempted); setCreationChoices(creationPreferences.get());
        })) preferenceError.set(preferenceError.get() + " Reopen Preferences to refresh the control.");
}
void PreferencesViewModel::submitCreationPreferences(const CalendarCreationPreferences& value) {
    const bool saved = workspace_.applyCreationPreferences(value);
    preferenceError.set(saved ? "" : "Could not save defaults. The previous values are retained.");
    if (saved) setCreationChoices(creationPreferences.get()); else recoverCreationChoices(value);
}
void PreferencesViewModel::chooseDefaultCalendar(int index) {
    if (index < 0 || static_cast<std::size_t>(index) >= defaultCalendarIds_.size()) return;
    const auto id = defaultCalendarIds_[static_cast<std::size_t>(index)];
    const auto calendars = workspace_.calendars.get();
    if (!id.empty() && std::ranges::none_of(calendars, [&](const auto& calendar) { return calendar.id == id && !calendar.readOnly; })) {
        recoverCreationChoices(creationPreferences.get()); return;
    }
    auto value = creationPreferences.get(); value.defaultCalendarId = id; submitCreationPreferences(value);
}
void PreferencesViewModel::chooseEventDuration(int index) {
    const auto& durations = CalendarCreationPreferences::eventDurations;
    if (index < 0 || static_cast<std::size_t>(index) >= durations.size()) return;
    eventDurationIndex.set(index); auto value = creationPreferences.get(); value.eventDurationMinutes = durations[index]; submitCreationPreferences(value);
}
// The chooser starts with the local source and exact account identities. A
// saved but disconnected account is shown as unavailable, never substituted.
void PreferencesViewModel::openDefaultTaskList() {
    if (!localActive.get()) return;
    taskListPickerTitle.set(addingSetTask_ ? "Add task list to set" : "Choose default task list");
    taskListChoiceAccessibility.set(addingSetTask_ ? "Set task list choice" : "Default task list choice");
    taskListConfirmText.set(addingSetTask_ ? "Add list" : "Use list");
    lvui::ListItemSelectorConfiguration accounts;
    accounts.placeholder = "Choose source"; accounts.options.push_back({serverAccountsOnly ? "Daymark" : "On this device"});
    preferenceTaskAccountIds_.clear(); preferenceTaskAccountIds_.push_back("");
    const auto saved = creationPreferences.get();
    bool found = saved.defaultTaskAccountId.empty();
    for (const auto& row : sidebarRows.get()) if (row.account && row.id.starts_with("account:") && row.id.size() > 8) {
        const auto id = row.id.substr(8);
        if (accounts.options.size() >= 399) break;
        if (id == saved.defaultTaskAccountId) { accounts.selected_index = static_cast<int>(accounts.options.size()); found = true; }
        accounts.options.push_back({row.name}); preferenceTaskAccountIds_.push_back(id);
    }
    if (!found) {
        accounts.selected_index = static_cast<int>(accounts.options.size());
        accounts.options.push_back({"Unavailable · " + saved.defaultTaskAccountId, false});
        preferenceTaskAccountIds_.push_back(saved.defaultTaskAccountId);
    }
    const auto selected = accounts.selected_index;
    lvui::ListItemSelectorConfiguration emptyLists; emptyLists.options.push_back({"Automatic"});
    preferenceTaskLists.set(std::move(emptyLists));
    preferenceTaskAccounts.set(std::move(accounts)); taskListPickerOpen.set(true);
    choosePreferenceTaskAccount(selected);
}

void PreferencesViewModel::setPreferenceTaskLists(std::vector<iiCalendarIntegration::RemoteTaskList> lists) {
    std::set<std::string, std::less<>> ids;
    if (lists.size() >= 399 || std::ranges::any_of(lists, [&](const auto& list) { return list.id.empty() || !ids.insert(list.id).second; })) {
        preferenceTaskListMessage.set("The task lists could not be displayed safely. Retry or choose another account.");
        taskListCanConfirm.set(false); return;
    }
    preferenceTaskListRows_ = std::move(lists);
    preferenceTaskListIds_.clear(); preferenceTaskListIds_.push_back("");
    lvui::ListItemSelectorConfiguration choices; choices.placeholder = "Select list";
    choices.options.push_back({"Automatic"});
    const auto saved = creationPreferences.get();
    bool found = saved.defaultTaskListId.empty() || saved.defaultTaskAccountId != preferenceTaskAccount_;
    std::map<std::string, std::size_t, std::less<>> counts;
    for (const auto& list : preferenceTaskListRows_) ++counts[list.title.empty() ? list.id : list.title];
    for (const auto& list : preferenceTaskListRows_) {
        auto label = list.title.empty() ? list.id : list.title;
        if (counts[label] > 1) label += " · " + list.id;
        if (list.requiresConfirmation) label += " · " + list.sourceName + " · " + list.sourceId + " (connect source)";
        if (list.readOnly) label += " · Read only";
        if (saved.defaultTaskAccountId == preferenceTaskAccount_ && saved.defaultTaskListId == list.id) {
            choices.selected_index = static_cast<int>(choices.options.size()); found = true;
        }
        choices.options.push_back({std::move(label), !list.readOnly || list.requiresConfirmation || addingSetTask_}); preferenceTaskListIds_.push_back(list.id);
    }
    if (!found) {
        choices.selected_index = static_cast<int>(choices.options.size());
        choices.options.push_back({"Unavailable · " + saved.defaultTaskListId, false});
        preferenceTaskListIds_.push_back(saved.defaultTaskListId);
    }
    preferenceTaskListId_ = found && choices.selected_index > 0 ? preferenceTaskListIds_[static_cast<std::size_t>(choices.selected_index)] : "";
    preferenceTaskLists.set(std::move(choices));
    taskListCanConfirm.set(found && (!addingSetTask_ || !preferenceTaskListId_.empty()));
    preferenceTaskListMessage.set(found ? (addingSetTask_ && preferenceTaskListId_.empty() ? "Choose a specific list." : "") :
                                  "The saved list is unavailable. Choose another list or Automatic.");
    if (found && !preferenceTaskListId_.empty()) choosePreferenceTaskList(preferenceTaskLists.get().selected_index);
}

void PreferencesViewModel::choosePreferenceTaskAccount(int index) {
    if (index < 0 || static_cast<std::size_t>(index) >= preferenceTaskAccountIds_.size()) return;
    preferenceTaskAccount_ = preferenceTaskAccountIds_[static_cast<std::size_t>(index)];
    approvedTaskSourceId_.clear();
    taskListConfirmText.set(addingSetTask_ ? "Add list" : "Use list");
    remindersReadUnavailable.set(!preferenceTaskAccount_.empty() && workspace_.taskAccountUsesReminders(preferenceTaskAccount_));
    remindersSourceConnected.set(!preferenceTaskAccount_.empty() && workspace_.hasLinkedReminderSource(preferenceTaskAccount_));
    auto accounts = preferenceTaskAccounts.get(); accounts.selected_index = index; preferenceTaskAccounts.set(std::move(accounts));
    const auto generation = ++preferenceTaskGeneration_;
    remindersPermissionDenied.set(false); taskListCanConfirm.set(false); preferenceTaskListMessage.set("");
    if (preferenceTaskAccount_.empty()) {
        taskListLoading.set(false);
        std::vector<iiCalendarIntegration::RemoteTaskList> local;
        for (const auto& calendar : workspace_.calendars.get())
            if (calendar.accountId.empty() && !calendar.readOnly) local.push_back({calendar.id, calendar.name});
        setPreferenceTaskLists(std::move(local)); return;
    }
    const auto rows = sidebarRows.get();
    if (std::ranges::none_of(rows, [&](const auto& row) { return row.account && row.id == "account:" + preferenceTaskAccount_; })) {
        taskListLoading.set(false); preferenceTaskListMessage.set("This account is unavailable. Choose another source."); return;
    }
    taskListLoading.set(true); preferenceTaskListMessage.set("Loading task lists…");
    const auto lifetime = std::weak_ptr(lifetime_);
    const bool deviceReminders = workspace_.taskAccountUsesReminders(preferenceTaskAccount_);
    workspace_.requestPreferenceTaskLists(preferenceTaskAccount_, [this, lifetime, generation, deviceReminders](auto error, auto lists) {
        if (lifetime.expired() || generation != preferenceTaskGeneration_ || !taskListPickerOpen.get()) return;
        taskListLoading.set(false);
        if (error) {
            const bool denied = deviceReminders && *error == iiCalendarIntegration::ExternalCalendarErrorCode::PermissionDenied;
            remindersPermissionDenied.set(denied);
            preferenceTaskListMessage.set(denied ? "Reminders access is denied. Open System Settings, then retry." : "Could not load task lists. Retry or choose another source.");
            taskListCanConfirm.set(false); return;
        }
        setPreferenceTaskLists(std::move(lists));
    });
}
void PreferencesViewModel::choosePreferenceTaskList(int index) {
    if (taskListLoading.get() || index < 0 || static_cast<std::size_t>(index) >= preferenceTaskListIds_.size()) return;
    const auto& id = preferenceTaskListIds_[static_cast<std::size_t>(index)];
    if (!id.empty() && std::ranges::none_of(preferenceTaskListRows_, [&](const auto& list) { return list.id == id; })) return;
    preferenceTaskListId_ = id;
    auto choices = preferenceTaskLists.get(); choices.selected_index = index; preferenceTaskLists.set(std::move(choices));
    taskListCanConfirm.set(!addingSetTask_ || !id.empty());
    const auto selected = std::ranges::find_if(preferenceTaskListRows_, [&](const auto& list) { return list.id == id; });
    const bool needsLink = selected != preferenceTaskListRows_.end() && selected->requiresConfirmation;
    taskListConfirmText.set(needsLink ? (selected->readOnly && !addingSetTask_ ? "Connect source" : "Connect source & use list") : addingSetTask_ ? "Add list" : "Use list");
    preferenceTaskListMessage.set(needsLink ? "Connect this Reminders source to read its lists for the selected calendar account." :
                                  addingSetTask_ && id.empty() ? "Choose a specific list." : "");
}
void PreferencesViewModel::confirmDefaultTaskList() {
    if (!taskListPickerOpen.get() || taskListLoading.get() || !taskListCanConfirm.get()) return;
    auto value = creationPreferences.get();
    value.defaultTaskAccountId.clear(); value.defaultTaskListId.clear(); value.defaultTaskListName.clear();
    if (!preferenceTaskListId_.empty()) {
        const auto found = std::ranges::find_if(preferenceTaskListRows_, [&](const auto& list) { return list.id == preferenceTaskListId_; });
        if (found == preferenceTaskListRows_.end()) { preferenceTaskListMessage.set("The selected list is unavailable."); return; }
        if (!preferenceTaskAccount_.empty() && found->requiresConfirmation && approvedTaskSourceId_ != found->sourceId) {
            if (found->sourceId.empty()) { preferenceTaskListMessage.set("This Reminders source has no stable identifier."); return; }
            const auto source = found->sourceId, account = preferenceTaskAccount_;
            const auto generation = preferenceTaskGeneration_;
            const auto lifetime = std::weak_ptr(lifetime_);
            taskListLoading.set(true); taskListCanConfirm.set(false); preferenceTaskListMessage.set("Connecting Reminders source…");
            workspace_.linkPreferenceReminderSource(account, source, [this, lifetime, generation, source](auto error) {
                if (lifetime.expired() || generation != preferenceTaskGeneration_ || !taskListPickerOpen.get()) return;
                taskListLoading.set(false); taskListCanConfirm.set(true);
                if (error) { preferenceTaskListMessage.set("Could not connect this Reminders source. Check access and retry."); return; }
                approvedTaskSourceId_ = source;
                confirmDefaultTaskList();
            });
            return;
        }
        if (found->readOnly && !addingSetTask_) {
            if (approvedTaskSourceId_ == found->sourceId && !approvedTaskSourceId_.empty()) {
                cancelDefaultTaskList(); status.set("Reminders source connected. Its list is read-only.");
            } else preferenceTaskListMessage.set("Choose a writable default task list.");
            return;
        }
        if (preferenceTaskAccount_.empty()) {
            const auto calendars = workspace_.calendars.get();
            if (std::ranges::none_of(calendars, [&](const auto& calendar) { return calendar.id == found->id && calendar.accountId.empty() && !calendar.readOnly; })) {
                preferenceTaskListMessage.set("The selected local list is unavailable."); return;
            }
        } else {
            const auto rows = sidebarRows.get();
            if (std::ranges::none_of(rows, [&](const auto& row) { return row.account && row.id == "account:" + preferenceTaskAccount_; })) {
                preferenceTaskListMessage.set("The selected account is unavailable."); return;
            }
        }
        value.defaultTaskAccountId = preferenceTaskAccount_; value.defaultTaskListId = found->id; value.defaultTaskListName = found->title;
    }
    if (addingSetTask_) {
        if (!calendarSetEditorOpen.get() || value.defaultTaskListId.empty()) {
            preferenceTaskListMessage.set("Choose a specific task list for this set."); return;
        }
        const auto duplicate = std::ranges::any_of(calendarSetDraft_.taskLists, [&](const auto& list) {
            return list.accountId == value.defaultTaskAccountId && list.listId == value.defaultTaskListId;
        });
        if (!duplicate) calendarSetDraft_.taskLists.push_back({value.defaultTaskAccountId, value.defaultTaskListId, value.defaultTaskListName});
        cancelDefaultTaskList(); refreshCalendarSetEditor(); return;
    }
    submitCreationPreferences(value);
    if (creationPreferences.get() == value) cancelDefaultTaskList();
    else preferenceTaskListMessage.set("Could not save the default list. The previous value is retained.");
}
void PreferencesViewModel::cancelDefaultTaskList() {
    ++preferenceTaskGeneration_; taskListPickerOpen.set(false); taskListLoading.set(false); taskListCanConfirm.set(false);
    remindersPermissionDenied.set(false); preferenceTaskListMessage.set("");
    remindersReadUnavailable.set(false);
    remindersSourceConnected.set(false);
    approvedTaskSourceId_.clear();
    addingSetTask_ = false;
}
void PreferencesViewModel::retryPreferenceTaskLists() {
    if (taskListPickerOpen.get()) choosePreferenceTaskAccount(preferenceTaskAccounts.get().selected_index);
}
void PreferencesViewModel::openRemindersSettings() { workspace_.openRemindersSettings(); }
void PreferencesViewModel::disconnectReminderSource() {
    if (!taskListPickerOpen.get() || taskListLoading.get() || !remindersSourceConnected.get()) return;
    const auto account = preferenceTaskAccount_;
    const auto generation = preferenceTaskGeneration_;
    const auto lifetime = std::weak_ptr(lifetime_);
    taskListLoading.set(true); taskListCanConfirm.set(false); preferenceTaskListMessage.set("Disconnecting Reminders source…");
    workspace_.linkPreferenceReminderSource(account, "", [this, lifetime, generation](auto error) {
        if (lifetime.expired() || generation != preferenceTaskGeneration_ || !taskListPickerOpen.get()) return;
        taskListLoading.set(false);
        if (error) { preferenceTaskListMessage.set("Could not disconnect the Reminders source. Retry."); taskListCanConfirm.set(true); return; }
        remindersSourceConnected.set(false); approvedTaskSourceId_.clear();
        choosePreferenceTaskAccount(preferenceTaskAccounts.get().selected_index);
    });
}
void PreferencesViewModel::createLocalCalendar() {
    const auto close = closeWindow_;
    workspace_.openCalendarModal();
    if (workspace_.calendarModalOpen.get() && close) close();
}
void PreferencesViewModel::addAccountFromDefaults() { openAccounts(); workspace_.openAccountPicker(); }
void PreferencesViewModel::chooseWeekStart(int index) {
    static constexpr std::array values{1, 6, 7};
    if (index < 0 || index >= static_cast<int>(values.size())) return;
    weekStartIndex.set(index);
    auto p = viewPreferences.get(); p.weekStart = values[index]; submitViewPreferences(p);
}
void PreferencesViewModel::chooseWeekStartMode(int index) {
    if (index < 0 || index > 1) return;
    weekStartModeIndex.set(index); auto p = viewPreferences.get();
    p.weekStartsOnSelectedDay = index == 1; submitViewPreferences(p);
}
void PreferencesViewModel::chooseWeekDays(int index) {
    if (index < 0 || index > 1) return;
    weekDayCountIndex.set(index); auto p = viewPreferences.get();
    p.weekDays = index == 0 ? 5 : 7; submitViewPreferences(p);
}
void PreferencesViewModel::chooseWeekendDays(int index) {
    if (index < 0 || index >= static_cast<int>(weekendDayMasks.size())) return;
    weekendDaysIndex.set(index); auto p = viewPreferences.get();
    p.weekendDays = weekendDayMasks[static_cast<std::size_t>(index)]; submitViewPreferences(p);
}
void PreferencesViewModel::chooseMonthWeeks(int index) {
    if (index < 0 || index > 2) return;
    monthWeekCountIndex.set(index); auto p = viewPreferences.get(); p.monthWeeks = index + 4; submitViewPreferences(p);
}
void PreferencesViewModel::chooseAgendaRange(int index) {
    static constexpr std::array values{7, 14, 30, 90};
    if (index < 0 || index >= static_cast<int>(values.size())) return;
    agendaRangeIndex.set(index);
    auto p = viewPreferences.get(); p.agendaDays = values[index]; submitViewPreferences(p);
}
void PreferencesViewModel::chooseEventTextSize(int index) {
    if (index < 0 || index >= static_cast<int>(eventTextSizes.size())) return;
    eventTextSizeIndex.set(index); auto p = viewPreferences.get(); p.eventTextSize = index; submitViewPreferences(p);
}
void PreferencesViewModel::chooseDayStart(int index) {
    if (index < 0 || index > 23) return;
    dayStartIndex.set(index); auto p = viewPreferences.get(); p.dayStartHour = index; submitViewPreferences(p);
}
void PreferencesViewModel::chooseDayEnd(int index) {
    if (index < 0 || index > 23) return;
    dayEndIndex.set(index); auto p = viewPreferences.get(); p.dayEndHour = index + 1; submitViewPreferences(p);
}
void PreferencesViewModel::chooseVisibleHours(int index) {
    const auto& values = CalendarViewPreferences::visibleHourCounts;
    if (index < 0 || index >= static_cast<int>(values.size())) return;
    visibleHoursIndex.set(index); auto p = viewPreferences.get(); p.visibleHours = values[index]; submitViewPreferences(p);
}
void PreferencesViewModel::showEventEndTimes(bool value) {
    showEndChoice.set(value); auto p = viewPreferences.get(); p.showEventEndTimes = value; submitViewPreferences(p);
}
void PreferencesViewModel::showTasksInCalendar(bool value) {
    showTasksChoice.set(value); auto p = viewPreferences.get(); p.showTasksInCalendar = value; submitViewPreferences(p);
}
void PreferencesViewModel::showCompletedTasks(bool value) {
    showCompletedChoice.set(value); auto p = viewPreferences.get(); p.showCompletedTasks = value; submitViewPreferences(p);
}
void PreferencesViewModel::organizeTasks(bool value) {
    organizeTasksChoice.set(value); auto p = viewPreferences.get(); p.organizeTasksByList = value; submitViewPreferences(p);
}
void PreferencesViewModel::showCalendarWeekNumbers(bool value) {
    showWeekNumbersChoice.set(value); auto p = viewPreferences.get(); p.showWeekNumbers = value; submitViewPreferences(p);
}
void PreferencesViewModel::chooseWeekNumberRule(int index) {
    if (index < 0 || index > 1) return;
    auto p = viewPreferences.get(); p.customWeekNumberStart = index == 1; submitViewPreferences(p);
}
void PreferencesViewModel::chooseCustomWeekDate(int index) {
    if (index < 0 || static_cast<std::size_t>(index) >= customWeekDates.size()) return;
    const auto selected = iiCalendarIntegration::Date(2001, 1, 1).addDays(index);
    auto p = viewPreferences.get(); p.customWeekStartMonth = static_cast<int>(selected.month());
    p.customWeekStartDay = static_cast<int>(selected.day()); submitViewPreferences(p);
}
void PreferencesViewModel::dimPastDays(bool value) {
    dimPastChoice.set(value); auto p = viewPreferences.get(); p.dimPastDays = value; submitViewPreferences(p);
}
void PreferencesViewModel::showMultiDayInAllDayArea(bool value) {
    multiDayChoice.set(value); auto p = viewPreferences.get(); p.multiDayInAllDayArea = value; submitViewPreferences(p);
}
void PreferencesViewModel::combineIdenticalEvents(bool value) {
    combineIdenticalChoice.set(value); auto p = viewPreferences.get(); p.combineIdenticalEvents = value; submitViewPreferences(p);
}
void PreferencesViewModel::showHiddenItems(bool value) {
    showHiddenChoice.set(value); auto p = viewPreferences.get(); p.showHiddenItems = value; submitViewPreferences(p);
}
void PreferencesViewModel::showEmojiBadges(bool value) {
    showEmojiChoice.set(value); auto p = viewPreferences.get(); p.showEmojiBadges = value; submitViewPreferences(p);
}
void PreferencesViewModel::showLocationMaps(bool value) {
    showMapsChoice.set(value); auto p = viewPreferences.get(); p.showLocationMaps = value; submitViewPreferences(p);
}
void PreferencesViewModel::goTodayAfterAdding(bool value) {
    goTodayChoice.set(value); auto p = creationPreferences.get(); p.goTodayAfterAdding = value; submitCreationPreferences(p);
}
void PreferencesViewModel::openAccountPicker() { iCloudPassword.set(""); iCloudFormOpen.set(false); workspace_.openAccountPicker(); }
bool PreferencesViewModel::beginAccountSelection() {
    if (!workspace_.localActive.get() || !workspace_.workspace) {
        status.set("Open a Daymark workspace before adding an account."); return false;
    }
    if (workspace_.calendarModalOpen.get() || workspace_.eventModalOpen.get() || workspace_.moveConfirmOpen.get() ||
        workspace_.deleteConfirmOpen.get() || workspace_.connectedTaskDialogOpen.get() || workspace_.connectedTaskSaving.get()) {
        status.set("Close the current calendar dialog before adding an account."); return false;
    }
    if (!accountPickerOpen.get()) workspace_.openAccountPicker();
    if (!accountPickerOpen.get()) {
        status.set("Could not start account selection. Try again."); return false;
    }
    return true;
}
void PreferencesViewModel::openICloudForm() {
    if (!beginAccountSelection()) return;
    // A pending device-permission watcher must not replace this form with a
    // source picker while the user is entering a direct iCloud credential.
    if (workspace_.deviceAccessNeedsSettings.get() || workspace_.accountConnectionPending()) {
        workspace_.cancelAccountPicker();
        if (!beginAccountSelection()) return;
    }
    if (!iCloudFormOpen.get()) status.set("");
    iCloudPassword.set(""); iCloudFormOpen.set(true);
}
void PreferencesViewModel::cancelICloudForm() {
    iCloudPassword.set(""); iCloudFormOpen.set(false);
    // Retire the unfinished provider as well as its worker revision, then
    // return to the account list without disturbing published accounts.
    workspace_.cancelAccountPicker();
    workspace_.openAccountPicker();
}
void PreferencesViewModel::iCloudAccountEdited(std::string value) { iCloudAccount.set(std::move(value)); }
void PreferencesViewModel::iCloudPasswordEdited(std::string value) { iCloudPassword.set(std::move(value)); }
void PreferencesViewModel::submitICloud() {
    auto password = iCloudPassword.get(); iCloudPassword.set("");
    workspace_.connectICloudDirect(iCloudAccount.get(), std::move(password));
}
void PreferencesViewModel::cancelAccountPicker() { iCloudPassword.set(""); iCloudFormOpen.set(false); workspace_.cancelAccountPicker(); }
void PreferencesViewModel::connectICloud() {
    if (!beginAccountSelection()) return;
    iCloudPassword.set(""); iCloudFormOpen.set(false); workspace_.connectICloud();
}
void PreferencesViewModel::connectDevice() {
    if (!beginAccountSelection()) return;
    iCloudPassword.set(""); iCloudFormOpen.set(false); workspace_.connectDevice();
}
void PreferencesViewModel::openCalendarSettings() { workspace_.openCalendarSettings(); }
void PreferencesViewModel::connectGoogle() {
    if (!beginAccountSelection()) return;
    iCloudPassword.set(""); iCloudFormOpen.set(false); workspace_.connectGoogle();
}
void PreferencesViewModel::connectOutlook() {
    if (!beginAccountSelection()) return;
    iCloudPassword.set(""); iCloudFormOpen.set(false); workspace_.connectOutlook();
}
std::function<void()> PreferencesViewModel::deviceSourceAction(std::string id) { return workspace_.deviceSourceAction(std::move(id)); }
void PreferencesViewModel::cancelDeviceSourceSelection() { workspace_.cancelDeviceSourceSelection(); }
// Retire connections only after the user confirms this exact workspace action.
void PreferencesViewModel::signOut() { if (localActive.get()) signOutConfirmation.set(true); }
void PreferencesViewModel::cancelSignOut() { signOutConfirmation.set(false); }
void PreferencesViewModel::confirmSignOut() {
    if (!signOutConfirmation.get()) return;
    signOutConfirmation.set(false);
    const auto close = closeWindow_;
    workspace_.disconnectAccounts();
    if (close) close();
}
