#include "LoginViewModel.h"
#include "CalendarSetSchedule.h"
#include <cmath>
#include "CalendarQuickAdd.h"
#include <LVUI/StyleTokens.h>
#include <array>
#include <charconv>
#include <cctype>
#include <set>
#include <stdexcept>
#include <utility>

namespace {
constexpr std::array alertMinutes{-1, 0, 5, 10, 15, 30, 60, 1440};
constexpr std::array repeats{iiCalendarIntegration::Frequency::None, iiCalendarIntegration::Frequency::Daily,
    iiCalendarIntegration::Frequency::Weekly, iiCalendarIntegration::Frequency::Monthly, iiCalendarIntegration::Frequency::Yearly};
constexpr std::size_t selectorLimit = 400; // LVUI ListItemSelector's documented limit.
constexpr std::string_view googleTaskNotice = "Google Tasks: end date is scheduled; no deadline, start date, time or availability.";
constexpr std::string_view externalTaskNotice = "Tasks do not save calendar availability.";
constexpr std::string_view quickReviewNotice = "Fix the quick entry or use its text as the title before saving.";

// Provider messages never include credentials or response content.
std::string externalCreationError(iiCalendarIntegration::ExternalCalendarErrorCode code, bool writing) {
    using Code = iiCalendarIntegration::ExternalCalendarErrorCode;
    switch (code) {
    case Code::AuthenticationRequired: return "Reconnect this account to grant calendar and task access.";
    case Code::PermissionDenied: return "The provider denied access or this destination is read-only.";
    case Code::NotFound: return "The selected calendar or task list is no longer available.";
    case Code::Unsupported: return "The provider cannot save one or more selected fields, such as repeat, alert, or location.";
    case Code::LimitExceeded: return "This account has too many items or lists to complete the request.";
    case Code::RateLimited: return "The provider is limiting requests. Try again later.";
    case Code::Busy: return "Another request is already running for this account.";
    default:
        return writing ? "The provider did not confirm the result. Check the account before retrying; the item may have been created."
                       : "Could not load task lists for this account.";
    }
}

// Map calendar categories to the LVUI library's three swatch roles.
struct Swatch final {
    lvui::StyleColor color, background, text;
};
using namespace lvui::figma_defaults;
constexpr std::array swatches{
    Swatch{accent_green_default, accent_green_subtle, accent_green_text},
    Swatch{accent_purple_default, accent_purple_subtle, accent_purple_text},
    Swatch{accent_blue_default, accent_blue_subtle, accent_blue_text},
    Swatch{accent_orange_default, accent_orange_subtle, accent_orange_text},
    Swatch{accent_red_default, accent_red_subtle, accent_red_text},
};
ii::gui::WidgetColor widgetColor(lvui::StyleColor value) {
    return {value.red, value.green, value.blue, value.alpha};
}

// Render a saved alert, including minute values supplied by the application API.
std::string alertLabel(int minutes) {
    if (minutes < 0) return "None";
    if (minutes == 0) return "At time of event";
    if (minutes == 60) return "1 hour before";
    if (minutes == 1440) return "1 day before";
    return std::to_string(minutes) + (minutes == 1 ? " minute before" : " minutes before");
}

// Commas delimit tags in the editor. Untouched legacy tags are never parsed.
std::vector<std::string> splitTags(std::string_view source) {
    std::vector<std::string> result;
    while (!source.empty()) {
        const auto comma = source.find(',');
        const auto separator = comma;
        const auto part = source.substr(0, separator);
        const auto first = part.find_first_not_of(" \t");
        if (first != part.npos) result.emplace_back(part.substr(first, part.find_last_not_of(" \t") - first + 1));
        if (separator == source.npos) break;
        source.remove_prefix(separator + 1);
    }
    return result;
}

// Strict decimal input avoids accepting a partially typed value or overflow.
unsigned personalNumber(const std::string& text, unsigned minimum, unsigned maximum, const char* message) {
    unsigned result = 0;
    const auto parsed = std::from_chars(text.data(), text.data() + text.size(), result);
    if (text.empty() || parsed.ec != std::errc{} || parsed.ptr != text.data() + text.size() || result < minimum || result > maximum)
        throw std::invalid_argument(message);
    return result;
}

std::string editableTime(iiCalendarIntegration::Instant instant, const iiCalendarIntegration::TimeZone& zone);

// Produce the right column from stored fields and the selected occurrence.
CalendarInspector makeInspector(const CalendarDisplayItem& item, const iiCalendarIntegration::Event& event,
                                const iiCalendarIntegration::TimeZone& zone, const std::vector<std::string>& repeatOptions,
                                const std::string& accountLabel) {
    CalendarInspector result;
    result.date = item.dateLabel;
    result.duration = item.durationLabel;
    result.calendar = item.calendar;
    if (!accountLabel.empty()) result.calendar += " · " + accountLabel;
    result.color = item.color;
    result.location = item.location;
    result.notes = item.notes;
    result.availability = event.busy ? "Busy" : "Free";
    result.repeat = repeatOptions.at(static_cast<std::size_t>(event.recurrence.frequency));
    result.alert = alertLabel(event.alarms.empty() ? -1 : static_cast<int>(event.alarms.front().beforeStart.seconds() / 60));
    if (event.alarms.size() > 1) result.alert += " · " + std::to_string(event.alarms.size() - 1) + " more";
    if (event.recurrence.frequency != iiCalendarIntegration::Frequency::None) {
        if (event.recurrence.interval > 1) result.repeat += " · every " + std::to_string(event.recurrence.interval);
        if (event.recurrence.count) result.repeat += " · " + std::to_string(*event.recurrence.count) + " occurrences";
        else if (event.recurrence.until) result.repeat += " · until " + event.recurrence.until->toString();
    }
    if (event.priority) result.priority = std::to_string(event.priority) + " (1 highest)";
    if (item.task) result.progress = std::to_string(event.percentComplete) + "%";
    if (item.task && event.due) {
        const auto occurrence = item.occurrenceRange ? item.occurrenceRange->start : event.range()->start;
        const auto due = calendarTaskDeadline(event, occurrence);
        result.deadline = editableTime(*due, zone);
        if (!result.deadline.ends_with("Z")) result.deadline += " · " + zone.id();
    }
    for (const auto& tag : event.tags) { if (!result.tags.empty()) result.tags += ", "; result.tags += tag; }
    for (const auto& candidate : {&event.url, &event.location.uri, &event.location.name}) {
        if (calendarWebLink(*candidate)) { result.callUrl = *candidate; break; }
    }
    for (const auto& work : event.attachments) {
        if (work.name.empty() || !calendarWebLink(work.uri)) continue;
        result.linkedName = work.name;
        result.linkedUrl = work.uri;
        break;
    }
    // Older local records may have no recorded timestamp. Epoch zero is the
    // storage default, not evidence that the user edited an item in 1970.
    result.updated = event.updated == iiCalendarIntegration::Instant{} ? "Updated time unavailable" :
        "Updated " + zone.at(event.updated).local.date.toString();
    if (!accountLabel.empty()) result.updated += " · " + accountLabel;
    if (item.task) result.taskAction = item.completed ? "Reopen task" : "Complete task";
    return result;
}

// Present editable local time when a round trip preserves the stored instant.
std::string editableTime(iiCalendarIntegration::Instant instant, const iiCalendarIntegration::TimeZone& zone) {
    const auto local = zone.at(instant).local;
    const auto text = local.date.toString() + " " + calendarTimeLabel(local.time);
    try { if (calendarParseTime(text, zone) == instant) return text; }
    catch (const std::invalid_argument&) { /* Ambiguous wall time requires its exact absolute instant. */ }
    return instant.toString();
}

// Insert candidates into existing empty lane segments so their controls never
// cover events. A separate lane is needed only when visible, non-busy events
// occupy every lane. All intervals and IDs remain local to their calendar day.
void placeFreeSlots(std::vector<CalendarTimelineDay>& days, const std::vector<CalendarFreeSlot>& slots, double hourHeight) {
    const auto gap = [hourHeight](int start, int end) {
        return CalendarTimeSegment{"gap/" + std::to_string(start), "", "", "", start, end, 0,
                                   (end - start) * hourHeight / 60.0, true, false};
    };
    for (auto& day : days) {
        for (const auto& slot : slots) {
            if (slot.date != day.date) continue;
            const auto containsSlot = [&](const CalendarTimeSegment& segment) {
                return segment.gap && segment.startMinute <= slot.startMinute && segment.endMinute >= slot.endMinute;
            };
            auto lane = std::ranges::find_if(day.lanes, [&](const CalendarLane& item) {
                return std::ranges::any_of(item.segments, containsSlot);
            });
            if (lane == day.lanes.end()) {
                day.lanes.push_back({day.id + "/" + std::to_string(day.lanes.size()), {gap(0, 1440)}, 0});
                lane = std::prev(day.lanes.end());
            }
            std::vector<CalendarTimeSegment> segments;
            for (const auto& segment : lane->segments) {
                if (!containsSlot(segment)) { segments.push_back(segment); continue; }
                if (segment.startMinute < slot.startMinute) segments.push_back(gap(segment.startMinute, slot.startMinute));
                CalendarTimeSegment candidate{slot.id, "", "Free · 90 min", slot.label, slot.startMinute,
                    slot.endMinute, 0, (slot.endMinute - slot.startMinute) * hourHeight / 60.0, false, false};
                candidate.candidate = true;
                candidate.accessibility = slot.date.toString() + " · " + slot.label;
                segments.push_back(std::move(candidate));
                if (slot.endMinute < segment.endMinute) segments.push_back(gap(slot.endMinute, segment.endMinute));
            }
            lane->segments = std::move(segments);
        }
        for (auto& lane : day.lanes) lane.width = day.width / static_cast<double>(day.lanes.size());
    }
}
} // namespace

LoginViewModel::LoginViewModel() {
    for (unsigned hour = 0; hour < 24; ++hour)
        hours.push_back({std::to_string(hour), calendarTimeLabel(iiCalendarIntegration::Time(hour, 0))});
    refreshAlertChoices(-1);
    publishViewPreferences({});
}

// Preview data has no owner or backing workspace. Reset display preferences so
// a previous account's private view choices do not leak after signing out.
void LoginViewModel::initializeCalendarPreview(iiCalendarIntegration::Instant now, std::string timeZone) {
    if (workspace || localActive.get()) return;
    const iiCalendarIntegration::TimeZone zone(std::move(timeZone));
    const auto today = zone.at(now).local.date;
    presentation.reset();
    publishViewPreferences({});
    presentation = std::make_unique<CalendarPresentation>(today, zone.id());
    presentation->setViewPreferences(viewPreferences.get());
    previousTick_ = now;
    workspaceMessage.set("No calendars connected");
    refreshCalendar();
    timelineAppeared(gridWidth.get(), timelineViewportHeight());
}

// Sign-out and failed local starts return to the same host-supplied clock;
// applications that do not install a preview time source retain their state.
void LoginViewModel::restoreCalendarPreview() {
    if (!previewTimeSource_) return;
    const auto [now, zone] = previewTimeSource_();
    initializeCalendarPreview(now, zone);
}

// Keep all weekday headers, the date picker and the projection in agreement.
void LoginViewModel::publishViewPreferences(const CalendarViewPreferences& preferences) {
    validateCalendarViewPreferences(preferences);
    if (presentation) {
        presentation->setViewPreferences(preferences);
        presentation->setDisplayTimeZone(preferences.overrideDisplayTimeZone ? preferences.displayTimeZone : std::string{},
                                         iiCalendarIntegration::Clock::sample().wallTime);
    }
    datePicker.setWeekStart(preferences.weekStart);
    datePicker.setWeekendDays(preferences.weekendDays);
    static constexpr std::array<const char*, 7> shortNames{"M", "T", "W", "T", "F", "S", "S"};
    static constexpr std::array<const char*, 7> longNames{"MON", "TUE", "WED", "THU", "FRI", "SAT", "SUN"};
    std::vector<CalendarWeekdayLabel> labels;
    for (int i = 0; i < 7; ++i) {
        const auto index = static_cast<std::size_t>((preferences.weekStart - 1 + i) % 7);
        labels.push_back({std::to_string(index), shortNames[index], longNames[index], calendarWeekendDay(static_cast<unsigned>(index + 1), preferences.weekendDays)});
    }
    weekdays.set(std::move(labels));
    viewPreferences.set(preferences);
    mainMonthHeight.set(static_cast<double>(preferences.monthWeeks) * 116.0);
    showWeekNumbers.set(preferences.showWeekNumbers);
    organizeTasksByList.set(preferences.organizeTasksByList);
    eventTextSize.set(preferences.eventTextSize);
    monthGridWidth.set(gridWidth.get() - (preferences.showWeekNumbers ? 32.0 : 0.0));
    monthColumnWidth.set(monthGridWidth.get() / 7.0);
    workdayOffset.set(preferences.dayStartHour * hourHeight.get());
    workdayHeight.set((preferences.dayEndHour - preferences.dayStartHour) * hourHeight.get());
}

bool LoginViewModel::applyViewPreferences(const CalendarViewPreferences& preferences) {
    if (!workspace || !presentation) return false;
    const bool startChanged = preferences.dayStartHour != viewPreferences.get().dayStartHour ||
                              preferences.visibleHours != viewPreferences.get().visibleHours;
    const auto oldZone = zoneName.get();
    try {
        workspace->setViewPreferences(preferences);
    } catch (const std::exception&) {
        status.set("Could not save calendar view preferences.");
        return false;
    }
    try {
        publishViewPreferences(preferences);
        refreshCalendar();
        if (oldZone != zoneName.get()) refreshExternal(false, iiCalendarIntegration::Clock::sample().wallTime);
        if (startChanged && showTimeline.get()) {
            (void)scrollRequest_.cancel(); timelinePositioned_ = false;
            timelineAppeared(gridWidth.get(), timelineViewportHeight());
        }
    } catch (const std::exception&) {
        // Persistence already committed; do not claim that the old setting survived.
        status.set("View settings were saved, but the calendar could not refresh.");
    }
    return true;
}

bool LoginViewModel::applyCreationPreferences(const CalendarCreationPreferences& preferences) {
    if (!workspace || !presentation) return false;
    try {
        workspace->setCreationPreferences(preferences);
        creationPreferences.set(preferences);
        return true;
    } catch (const std::exception&) {
        status.set("Could not save new-item defaults.");
        return false;
    }
}

bool LoginViewModel::applyCalendarSets(const CalendarSetState& state) {
    if (!workspace || !presentation || eventModalOpen.get() || eventSaving.get() || moveConfirmOpen.get() || calendarModalOpen.get() || deleteConfirmOpen.get()) {
        status.set("Finish the open draft before changing calendar sets."); return false;
    }
    auto next = state;
    const auto previous = workspace->calendarSets();
    preserveManualCalendarSetChoice(previous, next);
    try { workspace->setCalendarSets(next); }
    catch (...) { status.set("Could not save calendar sets. The previous selection is retained."); return false; }
    calendarSets.set(next);
    try { refreshCalendar(); }
    catch (...) { status.set("The calendar set was saved, but the display could not refresh."); }
    return true;
}

CalendarCreationPreferences LoginViewModel::effectiveCreationPreferences() const {
    auto defaults = creationPreferences.get();
    if (!workspace) return defaults;
    const auto& state = workspace->calendarSets();
    const auto found = std::ranges::find_if(state.sets, [&](const auto& set) { return set.id == state.activeId; });
    if (state.activeId.empty() || found == state.sets.end()) return defaults;
    if (!found->defaultCalendarId.empty()) defaults.defaultCalendarId = found->defaultCalendarId;
    if (!found->defaultTaskListId.empty()) {
        defaults.defaultTaskAccountId = found->defaultTaskAccountId;
        defaults.defaultTaskListId = found->defaultTaskListId;
        defaults.defaultTaskListName.clear();
        const auto task = std::ranges::find_if(found->taskLists, [&](const auto& item) {
            return item.accountId == found->defaultTaskAccountId && item.listId == found->defaultTaskListId;
        });
        if (task != found->taskLists.end()) defaults.defaultTaskListName = task->name;
    }
    return defaults;
}

bool LoginViewModel::resetPreferences() {
    if (!workspace || !presentation) return false;
    const auto oldZone = zoneName.get();
    try { workspace->resetPreferences(); }
    catch (const std::exception&) { status.set("Could not restore default settings."); return false; }
    try {
        publishViewPreferences(workspace->viewPreferences());
        creationPreferences.set(workspace->creationPreferences());
        refreshCalendar();
        if (oldZone != zoneName.get()) refreshExternal(false, iiCalendarIntegration::Clock::sample().wallTime);
        if (showTimeline.get()) {
            (void)scrollRequest_.cancel(); timelinePositioned_ = false;
            timelineAppeared(gridWidth.get(), timelineViewportHeight());
        }
    } catch (const std::exception&) {
        status.set("Defaults were restored, but the calendar could not refresh.");
    }
    return true;
}

std::shared_ptr<CalendarWorkspace> LoginViewModel::makeWorkspace(std::string owner) const {
    auto result = workspaceFactory_ ? workspaceFactory_(std::move(owner)) : std::make_shared<CalendarWorkspace>(std::move(owner));
    if (!result) throw std::runtime_error("Calendar workspace is unavailable");
    return result;
}

// The workspace commits metadata before the observable list is published.
// Callers decide which form to close; a failed save keeps its entered values.
bool LoginViewModel::saveLocalCalendar(std::string name, int color) {
    if (!localActive.get() || !workspace) { status.set("Continue locally first."); return false; }
    LocalCalendar created;
    try { created = workspace->createCalendar(std::move(name), color); }
    catch (const std::exception&) {
        modalMessage.set("Could not create calendar. Check the name, color and duplicates."); status.set(modalMessage.get()); return false;
    }
    calendars.set(workspace->calendars()); selectDraftCalendar(created); modalMessage.set("");
    try { refreshCalendar(); status.set(serverAccountsOnly_ ? "Calendar created in Daymark." : "Calendar created for this local session."); }
    catch (const std::exception&) { status.set("Calendar created, but the view could not be refreshed."); }
    return true;
}
void LoginViewModel::createCalendar() {
    if (saveLocalCalendar(calendarName.get(), calendarColorChoice.get())) { calendarName.set(""); calendarModalOpen.set(false); }
}
bool LoginViewModel::createCalendarFromPreferences(std::string name, int color) {
    if (calendarModalOpen.get() || eventModalOpen.get() || moveConfirmOpen.get() || eventSaving.get() || deleteConfirmOpen.get()) {
        modalMessage.set("Finish the open calendar or event draft before creating a calendar."); return false;
    }
    return saveLocalCalendar(std::move(name), color);
}
bool LoginViewModel::renameCalendarFromPreferences(const std::string& id, std::string name) {
    if (!workspace || eventModalOpen.get() || calendarModalOpen.get() || eventSaving.get() ||
        moveConfirmOpen.get() || deleteConfirmOpen.get() || connectedTaskDialogOpen.get()) {
        modalMessage.set("Finish the open draft before changing a calendar."); return false;
    }
    try { (void)workspace->renameCalendar(id, std::move(name)); }
    catch (const std::exception& error) { modalMessage.set(error.what()); return false; }
    try {
        creationPreferences.set(workspace->creationPreferences()); calendarSets.set(workspace->calendarSets());
        calendars.set(workspace->calendars()); refreshCalendar();
    } catch (const std::exception&) { status.set("Calendar renamed, but the view could not refresh."); }
    modalMessage.set(""); return true;
}
bool LoginViewModel::deleteCalendarFromPreferences(const std::string& id,
        const std::vector<std::pair<std::string, std::uint64_t>>& confirmedItems) {
    if (!workspace || eventModalOpen.get() || calendarModalOpen.get() || eventSaving.get() ||
        moveConfirmOpen.get() || deleteConfirmOpen.get() || connectedTaskDialogOpen.get()) {
        modalMessage.set("Finish the open draft before changing a calendar."); return false;
    }
    try { workspace->deleteCalendar(id, confirmedItems); }
    catch (const std::exception& error) { modalMessage.set(error.what()); return false; }
    try {
        creationPreferences.set(workspace->creationPreferences()); calendarSets.set(workspace->calendarSets());
        calendars.set(workspace->calendars()); nextNotificationPlan_.reset(); refreshCalendar();
    } catch (const std::exception&) { status.set("Calendar deleted, but the view could not refresh."); }
    modalMessage.set(""); return true;
}
bool LoginViewModel::restoreBackupFromPreferences(const std::filesystem::path& file, CalendarWorkspaceRevision confirmed) {
    if (!workspace || eventModalOpen.get() || calendarModalOpen.get() || eventSaving.get() ||
        moveConfirmOpen.get() || deleteConfirmOpen.get() || connectedTaskDialogOpen.get() || connectedTaskSaving.get()) {
        modalMessage.set("Finish the open draft before restoring a backup."); return false;
    }
    try { workspace->restoreFrom(file, confirmed); }
    catch (const std::exception& error) { modalMessage.set(error.what()); return false; }
    try {
        publishViewPreferences(workspace->viewPreferences());
        creationPreferences.set(workspace->creationPreferences()); calendarSets.set(workspace->calendarSets());
        calendars.set(workspace->calendars()); nextNotificationPlan_.reset(); refreshCalendar();
    } catch (const std::exception&) { status.set("Backup restored, but the view could not refresh."); }
    modalMessage.set(""); return true;
}

LoginViewModel::~LoginViewModel() {
    authorizationLifetime.reset();
    ++locationMapRevision_; cancelLocationMapRequest();
    closeExternalSessions();
    (void)clockTick_.cancel();
    (void)workspaceSyncTick_.cancel();
    (void)scrollRequest_.cancel();
}

void LoginViewModel::setWidgetLookup(WidgetLookup lookup) {
    widgets_ = std::move(lookup);
}

ii::gui::WidgetColor LoginViewModel::categoryColor(int index) const { return widgetColor(swatches.at(index).color); }
ii::gui::WidgetColor LoginViewModel::categorySurface(int index) const { return widgetColor(swatches.at(index).background); }
ii::gui::WidgetColor LoginViewModel::categoryInk(int index) const { return widgetColor(swatches.at(index).text); }
ii::gui::WidgetColor LoginViewModel::dragOutlineColor(bool valid) const {
    return widgetColor(valid ? accent_green_default : accent_red_default);
}

// The quick-add scrim uses the windowAlt token at the Figma layer's opacity.
ii::gui::WidgetColor LoginViewModel::quickAddBackdrop(ii::gui::WidgetColor color) const {
    color.alpha = 0.78;
    return color;
}

// Reserve the control area and toolbar, keeping all columns in the viewport.
void LoginViewModel::resizeWorkspace(double width, double height) {
    if (width > 0 && height > 0) {
        const auto previousInspector = showInspectorPanel.get(); const auto previousGrid = gridWidth.get();
        backgroundGrid.set(calendarBackgroundGrid(width, height));
        workspaceWidth_ = width;
        const bool compact = width < CalendarGrid::width + 32 + 204 + 16 + 248 + 288;
        if (compact != compactLayout.get()) {
            compactLayout.set(compact);
            showAccountsPanel.set(!compact); showAgendaPanel.set(!compact); showInspectorPanel.set(!compact);
        }
        reflowWorkspace();
        if (previousInspector != showInspectorPanel.get() && previousGrid == gridWidth.get() && presentation) refreshCalendar();
    }
    if (height > 100) {
        columnHeight.set(std::max(420.0, height - 100));
        updateCanvasBodyHeight();
    }
}

// The persistent receipt occupies its own row so finder messages and reminders
// remain visible. The canvas yields exactly that height rather than overlapping.
void LoginViewModel::updateCanvasBodyHeight() {
    const auto height = std::max(128.0, columnHeight.get() - 104.0 - (saveReceipt.get().empty() ? 0.0 : 48.0));
    const bool changed = height != canvasBodyHeight.get();
    const auto topHour = changed ? timelineScrollHour() : std::nullopt;
    canvasBodyHeight.set(height);
    if (changed && presentation) refreshCalendar();
    if (topHour && showTimeline.get()) positionTimelineAtHour(*topHour);
}
void LoginViewModel::publishSaveReceipt(std::string message) {
    saveReceipt.set(std::move(message));
    updateCanvasBodyHeight();
}
void LoginViewModel::dismissSaveReceipt() { publishSaveReceipt(""); }

// Widths derive from the actual visible panels and the LVUI content padding.
// The grid retains its design width when possible and shrinks before overflow.
void LoginViewModel::reflowWorkspace() {
    const auto account = showAccountsPanel.get() ? 204.0 + 16.0 : 0.0;
    const auto agenda = showAgendaPanel.get() ? 248.0 : 0.0;
    const auto inspector = showInspectorPanel.get() ? 288.0 : 0.0;
    const auto next = std::clamp(workspaceWidth_ - account - agenda - inspector - 32.0, 400.0, CalendarGrid::width);
    const bool changed = next != gridWidth.get();
    gridWidth.set(next); monthGridWidth.set(next - (showWeekNumbers.get() ? 32.0 : 0.0));
    monthColumnWidth.set(monthGridWidth.get() / 7.0); yearMonthWidth.set((next - 48.0) / 3.0);
    canvasWidth.set(next + 32.0); columnsWidth.set(agenda + next + 32.0 + inspector);
    if (changed && presentation) refreshCalendar();
}

void LoginViewModel::togglePanel(SupportingPanel panel) {
    const auto previousInspector = showInspectorPanel.get(); const auto previousGrid = gridWidth.get();
    const bool current = panel == SupportingPanel::Accounts ? showAccountsPanel.get() :
        panel == SupportingPanel::Agenda ? showAgendaPanel.get() : showInspectorPanel.get();
    if (compactLayout.get() && !current) {
        showAccountsPanel.set(false); showAgendaPanel.set(false); showInspectorPanel.set(false);
    }
    if (panel == SupportingPanel::Accounts) showAccountsPanel.set(!current);
    else if (panel == SupportingPanel::Agenda) showAgendaPanel.set(!current);
    else showInspectorPanel.set(!current);
    reflowWorkspace();
    if (previousInspector != showInspectorPanel.get() && previousGrid == gridWidth.get() && workspace && presentation) refreshCalendar();
}
void LoginViewModel::toggleAccountsPanel() { togglePanel(SupportingPanel::Accounts); }
void LoginViewModel::toggleAgendaPanel() { togglePanel(SupportingPanel::Agenda); }
void LoginViewModel::toggleInspectorPanel() { togglePanel(SupportingPanel::Inspector); }

// Host-owned actions can be exchanged without coupling the model to a window.
void LoginViewModel::setWindowActions(std::function<ii::core::Result<void>()> drag,
                                      std::function<ii::core::Result<void>(CalendarWindowAction)> action) {
    windowDrag_ = std::move(drag);
    windowAction_ = std::move(action);
}

// The native host must receive the active mouse-down synchronously.
ii::core::Result<bool> LoginViewModel::windowDragInput(const ii::gui::WidgetInput& input) {
    if (input.kind != ii::gui::WidgetInputKind::pointer_down || input.device != ii::gui::PointerDevice::mouse ||
        !(input.buttons & 1u) || !windowDrag_) return false;
    const auto action = windowDrag_;
    const auto lifetime = std::weak_ptr(authorizationLifetime);
    if (auto result = action(); !result) {
        if (!lifetime.expired()) {
            workspaceMessage.set("Could not move the window.");
            status.set("Could not move the window.");
        }
        return false;
    }
    return true;
}

// Closing can detach the view, so never access the model after its lifetime ends.
void LoginViewModel::requestWindowAction(CalendarWindowAction request) {
    const auto action = windowAction_;
    if (!action) return;
    const auto lifetime = std::weak_ptr(authorizationLifetime);
    if (auto result = action(request); !result && !lifetime.expired()) {
        workspaceMessage.set("Could not change the window.");
        status.set("Could not change the window.");
    }
}
void LoginViewModel::minimizeWindow() { requestWindowAction(CalendarWindowAction::minimize); }
void LoginViewModel::toggleMaximizeWindow() { requestWindowAction(CalendarWindowAction::toggleMaximize); }
void LoginViewModel::closeWindow() { requestWindowAction(CalendarWindowAction::close); }

// The actual viewport, excluding the header and all-day area, controls the scale.
double LoginViewModel::timelineViewportHeight() const {
    return std::clamp(canvasBodyHeight.get() - 56 - allDayHeight.get(), 128.0, 640.0);
}

void LoginViewModel::showTasks() {
    if (!widgets_ || !hasTasks.get()) return;
    if (const auto scroll = widgets_("agenda-scroll")) {
        if (const auto viewport = scroll->snapshot())
            (void)scroll->set_scroll_offset(viewport->content_height);
    }
}

// Convert the currently scrolled position to wall-clock hours before scaling.
std::optional<double> LoginViewModel::timelineScrollHour() const {
    if (!timelinePositioned_ || !showTimeline.get() || !widgets_ || hourHeight.get() <= 0) return std::nullopt;
    const auto scroll = widgets_("timeline-scroll");
    if (!scroll) return std::nullopt;
    const auto snapshot = scroll->snapshot();
    if (!snapshot) return std::nullopt;
    return snapshot->scroll_offset / hourHeight.get();
}

// The host posts positioning after geometry publication; a synchronous host
// may apply it immediately. A later resize supersedes the previous request.
void LoginViewModel::positionTimelineAtHour(double hour) {
    if (!widgets_) return;
    (void)scrollRequest_.cancel();
    const auto position = [this, hour] {
        if (!presentation ||
            (presentation->mode() != CalendarMode::Day && presentation->mode() != CalendarMode::Week)) return;
        auto scroll = widgets_("timeline-scroll");
        if (scroll && scroll->set_scroll_offset(hour * hourHeight.get()))
            timelinePositioned_ = true;
    };
    const auto requested = clockSender_.post(position);
    if (requested) scrollRequest_ = requested.token;
    else position();
}

// Set the native scroll position after publication, once for each mount.
void LoginViewModel::timelineAppeared(double, double height) {
    if (timelinePositioned_ || scrollRequest_.pending() || !widgets_ || height <= 0) return;
    positionTimelineAtHour(viewPreferences.get().dayStartHour);
}

// Anchor the native actions menu to its button after the inspector is mounted.
void LoginViewModel::openSelectedActions() {
    if (!hasSelectedEvent.get() || !widgets_) return;
    const auto button = widgets_("event-more");
    const auto menu = widgets_("event-actions");
    if (!button || !menu) return;
    if (const auto anchor = button->snapshot())
        (void)menu->open_at(anchor->bounds.x, anchor->bounds.y + anchor->bounds.height);
}

void LoginViewModel::toggleSelectedHidden() {
    if (!workspace || !hasSelectedEvent.get()) return;
    try {
        workspace->setEventHidden(selectedEventId.get(), selectedOccurrenceStart_, !selectedHidden.get());
        refreshCalendar();
    } catch (const std::exception&) { workspaceMessage.set("Could not change this item's hidden state."); }
}

// Capture ownership, identity and scope before asking for an irreversible write.
void LoginViewModel::beginDeleteSelected() {
    using namespace iiCalendarIntegration;
    if (!workspace || !presentation || !hasSelectedEvent.get() || eventSaving.get() || eventModalOpen.get() ||
        calendarModalOpen.get() || moveConfirmOpen.get() || deleteConfirmOpen.get() || connectedTaskDialogOpen.get() || connectedTaskSaving.get() || accountPickerOpen.get() || deviceSourcePickerOpen.get()) return;
    const auto event = workspace->event(selectedEventId.get());
    if (!event) { status.set("This item is no longer available."); return; }
    const bool remote = workspace->externalCalendar(event->calendarId);
    if (remote) {
        const auto calendars = workspace->calendars();
        const auto calendar = std::ranges::find_if(calendars, [&](const auto& value) { return value.id == event->calendarId; });
        const auto connection = calendar == calendars.end() ? connectedSessions_.end() : connectedSessions_.find(calendar->accountId);
        if (calendar == calendars.end() || calendar->readOnly || event->kind != EventKind::Event ||
            connection == connectedSessions_.end() || !connection->second.session || !connection->second.session->isOpen() || !externalDeleteRequest_) {
            workspaceMessage.set("Deleting this connected item is not supported here."); status.set(workspaceMessage.get()); return;
        }
        pendingLocalDeletion_ = PendingLocalDeletion{workspace, *event, selectedOccurrenceStart_, false, connection->second.session, calendar->accountId};
        deleteConfirmTitle.set("Delete this event?");
        deleteConfirmDetail.set("Only this occurrence will be removed from the connected calendar.");
        deleteConfirmDetailSecondary.set("The provider may notify attendees of the cancellation.");
        deleteConfirmAction.set("Delete event"); deleteCanChooseSeries.set(false); deleteConfirmCanSubmit.set(true);
        deleteConfirmError.set(""); deleteConfirmOpen.set(true); return;
    }
    const bool recurring = event->recurrence.frequency != Frequency::None || !event->recurrence.additional.empty();
    const bool task = event->kind == EventKind::Task;
    if (recurring && ((!task && event->kind != EventKind::Event) || selectedOccurrenceStart_.empty())) {
        workspaceMessage.set("Select one occurrence of a local item to delete."); status.set(workspaceMessage.get()); return;
    }
    pendingLocalDeletion_ = PendingLocalDeletion{workspace, *event, selectedOccurrenceStart_, false};
    deleteConfirmTitle.set(recurring ? (task ? "Delete this task only?" : "Delete this event only?") : task ? "Delete task?" : "Delete event?");
    deleteConfirmDetail.set(recurring ? "Only the selected occurrence will be removed." :
                            task ? (serverAccountsOnly_ ? "This task will be removed from Daymark." : "This task will be removed from this device.") :
                                   (serverAccountsOnly_ ? "This event will be removed from Daymark." : "This event will be removed from this device."));
    deleteConfirmDetailSecondary.set(recurring ? (task ? "Other tasks in the series stay the same." : "Other events in the series stay the same.") :
                                                "This cannot be undone.");
    deleteConfirmAction.set(recurring ? (task ? "Delete this task" : "Delete this event") : task ? "Delete task" : "Delete event");
    deleteCanChooseSeries.set(recurring); deleteConfirmCanSubmit.set(true); deleteConfirmError.set(""); deleteConfirmOpen.set(true);
}

void LoginViewModel::chooseDeleteSeries() {
    if (!deleteConfirmOpen.get() || !deleteCanChooseSeries.get() || !pendingLocalDeletion_) return;
    pendingLocalDeletion_->series = true; deleteCanChooseSeries.set(false); deleteConfirmError.set("");
    deleteConfirmTitle.set(pendingLocalDeletion_->event.kind == iiCalendarIntegration::EventKind::Task ? "Delete task series?" : "Delete series?");
    deleteConfirmDetail.set("All occurrences in this series will be removed.");
    deleteConfirmDetailSecondary.set(serverAccountsOnly_ ? "Edited or completed items stay in Daymark." : "Edited or completed items stay on this device.");
    deleteConfirmAction.set("Delete series");
}

// Revalidate the complete snapshot and selection, then rely on the store's
// revision condition to close the remaining check-to-write race.
void LoginViewModel::confirmDeleteSelected() {
    if (!deleteConfirmOpen.get() || !pendingLocalDeletion_ || eventSaving.get() || !deleteConfirmCanSubmit.get()) return;
    const auto pending = *pendingLocalDeletion_;
    const auto current = workspace ? workspace->event(pending.event.id) : std::nullopt;
    if (pending.workspace.lock() != workspace || !workspace || !current || *current != pending.event ||
        selectedEventId.get() != pending.event.id || selectedOccurrenceStart_ != pending.occurrence) {
        deleteConfirmError.set("This item changed. Close this dialog and select it again."); status.set(deleteConfirmError.get()); return;
    }
    if (!pending.accountId.empty()) {
        const auto session = pending.session.lock();
        const auto connected = connectedSessions_.find(pending.accountId);
        if (!session || !session->isOpen() || connected == connectedSessions_.end() || connected->second.session != session || !externalDeleteRequest_) {
            deleteConfirmError.set("This account is no longer connected. Close and select the event again."); deleteConfirmCanSubmit.set(false); return;
        }
        const auto generation = ++deleteGeneration_;
        const auto lifetime = std::weak_ptr(authorizationLifetime);
        eventSaving.set(true); deleteConfirmError.set("Deleting this event…");
        try {
            externalDeleteRequest_({session, pending.accountId, pending.event.calendarId, pending.event.id, pending.event},
                [this, lifetime, pending, session, generation](auto error, auto objects) mutable {
                    if (lifetime.expired() || generation != deleteGeneration_ || !pendingLocalDeletion_ ||
                        pending.workspace.lock() != workspace) return;
                    const auto account = connectedSessions_.find(pending.accountId);
                    if (account == connectedSessions_.end() || account->second.session != session || !session->isOpen()) return;
                    eventSaving.set(false);
                    if (error) {
                        account->second.availabilityRefreshFailed = true; deleteConfirmCanSubmit.set(false);
                        deleteConfirmError.set(*error == iiCalendarIntegration::ExternalCalendarErrorCode::Conflict ?
                            "This event changed. Close and refresh before trying again." :
                            "The provider did not confirm deletion. It may have been deleted; check the account before retrying.");
                        status.set(deleteConfirmError.get()); return;
                    }
                    cancelDeleteSelected();
                    try {
                        publishExternal(session, pending.accountId, std::move(objects));
                        if (presentation) { presentation->selectEvent(""); refreshCalendar(); }
                        workspaceMessage.set("Event deleted from the connected calendar."); status.set(workspaceMessage.get());
                    } catch (...) { status.set("Event deleted, but the calendar view could not refresh."); }
                });
        } catch (...) {
            eventSaving.set(false); deleteConfirmCanSubmit.set(false);
            deleteConfirmError.set("Could not start deletion. Close and try again."); status.set(deleteConfirmError.get());
        }
        return;
    }
    try {
        const auto occurrence = pending.occurrence.empty() ? std::optional<iiCalendarIntegration::Instant>{} :
            std::optional{iiCalendarIntegration::Instant::parse(pending.occurrence)};
        if (pending.series) workspace->deleteLocalSeries(pending.event.id, pending.event.revision);
        else workspace->deleteLocalItem(pending.event.id, occurrence, pending.event.revision);
    } catch (const std::exception&) {
        deleteConfirmError.set("Could not delete this item. Nothing was deleted; try again."); status.set(deleteConfirmError.get()); return;
    }
    const bool task = pending.event.kind == iiCalendarIntegration::EventKind::Task;
    cancelDeleteSelected();
    try {
        presentation->selectEvent(""); refreshCalendar();
        workspaceMessage.set(task ? "Task deleted." : "Event deleted."); status.set(workspaceMessage.get());
    } catch (const std::exception&) { status.set("Item deleted, but the calendar view could not refresh."); }
}

void LoginViewModel::cancelDeleteSelected() {
    if (eventSaving.get()) return;
    ++deleteGeneration_; deleteConfirmCanSubmit.set(true);
    pendingLocalDeletion_.reset(); deleteConfirmOpen.set(false); deleteCanChooseSeries.set(false); deleteConfirmError.set("");
    deleteConfirmTitle.set(""); deleteConfirmDetail.set(""); deleteConfirmDetailSecondary.set(""); deleteConfirmAction.set("");
}

void LoginViewModel::openSelectedBadgeEditor() {
    if (!workspace || !hasSelectedEvent.get() || !selectedCanBadge.get()) return;
    badgeEditorId_ = selectedEventId.get(); badgeEditorOccurrence_ = selectedOccurrenceStart_;
    eventBadgeDraft.set(workspace->eventBadge(badgeEditorId_, badgeEditorOccurrence_));
    eventBadgeError.set(""); eventBadgeEditorOpen.set(true);
}
void LoginViewModel::eventBadgeEdited(const std::string& value) { eventBadgeDraft.set(value); eventBadgeError.set(""); }
void LoginViewModel::cancelSelectedBadge() {
    eventBadgeEditorOpen.set(false); eventBadgeDraft.set(""); eventBadgeError.set("");
    badgeEditorId_.clear(); badgeEditorOccurrence_.clear();
}
void LoginViewModel::saveSelectedBadge() {
    if (!workspace || !eventBadgeEditorOpen.get() || !hasSelectedEvent.get() || selectedEventId.get() != badgeEditorId_ ||
        selectedOccurrenceStart_ != badgeEditorOccurrence_) { cancelSelectedBadge(); return; }
    try {
        workspace->setEventBadge(badgeEditorId_, badgeEditorOccurrence_, eventBadgeDraft.get());
        cancelSelectedBadge(); refreshCalendar();
    } catch (const std::exception&) { eventBadgeError.set("Enter a short emoji or symbol without line breaks."); }
}

// Local details use the identity of a loaded provider snapshot. The captured
// source and overlay prevent a stale dialog from silently replacing edits.
void LoginViewModel::beginPersonalDetails(CalendarHiddenItem key, std::optional<iiCalendarIntegration::Event> event,
                                          std::optional<iiCalendarIntegration::RemoteTask> task) {
    if (!workspace || personalDialogOpen.get() || connectedTaskDialogOpen.get() || connectedTaskSaving.get() ||
        eventModalOpen.get() || calendarModalOpen.get() || deleteConfirmOpen.get() || moveConfirmOpen.get()) return;
    const auto stored = workspace->personalDetails(key);
    pendingPersonalDetails_ = PendingPersonalDetails{std::move(key), stored, workspace, std::move(event), std::move(task)};
    personalDialogIsTask.set(pendingPersonalDetails_->task.has_value() ||
        (pendingPersonalDetails_->event && pendingPersonalDetails_->event->kind == iiCalendarIntegration::EventKind::Task));
    personalPriority.set(stored.priority ? std::to_string(*stored.priority) : "");
    personalProgress.set(stored.progress ? std::to_string(*stored.progress) : "");
    personalDeadline.set(stored.deadline.value_or("")); personalURL.set(stored.url.value_or(""));
    std::string tags;
    if (stored.tags) for (const auto& tag : *stored.tags) { if (!tags.empty()) tags += ", "; tags += tag; }
    personalTags.set(std::move(tags)); personalError.set(""); personalDialogOpen.set(true);
}
void LoginViewModel::openSelectedPersonalDetails() {
    if (!workspace || !hasSelectedEvent.get()) return;
    auto event = workspace->event(selectedEventId.get());
    if (!event || !workspace->externalCalendar(event->calendarId)) return;
    beginPersonalDetails(calendarHiddenEvent(event->id), event, {});
}
std::function<void()> LoginViewModel::connectedTaskPersonalAction(std::string account, std::string list, std::string id) {
    return [this, account = std::move(account), list = std::move(list), id = std::move(id)] {
        if (list.empty()) return;
        if (const auto task = connectedTask(account, list, id))
            beginPersonalDetails(calendarHiddenTask(account, list, id), {}, task);
    };
}
void LoginViewModel::cancelPersonalDetails() {
    pendingPersonalDetails_.reset(); personalDialogOpen.set(false); personalError.set("");
}
void LoginViewModel::savePersonalDetails() {
    if (!personalDialogOpen.get() || !pendingPersonalDetails_ || !workspace || pendingPersonalDetails_->workspace.lock() != workspace) return;
    const auto pending = *pendingPersonalDetails_;
    try {
        (void)workspace->refreshFromDisk();
        if (workspace->personalDetails(pending.key) != pending.original ||
            (pending.event && workspace->event(pending.key.itemId) != pending.event) ||
            (pending.task && connectedTask(pending.key.accountId,pending.key.listId,pending.key.itemId) != pending.task))
            throw std::invalid_argument("This item or its personal details changed. Reopen the editor.");
        CalendarPersonalDetails details;
        if (!personalPriority.get().empty()) details.priority = personalNumber(personalPriority.get(),0,9,"Priority must be from 0 to 9.");
        if (personalDialogIsTask.get()) {
            if (!personalProgress.get().empty()) details.progress = personalNumber(personalProgress.get(),0,99,"Progress must be from 0 to 99.");
            if (!personalDeadline.get().empty()) details.deadline = calendarParseTime(personalDeadline.get(),iiCalendarIntegration::TimeZone(zoneName.get())).toString();
        }
        if (!personalTags.get().empty()) details.tags = splitTags(personalTags.get());
        if (!personalURL.get().empty()) details.url = personalURL.get();
        workspace->setPersonalDetails(pending.key, details);
    } catch (const std::exception& error) { personalError.set(error.what()); return; }
    cancelPersonalDetails();
    try { refreshCalendar(); workspaceMessage.set("Personal details saved in Daymark only."); }
    catch (const std::exception&) { workspaceMessage.set("Personal details were saved, but the view could not refresh."); }
}

// The inspector invokes this only in response to an explicit user action.
void LoginViewModel::openWebLink(const std::string& url) {
    if (calendarWebLink(url) && !ii::gui::open_external_url(url))
        workspaceMessage.set("Could not open the link.");
}

void LoginViewModel::openSelectedCall() { openWebLink(inspector.get().callUrl); }
void LoginViewModel::openSelectedWork() { openWebLink(inspector.get().linkedUrl); }

// Advance the clock line independently of date navigation and calendar selection.
void LoginViewModel::updateClockMarker(iiCalendarIntegration::Instant now) {
    const auto local = iiCalendarIntegration::TimeZone(zoneName.get()).at(now).local;
    const auto days = timeline.get();
    showNow.set(std::ranges::any_of(days, [&](const auto& day) { return day.date == local.date; }));
    nowOffset.set(hourHeight.get() * local.time.secondOfDay() / 3600.0);
}

void LoginViewModel::synchronizeWorkspace() {
    if (!localActive.get() || !workspace || !presentation || calendarModalOpen.get() || eventModalOpen.get() ||
        eventSaving.get() || moveConfirmOpen.get() || deleteConfirmOpen.get() ||
        connectedTaskDialogOpen.get() || connectedTaskSaving.get() || personalDialogOpen.get()) return;
    try {
        if (!workspace->refreshFromDisk()) return;
        publishViewPreferences(workspace->viewPreferences());
        creationPreferences.set(workspace->creationPreferences());
        calendarSets.set(workspace->calendarSets());
        calendars.set(workspace->calendars());
        nextNotificationPlan_.reset();
        refreshCalendar();
    } catch (const std::exception&) {
        workspaceMessage.set("Could not refresh Daymark changes. The current view is retained; retry shortly.");
    }
}

void LoginViewModel::checkClock(iiCalendarIntegration::Instant now) {
    if (!presentation) return;
    if (!workspace) {
        // The backdrop is not navigable. Keep its anchor on today even when
        // the clock moves backwards or crosses a week/month boundary.
        previousTick_ = now;
        const auto date = iiCalendarIntegration::TimeZone(zoneName.get()).at(now).local.date;
        if (presentation->anchor() != date || presentation->observeToday(date)) {
            presentation->goToToday(date);
            refreshCalendar();
        }
        updateClockMarker(now);
        updateIndicator(now);
        return;
    }
    updateCalendarSetSchedule(now);
    const auto previous = previousTick_.value_or(now);
    if (now < previous) {
        previousTick_ = now;
        nextNotificationPlan_.reset();
        updateClockMarker(now);
        updateIndicator(now);
        return;
    }
    const auto first = std::upper_bound(reminders_.begin(), reminders_.end(), previous,
                                        [](const auto time, const auto& item) { return time < item.due; });
    const auto end = std::upper_bound(first, reminders_.end(), now,
                                      [](const auto time, const auto& item) { return time < item.due; });
    if (first != end) {
        std::string message = "Reminder · " + std::prev(end)->title;
        if (end - first > 1) message += " · +" + std::to_string(end - first - 1);
        dragFeedback.set("");
        workspaceMessage.set(std::move(message));
    }
    previousTick_ = now;
    const auto zone = iiCalendarIntegration::TimeZone(zoneName.get());
    if (presentation->observeToday(zone.at(now).local.date)) refreshCalendar();
    else if (findingFreeTime.get() && !currentFreeSlots_.empty() && currentFreeSlots_.front().range.start <= now)
        refreshCalendar();
    updateClockMarker(now);
    updateIndicator(now);
    if (notificationRequest_ && workspace && (!nextNotificationPlan_ || now >= *nextNotificationPlan_)) {
        nextNotificationPlan_ = now + notificationPolicy_.refreshInterval;
        try {
            std::set<std::string> allowed;
            const bool hasSet = !workspace->calendarSets().activeId.empty();
            for (const auto& calendar : calendarRows.get()) if (calendar.visible || hasSet) allowed.insert(calendar.id);
            publishNotificationPlan(calendarPlanNotifications(workspace->allEvents(), allowed, now, notificationPolicy_.horizon, notificationPolicy_.maximum));
        } catch (const std::exception&) { status.set("Could not plan system reminders. Existing notifications were retained."); }
    }
    try { refreshExternal(true, now); }
    catch (...) { status.set("Could not schedule calendar synchronization."); }
}

// No transition may displace an open draft. Failed persistence leaves both the
// selected set and the saved recovery metadata unchanged and retries next tick.
void LoginViewModel::updateCalendarSetSchedule(iiCalendarIntegration::Instant now) {
    if (!workspace || !presentation || eventModalOpen.get() || eventSaving.get() || calendarModalOpen.get() || moveConfirmOpen.get() || deleteConfirmOpen.get()) return;
    try {
        const auto current = workspace->calendarSets();
        const auto next = advanceCalendarSetTime(current, now, iiCalendarIntegration::TimeZone(zoneName.get()));
        if (next == current) return;
        workspace->setCalendarSets(next); calendarSets.set(next); refreshCalendar();
    } catch (...) { status.set("Could not update the scheduled calendar set."); }
}

// Request a complete visible interval only when it is missing or is due for a
// periodic refresh. Each completion is bound to one session and request ID.
void LoginViewModel::refreshExternal(bool periodic, iiCalendarIntegration::Instant now, bool explicitRetry) {
    using namespace iiCalendarIntegration;
    if (!presentation || !workspace || !externalRefreshRequest_) return;
    const TimeZone zone(zoneName.get());
    const auto anchor = presentation->anchor();
    auto first = anchor.addDays(-8), last = anchor.addDays(9);
    if (presentation->mode() == CalendarMode::Month) {
        first = Date(anchor.year(), anchor.month(), 1).addDays(-7);
        last = Date(anchor.year(), anchor.month(), 1).addMonths(1).addDays(7);
    } else if (presentation->mode() == CalendarMode::Year) {
        first = Date(anchor.year(), 1, 1);
        last = Date(anchor.year() + 1, 1, 1);
    }
    const TimeRange required{zone.dayRange(first).start, zone.dayRange(last).start};
    const TimeRange requested = presentation->mode() == CalendarMode::Year ? required :
        TimeRange{zone.dayRange(anchor.addDays(-60)).start, zone.dayRange(anchor.addDays(260)).start};
    std::vector<std::string> accounts;
    bool scheduled = false;
    for (const auto& [id, value] : connectedSessions_) { (void)value; accounts.push_back(id); }
    for (const auto& id : accounts) {
        auto found = connectedSessions_.find(id);
        if (found == connectedSessions_.end()) continue;
        auto& entry = found->second;
        if (pendingExternalUpdate_ && pendingExternalUpdate_->request.accountId == id) continue;
        const bool due = periodic && (!entry.nextRefresh || now >= *entry.nextRefresh);
        const bool covered = entry.loadedWindow && entry.loadedWindow->start <= required.start && entry.loadedWindow->end >= required.end;
        if (entry.refreshRequest || (!explicitRetry && entry.retryNotBefore && now < *entry.retryNotBefore) || (covered && !due)) continue;
        const auto session = entry.session;
        // EventKit calendar sources selected as Google accounts do not imply
        // access to Google Tasks or to an unrelated macOS Reminders source.
        const bool readTasks = due && !entry.systemGoogle;
        const auto request = ++refreshSequence_;
        entry.refreshRequest = request;
        scheduled = true;
        entry.nextRefresh = now + Duration(5 * 60);
        const auto lifetime = std::weak_ptr(authorizationLifetime);
        externalRefreshRequest_(session, id, requested, readTasks,
            [this, lifetime, session, id, request, requested](std::optional<ExternalCalendarErrorCode> error,
                std::vector<CalendarObject> objects, std::optional<std::vector<RemoteTask>> tasks, bool taskFailure) mutable {
                if (lifetime.expired()) return;
                auto current = connectedSessions_.find(id);
                if (current == connectedSessions_.end() || current->second.session != session || current->second.refreshRequest != request) return;
                current->second.refreshRequest = 0;
                if (error) {
                    current->second.availabilityRefreshFailed = true;
                    // Failure to load an uncovered interval must not issue a
                    // request on every tick or navigation. Start the cooldown
                    // at completion because the worker may have been delayed.
                    current->second.retryNotBefore = Clock::sample().wallTime + Duration(5 * 60);
                    status.set("Could not refresh a connected calendar. The previous view is retained.");
                    if (findingFreeTime.get()) refreshCalendar();
                    return;
                }
                try {
                    current->second.availabilityRefreshFailed = false;
                    current->second.retryNotBefore.reset();
                    publishExternal(session, id, std::move(objects));
                    current = connectedSessions_.find(id);
                    if (current == connectedSessions_.end() || current->second.session != session) return;
                    current->second.loadedWindow = requested;
                    const bool sourceChanged = std::exchange(current->second.taskSourceRefreshPending, false);
                    current->second.nextRefresh = sourceChanged ? Clock::sample().wallTime : Clock::sample().wallTime + Duration(5 * 60);
                    if (findingFreeTime.get()) refreshCalendar();
                    if (tasks && !sourceChanged) publishExternalTasks(session, id, std::move(*tasks));
                    if (taskFailure) status.set(current->second.account.providerId == "apple" ?
                        "Calendar refreshed. Reminders need permission and an exactly matching source." :
                        "Calendars refreshed, but some tasks could not be loaded.");
                    // The user may have navigated again while this request ran.
                    refreshExternal(sourceChanged, Clock::sample().wallTime);
                } catch (...) {
                    if (auto failed = connectedSessions_.find(id); failed != connectedSessions_.end() && failed->second.session == session) {
                        failed->second.availabilityRefreshFailed = true;
                        failed->second.retryNotBefore = Clock::sample().wallTime + Duration(5 * 60);
                    }
                    status.set("Could not display a refreshed calendar.");
                    if (findingFreeTime.get()) refreshCalendar();
                }
            });
    }
    if (scheduled && findingFreeTime.get()) refreshCalendar();
}

// Coalesce projections while an OS scheduling operation is in flight. An
// unsuccessful operation leaves the last confirmed plan intact for retry.
void LoginViewModel::publishNotificationPlan(CalendarNotificationPlan plan) {
    notificationDesired_ = std::move(plan);
    if (!notificationRequest_ || notificationPending_ || (notificationApplied_ && *notificationApplied_ == *notificationDesired_)) return;
    const auto requested = *notificationDesired_; const auto lifetime = std::weak_ptr(authorizationLifetime);
    notificationPending_ = true;
    try {
        notificationRequest_(requested, [this, lifetime, requested](bool success, std::string error) {
            if (lifetime.expired()) return;
            notificationPending_ = false;
            if (success) {
                notificationApplied_ = requested;
                if (requested.truncated) status.set("Only the next " + std::to_string(notificationPolicy_.maximum) + " reminders are scheduled. Reopen Daymark to schedule more.");
                else if (requested.incomplete) status.set("Some provider reminders cannot be scheduled by Daymark. Check the source calendar.");
            } else status.set(error.empty() ? "Could not schedule system reminders." : std::move(error));
            if (notificationDesired_ && *notificationDesired_ != requested) publishNotificationPlan(*notificationDesired_);
        });
    } catch (const std::exception&) { notificationPending_ = false; status.set("Could not start system reminder scheduling."); }
}

void LoginViewModel::refreshCalendar() {
    if (!presentation) return;
    const auto state = workspace ? workspace->calendarSets() : CalendarSetState{};
    const auto set = std::ranges::find_if(state.sets, [&](const auto& item) { return item.id == state.activeId; });
    const std::optional<CalendarSet> activeSet = state.activeId.empty() || set == state.sets.end() ? std::nullopt : std::optional(*set);
    presentation->setCalendarSet(activeSet);
    presentation->setHiddenItems(workspace ? workspace->hiddenItems() : CalendarHiddenItems{});
    presentation->setEventBadges(workspace ? workspace->eventBadges() : CalendarEventBadges{});
    calendarSets.set(state);
    const auto topHour = timelineScrollHour();
    if (timelineDrag_) {
        timelineDrag_.reset(); dragPreview.set({});
        dragFeedback.set("Calendar changed. Start the move again.");
    }
    const auto localCalendars = workspace ? workspace->calendars() : std::vector<LocalCalendar>{};
    auto localEvents = workspace ? workspace->allEvents() : std::vector<iiCalendarIntegration::Event>{};
    // CalDAV DATE values have no time zone. Project iCloud all-day events in
    // the active display zone, without changing their stored provider snapshot.
    for (auto& event : localEvents) {
        const auto provider = event.properties.find("external.provider");
        if (provider != event.properties.end() && provider->second == "icloud")
            if (auto* date = std::get_if<iiCalendarIntegration::AllDaySchedule>(&event.schedule)) date->zone = presentation->displayTimeZone();
        if (workspace && workspace->externalCalendar(event.calendarId)) {
            const auto personal = workspace->personalDetails(calendarHiddenEvent(event.id));
            if (personal.priority) event.priority = *personal.priority;
            if (personal.progress && event.kind == iiCalendarIntegration::EventKind::Task) event.percentComplete = *personal.progress;
            if (personal.deadline && event.kind == iiCalendarIntegration::EventKind::Task)
                event.due = personal.deadline->empty() ? std::optional<iiCalendarIntegration::Instant>{} : iiCalendarIntegration::Instant::parse(*personal.deadline);
            if (personal.tags) event.tags = *personal.tags;
            if (personal.url) event.url = *personal.url;
        }
    }
    const auto previousHourHeight = hourHeight.get();
    const auto mode = presentation->mode();
    const bool extraZone = viewPreferences.get().showAdditionalTimeZone && (mode == CalendarMode::Day || mode == CalendarMode::Week);
    // Reserve a distinct gutter so the secondary clock never covers event lanes.
    const auto extraWidth = extraZone ? 2.0 * CalendarGrid::timeGutter : 0.0;
    auto screen = presentation->project(localCalendars, localEvents, gridWidth.get() - extraWidth, previousHourHeight);
    if (workspace && notificationRequest_) {
        try {
            std::set<std::string> allowed;
            for (const auto& calendar : screen.calendars)
                if (calendar.visible || activeSet) allowed.insert(calendar.id);
            const auto now = iiCalendarIntegration::Clock::sample().wallTime;
            nextNotificationPlan_ = now + notificationPolicy_.refreshInterval;
            publishNotificationPlan(calendarPlanNotifications(localEvents, allowed, now, notificationPolicy_.horizon, notificationPolicy_.maximum));
        } catch (const std::exception&) { status.set("Could not plan system reminders. Existing notifications were retained."); }
    }
    if (taskCheckboxReset_) {
        const auto reset = [&](auto& items) {
            for (auto& item : items)
                if (item.id == taskCheckboxReset_->id && item.occurrenceStart == taskCheckboxReset_->occurrence)
                    item.key += "/completion-reset-" + std::to_string(taskCheckboxReset_->generation);
        };
        reset(screen.tasksToday); reset(screen.taskListItems);
    }
    std::size_t allDayCount = 0;
    std::vector<CalendarLane> lanes;
    for (const auto& day : screen.timeline) {
        allDayCount = std::max(allDayCount, day.allDayEvents.size());
    }
    allDayHeight.set(std::min(96.0, std::max(32.0, static_cast<double>(std::min<std::size_t>(allDayCount, 4)) * 24.0)));
    // The all-day area can change the viewport after projection. Scale its
    // segments together before publishing; durations and event data stay intact.
    const auto nextHourHeight = timelineViewportHeight() / viewPreferences.get().visibleHours;
    if (nextHourHeight != previousHourHeight) {
        const auto ratio = nextHourHeight / previousHourHeight;
        for (auto& day : screen.timeline)
            for (auto& lane : day.lanes)
                for (auto& segment : lane.segments) segment.height *= ratio;
        hourHeight.set(nextHourHeight);
        dayHeight.set(24.0 * nextHourHeight);
    }
    workdayOffset.set(viewPreferences.get().dayStartHour * nextHourHeight);
    workdayHeight.set((viewPreferences.get().dayEndHour - viewPreferences.get().dayStartHour) * nextHourHeight);
    std::vector<CalendarYearRow> quarters;
    for (std::size_t index = 0; index < screen.yearMonths.size(); index += 3) {
        CalendarYearRow row{std::to_string(index / 3), {}};
        for (std::size_t offset = 0; offset < 3 && index + offset < screen.yearMonths.size(); ++offset)
            row.months.push_back(screen.yearMonths[index + offset]);
        quarters.push_back(std::move(row));
    }
    const auto selected = screen.selectedEvent;
    showDay.set(screen.mode == CalendarMode::Day);
    showWeek.set(screen.mode == CalendarMode::Week);
    showMonth.set(screen.mode == CalendarMode::Month);
    showYear.set(screen.mode == CalendarMode::Year);
    showTimeline.set(screen.mode == CalendarMode::Day || screen.mode == CalendarMode::Week);
    viewHeading.set(std::move(screen.heading));
    monthHeading.set(screen.month.title);
    zoneName.set(std::move(screen.zone));
    const auto zone = iiCalendarIntegration::TimeZone(zoneName.get());
    updateIndicatorEvents(screen.agenda);
    if (indicatorTime_) updateIndicator(*indicatorTime_);
    const auto offset = zone.at(zone.dayRange(screen.anchor).start + iiCalendarIntegration::Duration(12 * 3600)).utcOffsetSeconds;
    zoneLabel.set(zone.id() + " · " + calendarOffsetLabel(offset));
    zoneOffset.set(calendarOffsetLabel(offset, true));
    additionalTimeZoneWidth.set(extraWidth); showAdditionalTimeZone.set(extraZone);
    if (extraZone) {
        additionalTimeZoneHeading.set(viewPreferences.get().additionalTimeZone);
        additionalTimeZoneDate.set(screen.anchor.toString());
        additionalTimeZoneHours.set(calendarAdditionalHours(screen.anchor, zone, iiCalendarIntegration::TimeZone(viewPreferences.get().additionalTimeZone)));
    } else {
        additionalTimeZoneHeading.set(""); additionalTimeZoneDate.set(""); additionalTimeZoneHours.set({});
    }
    calendarSummary.set(std::to_string(localCalendars.size()) + (localCalendars.size() == 1 ? " calendar" : " calendars"));
    const auto& visibleLocalTasks = viewPreferences.get().organizeTasksByList ? screen.taskListItems : screen.tasksToday;
    const auto outstanding = std::ranges::count_if(visibleLocalTasks, [](const auto& item) { return !item.completed; });
    std::vector<CalendarConnectedTaskRow> remoteRows;
    std::size_t remoteOutstanding = 0;
    for (const auto& [accountId, tasks] : externalTasks_) {
        const auto connection = connectedSessions_.find(accountId);
        if (connection == connectedSessions_.end()) continue;
        const auto name = connection->second.account.displayName.empty() ? connection->second.account.providerId : connection->second.account.displayName;
        for (const auto& task : tasks) {
            if (activeSet && (task.listId.empty() || std::ranges::none_of(activeSet->taskLists, [&](const auto& list) {
                return list.accountId == accountId && list.listId == task.listId;
            }))) continue;
            if (task.completed && !viewPreferences.get().showCompletedTasks) continue;
            const bool canHide = !task.listId.empty();
            const bool hidden = canHide && workspace && workspace->isConnectedTaskHidden(accountId, task.listId, task.id);
            if (hidden && !viewPreferences.get().showHiddenItems) continue;
            if (!task.completed) ++remoteOutstanding;
            std::string date = "No date";
            if (task.dueDate) date = task.dueDate->toString();
            else if (task.due) {
                const auto local = zone.at(*task.due).local;
                date = local.date.toString() + " " + calendarTimeLabel(local.time);
            }
            auto detail = (task.completed ? std::string("Completed · ") : std::string()) + name;
            if (!task.listTitle.empty()) detail += " · " + task.listTitle;
            detail += " · " + date;
            if (task.readOnly) detail += " · Read only";
            else if (task.recurring) detail += " · Repeating";
            else if (task.version.empty()) detail += " · Refresh to edit";
            if (workspace && !task.listId.empty()) {
                const auto personal = workspace->personalDetails(calendarHiddenTask(accountId,task.listId,task.id));
                if (personal.priority && *personal.priority) detail += " · Priority " + std::to_string(*personal.priority);
                if (personal.progress) detail += " · " + std::to_string(*personal.progress) + "%";
                if (personal.deadline && !personal.deadline->empty()) detail += " · Personal deadline " + *personal.deadline;
                if (personal.tags && !personal.tags->empty()) {
                    detail += " · "; for (std::size_t i = 0; i < personal.tags->size(); ++i) { if (i) detail += ", "; detail += (*personal.tags)[i]; }
                }
            }
            const auto list = task.listId.empty() || task.listTitle.empty() ? std::string("Unidentified list") : task.listTitle;
            const auto groupKey = task.listId.empty() ? "item:" + task.id : "list:" + task.listId;
            const auto group = "connected:" + std::to_string(accountId.size()) + ":" + accountId + ":" + std::to_string(groupKey.size()) + ":" + groupKey;
            std::optional<iiCalendarIntegration::Instant> due = task.due;
            if (!due && task.dueDate) due = zone.dayRange(*task.dueDate).start;
            const auto title = task.title.empty() ? std::string("Untitled task") : task.title;
            const bool editableSeries = connection->second.account.providerId == "apple" || connection->second.account.providerId == "microsoft";
            remoteRows.push_back({task.id, (hidden ? "[Hidden] " : "") + title, std::move(detail), group, name + " · " + list, due,
                                  accountId, task.listId, hidden, canHide, task.completed, !task.readOnly && !task.version.empty() && !task.recurring,
                                  !task.readOnly && !task.version.empty() && (!task.recurring || editableSeries)});
        }
    }
    std::stable_sort(remoteRows.begin(), remoteRows.end(), [](const auto& a, const auto& b) {
        if (a.date != b.date) return a.date && (!b.date || *a.date < *b.date);
        return a.key < b.key;
    });
    std::map<std::string, CalendarTaskGroup, std::less<>> groupedTasks;
    for (const auto& item : screen.taskListItems) {
        const auto source = std::ranges::find_if(localCalendars, [&](const auto& calendar) { return calendar.id == item.calendarId; });
        const auto id = "calendar:" + std::to_string(item.calendarId.size()) + ":" + item.calendarId;
        const auto owner = source == localCalendars.end() ? std::string("Unknown source") :
            calendarAccountLabel(source->accountId);
        auto [group, inserted] = groupedTasks.try_emplace(id, CalendarTaskGroup{id, owner + " · " + item.calendar, {}, {}});
        (void)inserted; group->second.local.push_back(item);
    }
    for (const auto& item : remoteRows) {
        auto [group, inserted] = groupedTasks.try_emplace(item.groupId, CalendarTaskGroup{item.groupId, item.groupTitle, {}, {}});
        (void)inserted; group->second.connected.push_back(item);
    }
    std::map<std::string, unsigned, std::less<>> groupNames;
    for (const auto& [id, group] : groupedTasks) { (void)id; ++groupNames[group.title]; }
    std::vector<CalendarTaskGroup> taskGroupRows;
    for (auto& [id, group] : groupedTasks) {
        if (groupNames[group.title] > 1) group.title += " · " + id;
        taskGroupRows.push_back(std::move(group));
    }
    tasksSummary.set("Tasks " + std::to_string(outstanding + remoteOutstanding));
    sidebarRows.set(workspace ? makeSidebarRows(localCalendars, screen.calendars) : std::vector<CalendarSidebarRow>{});
    calendarRows.set(std::move(screen.calendars));
    monthWeeks.set(std::move(screen.month.weeks));
    mainMonthWeeks.set(std::move(screen.mainMonthWeeks));
    monthDays.set(std::move(screen.month.days));
    mainMonthDays.set(std::move(screen.mainMonthDays));
    yearMonths.set(std::move(screen.yearMonths));
    yearRows.set(std::move(quarters));
    refreshFreeTime(localCalendars, localEvents, screen.timeline);
    placeFreeSlots(screen.timeline, currentFreeSlots_, nextHourHeight);
    for (const auto& day : screen.timeline) lanes.insert(lanes.end(), day.lanes.begin(), day.lanes.end());
    timeline.set(std::move(screen.timeline));
    timelineLanes.set(std::move(lanes));
    agenda.set(std::move(screen.agenda));
    agendaGroups.set(std::move(screen.agendaGroups));
    hasTasksToday.set(!screen.tasksToday.empty());
    hasConnectedTasks.set(!remoteRows.empty());
    hasTasks.set(!visibleLocalTasks.empty() || !remoteRows.empty());
    connectedTasks.set(std::move(remoteRows));
    tasksToday.set(std::move(screen.tasksToday));
    taskGroups.set(std::move(taskGroupRows));
    reminders_ = std::move(screen.reminders);
    hasSelectedEvent.set(selected.has_value());
    selectedHidden.set(selected && selected->hidden);
    selectedEventEditable.set(false);
    selectedConnected.set(false);
    selectedEventId.set(selected ? selected->id : "");
    selectedOccurrenceStart_ = selected ? selected->occurrenceStart : "";
    if (eventBadgeEditorOpen.get() && (!selected || selected->id != badgeEditorId_ || selected->occurrenceStart != badgeEditorOccurrence_))
        cancelSelectedBadge();
    selectedCanBadge.set(selected && !selected->task);
    selectedBadge.set(workspace && selected && !selected->task ? workspace->eventBadge(selected->id, selected->occurrenceStart) : "");
    selectedBadgeVisible.set(selectedCanBadge.get() && viewPreferences.get().showEmojiBadges && !selectedBadge.get().empty());
    selectedHideAction.set(selected && selected->hidden ? (selectedOccurrenceStart_.empty() ? "Unhide item" : "Unhide this occurrence") :
                           (selectedOccurrenceStart_.empty() ? "Hide item" : "Hide this occurrence"));
    selectedTitle.set(selected ? selected->title : "");
    std::vector<CalendarEventCopyRow> copyRows;
    if (selected) {
        for (const auto& copy : selected->copies) {
            const auto source = std::ranges::find_if(localCalendars, [&](const auto& calendar) { return calendar.id == copy.calendarId; });
            auto label = source == localCalendars.end() ? copy.calendar + " · " + copy.calendarId : calendarDestinationLabel(*source);
            // Two distinct events can belong to the same calendar; expose an
            // identity rather than presenting indistinguishable choices.
            if (std::ranges::count_if(selected->copies, [&](const auto& other) { return other.calendarId == copy.calendarId; }) > 1)
                label += " · " + copy.id;
            if (copy.id == selected->id && copy.occurrenceStart == selected->occurrenceStart) label += " · Selected";
            copyRows.push_back({copy.key, copy.id, copy.occurrenceStart, std::move(label)});
        }
    }
    hasSelectedEventCopies.set(!copyRows.empty());
    selectedEventCopies.set(std::move(copyRows));
    std::vector<CalendarFavoriteTimeZone> favoriteTimes;
    const auto favoritesEnabled = viewPreferences.get().showFavoriteTimeZones && !viewPreferences.get().favoriteTimeZones.empty();
    favoriteAllDayNote.set(selected && !selected->task && selected->allDay && favoritesEnabled);
    if (selected && !selected->task && !selected->allDay && selected->occurrenceRange && favoritesEnabled)
        favoriteTimes = calendarFavoriteTimes(*selected->occurrenceRange, viewPreferences.get().favoriteTimeZones);
    hasSelectedFavoriteTimes.set(!favoriteTimes.empty()); selectedFavoriteTimes.set(std::move(favoriteTimes));
    const auto event = std::ranges::find_if(localEvents, [&](const auto& item) { return selected && item.id == selected->id; });
    if (selected && event != localEvents.end()) {
        const auto calendar = std::ranges::find_if(localCalendars, [&](const auto& item) { return item.id == event->calendarId; });
        const bool external = calendar != localCalendars.end() && !calendar->accountId.empty();
        selectedConnected.set(external);
        selectedEventEditable.set(calendar != localCalendars.end() && !calendar->readOnly &&
                                  (!external || event->kind == iiCalendarIntegration::EventKind::Event));
        const auto label = external ? calendarAccountLabel(calendar->accountId) : event->ownerId;
        inspector.set(makeInspector(*selected, *event, zone, repeatOptions, label));
    } else inspector.set({});
    updateLocationMap(selected, event == localEvents.end() ? nullptr : &*event);
    const auto now = !workspace && previousTick_ ? *previousTick_ : iiCalendarIntegration::Clock::sample().wallTime;
    if (!previousTick_) previousTick_ = now;
    updateClockMarker(now);
    if (topHour && nextHourHeight != previousHourHeight && showTimeline.get()) positionTimelineAtHour(*topHour);
    if (calendarSearchActive.get()) refreshCalendarSearch();
}

// Search the durable local index and the account snapshots already present in
// the workspace. No provider requests are implied by a local text edit.
void LoginViewModel::calendarSearchEdited(std::string value) {
    calendarSearch.set(std::move(value));
    calendarSearchActive.set(!calendarSearch.get().empty());
    refreshCalendarSearch();
}
void LoginViewModel::refreshCalendarSearch() {
    const auto query = calendarSearch.get();
    if (query.empty() || !workspace) { calendarSearchResults.set({}); calendarSearchMessage.set(""); return; }
    if (query.size() > 1024) { calendarSearchResults.set({}); calendarSearchMessage.set("Search text is too long."); return; }
    const auto fold = [](std::string value) {
        // UTF-8 non-ASCII bytes remain intact, so scripts without case still
        // match exactly; ASCII case is folded without corrupting UTF-8.
        for (char& c : value) if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
        return value;
    };
    try {
        const auto needle = fold(query);
        const iiCalendarIntegration::TimeZone zone(zoneName.get());
        std::vector<CalendarSearchRow> matches;
        bool limited = false;
        for (const auto& event : workspace->allEvents()) {
            std::string text = event.title + "\n" + event.location.name + "\n" + event.location.address + "\n" + event.description;
            for (const auto& tag : event.tags) text += "\n" + tag;
            if (fold(std::move(text)).find(needle) == std::string::npos) continue;
            const auto range = event.range();
            if (!range) continue;
            if (matches.size() == 200) { limited = true; break; }
            const auto date = std::get_if<iiCalendarIntegration::AllDaySchedule>(&event.schedule)
                ? std::get<iiCalendarIntegration::AllDaySchedule>(event.schedule).start
                : zone.at(range->start).local.date;
            const auto source = workspace->externalCalendar(event.calendarId) ? "Connected snapshot" : "Daymark";
            matches.push_back({event.id, event.title, date.toString() + " · " + source});
        }
        std::ranges::sort(matches, [](const auto& a, const auto& b) { return std::tie(a.detail, a.title, a.id) < std::tie(b.detail, b.title, b.id); });
        calendarSearchResults.set(std::move(matches));
        calendarSearchMessage.set(limited ? "First 200 results; connected results cover loaded dates only." :
            "Daymark items and loaded connected events.");
    } catch (const std::exception&) { calendarSearchResults.set({}); calendarSearchMessage.set("Search could not be completed."); }
}
std::function<void()> LoginViewModel::calendarSearchResultAction(std::string id) {
    return [this, id = std::move(id)] {
        if (!workspace || !presentation) return;
        try {
            const auto event = workspace->event(id);
            if (!event || !event->range()) { calendarSearchMessage.set("That item is no longer available."); return; }
            const auto range = *event->range();
            const auto date = std::get_if<iiCalendarIntegration::AllDaySchedule>(&event->schedule)
                ? std::get<iiCalendarIntegration::AllDaySchedule>(event->schedule).start
                : iiCalendarIntegration::TimeZone(zoneName.get()).at(range.start).local.date;
            presentation->selectDate(date);
            setViewMode(CalendarMode::Day);
            selectEvent(id, event->recurrence.frequency == iiCalendarIntegration::Frequency::None ? "" : range.start.toString());
            if (!hasSelectedEvent.get()) calendarSearchMessage.set("Show the item's calendar and include hidden items to select it.");
        } catch (const std::exception&) { calendarSearchMessage.set("Could not open that item."); }
    };
}

void LoginViewModel::selectDate(const std::string& value) {
    if (!presentation) return;
    dragFeedback.set("");
    try { presentation->selectDate(iiCalendarIntegration::Date::parse(value)); refreshCalendar(); refreshExternal(false, iiCalendarIntegration::Clock::sample().wallTime); }
    catch (const std::exception&) { status.set("Could not select that date."); }
}
void LoginViewModel::previous() {
    if (!presentation) return;
    dragFeedback.set("");
    try { presentation->move(-1); refreshCalendar(); refreshExternal(false, iiCalendarIntegration::Clock::sample().wallTime); }
    catch (const std::exception&) { status.set("Could not move to the previous period."); }
}
void LoginViewModel::next() {
    if (!presentation) return;
    dragFeedback.set("");
    try { presentation->move(1); refreshCalendar(); refreshExternal(false, iiCalendarIntegration::Clock::sample().wallTime); }
    catch (const std::exception&) { status.set("Could not move to the next period."); }
}
void LoginViewModel::previousMonth() {
    if (!presentation) return;
    dragFeedback.set("");
    try { presentation->selectDate(presentation->anchor().addMonths(-1)); refreshCalendar(); refreshExternal(false, iiCalendarIntegration::Clock::sample().wallTime); }
    catch (const std::exception&) { status.set("Could not move to the previous month."); }
}
void LoginViewModel::nextMonth() {
    if (!presentation) return;
    dragFeedback.set("");
    try { presentation->selectDate(presentation->anchor().addMonths(1)); refreshCalendar(); refreshExternal(false, iiCalendarIntegration::Clock::sample().wallTime); }
    catch (const std::exception&) { status.set("Could not move to the next month."); }
}
void LoginViewModel::goToday() {
    if (!presentation) return;
    dragFeedback.set("");
    try {
        const iiCalendarIntegration::TimeZone zone(zoneName.get());
        presentation->goToToday(zone.at(iiCalendarIntegration::Clock::sample().wallTime).local.date);
        refreshCalendar();
        refreshExternal(false, iiCalendarIntegration::Clock::sample().wallTime);
    } catch (const std::exception&) { status.set("Could not determine today's date."); }
}
// Preserve a manually scrolled viewport while switching between day and week.
void LoginViewModel::setViewMode(CalendarMode mode) {
    if (!presentation || presentation->mode() == mode) return;
    dragFeedback.set("");
    if (mode == CalendarMode::Month || mode == CalendarMode::Year) {
        (void)scrollRequest_.cancel();
        timelinePositioned_ = false;
    }
    presentation->setMode(mode);
    if (mode != CalendarMode::Week) {
        findingFreeTime.set(false); currentFreeSlots_.clear(); freeTimeColumns.set({}); freeTimeMessage.set("");
    }
    refreshCalendar();
    refreshExternal(false, iiCalendarIntegration::Clock::sample().wallTime);
    if (showTimeline.get()) timelineAppeared(gridWidth.get(), timelineViewportHeight());
}

void LoginViewModel::dayMode() { setViewMode(CalendarMode::Day); }
void LoginViewModel::weekMode() { setViewMode(CalendarMode::Week); }
void LoginViewModel::monthMode() { setViewMode(CalendarMode::Month); }
void LoginViewModel::yearMode() { setViewMode(CalendarMode::Year); }

// Opening the finder first invalidates its previous result and refreshes each
// attached account. No candidate represents a remote reservation.
void LoginViewModel::toggleFreeTime() {
    if (!localActive.get() || !workspace || !presentation || presentation->mode() != CalendarMode::Week) return;
    dragFeedback.set("");
    if (findingFreeTime.get()) {
        findingFreeTime.set(false); currentFreeSlots_.clear(); freeTimeColumns.set({}); freeTimeMessage.set(""); return;
    }
    findingFreeTime.set(true);
    const auto now = iiCalendarIntegration::Clock::sample().wallTime;
    for (auto& [id, entry] : connectedSessions_) {
        (void)id; entry.nextRefresh = now; entry.availabilityRefreshFailed = true;
    }
    try { refreshExternal(true, now, true); }
    catch (...) {
        for (auto& [id, entry] : connectedSessions_) { (void)id; entry.availabilityRefreshFailed = true; entry.refreshRequest = 0; }
    }
    refreshCalendar();
}

// Project representative candidates as non-overlapping vertical segments.
// Every account must have a complete, successfully refreshed weekly snapshot.
void LoginViewModel::refreshFreeTime(const std::vector<LocalCalendar>& calendars,
                                     const std::vector<iiCalendarIntegration::Event>& events,
                                     const std::vector<CalendarTimelineDay>& days) {
    using namespace iiCalendarIntegration;
    currentFreeSlots_.clear();
    freeTimeColumns.set({});
    if (!findingFreeTime.get() || !presentation || presentation->mode() != CalendarMode::Week) return;
    if (std::ranges::none_of(calendars, [](const auto& calendar) { return !calendar.readOnly; })) {
        freeTimeMessage.set("Add a writable calendar to save a free time."); return;
    }
    const TimeZone zone(zoneName.get());
    if (days.empty()) { freeTimeMessage.set("No visible days to search."); return; }
    const auto first = days.front().date;
    const TimeRange week{zone.dayRange(first).start, zone.dayRange(days.back().date).end};
    if (pendingExternalUpdate_ || pendingExternalCreation_) {
        freeTimeMessage.set("Waiting for calendar changes before finding free time."); return;
    }
    for (const auto& [id, entry] : connectedSessions_) {
        (void)id;
        if (entry.refreshRequest) { freeTimeMessage.set("Refreshing connected calendars…"); return; }
        if (!externalRefreshRequest_ || entry.availabilityRefreshFailed || !entry.loadedWindow ||
            entry.loadedWindow->start > week.start || entry.loadedWindow->end < week.end) {
            freeTimeMessage.set("Could not verify every calendar. Retry the search."); return;
        }
        if (!entry.nextRefresh || iiCalendarIntegration::Clock::sample().wallTime >= *entry.nextRefresh) {
            freeTimeMessage.set("Refreshing connected calendars…"); return;
        }
    }
    try {
        currentFreeSlots_ = calendarFindFreeSlotsInRange(events, first, static_cast<int>(days.size()), zone, Clock::sample().wallTime);
        std::vector<CalendarFreeColumn> columns;
        for (const auto& day : days) {
            CalendarFreeColumn column{day.id, day.width, {}};
            int cursor = 0;
            for (const auto& slot : currentFreeSlots_) if (slot.date == day.date) {
                if (slot.startMinute > cursor)
                    column.segments.push_back({"gap/" + std::to_string(cursor), "", "", (slot.startMinute - cursor) * hourHeight.get() / 60.0, false});
                column.segments.push_back({slot.id, slot.label, slot.date.toString() + " · " + slot.label,
                    (slot.endMinute - slot.startMinute) * hourHeight.get() / 60.0, true});
                cursor = slot.endMinute;
            }
            if (cursor < 1440) column.segments.push_back({"gap/" + std::to_string(cursor), "", "", (1440 - cursor) * hourHeight.get() / 60.0, false});
            columns.push_back(std::move(column));
        }
        freeTimeColumns.set(std::move(columns));
        freeTimeMessage.set(currentFreeSlots_.empty() ? "No 90-minute candidates in this week." :
            "90-minute candidates · All calendars, including hidden · Availability may change.");
    } catch (...) {
        currentFreeSlots_.clear(); freeTimeColumns.set({});
        freeTimeMessage.set("Could not calculate free time from the calendar data.");
    }
}

std::function<void()> LoginViewModel::freeSlotAction(std::string id) {
    return [this, id = std::move(id)] { chooseFreeSlot(id); };
}

void LoginViewModel::chooseFreeSlot(const std::string& id) {
    if (!findingFreeTime.get() || !workspace || !presentation || eventModalOpen.get() || calendarModalOpen.get() || deleteConfirmOpen.get()) return;
    const auto found = std::ranges::find_if(currentFreeSlots_, [&](const auto& slot) { return slot.id == id; });
    if (found == currentFreeSlots_.end() || found->range.start < iiCalendarIntegration::Clock::sample().wallTime) {
        refreshCalendar(); freeTimeMessage.set("That candidate is no longer available. Choose another."); return;
    }
    const auto slot = *found;
    const auto available = workspace->calendars();
    const auto destination = std::ranges::find_if(available, [](const auto& calendar) { return !calendar.readOnly; });
    if (destination == available.end()) { freeTimeMessage.set("Add a writable calendar to save a free time."); return; }
    presentation->selectDate(slot.date);
    openNewEntry(false);
    if (!eventModalOpen.get()) return;
    freeTimeDraft_ = true;
    freeTimeDraftRange_ = slot.range;
    selectDraftCalendar(*destination);
    const iiCalendarIntegration::TimeZone zone(zoneName.get());
    eventAllDayEdited(false);
    eventStartEdited(editableTime(slot.range.start, zone));
    eventEndEdited(editableTime(slot.range.end, zone));
    modalMessage.set("90-minute candidate. Choose the calendar and save when ready.");
    refreshCalendar();
}

void LoginViewModel::selectEvent(const std::string& id, const std::string& occurrenceStart) {
    if (!presentation) return;
    dragFeedback.set("");
    if (compactLayout.get() && !showInspectorPanel.get()) {
        showAccountsPanel.set(false); showAgendaPanel.set(false); showInspectorPanel.set(true);
        reflowWorkspace();
    }
    presentation->selectEvent(id, occurrenceStart);
    refreshCalendar();
}
void LoginViewModel::toggleCalendar(const std::string& id) {
    if (!presentation) return;
    const auto rows = calendarRows.get();
    const auto row = std::find_if(rows.begin(), rows.end(), [&](const auto& item) { return item.id == id; });
    if (row == rows.end()) return;
    visibilityAction(id)(!row->visible);
}
std::function<void()> LoginViewModel::dateAction(std::string date) {
    return [this, date = std::move(date)] { selectDate(date); };
}
std::function<void()> LoginViewModel::eventAction(std::string id, std::string occurrenceStart) {
    return [this, id = std::move(id), occurrenceStart = std::move(occurrenceStart)] { selectEvent(id, occurrenceStart); };
}

std::function<ii::core::Result<bool>(const ii::gui::WidgetInput&)> LoginViewModel::eventDragAction(
    std::string id, std::string occurrenceStart, std::string laneId) {
    return [this, id = std::move(id), occurrenceStart = std::move(occurrenceStart), laneId = std::move(laneId)]
        (const ii::gui::WidgetInput& input) { return timelineEventInput(id, occurrenceStart, laneId, input); };
}

std::function<ii::core::Result<bool>(const ii::gui::WidgetInput&)> LoginViewModel::allDayDragAction(
    std::string id, std::string occurrenceStart, std::string dayId) {
    return eventDragAction(std::move(id), std::move(occurrenceStart), "all-day/" + dayId);
}

void LoginViewModel::reportTimelineMove(const std::string& message) {
    dragFeedback.set(message); status.set(message); workspaceMessage.set(message);
}

void LoginViewModel::refreshTimelineDragViewport() {
    if (!timelineDrag_ || !timelineDrag_->viewport) return;
    const auto id = timelineDrag_->id, lane = timelineDrag_->laneId, occurrence = timelineDrag_->occurrenceStart;
    const auto device = timelineDrag_->deviceId;
    const auto viewport = *timelineDrag_->viewport;
    try {
        const auto snapshot = viewport.snapshot();
        if (!timelineDrag_ || timelineDrag_->id != id || timelineDrag_->occurrenceStart != occurrence ||
            timelineDrag_->laneId != lane || timelineDrag_->deviceId != device) return;
        if (!snapshot || snapshot->bounds.height <= 0) {
            timelineDrag_.reset(); dragPreview.set({}); reportTimelineMove("Calendar changed. Start the move again."); return;
        }
        timelineDrag_->context.viewportStart = snapshot->scroll_offset;
        timelineDrag_->context.viewportHeight = snapshot->bounds.height;
    } catch (const std::exception&) {
        if (timelineDrag_ && timelineDrag_->id == id && timelineDrag_->occurrenceStart == occurrence &&
            timelineDrag_->laneId == lane && timelineDrag_->deviceId == device) {
            timelineDrag_.reset(); dragPreview.set({}); reportTimelineMove("Calendar changed. Start the move again.");
        }
    }
}

// The captured listener receives local coordinates even after the pointer exits
// the event. Motion publishes only a preview; a drop reuses the identical plan.
ii::core::Result<bool> LoginViewModel::timelineEventInput(const std::string& id, const std::string& occurrenceStart,
    const std::string& laneId, const ii::gui::WidgetInput& input) {
    using namespace iiCalendarIntegration;
    using Kind = ii::gui::WidgetInputKind;
    if (input.kind == Kind::focus_lost
#if defined(IIGUI_POINTER_CANCEL_API)
        || input.kind == Kind::pointer_cancel
#endif
    ) {
        // A previous listener losing focus must not cancel a newer gesture.
        if (timelineDrag_ && timelineDrag_->id == id && timelineDrag_->occurrenceStart == occurrenceStart && timelineDrag_->laneId == laneId) {
#if defined(IIGUI_POINTER_CANCEL_API)
            if (input.kind == Kind::pointer_cancel && timelineDrag_->deviceId != input.device_id) return false;
#endif
            timelineDrag_.reset(); dragPreview.set({});
        }
        return false;
    }
    if (input.kind == Kind::pointer_down) {
        if (!(input.buttons & 1u) || !input.local_position || !workspace || !presentation || eventSaving.get() ||
            eventModalOpen.get() || calendarModalOpen.get() || moveConfirmOpen.get() || deleteConfirmOpen.get()) return false;
        try {
            const auto days = timeline.get();
            for (const auto& day : days) {
                if (std::ranges::any_of(day.allDayEvents, [&](const auto& item) {
                    return item.id == id && item.occurrenceStart == occurrenceStart && item.combined;
                })) return false;
                for (const auto& lane : day.lanes)
                    if (std::ranges::any_of(lane.segments, [&](const auto& item) {
                        return item.eventId == id && item.occurrenceStart == occurrenceStart && item.combined;
                    })) return false;
            }
            const auto event = workspace->event(id);
            if (days.empty() || !event || !event->range()) return false;
            const auto available = workspace->calendars();
            const auto calendar = std::ranges::find_if(available, [&](const auto& item) { return item.id == event->calendarId; });
            TimelineDrag drag;
            drag.id = id; drag.occurrenceStart = occurrenceStart; drag.laneId = laneId; drag.deviceId = input.device_id;
            drag.x = input.local_position->x; drag.y = input.local_position->y; drag.workspace = workspace;
            drag.context.event = *event;
            try {
                drag.context.occurrenceStart = occurrenceStart.empty() ? event->range()->start : Instant::parse(occurrenceStart);
                drag.context.displayZone = TimeZone(zoneName.get());
            } catch (const std::exception&) { reportTimelineMove("Could not determine the event's time."); return false; }
            drag.context.firstDay = days.front().date; drag.context.dayCount = static_cast<int>(days.size());
            drag.context.pressY = drag.y; drag.context.gutter = CalendarGrid::timeGutter;
            drag.context.hourHeight = hourHeight.get();
            drag.context.writable = calendar != available.end() && !calendar->readOnly;
            if (calendar != available.end()) drag.calendar = *calendar;
            else drag.context.unavailableReason = "This calendar is no longer available.";
            const bool external = calendar != available.end() && !calendar->accountId.empty();
            if (external) {
                const auto connection = connectedSessions_.find(calendar->accountId);
                if (connection == connectedSessions_.end() || !externalUpdateRequest_) {
                    if (drag.context.writable) {
                        drag.context.writable = false; drag.context.unavailableReason = "This connected calendar cannot be edited now.";
                    }
                } else drag.session = connection->second.session;
            }
            if (presentation->mode() != CalendarMode::Week) {
                drag.context.writable = false; drag.context.unavailableReason = "Move events from the week view.";
            }
            drag.context.singleOccurrence = external || event->recurrence != RecurrenceRule{};
            bool found = false;
            for (std::size_t d = 0; d < days.size() && !found; ++d) {
                const auto& day = days[d];
                if (laneId == "all-day/" + day.id && day.width > 0) {
                    for (std::size_t row = 0; row < day.allDayEvents.size(); ++row) {
                        const auto& item = day.allDayEvents[row];
                        if (item.id != id || item.occurrenceStart != occurrenceStart) continue;
                        drag.context.allDay = true; drag.context.sourceDay = static_cast<int>(d);
                        drag.context.dayWidth = day.width; drag.context.dayX = 4 + drag.x;
                        drag.context.sourceTop = 4 + static_cast<double>(row) * 24;
                        drag.context.viewportHeight = allDayHeight.get(); found = true; break;
                    }
                }
                for (std::size_t l = 0; l < day.lanes.size() && !found; ++l) {
                    const auto& lane = day.lanes[l];
                    if (lane.id != laneId || day.width <= 0) continue;
                    const auto segment = std::ranges::find_if(lane.segments, [&](const auto& item) {
                        return !item.gap && !item.candidate && item.eventId == id && item.occurrenceStart == occurrenceStart;
                    });
                    if (segment == lane.segments.end()) continue;
                    drag.context.sourceDay = static_cast<int>(d); drag.context.dayWidth = day.width;
                    drag.context.dayX = static_cast<double>(l) * lane.width + (lane.width >= 24 ? 6 : 0) + drag.x;
                    drag.context.sourceTop = segment->startMinute * hourHeight.get() / 60.0 + (segment->height > 8 ? 2 : 0);
                    drag.context.viewportHeight = dayHeight.get(); found = true;
                }
            }
            if (!found) return false;
            if (widgets_) {
                const auto viewport = widgets_(drag.context.allDay ? "all-day-scroll" : "timeline-scroll");
                if (!viewport) { reportTimelineMove("Could not determine the visible calendar. Try again."); return false; }
                const auto snapshot = viewport->snapshot();
                if (!snapshot || snapshot->bounds.height <= 0) {
                    reportTimelineMove("Could not determine the visible calendar. Try again."); return false;
                }
                drag.viewport = *viewport;
                drag.context.viewportStart = snapshot->scroll_offset;
                drag.context.viewportHeight = snapshot->bounds.height;
            }
            dragFeedback.set(""); dragPreview.set({}); timelineDrag_ = std::move(drag);
            return true;
        } catch (const std::exception&) {
            reportTimelineMove("Could not start moving this event."); return false;
        }
    }
    if (!timelineDrag_ || timelineDrag_->id != id || timelineDrag_->occurrenceStart != occurrenceStart ||
        timelineDrag_->laneId != laneId || timelineDrag_->deviceId != input.device_id) return false;
    if (input.kind != Kind::pointer_move && input.kind != Kind::pointer_up) return false;
    if (!input.local_position) {
        if (input.kind == Kind::pointer_up) {
            timelineDrag_.reset(); dragPreview.set({}); reportTimelineMove("Could not determine the drop position.");
        }
        return true;
    }
    refreshTimelineDragViewport();
    if (!timelineDrag_ || timelineDrag_->id != id || timelineDrag_->occurrenceStart != occurrenceStart ||
        timelineDrag_->laneId != laneId || timelineDrag_->deviceId != input.device_id) return true;
    const auto dx = input.local_position->x - timelineDrag_->x, dy = input.local_position->y - timelineDrag_->y;
    if (input.kind == Kind::pointer_move) {
        if (std::isfinite(dx) && std::isfinite(dy) && std::hypot(dx, dy) <= 8) { dragPreview.set({}); return true; }
        const auto plan = calendarPlanDrag(timelineDrag_->context, dx, dy);
        dragPreview.set({true, plan.valid, plan.allDay, plan.left, plan.top, plan.width, plan.height, plan.label, plan.feedback});
        return true;
    }
    auto drag = std::move(*timelineDrag_); timelineDrag_.reset(); dragPreview.set({});
    if (!workspace || !presentation || !localActive.get()) return true;
    if (std::isfinite(dx) && std::isfinite(dy) && std::hypot(dx, dy) <= 8) { selectEvent(id, occurrenceStart); return true; }
    dismissSaveReceipt();
    auto plan = calendarPlanDrag(drag.context, dx, dy);
    if (!plan.valid) { reportTimelineMove(plan.feedback); return true; }
    PendingTimelineMove move{std::move(drag), std::move(plan)};
    try {
        if (!timelineMoveCurrent(move.source)) { reportTimelineMove("The event or account changed. Start the move again."); return true; }
    } catch (const std::exception&) { reportTimelineMove("Could not verify the event. Start the move again."); return true; }
    if (move.source.context.singleOccurrence) {
        moveConfirmDetail.set(move.source.context.event.title + " · " + move.plan.feedback);
        pendingTimelineMove_ = std::move(move); moveConfirmOpen.set(true);
    } else executeTimelineMove(std::move(move));
    return true;
}

bool LoginViewModel::timelineMoveCurrent(const TimelineDrag& source) const {
    const auto expected = source.workspace.lock();
    if (!expected || workspace != expected || !localActive.get() || !presentation || eventSaving.get()) return false;
    const auto event = workspace->event(source.id);
    if (!event || *event != source.context.event) return false;
    const auto calendars = workspace->calendars();
    const auto calendar = std::ranges::find_if(calendars, [&](const auto& item) { return item.id == source.calendar.id; });
    if (calendar == calendars.end() || calendar->readOnly || calendar->accountId != source.calendar.accountId) return false;
    if (!calendar->accountId.empty()) {
        const auto connection = connectedSessions_.find(calendar->accountId);
        const auto session = source.session.lock();
        if (connection == connectedSessions_.end() || !session || connection->second.session != session || !session->isOpen()) return false;
    }
    return true;
}

void LoginViewModel::executeTimelineMove(PendingTimelineMove move) {
    using namespace iiCalendarIntegration;
    try {
        if (!timelineMoveCurrent(move.source)) { reportTimelineMove("The event or account changed. Start the move again."); return; }
        const auto& source = move.source.context.event;
        if (!move.source.calendar.accountId.empty()) {
            requestExternalUpdate(move.source.calendar, source.id, {source.title, move.plan.schedule}, source, false); return;
        }
        CalendarEventDraft draft; draft.calendarId = move.source.calendar.id; draft.title = source.title;
        draft.location = source.location.name; draft.notes = source.description; draft.busy = source.busy;
        if (const auto* timed = std::get_if<TimedSchedule>(&move.plan.schedule)) {
            draft.start = timed->range.start.toString(); draft.end = timed->range.end.toString(); draft.zone = timed->zone;
        } else if (const auto* allDay = std::get_if<AllDaySchedule>(&move.plan.schedule)) {
            draft.allDay = true; draft.start = allDay->start.toString(); draft.end = allDay->end.toString(); draft.zone = allDay->zone;
        } else throw std::invalid_argument("A valid move requires a schedule");
        const auto saved = source.recurrence != RecurrenceRule{}
            ? workspace->updateLocalOccurrence(source.id, move.source.context.occurrenceStart, draft, source.revision)
            : workspace->updateEvent(source.id, draft, source.revision);
        presentation->selectEvent(saved.id); refreshCalendar(); reportTimelineMove("Event moved.");
    } catch (const std::exception&) { reportTimelineMove("Could not move this event to that time."); }
}

void LoginViewModel::confirmTimelineMove() {
    if (!moveConfirmOpen.get() || !pendingTimelineMove_ || eventSaving.get()) return;
    auto move = std::move(*pendingTimelineMove_); pendingTimelineMove_.reset();
    moveConfirmOpen.set(false); moveConfirmDetail.set("");
    executeTimelineMove(std::move(move));
}
void LoginViewModel::cancelTimelineMove() {
    const bool wasOpen = moveConfirmOpen.get();
    pendingTimelineMove_.reset(); moveConfirmOpen.set(false); moveConfirmDetail.set("");
    if (wasOpen && localActive.get()) reportTimelineMove("Move cancelled.");
}


// A crowded month cell is a drill-down to all of its scheduled items.
std::function<void()> LoginViewModel::showDayAction(std::string date) {
    return [this, date = std::move(date)] {
        if (!presentation) return;
        presentation->selectDate(iiCalendarIntegration::Date::parse(date));
        if (showDay.get()) { refreshCalendar(); refreshExternal(false, iiCalendarIntegration::Clock::sample().wallTime); }
        else dayMode();
    };
}

// Open the month represented by a year card while keeping its date selection.
std::function<void()> LoginViewModel::showMonthAction(std::string date) {
    return [this, date = std::move(date)] {
        if (!presentation) return;
        presentation->selectDate(iiCalendarIntegration::Date::parse(date));
        if (showMonth.get()) { refreshCalendar(); refreshExternal(false, iiCalendarIntegration::Clock::sample().wallTime); }
        else monthMode();
    };
}

std::function<void(bool)> LoginViewModel::taskAction(std::string id, std::string occurrence) {
    return [this, id = std::move(id), occurrence = std::move(occurrence)](bool completed) { completeTask(id, occurrence, completed); };
}

std::optional<iiCalendarIntegration::RemoteTask> LoginViewModel::connectedTask(const std::string& account, const std::string& list, const std::string& id) const {
    const auto snapshot = externalTasks_.find(account);
    if (snapshot == externalTasks_.end()) return {};
    const auto item = std::ranges::find_if(snapshot->second, [&](const auto& task) { return task.id == id && task.listId == list; });
    return item == snapshot->second.end() ? std::optional<iiCalendarIntegration::RemoteTask>{} : *item;
}
std::function<void()> LoginViewModel::connectedTaskCompletionAction(std::string account, std::string list, std::string id) {
    return [this, account = std::move(account), list = std::move(list), id = std::move(id)] {
        if (connectedTaskDialogOpen.get() || connectedTaskSaving.get() || eventModalOpen.get() || deleteConfirmOpen.get()) return;
        const auto item = connectedTask(account, list, id);
        if (!item) { workspaceMessage.set("This connected task is no longer available."); return; }
        iiCalendarIntegration::RemoteTaskUpdate change; change.completed = !item->completed;
        submitConnectedTask(*item, std::move(change), false, false);
    };
}
std::function<void()> LoginViewModel::connectedTaskEditAction(std::string account, std::string list, std::string id) {
    return [this, account = std::move(account), list = std::move(list), id = std::move(id)] { beginConnectedTaskEdit(account, list, id); };
}
std::function<void()> LoginViewModel::connectedTaskDeleteAction(std::string account, std::string list, std::string id) {
    return [this, account = std::move(account), list = std::move(list), id = std::move(id)] { beginConnectedTaskDelete(account, list, id); };
}
void LoginViewModel::beginConnectedTaskEdit(const std::string& account, const std::string& list, const std::string& id) {
    if (connectedTaskDialogOpen.get() || connectedTaskSaving.get() || eventModalOpen.get() || calendarModalOpen.get() || deleteConfirmOpen.get() || moveConfirmOpen.get()) return;
    const auto task = connectedTask(account, list, id); const auto session = connectedSessions_.find(account);
    if (!task || session == connectedSessions_.end() || !session->second.session || !externalTaskMutationRequest_) {
        workspaceMessage.set("This connected task is not available for editing."); return;
    }
    const auto provider = session->second.account.providerId;
    const bool supportsSeries = provider == "apple" || provider == "microsoft";
    if (task->readOnly || task->version.empty() || (task->recurring && !supportsSeries)) {
        workspaceMessage.set(task->readOnly ? "This task list is read-only." : task->recurring ? "This provider cannot safely edit repeating tasks." : "Refresh this task before editing; its version is unavailable."); return;
    }
    pendingConnectedTask_ = *task; pendingConnectedTaskSession_ = session->second.session;
    connectedTaskTitle.set(task->title); connectedTaskNotes.set(task->description); connectedTaskError.set("");
    const auto textDate = [](const auto& date, const auto& instant) { return date ? date->toString() : instant ? instant->toString() : std::string{}; };
    initialConnectedTaskStart_ = textDate(task->startDate, task->start);
    initialConnectedTaskDue_ = textDate(task->dueDate, task->due);
    connectedTaskStart.set(initialConnectedTaskStart_); connectedTaskDue.set(initialConnectedTaskDue_);
    initialConnectedTaskRepeat_ = task->repeat ? static_cast<int>(*task->repeat) : 5;
    connectedTaskRepeatIndex.set(initialConnectedTaskRepeat_); connectedTaskRepeatEnabled.set(supportsSeries);
    connectedTaskStartEnabled.set(provider != "google");
    connectedTaskScheduleNotice.set(task->recurring ? "Changes apply to the repeating task; changing Repeat replaces its current pattern." :
        provider == "google" ? "Google Tasks stores a scheduled date only and does not expose repeat editing." :
        provider == "microsoft" ? "Microsoft To Do needs a date and time. Changing Repeat affects the series." :
        "Use YYYY-MM-DD or an ISO 8601 date and time. Changing Repeat affects the series.");
    connectedTaskDeleting.set(false); connectedTaskCanSubmit.set(true); connectedTaskDialogOpen.set(true);
}
void LoginViewModel::beginConnectedTaskDelete(const std::string& account, const std::string& list, const std::string& id) {
    beginConnectedTaskEdit(account, list, id);
    if (!connectedTaskDialogOpen.get() || !pendingConnectedTask_) return;
    if (pendingConnectedTask_->recurring) { cancelConnectedTask(); workspaceMessage.set("Deleting repeating connected tasks is not supported here."); return; }
    connectedTaskDeleting.set(true);
    connectedTaskDeleteNotice.set(pendingConnectedTask_->sharedAssignment ? "Assigned tasks may also be removed at their source." : "This cannot be undone.");
}
void LoginViewModel::confirmConnectedTask() {
    if (!connectedTaskDialogOpen.get() || connectedTaskSaving.get() || !connectedTaskCanSubmit.get() || !pendingConnectedTask_) return;
    iiCalendarIntegration::RemoteTaskUpdate change;
    if (!connectedTaskDeleting.get()) {
        if (connectedTaskTitle.get().find_first_not_of(" \t\r\n") == std::string::npos) { connectedTaskError.set("Enter a task title."); return; }
        if (connectedTaskTitle.get() != pendingConnectedTask_->title) change.title = connectedTaskTitle.get();
        if (connectedTaskNotes.get() != pendingConnectedTask_->description) change.description = connectedTaskNotes.get();
        const auto parseDate = [&](const std::string& value, const std::string& originalZone) {
            iiCalendarIntegration::RemoteTaskDateUpdate result;
            if (value.empty()) return result;
            if (value.size() == 10) result.date = iiCalendarIntegration::Date::parse(value);
            else {
                result.zone = originalZone.empty() ? zoneName.get() : originalZone;
                result.instant = calendarParseTime(value, iiCalendarIntegration::TimeZone(result.zone));
            }
            return result;
        };
        try {
            if (connectedTaskStart.get() != initialConnectedTaskStart_) change.start = parseDate(connectedTaskStart.get(), pendingConnectedTask_->startZone);
            if (connectedTaskDue.get() != initialConnectedTaskDue_) change.due = parseDate(connectedTaskDue.get(), pendingConnectedTask_->dueZone);
        } catch (const std::exception&) { connectedTaskError.set("Enter a valid date or ISO 8601 time."); return; }
        if (connectedTaskRepeatIndex.get() != initialConnectedTaskRepeat_) {
            if (connectedTaskRepeatIndex.get() < 0 || connectedTaskRepeatIndex.get() >= 5) { connectedTaskError.set("Choose a repeat pattern."); return; }
            change.repeat = static_cast<iiCalendarIntegration::Frequency>(connectedTaskRepeatIndex.get());
        }
        const auto connection = connectedSessions_.find(pendingConnectedTask_->accountId);
        const auto provider = connection == connectedSessions_.end() ? std::string{} : connection->second.account.providerId;
        if (provider == "google" && change.due && change.due->instant) {
            connectedTaskError.set("Google Tasks can save only a scheduled date, without a time."); return;
        }
        if (provider == "microsoft" && ((change.start && change.start->date) || (change.due && change.due->date))) {
            connectedTaskError.set("Microsoft To Do needs a date and time, not a date alone."); return;
        }
        change.confirmSeries = pendingConnectedTask_->recurring || change.repeat.has_value();
        if (!change.title && !change.description && !change.start && !change.due && !change.repeat) { cancelConnectedTask(); return; }
    }
    submitConnectedTask(*pendingConnectedTask_, std::move(change), connectedTaskDeleting.get(), true);
}
void LoginViewModel::cancelConnectedTask() {
    if (connectedTaskSaving.get()) return;
    ++connectedTaskGeneration_; pendingConnectedTask_.reset(); pendingConnectedTaskSession_.reset();
    connectedTaskDialogOpen.set(false); connectedTaskDeleting.set(false); connectedTaskCanSubmit.set(true); connectedTaskError.set("");
}
// A provider mutation owns its captured account snapshot until the UI-thread
// completion. A stale session or a changed projection can never receive it.
void LoginViewModel::submitConnectedTask(const iiCalendarIntegration::RemoteTask& task, iiCalendarIntegration::RemoteTaskUpdate change, bool deleting, bool dialog) {
    const auto current = connectedTask(task.accountId, task.listId, task.id);
    const auto connection = connectedSessions_.find(task.accountId);
    if (!current || *current != task || connection == connectedSessions_.end() || !connection->second.session ||
        !connection->second.session->isOpen() || !externalTaskMutationRequest_ || task.readOnly || task.version.empty() ||
        (task.recurring && (deleting || !change.confirmSeries)) ||
        (dialog && pendingConnectedTaskSession_.lock() != connection->second.session)) {
        const std::string message = "This task changed or cannot be safely modified. Refresh the account first.";
        if (dialog) { connectedTaskError.set(message); connectedTaskCanSubmit.set(false); } else workspaceMessage.set(message);
        status.set(message); return;
    }
    const auto session = connection->second.session; const auto generation = ++connectedTaskGeneration_;
    const auto lifetime = std::weak_ptr(authorizationLifetime); const auto expectedWorkspace = workspace;
    activeConnectedTaskAccount_ = task.accountId; connectedTaskSaving.set(true);
    if (dialog) connectedTaskError.set(deleting ? "Deleting task…" : "Saving task…");
    else { workspaceMessage.set("Updating the connected task…"); status.set(workspaceMessage.get()); }
    try {
        externalTaskMutationRequest_({session, task.accountId, task, std::move(change), deleting},
            [this, lifetime, expectedWorkspace, session, task, generation, deleting, dialog](auto error, auto saved) mutable {
                if (lifetime.expired() || generation != connectedTaskGeneration_ || workspace != expectedWorkspace) return;
                const auto account = connectedSessions_.find(task.accountId);
                if (account == connectedSessions_.end() || account->second.session != session || !session->isOpen()) return;
                activeConnectedTaskAccount_.clear(); connectedTaskSaving.set(false);
                if (error || (!deleting && !saved)) {
                    const std::string message = error && *error == iiCalendarIntegration::ExternalCalendarErrorCode::Conflict ?
                        "This task changed. Close and refresh the account before retrying." :
                        error && *error == iiCalendarIntegration::ExternalCalendarErrorCode::PermissionDenied ?
                        "The provider denied access to this task. Check its permissions." :
                        error && *error == iiCalendarIntegration::ExternalCalendarErrorCode::Unsupported ?
                        "The provider cannot safely change this task." :
                        "The provider did not confirm the result. The task may have changed; check the account before retrying.";
                    if (dialog) { connectedTaskError.set(message); connectedTaskCanSubmit.set(false); } else workspaceMessage.set(message);
                    status.set(message); return;
                }
                auto snapshot = externalTasks_.find(task.accountId);
                if (snapshot == externalTasks_.end()) { status.set("Task changed, but the view could not refresh."); return; }
                auto item = std::ranges::find_if(snapshot->second, [&](const auto& value) { return value.id == task.id && value.listId == task.listId; });
                if (item == snapshot->second.end() || *item != task) { status.set("Task changed, but the view needs a refresh."); return; }
                if (deleting) snapshot->second.erase(item); else *item = std::move(*saved);
                if (dialog) cancelConnectedTask();
                try { refreshCalendar(); workspaceMessage.set(deleting ? "Task deleted." : "Task updated."); status.set(workspaceMessage.get()); }
                catch (...) { status.set("Task changed, but the view could not refresh."); }
            });
    } catch (...) {
        activeConnectedTaskAccount_.clear(); connectedTaskSaving.set(false);
        if (dialog) { connectedTaskError.set("Could not start the provider request."); connectedTaskCanSubmit.set(false); }
        else workspaceMessage.set("Could not start the provider request.");
    }
}
void LoginViewModel::retireConnectedTaskRequest(const std::string& account) {
    if (activeConnectedTaskAccount_ != account) return;
    ++connectedTaskGeneration_; activeConnectedTaskAccount_.clear(); connectedTaskSaving.set(false);
    const std::string message = "The account changed during the request. Check the provider before retrying.";
    if (connectedTaskDialogOpen.get()) { connectedTaskError.set(message); connectedTaskCanSubmit.set(false); }
    else workspaceMessage.set(message);
    status.set(message);
}

std::function<void()> LoginViewModel::connectedTaskHiddenAction(std::string account, std::string list, std::string id) {
    return [this, account = std::move(account), list = std::move(list), id = std::move(id)] {
        if (!workspace || list.empty()) return;
        const auto snapshot = externalTasks_.find(account);
        if (snapshot == externalTasks_.end() || std::ranges::none_of(snapshot->second, [&](const auto& task) {
            return task.id == id && task.listId == list;
        })) return;
        try {
            workspace->setConnectedTaskHidden(account, list, id, !workspace->isConnectedTaskHidden(account, list, id));
            refreshCalendar();
        } catch (const std::exception&) { workspaceMessage.set("Could not change this task's hidden state."); }
    };
}

// Keep the visible checkbox and event status consistent with the stored task.
void LoginViewModel::completeTask(const std::string& id, const std::string& occurrence, bool completed) {
    if (!workspace) return;
    std::string selectedReplacement;
    try {
        const auto source = workspace->event(id);
        if (!source || source->kind != iiCalendarIntegration::EventKind::Task) throw std::invalid_argument("Task is unavailable");
        const bool recurring = source->recurrence.frequency != iiCalendarIntegration::Frequency::None || !source->recurrence.additional.empty();
        if (recurring) {
            if (occurrence.empty()) throw std::invalid_argument("Select a task occurrence first");
            auto saved = workspace->setTaskOccurrenceCompleted(id, iiCalendarIntegration::Instant::parse(occurrence), completed,
                iiCalendarIntegration::Clock::sample().wallTime, source->revision);
            if (presentation && selectedEventId.get() == id && selectedOccurrenceStart_ == occurrence && saved.id != id)
                selectedReplacement = std::move(saved.id);
        } else workspace->setTaskCompleted(id, completed);
    } catch (const std::exception& error) {
        const auto text = std::string(error.what());
        workspaceMessage.set(text.find("Unhide") != std::string::npos ? text : "Could not update this task occurrence.");
        status.set(workspaceMessage.get());
        ++taskCheckboxGeneration_; if (!taskCheckboxGeneration_) ++taskCheckboxGeneration_;
        taskCheckboxReset_ = TaskCheckboxReset{id, occurrence, taskCheckboxGeneration_};
        try { refreshCalendar(); } catch (const std::exception&) {}
        return;
    }
    // Projection is separate from the transaction: a refresh failure cannot
    // turn a committed write into a reported storage failure.
    try {
        if (presentation && !selectedReplacement.empty()) presentation->selectEvent(std::move(selectedReplacement));
        refreshCalendar();
    } catch (const std::exception&) {
        workspaceMessage.set("Task saved, but the calendar view could not refresh."); status.set(workspaceMessage.get());
    }
}

void LoginViewModel::toggleSelectedTask() {
    if (!workspace) return;
    const auto selected = workspace->event(selectedEventId.get());
    if (selected && selected->kind == iiCalendarIntegration::EventKind::Task)
        completeTask(selected->id, selectedOccurrenceStart_, selected->status != iiCalendarIntegration::EventStatus::Completed);
}
std::function<void(bool)> LoginViewModel::visibilityAction(std::string id) {
    return [this, id = std::move(id)](bool visible) {
        if (!presentation || !workspace) return;
        auto state = workspace->calendarSets();
        const auto set = std::ranges::find_if(state.sets, [&](const auto& item) { return item.id == state.activeId; });
        if (!state.activeId.empty() && set != state.sets.end()) {
            if (std::ranges::none_of(calendars.get(), [&](const auto& calendar) { return calendar.id == id; })) return;
            const auto member = std::ranges::find(set->calendarIds, id);
            const bool clearedDefault = !visible && set->defaultCalendarId == id;
            if (visible && member == set->calendarIds.end()) set->calendarIds.push_back(id);
            else if (!visible && member != set->calendarIds.end()) set->calendarIds.erase(member);
            if (clearedDefault) set->defaultCalendarId.clear();
            if (!applyCalendarSets(state)) { workspaceMessage.set("Could not change this calendar set."); refreshCalendar(); }
            else if (clearedDefault) workspaceMessage.set("The set's default calendar was cleared; the general default now applies.");
            return;
        }
        presentation->setCalendarVisible(id, visible);
        refreshCalendar();
    };
}

// Project a canonical event value into the two controls without rewriting it.
// Explicit-offset values are displayed in the draft's time zone and remain
// unchanged until the user actually chooses a new date or time.
void LoginViewModel::updateDraftProjection(const std::string& value,
        ii::core::Observable<std::string>& date, ii::core::Observable<std::string>& time) {
    auto day = value.size() >= 10 ? value.substr(0, 10) : std::string{};
    auto clock = value.size() >= 16 ? value.substr(11, 5) : std::string{};
    if (value.size() > 16) {
        try {
            const auto zone = iiCalendarIntegration::TimeZone(eventDraftZone.empty() ? zoneName.get() : eventDraftZone);
            const auto local = zone.at(calendarParseTime(value, zone)).local;
            day = local.date.toString();
            clock = calendarTimeLabel(local.time);
        } catch (const std::exception&) {
            // Keep the entered fragments available when validation will reject them.
        }
    }
    date.set(std::move(day));
    time.set(std::move(clock));
}

void LoginViewModel::eventStartEdited(std::string value) {
    updateDraftProjection(value, eventStartDate, eventStartTime);
    eventStart.set(std::move(value));
    eventQuickPreview.set({});
}

void LoginViewModel::eventEndEdited(std::string value) {
    updateDraftProjection(value, eventEndDate, eventEndTime);
    eventEnd.set(std::move(value));
    eventQuickPreview.set({});
}

// Open a popup against its actual field; the calendar picker owns its own month.
void LoginViewModel::openDatePicker(PickerTarget target) {
    if (!eventModalOpen.get() || !widgets_) return;
    const auto& value = target == PickerTarget::Start ? eventStartDate : eventEndDate;
    if (!datePicker.showDate(value.get())) return;
    const auto button = widgets_(target == PickerTarget::Start ? "event-start-date" : "event-end-date");
    const auto popup = widgets_("event-date-picker");
    if (!button || !popup) return;
    closePicker("event-time-picker");
    datePickerTarget_ = target;
    if (const auto anchor = button->snapshot())
        (void)popup->open_at(anchor->bounds.x, anchor->bounds.y + anchor->bounds.height);
}

void LoginViewModel::openStartDatePicker() { openDatePicker(PickerTarget::Start); }
void LoginViewModel::openEndDatePicker() { openDatePicker(PickerTarget::End); }
void LoginViewModel::previousPickerMonth() { datePicker.moveMonth(-1); }
void LoginViewModel::nextPickerMonth() { datePicker.moveMonth(1); }

void LoginViewModel::choosePickerDate(const std::string& date) {
    try { (void)iiCalendarIntegration::Date::parse(date); }
    catch (const std::exception&) { return; }
    const bool start = datePickerTarget_ == PickerTarget::Start;
    const auto time = start ? eventStartTime.get() : eventEndTime.get();
    if (updatePickerDraft(datePickerTarget_, date, time)) closePicker("event-date-picker");
}

std::function<void()> LoginViewModel::pickerDateAction(std::string date) {
    return [this, date = std::move(date)] { choosePickerDate(date); };
}

// The time picker stages hour and minute values until its Apply action.
void LoginViewModel::openTimePicker(PickerTarget target) {
    if (!eventModalOpen.get() || eventAllDay.get() || !widgets_) return;
    const auto& value = target == PickerTarget::Start ? eventStartTime : eventEndTime;
    if (!timePicker.showTime(value.get())) return;
    const auto button = widgets_(target == PickerTarget::Start ? "event-start-time" : "event-end-time");
    const auto popup = widgets_("event-time-picker");
    if (!button || !popup) return;
    closePicker("event-date-picker");
    timePickerTarget_ = target;
    if (const auto anchor = button->snapshot())
        (void)popup->open_at(anchor->bounds.x, anchor->bounds.y + anchor->bounds.height);
}

void LoginViewModel::openStartTimePicker() { openTimePicker(PickerTarget::Start); }
void LoginViewModel::openEndTimePicker() { openTimePicker(PickerTarget::End); }
void LoginViewModel::pickerHourChosen(int index) { timePicker.chooseHour(index); }
void LoginViewModel::pickerMinuteChosen(int index) { timePicker.chooseMinute(index); }

void LoginViewModel::applyTimePicker() {
    const bool start = timePickerTarget_ == PickerTarget::Start;
    const auto date = start ? eventStartDate.get() : eventEndDate.get();
    if (!date.empty() && updatePickerDraft(timePickerTarget_, date, timePicker.value()))
        closePicker("event-time-picker");
}

void LoginViewModel::cancelTimePicker() { closePicker("event-time-picker"); }

// Keep untouched RFC 3339 instants byte-for-byte, and retain any seconds and
// fractional seconds when a picker changes the visible date or minute.
bool LoginViewModel::updatePickerDraft(PickerTarget target, const std::string& date, const std::string& time) {
    const bool start = target == PickerTarget::Start;
    const auto oldDate = start ? eventStartDate.get() : eventEndDate.get();
    const auto oldTime = start ? eventStartTime.get() : eventEndTime.get();
    if (date == oldDate && (eventAllDay.get() || time == oldTime)) return true;
    auto value = eventAllDay.get() ? date : date + " " + time;
    const auto original = start ? eventStart.get() : eventEnd.get();
    if (!eventAllDay.get() && original.size() > 16) {
        try {
            const auto zone = iiCalendarIntegration::TimeZone(eventDraftZone.empty() ? zoneName.get() : eventDraftZone);
            const auto previous = zone.at(calendarParseTime(original, zone)).local.time;
            if (previous.second() || previous.fraction()) {
                const auto selected = iiCalendarIntegration::Time::parse(time + ":00");
                const iiCalendarIntegration::Time precise(selected.hour(), selected.minute(), previous.second(), previous.fraction());
                value = zone.resolve({iiCalendarIntegration::Date::parse(date), precise},
                    iiCalendarIntegration::AmbiguousTime::Reject, iiCalendarIntegration::MissingTime::Reject).toString();
            }
        } catch (const std::exception&) {
            modalMessage.set("Choose an unambiguous local date and time.");
            return false;
        }
    }
    if (start) eventStartEdited(value); else eventEndEdited(value);
    modalMessage.set("");
    return true;
}

void LoginViewModel::closePicker(std::string_view id) {
    if (!widgets_) return;
    if (const auto popup = widgets_(id)) (void)popup->close_popup();
}

void LoginViewModel::eventAllDayEdited(bool value) {
    if (value != eventAllDay.get()) {
        closePicker("event-date-picker");
        closePicker("event-time-picker");
        const auto start = eventStart.get();
        const auto end = eventEnd.get();
        try {
            const auto zone = iiCalendarIntegration::TimeZone(eventDraftZone.empty() ? zoneName.get() : eventDraftZone);
            if (value) {
                const auto from = calendarParseTime(start, zone);
                const auto to = calendarParseTime(end, zone);
                const auto lastMoment = to > from ? to - iiCalendarIntegration::Duration(0, 1) : from;
                eventStartEdited(zone.at(from).local.date.toString());
                eventEndEdited(zone.at(lastMoment).local.date.toString());
            } else if (!start.empty() && !end.empty()) {
                const auto from = iiCalendarIntegration::Date::parse(start), last = iiCalendarIntegration::Date::parse(end);
                eventStartEdited(from.toString() + " 09:00");
                eventEndEdited(last.toString() + " 10:00");
            }
        } catch (const std::exception&) {
            // Preserve unfinished input so users can correct it in either mode.
        }
    }
    eventAllDay.set(value);
    eventQuickPreview.set({});
    eventStartLabel.set("Starts");
    eventEndLabel.set("Ends");
}

void LoginViewModel::clearQuickValidationMessage() {
    if (modalMessage.get() == quickReviewNotice) { modalMessage.set(""); updateTaskNotice(); }
}

void LoginViewModel::eventTitleEdited(std::string value) {
    eventTitle.set(std::move(value)); eventQuickPreview.set({}); quickOwnsTitle_ = false;
    eventQuickTitleVisible.set(true);
    if (eventQuickNeedsReview.get()) {
        eventQuickNeedsReview.set(false);
        eventQuickMessage.set("Using the edited title and the date and time below.");
    }
    clearQuickValidationMessage();
}

void LoginViewModel::eventLocationEdited(std::string value) {
    eventLocation.set(std::move(value)); eventQuickPreview.set({}); quickOwnsLocation_ = false;
}

// Plain titles are useful on their own. Apparent but invalid schedules retain
// the displayed draft while blocking a write until the user resolves the input.
void LoginViewModel::eventQuickEdited(std::string value) {
    eventQuickInput.set(value);
    eventQuickPreview.set({});
    eventQuickMessage.set(""); eventQuickNeedsReview.set(false);
    clearQuickValidationMessage();
    if (!presentation || !eventModalOpen.get()) return;
    const auto first = value.find_first_not_of(" \t\r\n");
    if (first == std::string::npos) {
        if (quickOwnsTitle_) { eventTitle.set(""); eventQuickTitleVisible.set(false); }
        if (quickOwnsLocation_) eventLocation.set("");
        quickOwnsTitle_ = false; quickOwnsLocation_ = false;
        return;
    }
    const auto zone = eventDraftZone.empty() ? zoneName.get() : eventDraftZone;
    const auto parsed = parseQuickAdd(value, presentation->anchor(), zone);
    if (!parsed) {
        if (quickOwnsLocation_) eventLocation.set("");
        quickOwnsLocation_ = false;
        if (quickAddHasScheduleHint(value)) {
            eventQuickNeedsReview.set(true);
            eventQuickMessage.set("Can't read the weekday or time range. Example: Review Fri 2–3pm.");
        } else {
            eventTitle.set(value.substr(first, value.find_last_not_of(" \t\r\n") - first + 1));
            quickOwnsTitle_ = true;
            eventQuickTitleVisible.set(false);
            eventQuickMessage.set("No date/time recognized · The date and time below will be used.");
        }
        return;
    }
    eventAllDayEdited(false);
    eventTitle.set(parsed->title); quickOwnsTitle_ = true; eventQuickTitleVisible.set(true);
    eventStartEdited(parsed->start); eventEndEdited(parsed->end);
    const auto date = iiCalendarIntegration::Date::parse(parsed->start.substr(0, 10));
    const auto title = calendarDateLabel(date, true);
    const auto time = parsed->start.substr(11) + "–" + parsed->end.substr(11);
    if (!parsed->location.empty()) { eventLocation.set(parsed->location); quickOwnsLocation_ = true; }
    else if (quickOwnsLocation_) { eventLocation.set(""); quickOwnsLocation_ = false; }
    eventQuickPreview.set({title, time, parsed->location});
}

void LoginViewModel::useQuickTextAsTitle() {
    if (!eventQuickNeedsReview.get() || eventSaving.get()) return;
    const auto value = eventQuickInput.get();
    const auto first = value.find_first_not_of(" \t\r\n");
    if (first == std::string::npos) return;
    eventTitle.set(value.substr(first, value.find_last_not_of(" \t\r\n") - first + 1));
    quickOwnsTitle_ = true; eventQuickNeedsReview.set(false); eventQuickTitleVisible.set(false);
    eventQuickMessage.set("Using this text as the title · Check the date and time below.");
    clearQuickValidationMessage();
}

void LoginViewModel::toggleEventDetails() {
    if (!eventSaving.get()) eventDetailsOpen.set(!eventDetailsOpen.get());
}

// Display the account that owns a calendar rather than the workspace identity.
std::string LoginViewModel::calendarAccountLabel(const std::string& accountId) const {
    if (accountId.empty()) return serverAccountsOnly_ ? "Daymark" : "On this device";
    const auto found = connectedSessions_.find(accountId);
    if (found == connectedSessions_.end()) return "Account unavailable";
    const auto& account = found->second.account;
    std::string name = found->second.systemGoogle || account.providerId == "google" ? "Google" :
        account.providerId == "microsoft" ? "Outlook" :
        account.providerId == "icloud" ? "iCloud" :
        account.providerId == "apple" ? "Device" : account.providerId;
    const auto& identity = account.email.empty() ? account.displayName : account.email;
    if (!identity.empty() && identity != name) name += " · " + identity;
    return name;
}

// Duplicate account/calendar names retain the selected calendar identifier so
// a successful write can still be attributed to one concrete destination.
std::string LoginViewModel::calendarDestinationLabel(const LocalCalendar& calendar) const {
    const auto account = calendarAccountLabel(calendar.accountId);
    auto label = account + " · " + calendar.name;
    for (const auto& other : calendars.get()) {
        if (other.id != calendar.id && other.name == calendar.name && calendarAccountLabel(other.accountId) == account) {
            label += " · " + calendar.id;
            break;
        }
    }
    return label;
}

// Publish choices with their selected identifier in one LVUI update.
void LoginViewModel::refreshCalendarChoices() {
    const auto list = calendars.get();
    lvui::ListItemSelectorConfiguration choices;
    choices.placeholder = "Select calendar";
    // LVUI requires a nonnegative selected index; a disabled first row makes
    // an unresolved destination visible without selecting another account.
    const bool useName = list.size() >= selectorLimit;
    if (!useName) {
        choices.options.push_back({"Select calendar", false});
        std::map<std::string, std::size_t, std::less<>> counts;
        std::vector<std::string> labels;
        labels.reserve(list.size());
        for (const auto& calendar : list) {
            auto& label = labels.emplace_back(calendar.name + " · " + calendarAccountLabel(calendar.accountId));
            ++counts[label];
        }
        for (std::size_t index = 0; index < list.size(); ++index) {
            const auto& calendar = list[index];
            if (calendar.id == eventCalendarId_) choices.selected_index = static_cast<int>(index + 1);
            auto& label = labels[index];
            // Identical labels remain distinguishable even when an account has
            // no unique display name or exposes duplicate calendar titles.
            if (counts.at(label) > 1) label += " · " + calendar.id;
            if (freeTimeDraft_ && !eventTask.get() && calendar.readOnly) label += " · Read-only";
            choices.options.push_back({std::move(label), !freeTimeDraft_ || eventTask.get() || !calendar.readOnly});
        }
    }
    useCalendarNameField.set(useName);
    calendarChoices.set(std::move(choices));
}

void LoginViewModel::eventCalendarEdited(std::string value) {
    eventCalendar.set(std::move(value));
    eventCalendarId_.clear();
    const auto list = calendars.get();
    for (const auto& calendar : list) if (calendar.name == eventCalendar.get()) {
        if (!eventCalendarId_.empty()) { eventCalendarId_.clear(); break; }
        eventCalendarId_ = calendar.id;
    }
    refreshCalendarChoices();
    updateTaskNotice();
}

void LoginViewModel::selectDraftCalendar(const LocalCalendar& calendar) {
    eventCalendarId_ = calendar.id;
    eventCalendar.set(calendar.name);
    refreshCalendarChoices();
    updateTaskNotice();
}

void LoginViewModel::eventCalendarChosen(int index) {
    const auto list = calendars.get();
    if (index > 0 && static_cast<std::size_t>(index) <= list.size() &&
        (!freeTimeDraft_ || eventTask.get() || !list[static_cast<std::size_t>(index - 1)].readOnly))
        selectDraftCalendar(list[static_cast<std::size_t>(index - 1)]);
}

// Preserve arbitrary minute leads authored through the Calendar API.
void LoginViewModel::refreshAlertChoices(int minutes) {
    alertMinutes_ = minutes;
    lvui::ListItemSelectorConfiguration choices;
    for (const auto value : alertMinutes) {
        if (value == minutes) choices.selected_index = static_cast<int>(choices.options.size());
        choices.options.push_back({alertLabel(value)});
    }
    if (std::ranges::find(alertMinutes, minutes) == alertMinutes.end()) {
        choices.selected_index = static_cast<int>(choices.options.size());
        choices.options.push_back({alertLabel(minutes)});
    }
    alertChoices.set(std::move(choices));
}

void LoginViewModel::eventAlertChosen(int index) {
    if (index >= 0 && static_cast<std::size_t>(index) < alertMinutes.size()) {
        if (alertMinutes[static_cast<std::size_t>(index)] != alertMinutes_) alertEdited_ = true;
        refreshAlertChoices(alertMinutes[static_cast<std::size_t>(index)]);
    }
}

void LoginViewModel::eventRepeatChosen(int index) {
    if (index >= 0 && static_cast<std::size_t>(index) < repeats.size()) {
        if (index != repeatIndex.get()) {
            eventRepeatInterval.set("1"); eventRepeatCount.set(""); eventRepeatHint.set("");
            intervalEdited_ = false; countEdited_ = false;
        }
        repeatIndex.set(index);
    }
}

// Choose user-facing create/edit labels from the draft's current type.
void LoginViewModel::updateEventDialogLabels() {
    const bool editing = !eventEditingId.get().empty();
    if (eventTask.get()) {
        eventModalTitle.set(editing ? "Edit task" : "New Task");
        eventModalAction.set(editing ? "Save task" : "Add task");
    } else {
        eventModalTitle.set(editing ? "Edit event" : "New event");
        eventModalAction.set(editing ? "Save event" : "Add event");
    }
}

void LoginViewModel::eventTaskMode() {
    eventTask.set(true);
    eventIsEvent.set(false);
    updateEventDialogLabels();
    if (freeTimeDraft_) refreshCalendarChoices();
    updateTaskNotice();
}

void LoginViewModel::eventEventMode() {
    eventTask.set(false);
    eventIsEvent.set(true);
    updateEventDialogLabels();
    if (freeTimeDraft_) refreshCalendarChoices();
    updateTaskNotice();
}

void LoginViewModel::updateTaskNotice() {
    const auto list = calendars.get();
    const auto calendar = std::ranges::find_if(list, [&](const auto& item) { return item.id == eventCalendarId_; });
    const auto connection = calendar == list.end() ? connectedSessions_.end() : connectedSessions_.find(calendar->accountId);
    const bool externalTask = eventTask.get() && connection != connectedSessions_.end();
    const bool googleTask = externalTask && connection->second.account.providerId == "google";
    eventPersonalEnabled.set(calendar != list.end() && calendar->accountId.empty());
    eventAvailabilityEnabled.set(!externalTask);
    if (externalTask) modalMessage.set(std::string(googleTask ? googleTaskNotice : externalTaskNotice));
    else if (modalMessage.get() == googleTaskNotice || modalMessage.get() == externalTaskNotice) modalMessage.set("");
}

// Both toolbar actions capture the selected day and draft time zone only after
// confirming that no other modal or existing draft can be displaced.
void LoginViewModel::openNewEntry(bool task) {
    if (!localActive.get() || !workspace || !presentation || calendarModalOpen.get() || eventModalOpen.get() || moveConfirmOpen.get() || deleteConfirmOpen.get() || connectedTaskDialogOpen.get() || connectedTaskSaving.get()) return;
    const auto list = calendars.get();
    if (list.empty()) {
        // A new item never creates a destination as a side effect. The owner
        // can explicitly create a local calendar or connect an account.
        const auto message = "Add a calendar in Preferences or connect an account first.";
        dragFeedback.set("");
        workspaceMessage.set(message);
        if (findingFreeTime.get()) freeTimeMessage.set(message);
        return;
    }
    dragFeedback.set("");
    dismissSaveReceipt();
    eventDetailsOpen.set(false);
    auto defaults = effectiveCreationPreferences();
    const auto setState = workspace->calendarSets();
    const auto set = std::ranges::find_if(setState.sets, [&](const auto& item) { return item.id == setState.activeId; });
    const CalendarSet* activeSet = !setState.activeId.empty() && set != setState.sets.end() ? &*set : nullptr;
    if (task && activeSet && defaults.defaultTaskListId.empty() && !activeSet->taskLists.empty()) {
        const auto& first = activeSet->taskLists.front();
        defaults.defaultTaskAccountId = first.accountId; defaults.defaultTaskListId = first.listId; defaults.defaultTaskListName = first.name;
    }
    draftCreationPreferences_ = defaults;
    const auto configured = defaults.defaultCalendarId;
    bool defaultUnavailable = false;
    if (task && activeSet && defaults.defaultTaskListId.empty()) {
        eventCalendarId_.clear(); eventCalendar.set(""); refreshCalendarChoices(); defaultUnavailable = true;
    } else if (task && !defaults.defaultTaskListId.empty()) {
        const auto target = std::ranges::find_if(list, [&](const auto& item) {
            return defaults.defaultTaskAccountId.empty()
                ? item.accountId.empty() && item.id == defaults.defaultTaskListId && !item.readOnly
                : item.accountId == defaults.defaultTaskAccountId;
        });
        if (target != list.end()) selectDraftCalendar(*target);
        else { eventCalendarId_.clear(); eventCalendar.set(""); refreshCalendarChoices(); defaultUnavailable = true; }
    } else if (!task && !configured.empty()) {
        const auto target = std::ranges::find_if(list, [&](const auto& item) {
            return item.id == configured && !item.readOnly;
        });
        if (target != list.end()) selectDraftCalendar(*target);
        else {
            eventCalendarId_.clear(); eventCalendar.set(""); refreshCalendarChoices();
            defaultUnavailable = true;
        }
    } else if (!task) {
        const auto allowed = [&](const auto& item) { return !item.readOnly && (!activeSet || std::ranges::find(activeSet->calendarIds, item.id) != activeSet->calendarIds.end()); };
        const auto current = std::ranges::find_if(list, [&](const auto& item) { return item.id == eventCalendarId_ && allowed(item); });
        if (current != list.end()) selectDraftCalendar(*current);
        else {
            const auto writable = std::ranges::find_if(list, allowed);
            if (writable != list.end()) selectDraftCalendar(*writable);
            else { eventCalendarId_.clear(); eventCalendar.set(""); refreshCalendarChoices(); defaultUnavailable = true; }
        }
    } else if (eventCalendarId_.empty() && eventCalendar.get().empty()) selectDraftCalendar(list.front());
    else if (std::ranges::none_of(list, [&](const auto& item) { return item.id == eventCalendarId_; })) {
        eventCalendarId_.clear();
        refreshCalendarChoices();
    } else refreshCalendarChoices();
    eventEditingId.set(""); eventExternalEditing.set(false); eventOccurrenceEditing.set(false); eventEditingOccurrence_.clear();
    eventEditingSnapshot_.reset(); eventEditingWorkspace_.reset(); eventEditingSession_.reset();
    if (task) eventTaskMode(); else eventEventMode();
    eventDraftZone = zoneName.get();
    eventZoneLabel.set(zoneLabel.get());
    const auto date = presentation->anchor().toString();
    eventStartEdited(date + " 09:00");
    const auto endMinutes = 9 * 60 + (task ? 60 : creationPreferences.get().eventDurationMinutes);
    eventEndEdited(date + " " + calendarTimeLabel(iiCalendarIntegration::Time(static_cast<unsigned>(endMinutes / 60), static_cast<unsigned>(endMinutes % 60))));
    modalMessage.set(defaultUnavailable ? (task ? "The default task list is unavailable. Choose another destination." :
                                          "The default calendar is unavailable or read-only. Choose another calendar.") : "");
    eventModalOpen.set(true);
    updateTaskNotice();
}

void LoginViewModel::openEventModal() { openNewEntry(false); }
void LoginViewModel::openTaskModal() { openNewEntry(true); }

// Discard modal state as a unit while retaining the last chosen calendar.
void LoginViewModel::cancelEvent() {
    if (eventSaving.get()) return;
    ++externalCreationGeneration_;
    pendingExternalCreation_.reset(); availableTaskLists_.clear(); selectedTaskListId_.clear();
    freeTimeDraft_ = false; freeTimeDraftRange_.reset();
    taskListModalOpen.set(false); taskListMessage.set("");
    eventModalOpen.set(false);
    eventAllDayEdited(false);
    eventEditingId.set(""); eventExternalEditing.set(false); eventOccurrenceEditing.set(false); eventEditingOccurrence_.clear();
    eventEditingSnapshot_.reset(); eventEditingWorkspace_.reset(); eventEditingSession_.reset();
    eventEventMode();
    eventBusyEdited(true);
    refreshAlertChoices(-1);
    draftCreationPreferences_ = {};
    repeatIndex.set(0);
    eventTitle.set("");
    eventStartEdited("");
    eventEndEdited("");
    eventLocation.set("");
    eventNotes.set("");
    eventPriority.set("0"); eventProgress.set("0"); eventDeadline.set(""); eventTags.set(""); eventReferenceURL.set("");
    eventRepeatInterval.set("1"); eventRepeatCount.set(""); eventRepeatHint.set(""); eventAlertHint.set(""); eventProgressEditable.set(true);
    priorityEdited_ = progressEdited_ = deadlineEdited_ = tagsEdited_ = urlEdited_ = intervalEdited_ = countEdited_ = false;
    alertEdited_ = false;
    eventQuickInput.set("");
    eventQuickMessage.set(""); eventQuickNeedsReview.set(false); eventQuickTitleVisible.set(false); eventDetailsOpen.set(false);
    quickOwnsTitle_ = false; quickOwnsLocation_ = false;
    eventDraftZone.clear();
    eventZoneLabel.set("");
    eventModalTitle.set("New event");
    eventModalAction.set("Add event");
    modalMessage.set("");
}

// Retire all state derived from a signed-out or replaced local session.
void LoginViewModel::clearWorkspace() {
    activeConnectedTaskAccount_.clear(); connectedTaskSaving.set(false); cancelConnectedTask();
    nextNotificationPlan_.reset();
    if (notificationRequest_) publishNotificationPlan({});
    clearLocationMap();
    dismissSaveReceipt();
    timelineDrag_.reset(); dragPreview.set({}); cancelTimelineMove(); dragFeedback.set("");
    findingFreeTime.set(false); currentFreeSlots_.clear(); freeTimeColumns.set({}); freeTimeMessage.set(""); freeTimeDraft_ = false; freeTimeDraftRange_.reset();
    ++externalCreationGeneration_;
    eventSaving.set(false); pendingExternalCreation_.reset(); pendingExternalUpdate_.reset(); taskListModalOpen.set(false);
    cancelCalendar();
    cancelEvent();
    cancelDeleteSelected();
    taskCheckboxReset_.reset(); taskCheckboxGeneration_ = 0;
    (void)scrollRequest_.cancel();
    timelinePositioned_ = false;
    workspace.reset();
    presentation.reset();
    indicatorEvents_.clear();
    if(indicatorTime_) updateIndicator(*indicatorTime_);
    creationPreferences.set({});
    calendarSets.set({});
    calendars.set({});
    events.set({});
    calendarRows.set({});
    sidebarRows.set({});
    accountPickerOpen.set(false);
    accountConnectionRequested.set(false);
    monthWeeks.set({});
    monthDays.set({});
    mainMonthWeeks.set({});
    mainMonthDays.set({});
    yearMonths.set({});
    yearRows.set({});
    timeline.set({});
    timelineLanes.set({});
    agenda.set({});
    agendaGroups.set({});
    tasksToday.set({});
    connectedTasks.set({}); taskGroups.set({}); externalTasks_.clear(); hasTasksToday.set(false); hasConnectedTasks.set(false);
    hasTasks.set(false);
    hasSelectedEvent.set(false);
    selectedHidden.set(false); selectedHideAction.set("Hide item");
    selectedCanBadge.set(false); selectedBadgeVisible.set(false); selectedBadge.set(""); cancelSelectedBadge();
    selectedEventId.set("");
    selectedTitle.set("");
    inspector.set({});
    hasSelectedEventCopies.set(false); selectedEventCopies.set({});
    hasSelectedFavoriteTimes.set(false); selectedFavoriteTimes.set({}); favoriteAllDayNote.set(false);
    showAdditionalTimeZone.set(false); additionalTimeZoneWidth.set(0); additionalTimeZoneHours.set({});
    additionalTimeZoneHeading.set(""); additionalTimeZoneDate.set("");
    showNow.set(false);
    reminders_.clear();
    previousTick_.reset();
    eventCalendarEdited("");
    workspaceMessage.set(serverAccountsOnly_ ? "Daymark calendars" : "Local workspace");
}

void LoginViewModel::editSelectedEvent() {
    if (!workspace || eventSaving.get()) return;
    if (calendarModalOpen.get() || eventModalOpen.get() || deviceSourcePickerOpen.get() || moveConfirmOpen.get() || deleteConfirmOpen.get()) return;
    const auto selected = workspace->event(selectedEventId.get());
    if (!selected) return;
    const auto list = workspace->calendars();
    const auto calendar = std::find_if(list.begin(), list.end(), [&](const auto& item) { return item.id == selected->calendarId; });
    if (calendar == list.end()) return;
    if (calendar->readOnly) { status.set("This calendar is read-only."); return; }
    const bool external = workspace->externalCalendar(calendar->id);
    if (external && selected->kind != iiCalendarIntegration::EventKind::Event) { status.set("This item cannot be edited."); return; }
    if (external) {
        const auto connection = connectedSessions_.find(calendar->accountId);
        if (connection == connectedSessions_.end() || !connection->second.session || !connection->second.session->isOpen()) {
            status.set("The connected calendar is unavailable."); return;
        }
        eventEditingSession_ = connection->second.session;
    } else eventEditingSession_.reset();
    eventEditingSnapshot_ = *selected; eventEditingWorkspace_ = workspace;
    dragFeedback.set("");
    dismissSaveReceipt(); eventDetailsOpen.set(false);
    eventExternalEditing.set(external);
    const bool localOccurrence = !external && selected->kind == iiCalendarIntegration::EventKind::Event && selected->recurrence != iiCalendarIntegration::RecurrenceRule{} && !selectedOccurrenceStart_.empty();
    eventOccurrenceEditing.set(external || localOccurrence);
    eventEditingOccurrence_ = localOccurrence ? selectedOccurrenceStart_ : "";
    eventEditingId.set(selected->id); selectDraftCalendar(*calendar); eventTitle.set(selected->title);
    eventLocation.set(selected->location.name); eventNotes.set(selected->description);
    eventPriority.set(std::to_string(selected->priority)); eventProgress.set(std::to_string(selected->percentComplete));
    std::string tags;
    for (const auto& tag : selected->tags) { if (!tags.empty()) tags += ", "; tags += tag; }
    eventTags.set(std::move(tags)); eventReferenceURL.set(selected->url);
    eventRepeatInterval.set(std::to_string(selected->recurrence.interval));
    eventRepeatCount.set(selected->recurrence.count ? std::to_string(*selected->recurrence.count) : "");
    eventRepeatHint.set(selected->recurrence.until ? "This series has an end date; entering a count replaces it." : "");
    eventProgressEditable.set(selected->status != iiCalendarIntegration::EventStatus::Completed);
    priorityEdited_ = progressEdited_ = deadlineEdited_ = tagsEdited_ = urlEdited_ = intervalEdited_ = countEdited_ = false;
    eventBusyEdited(selected->busy);
    refreshAlertChoices(selected->alarms.empty() ? -1 : static_cast<int>(selected->alarms.front().beforeStart.seconds() / 60));
    alertEdited_ = false;
    eventAlertHint.set(selected->alarms.size() > 1 ? "Choosing a different alert replaces all existing alerts." : "");
    repeatIndex.set(static_cast<int>(selected->recurrence.frequency));
    eventDraftZone = selected->zone();
    const auto zone = iiCalendarIntegration::TimeZone(eventDraftZone);
    eventDeadline.set(selected->due ? editableTime(*selected->due, zone) : "");
    const auto range = selected->range();
    if (range) eventZoneLabel.set(zone.id() + " · " + calendarOffsetLabel(zone.at(range->start).utcOffsetSeconds));
    if (selected->kind == iiCalendarIntegration::EventKind::Task) eventTaskMode(); else eventEventMode();
    if (const auto* allDay = std::get_if<iiCalendarIntegration::AllDaySchedule>(&selected->schedule)) {
        eventAllDayEdited(true);
        const auto date = localOccurrence ? zone.at(iiCalendarIntegration::Instant::parse(eventEditingOccurrence_)).local.date : allDay->start;
        eventStartEdited(date.toString()); eventEndEdited(date.addDays(allDay->end.epochDay() - allDay->start.epochDay() - 1).toString());
    } else if (const auto* timed = std::get_if<iiCalendarIntegration::TimedSchedule>(&selected->schedule)) {
        eventAllDayEdited(false);
        const auto start = localOccurrence ? iiCalendarIntegration::Instant::parse(eventEditingOccurrence_) : timed->range.start;
        eventStartEdited(editableTime(start, zone));
        eventEndEdited(editableTime(start + (timed->range.end - timed->range.start), zone));
    } else {
        status.set("This event has no editable schedule.");
        cancelEvent();
        return;
    }
    const bool taskSeries = !external && selected->kind == iiCalendarIntegration::EventKind::Task &&
                            selected->recurrence != iiCalendarIntegration::RecurrenceRule{};
    modalMessage.set(eventOccurrenceEditing.get() ? "Changes apply to this event only. Title and time can be edited." :
                     taskSeries ? "Changes apply to the repeating task series; completed separate occurrences remain unchanged." : "");
    eventModalOpen.set(true);
}

void LoginViewModel::createEvent() {
    if (eventSaving.get() || taskListModalOpen.get()) return;
    if (eventQuickNeedsReview.get()) {
        modalMessage.set(std::string(quickReviewNotice)); return;
    }
    if (!localActive.get() || !workspace) { status.set("Continue locally first."); return; }
    const auto list = workspace->calendars();
    const auto calendar = std::find_if(list.begin(), list.end(), [&](const auto& item) { return item.id == eventCalendarId_; });
    if (calendar == list.end()) { modalMessage.set("Select an available calendar; duplicate names require a unique choice."); status.set(modalMessage.get()); return; }
    const auto editing = eventEditingId.get();
    if (!editing.empty()) {
        const auto original = workspace->event(editing);
        bool current = eventEditingWorkspace_.lock() == workspace && eventEditingSnapshot_ && original && *original == *eventEditingSnapshot_;
        if (current && eventExternalEditing.get()) {
            const auto connection = connectedSessions_.find(calendar->accountId);
            const auto session = eventEditingSession_.lock();
            current = session && session->isOpen() && connection != connectedSessions_.end() && connection->second.session == session;
        }
        if (!current) {
            modalMessage.set("This event changed since editing began. Close and reopen it before saving.");
            status.set(modalMessage.get()); return;
        }
    }
    CalendarEventDraft draft;
    draft.calendarId = calendar->id; draft.title = eventTitle.get(); draft.start = eventStart.get(); draft.end = eventEnd.get();
    draft.zone = eventDraftZone.empty() ? zoneName.get() : eventDraftZone;
    draft.location = eventLocation.get(); draft.notes = eventNotes.get();
    draft.allDay = eventAllDay.get(); draft.task = eventTask.get(); draft.busy = eventBusy.get();
    if (draft.allDay) {
        try {
            const auto start = iiCalendarIntegration::Date::parse(draft.start);
            const auto last = iiCalendarIntegration::Date::parse(draft.end);
            if (last.epochDay() < start.epochDay()) throw std::invalid_argument("end precedes start");
            // The editor shows the last included date; the storage and provider
            // APIs use the conventional exclusive end date.
            draft.end = last.addDays(1).toString();
        } catch (const std::exception&) {
            modalMessage.set("Choose an ending date on or after the start date."); status.set(modalMessage.get()); return;
        }
    }
    if (freeTimeDraft_ && freeTimeDraftRange_ && !draft.allDay && !draft.task) {
        try {
            const iiCalendarIntegration::TimeZone zone(draft.zone);
            const iiCalendarIntegration::TimeRange requested{calendarParseTime(draft.start, zone), calendarParseTime(draft.end, zone)};
            if (requested == *freeTimeDraftRange_ &&
                (requested.start < iiCalendarIntegration::Clock::sample().wallTime ||
                 std::ranges::none_of(currentFreeSlots_, [&](const auto& slot) { return slot.range == requested; }))) {
                modalMessage.set("Calendar availability changed. Close this draft and retry the search."); status.set(modalMessage.get()); return;
            }
        } catch (const std::exception&) { /* Normal draft validation reports malformed times. */ }
    }
    const std::string itemName = draft.task ? "Task" : "Event";
    const auto destination = calendarDestinationLabel(*calendar);
    if (alertEdited_) draft.alertMinutes = alertMinutes_;
    draft.repeat = repeats.at(static_cast<std::size_t>(repeatIndex.get()));
    const bool personalDirty = priorityEdited_ || progressEdited_ || deadlineEdited_ || tagsEdited_ || urlEdited_ || intervalEdited_ || countEdited_;
    if (workspace->externalCalendar(calendar->id) && personalDirty) {
        modalMessage.set(serverAccountsOnly_ ? "Personal details can only be saved in a Daymark calendar. Choose a Daymark destination or clear the draft." :
                         "Personal details can only be saved in a local calendar. Return to a local destination or clear the draft.");
        status.set(modalMessage.get()); return;
    }
    if (!workspace->externalCalendar(calendar->id) && !eventOccurrenceEditing.get()) {
        try {
            if (priorityEdited_) draft.priority = personalNumber(eventPriority.get(), 0, 9, "Priority must be a number from 0 to 9.");
            if (progressEdited_) {
                if (!draft.task) throw std::invalid_argument("Progress is available for tasks only.");
                draft.progress = personalNumber(eventProgress.get(), 0, 99, "Progress must be a number from 0 to 99.");
            }
            if (deadlineEdited_) {
                if (!draft.task) throw std::invalid_argument("A deadline is available for tasks only.");
                draft.deadline = eventDeadline.get();
            }
            if (tagsEdited_) draft.tags = splitTags(eventTags.get());
            if (urlEdited_) draft.url = eventReferenceURL.get();
            if (intervalEdited_) draft.repeatInterval = personalNumber(eventRepeatInterval.get(), 1, 100000, "Repeat interval must be 1 to 100000.");
            if (countEdited_) draft.repeatCount = eventRepeatCount.get().empty() ? 0 : personalNumber(eventRepeatCount.get(), 1, 100000, "Repeat count must be 1 to 100000 or blank.");
        } catch (const std::exception& error) { modalMessage.set(error.what()); status.set(modalMessage.get()); return; }
    }
    if (workspace->externalCalendar(calendar->id)) {
        if (!editing.empty()) {
            const auto original = workspace->event(editing);
            if (!original || original->calendarId != calendar->id || calendar->readOnly) {
                modalMessage.set("This calendar is read-only or the event is unavailable."); status.set(modalMessage.get()); return;
            }
            try {
                CalendarEventDraft fields;
                fields.calendarId = draft.calendarId; fields.title = draft.title; fields.start = draft.start; fields.end = draft.end;
                fields.zone = draft.zone; fields.allDay = draft.allDay;
                const auto validated = workspace->prepareExternal(fields);
                if (validated.schedule.index() != original->schedule.index()) throw std::invalid_argument("Changing all-day type is not supported");
                requestExternalUpdate(*calendar, editing, {validated.title, validated.schedule}, *eventEditingSnapshot_, true);
            } catch (const std::exception& error) { modalMessage.set(std::string("Could not save. ") + error.what()); status.set(modalMessage.get()); }
            return;
        }
        if (calendar->readOnly && !draft.task) { modalMessage.set("This calendar is read-only; writing is not supported."); status.set(modalMessage.get()); return; }
        requestExternalCreation(*calendar, draft);
        return;
    }
    iiCalendarIntegration::Event saved;
    try {
        if (editing.empty()) saved = workspace->createEvent(draft);
        else if (!eventEditingOccurrence_.empty()) saved = workspace->updateLocalOccurrence(editing, iiCalendarIntegration::Instant::parse(eventEditingOccurrence_), draft, eventEditingSnapshot_->revision);
        else saved = workspace->updateEvent(editing, draft, eventEditingSnapshot_->revision);
    }
    catch (const std::exception& error) {
        modalMessage.set(std::string("Could not save. ") + error.what()); status.set(modalMessage.get()); return;
    }
    const auto range = saved.range();
    if (!range) {
        publishSaveReceipt(itemName + " saved · " + destination + " · Schedule unavailable.");
        status.set(itemName + " saved, but its schedule could not be displayed."); return;
    }
    auto rows = events.get();
    CalendarEventRow row{saved.id, calendar->name, saved.title, range->start.toString(), range->end.toString()};
    const auto old = std::find_if(rows.begin(), rows.end(), [&](const auto& item) { return item.id == saved.id; });
    if (old == rows.end()) rows.push_back(std::move(row)); else *old = std::move(row);
    events.set(std::move(rows));
    if (presentation) presentation->selectEvent(saved.id);
    selectDraftCalendar(*calendar);
    cancelEvent();
    publishSaveReceipt(itemName + " saved · " + destination);
    try {
        if (editing.empty() && creationPreferences.get().goTodayAfterAdding) goToday();
        else refreshCalendar();
        status.set(itemName + (serverAccountsOnly_ ? (editing.empty() ? " created in Daymark." : " updated in Daymark.") :
                                                   (editing.empty() ? " created for this local session." : " updated for this local session.")));
    }
    catch (const std::exception&) { status.set(itemName + " saved, but the calendar view could not be refreshed."); }
}

// Preserve the current snapshot until the provider confirms this exact write.
void LoginViewModel::requestExternalUpdate(const LocalCalendar& calendar, const std::string& eventId,
                                           iiCalendarIntegration::EventOccurrenceUpdate change,
                                           const iiCalendarIntegration::Event& expected, bool modal) {
    const auto connection = connectedSessions_.find(calendar.accountId);
    if (eventSaving.get() || calendar.readOnly || connection == connectedSessions_.end() || !externalUpdateRequest_) {
        const std::string message = calendar.readOnly ? "This calendar is read-only." : "The connected calendar cannot be edited now.";
        if (modal) modalMessage.set(message); else { workspaceMessage.set(message); dragFeedback.set(message); }
        status.set(message); return;
    }
    PendingExternalUpdate pending{{connection->second.session, calendar.accountId, calendar.id, eventId, std::move(change), expected},
                                  workspace, ++externalCreationGeneration_, modal, calendarDestinationLabel(calendar)};
    if (findingFreeTime.get() && connection->second.refreshRequest) connection->second.availabilityRefreshFailed = true;
    connection->second.refreshRequest = 0;
    pendingExternalUpdate_ = pending; eventSaving.set(true);
    if (findingFreeTime.get()) refreshCalendar();
    if (modal) modalMessage.set("Saving this event.");
    else reportTimelineMove("Saving event move.");
    const auto lifetime = std::weak_ptr(authorizationLifetime);
    try {
        externalUpdateRequest_(pending.request, [this, lifetime, pending](auto error, auto saved, auto objects) mutable {
            if (lifetime.expired() || !pendingExternalUpdate_ || pendingExternalUpdate_->generation != pending.generation ||
                workspace != pending.workspace) return;
            const auto current = connectedSessions_.find(pending.request.accountId);
            if (current == connectedSessions_.end() || current->second.session != pending.request.session || !pending.request.session->isOpen()) return;
            pendingExternalUpdate_.reset(); eventSaving.set(false);
            if (error) {
                current->second.availabilityRefreshFailed = true;
                auto message = *error == iiCalendarIntegration::ExternalCalendarErrorCode::Conflict
                    ? std::string("This event changed elsewhere. Refresh the calendar before retrying.")
                    : *error == iiCalendarIntegration::ExternalCalendarErrorCode::Unsupported
                        ? std::string("The provider cannot safely save this event. Refresh the account or edit it in the provider.")
                    : (*error == iiCalendarIntegration::ExternalCalendarErrorCode::Transport ||
                       *error == iiCalendarIntegration::ExternalCalendarErrorCode::InvalidResponse ||
                       *error == iiCalendarIntegration::ExternalCalendarErrorCode::StaleSession)
                        ? std::string("The provider did not confirm the update. Check the account before retrying; the event may have changed.")
                        : externalCreationError(*error, true);
                if (pending.modal) modalMessage.set(message); else { workspaceMessage.set(message); dragFeedback.set(message); }
                status.set(message); if (findingFreeTime.get()) refreshCalendar(); return;
            }
            const bool visible = std::ranges::any_of(objects, [&](const auto& object) {
                return std::ranges::any_of(object.events, [&](const auto& item) { return item.id == saved.id; });
            });
            try {
                publishExternal(pending.request.session, pending.request.accountId, std::move(objects));
                if (presentation && visible) { presentation->selectEvent(saved.id); refreshCalendar(); }
                if (pending.modal) {
                    cancelEvent(); publishSaveReceipt("Event saved · " + pending.destinationLabel);
                }
                const std::string message = visible ? "Event updated in the connected account." : "Event updated outside the loaded calendar period.";
                if (!pending.modal) { workspaceMessage.set(message); dragFeedback.set(message); }
                status.set(message);
            } catch (...) {
                current->second.availabilityRefreshFailed = true;
                const std::string message = "Event saved, but the calendar view could not be refreshed.";
                if (pending.modal) modalMessage.set(message); else { workspaceMessage.set(message); dragFeedback.set(message); }
                status.set(message); if (findingFreeTime.get()) refreshCalendar();
            }
        });
    } catch (...) {
        pendingExternalUpdate_.reset(); eventSaving.set(false);
        if (auto current = connectedSessions_.find(calendar.accountId); current != connectedSessions_.end()) current->second.availabilityRefreshFailed = true;
        const std::string message = "Could not start the provider request.";
        if (modal) modalMessage.set(message); else { workspaceMessage.set(message); dragFeedback.set(message); }
        status.set(message); if (findingFreeTime.get()) refreshCalendar();
    }
}

// Disconnect and replacement make any late completion ineligible for publication.
void LoginViewModel::cancelExternalUpdate(const std::string& accountId) {
    if (!pendingExternalUpdate_ || pendingExternalUpdate_->request.accountId != accountId) return;
    const bool modal = pendingExternalUpdate_->modal;
    ++externalCreationGeneration_; pendingExternalUpdate_.reset(); eventSaving.set(false);
    const std::string message = "The account changed during the request. Check the provider before retrying.";
    if (modal) modalMessage.set(message); else { workspaceMessage.set(message); dragFeedback.set(message); }
    status.set(message);
}

bool LoginViewModel::externalCreationCurrent(const PendingExternalCreation& pending) const {
    const auto connection = connectedSessions_.find(pending.request.accountId);
    return pendingExternalCreation_ && pending.generation == externalCreationGeneration_ &&
        pendingExternalCreation_->generation == pending.generation && workspace == pending.workspace && eventModalOpen.get() &&
        connection != connectedSessions_.end() && connection->second.session == pending.request.session && pending.request.session->isOpen();
}

// Preference lookups use the same worker and permission path as task creation.
// A replaced workspace or account makes the result stale before publication.
void LoginViewModel::requestPreferenceTaskLists(std::string accountId, ExternalTaskListsCompletion completion) {
    if (!completion) return;
    const auto connection = connectedSessions_.find(accountId);
    if (!workspace || connection == connectedSessions_.end() || connection->second.systemGoogle || !connection->second.session ||
        !connection->second.session->isOpen() || !externalTaskListsRequest_) {
        completion(iiCalendarIntegration::ExternalCalendarErrorCode::Unsupported, {}); return;
    }
    const auto expectedWorkspace = workspace;
    const auto session = connection->second.session;
    const auto provider = connection->second.account.providerId;
    const auto lifetime = std::weak_ptr(authorizationLifetime);
    const auto completed = std::make_shared<bool>(false);
    auto finish = [this, lifetime, expectedWorkspace, session, accountId, provider, completed, completion = std::move(completion)]
        (std::optional<iiCalendarIntegration::ExternalCalendarErrorCode> error,
         std::vector<iiCalendarIntegration::RemoteTaskList> lists) mutable {
            if (lifetime.expired() || std::exchange(*completed, true)) return;
            const auto current = connectedSessions_.find(accountId);
            if (workspace != expectedWorkspace || current == connectedSessions_.end() || current->second.session != session || !session->isOpen()) {
                completion(iiCalendarIntegration::ExternalCalendarErrorCode::StaleSession, {}); return;
            }
            if (!error && provider == "apple") current->second.nextRefresh.reset();
            completion(error, std::move(lists));
            if (!error && provider == "apple") refreshExternal(true, iiCalendarIntegration::Clock::sample().wallTime);
        };
    try { externalTaskListsRequest_(session, std::move(accountId), provider, finish); }
    catch (...) { finish(iiCalendarIntegration::ExternalCalendarErrorCode::Transport, std::vector<iiCalendarIntegration::RemoteTaskList>{}); }
}
void LoginViewModel::linkPreferenceReminderSource(std::string accountId, std::string sourceId,
                                                 ExternalTaskSourceCompletion completion, bool persist) {
    if (!completion) return;
    const auto found = connectedSessions_.find(accountId);
    if (!workspace || found == connectedSessions_.end() || found->second.systemGoogle || found->second.account.providerId != "apple" ||
        !found->second.session || !found->second.session->isOpen() || found->second.deviceSourceId.empty() ||
        !externalTaskSourceRequest_) {
        completion(iiCalendarIntegration::ExternalCalendarErrorCode::Unsupported); return;
    }
    const auto session = found->second.session;
    const auto expectedWorkspace = workspace;
    const auto calendarSource = found->second.deviceSourceId;
    const auto lifetime = std::weak_ptr(authorizationLifetime);
    auto completed = std::make_shared<bool>(false);
    auto finish = [this, lifetime, expectedWorkspace, session, accountId, sourceId, calendarSource, persist, completed,
                   completion = std::move(completion)](std::optional<iiCalendarIntegration::ExternalCalendarErrorCode> error) mutable {
        if (lifetime.expired() || std::exchange(*completed, true)) return;
        auto current = connectedSessions_.find(accountId);
        if (workspace != expectedWorkspace || current == connectedSessions_.end() || current->second.session != session ||
            current->second.deviceSourceId != calendarSource || !session->isOpen()) {
            completion(iiCalendarIntegration::ExternalCalendarErrorCode::StaleSession); return;
        }
        if (!error) {
            externalTasks_.erase(accountId);
            current->second.taskSourceRefreshPending = current->second.refreshRequest != 0;
            current->second.nextRefresh.reset();
            try { if (persist) workspace->setReminderSource(calendarSource, sourceId); }
            catch (...) { error = iiCalendarIntegration::ExternalCalendarErrorCode::Transport; }
            try { refreshCalendar(); refreshExternal(true, iiCalendarIntegration::Clock::sample().wallTime); }
            catch (...) { status.set("Reminders source linked, but the task view could not refresh."); }
        }
        completion(error);
    };
    try { externalTaskSourceRequest_(session, accountId, sourceId, finish); }
    catch (...) { finish(iiCalendarIntegration::ExternalCalendarErrorCode::Transport); }
}
bool LoginViewModel::hasLinkedReminderSource(const std::string& accountId) const {
    const auto found = connectedSessions_.find(accountId);
    return workspace && found != connectedSessions_.end() && !found->second.systemGoogle && found->second.account.providerId == "apple" &&
           !found->second.deviceSourceId.empty() && workspace->reminderSource(found->second.deviceSourceId).has_value();
}
bool LoginViewModel::taskAccountUsesReminders(const std::string& accountId) const {
    const auto connection = connectedSessions_.find(accountId);
    return connection != connectedSessions_.end() && !connection->second.systemGoogle && connection->second.account.providerId == "apple";
}

void LoginViewModel::requestExternalCreation(const LocalCalendar& calendar, const CalendarEventDraft& draft) {
    const auto connection = connectedSessions_.find(calendar.accountId);
    if (draft.task && connection != connectedSessions_.end() && connection->second.systemGoogle) {
        modalMessage.set("This connection supports calendar events, not Google Tasks."); status.set(modalMessage.get()); return;
    }
    if (connection == connectedSessions_.end() || !externalWriteRequest_ || (draft.task && !externalTaskListsRequest_)) {
        modalMessage.set("Creating items in connected accounts is not supported by this host."); status.set(modalMessage.get()); return;
    }
    iiCalendarIntegration::Event event;
    try { event = workspace->prepareExternal(draft); }
    catch (const std::exception& error) { modalMessage.set(std::string("Could not save. ") + error.what()); status.set(modalMessage.get()); return; }
    PendingExternalCreation pending{{connection->second.session, calendar.accountId, calendar.id, {}, std::move(event)},
        workspace, ++externalCreationGeneration_, calendarAccountLabel(calendar.accountId), calendarDestinationLabel(calendar), {}};
    pendingExternalCreation_ = pending;
    eventSaving.set(true);
    if (findingFreeTime.get()) refreshCalendar();
    if (!draft.task) { sendExternalCreation(std::move(pending)); return; }
    modalMessage.set("Finding the task list for this account.");
    const auto defaults = draftCreationPreferences_;
    const auto requestedList = defaults.defaultTaskAccountId == pending.request.accountId ? defaults.defaultTaskListId : std::string{};
    const auto lifetime = std::weak_ptr(authorizationLifetime);
    try {
        externalTaskListsRequest_(pending.request.session, pending.request.accountId, connection->second.account.providerId,
            [this, lifetime, pending, requestedList](auto error, auto lists) mutable {
                if (lifetime.expired() || !externalCreationCurrent(pending)) return;
                if (error) { eventSaving.set(false); pendingExternalCreation_.reset(); modalMessage.set(externalCreationError(*error, false)); status.set(modalMessage.get()); if (findingFreeTime.get()) refreshCalendar(); return; }
                std::erase_if(lists, [](const auto& list) { return list.readOnly; });
                const auto preferred = requestedList.empty()
                    ? std::find_if(lists.begin(), lists.end(), [](const auto& list) { return list.isDefault; })
                    : std::find_if(lists.begin(), lists.end(), [&](const auto& list) { return list.id == requestedList; });
                if (preferred != lists.end() && !preferred->requiresConfirmation) {
                    pending.request.taskListId = preferred->id;
                    pending.taskListTitle = preferred->title.empty() ? preferred->id : preferred->title;
                    sendExternalCreation(std::move(pending)); return;
                }
                if (lists.empty() || lists.size() >= selectorLimit) {
                    eventSaving.set(false); pendingExternalCreation_.reset();
                    modalMessage.set(lists.empty() ? "No writable task list is available for this account." : "Too many task lists to select."); status.set(modalMessage.get()); if (findingFreeTime.get()) refreshCalendar(); return;
                }
                const bool requestedMissing = !requestedList.empty() && preferred == lists.end();
                const bool requestedNeedsConfirmation = !requestedList.empty() && preferred != lists.end() && preferred->requiresConfirmation;
                availableTaskLists_ = std::move(lists); selectedTaskListId_.clear();
                lvui::ListItemSelectorConfiguration choices; choices.placeholder = "Select list";
                choices.options.push_back({"Select list", false});
                std::map<std::string, std::size_t, std::less<>> counts;
                auto labelFor = [](const auto& list) {
                    auto label = list.title.empty() ? list.id : list.title;
                    if (list.requiresConfirmation) label += " · " + list.sourceName + " · " + list.sourceId + " (confirm source)";
                    return label;
                };
                for (const auto& list : availableTaskLists_) ++counts[labelFor(list)];
                for (const auto& list : availableTaskLists_) {
                    auto label = labelFor(list);
                    if (counts.at(label) > 1) label += " · " + list.id;
                    choices.options.push_back({std::move(label)});
                    if (requestedNeedsConfirmation && list.id == requestedList) {
                        choices.selected_index = static_cast<int>(choices.options.size() - 1);
                        selectedTaskListId_ = list.id;
                    }
                }
                taskListChoices.set(std::move(choices));
                taskListMessage.set(requestedMissing ? "The saved default list is unavailable. Choose another list." :
                                    requestedNeedsConfirmation ? "Confirm this Reminders source; it may belong to a different account." : "");
                eventSaving.set(false); taskListModalOpen.set(true);
            });
    } catch (...) { eventSaving.set(false); pendingExternalCreation_.reset(); modalMessage.set("Could not start task list lookup."); status.set(modalMessage.get()); if (findingFreeTime.get()) refreshCalendar(); }
}

void LoginViewModel::taskListChosen(int index) {
    if (!taskListModalOpen.get() || index <= 0 || static_cast<std::size_t>(index) > availableTaskLists_.size()) return;
    const auto& selected = availableTaskLists_[static_cast<std::size_t>(index - 1)];
    selectedTaskListId_ = selected.id;
    auto choices = taskListChoices.get(); choices.selected_index = index; taskListChoices.set(std::move(choices));
    taskListMessage.set(selected.requiresConfirmation ? "This Reminders source may belong to a different account. Confirm it before saving." : "");
}
void LoginViewModel::confirmTaskList() {
    if (!taskListModalOpen.get() || !pendingExternalCreation_) return;
    if (selectedTaskListId_.empty()) { taskListMessage.set("Select a list from this account."); return; }
    auto pending = *pendingExternalCreation_;
    if (!externalCreationCurrent(pending)) { cancelTaskList(); modalMessage.set("The selected account is no longer available."); return; }
    pending.request.taskListId = selectedTaskListId_;
    const auto selected = std::find_if(availableTaskLists_.begin(), availableTaskLists_.end(),
        [&](const auto& list) { return list.id == selectedTaskListId_; });
    if (selected == availableTaskLists_.end()) { cancelTaskList(); modalMessage.set("The selected task list is no longer available."); return; }
    pending.request.confirmUnverifiedSource = selected->requiresConfirmation;
    pending.taskListTitle = selected->title.empty() ? selected->id : selected->title;
    taskListModalOpen.set(false); eventSaving.set(true); sendExternalCreation(std::move(pending));
}
void LoginViewModel::cancelTaskList() {
    taskListModalOpen.set(false); availableTaskLists_.clear(); selectedTaskListId_.clear();
    pendingExternalCreation_.reset(); ++externalCreationGeneration_; taskListMessage.set(""); modalMessage.set("");
    updateTaskNotice();
    if (findingFreeTime.get()) refreshCalendar();
}

void LoginViewModel::sendExternalCreation(PendingExternalCreation pending) {
    if (!externalCreationCurrent(pending)) { eventSaving.set(false); return; }
    const bool task = pending.request.draft.kind == iiCalendarIntegration::EventKind::Task;
    modalMessage.set(task ? "Creating task in the selected account." : "Creating event in the selected account.");
    const auto lifetime = std::weak_ptr(authorizationLifetime);
    try {
        externalWriteRequest_(pending.request, [this, lifetime, pending, task](auto error, auto saved, auto objects) mutable {
            if (lifetime.expired() || !externalCreationCurrent(pending)) return;
            eventSaving.set(false);
            if (error) {
                pendingExternalCreation_.reset();
                if (auto current = connectedSessions_.find(pending.request.accountId); current != connectedSessions_.end())
                    current->second.availabilityRefreshFailed = true;
                modalMessage.set(externalCreationError(*error, true)); status.set(modalMessage.get());
                if (findingFreeTime.get()) refreshCalendar();
                return;
            }
            pendingExternalCreation_.reset();
            if (task) {
                const auto snapshot = externalTasks_.find(pending.request.accountId);
                if (snapshot != externalTasks_.end()) {
                    iiCalendarIntegration::RemoteTask item;
                    item.id = saved.id; item.accountId = pending.request.accountId; item.listId = pending.request.taskListId;
                    item.title = saved.title; item.description = saved.description;
                    if (const auto id = saved.properties.find("external.task"); id != saved.properties.end()) item.remoteId = id->second;
                    item.listTitle = pending.taskListTitle;
                    if (const auto* allDay = std::get_if<iiCalendarIntegration::AllDaySchedule>(&saved.schedule)) item.dueDate = allDay->start;
                    if (const auto* timed = std::get_if<iiCalendarIntegration::TimedSchedule>(&saved.schedule)) {
                        item.start = timed->range.start; item.due = timed->range.end;
                    }
                    auto& entries = snapshot->second;
                    const auto existing = std::find_if(entries.begin(), entries.end(), [&](const auto& value) { return value.id == item.id; });
                    if (existing == entries.end()) entries.push_back(std::move(item)); else *existing = std::move(item);
                    refreshCalendar();
                }
                cancelEvent();
                publishSaveReceipt("Task saved · " + pending.accountLabel + " · Task list: " + pending.taskListTitle);
                if (creationPreferences.get().goTodayAfterAdding) goToday();
                else if (findingFreeTime.get()) refreshCalendar();
                status.set("Task created in the connected account.");
                if (auto current = connectedSessions_.find(pending.request.accountId); current != connectedSessions_.end()) current->second.nextRefresh.reset();
                try { refreshExternal(true, iiCalendarIntegration::Clock::sample().wallTime); }
                catch (...) { status.set("Task created, but the account could not be refreshed."); }
                return;
            }
            const bool visible = std::ranges::any_of(objects, [&](const auto& object) {
                return std::ranges::any_of(object.events, [&](const auto& event) { return event.id == saved.id; });
            });
            try {
                publishExternal(pending.request.session, pending.request.accountId, std::move(objects));
                if (presentation && visible) { presentation->selectEvent(saved.id); refreshCalendar(); }
                cancelEvent();
                publishSaveReceipt("Event saved · " + pending.calendarLabel + (visible ? "" : " · Outside the loaded calendar period."));
                if (creationPreferences.get().goTodayAfterAdding) goToday();
                status.set(visible ? "Event created in the connected account." : "Event created; its date is outside the loaded calendar window.");
            } catch (...) {
                if (auto current = connectedSessions_.find(pending.request.accountId); current != connectedSessions_.end()) current->second.availabilityRefreshFailed = true;
                cancelEvent(); publishSaveReceipt("Event saved · " + pending.calendarLabel + " · View could not refresh.");
                status.set("Event created, but the calendar view could not be refreshed."); if (findingFreeTime.get()) refreshCalendar();
            }
        });
    } catch (...) {
        eventSaving.set(false); pendingExternalCreation_.reset();
        if (auto current = connectedSessions_.find(pending.request.accountId); current != connectedSessions_.end()) current->second.availabilityRefreshFailed = true;
        modalMessage.set("Could not start the provider request."); status.set(modalMessage.get()); if (findingFreeTime.get()) refreshCalendar();
    }
}

// The product chooses this policy before opening or restoring a workspace.
// Existing durable calendars belong to Daymark and are never removed by it.
void LoginViewModel::requireServerAccounts() {
    if (workspace || localActive.get()) throw std::logic_error("Account policy must be selected before opening a workspace");
    serverAccountsOnly_ = true;
}

// Dispatch provider selection to the host's non-blocking authorization integration.
void LoginViewModel::requestProvider(CalendarProvider provider) {
    ++calendarSettingsGeneration_;
    if (serverAccountsOnly_ && (provider == CalendarProvider::Device || provider == CalendarProvider::ICloud)) {
        status.set("Connect calendar services in Preferences."); return;
    }
    if (!providerRequest_) { status.set("This provider is not configured yet."); return; }
    status.set("Waiting for calendar authorization.");
    try { providerRequest_(provider); }
    catch (...) { status.set("Could not start calendar authorization."); }
}

// Called only after the user explicitly submits the Preferences form. The host
// owns credential custody and asynchronously publishes only current sessions.
void LoginViewModel::connectICloudDirect(std::string account, std::string appPassword) {
    if (!localActive.get() || !accountPickerOpen.get() || !iCloudRequest_) return;
    if (account.empty() || appPassword.empty()) { status.set("Enter your Apple Account and app-specific password."); return; }
    status.set("Connecting to iCloud Calendar.");
    try { iCloudRequest_(std::move(account), std::move(appPassword)); }
    catch (...) { status.set("Could not start the iCloud connection."); }
}

void LoginViewModel::openCalendarSettings() {
    const auto generation = ++calendarSettingsGeneration_;
    if (!calendarSettingsRequest_) { status.set("Open System Settings and allow Daymark full calendar access."); return; }
    status.set("Opening Calendar Privacy Settings.");
    const auto lifetime = std::weak_ptr(authorizationLifetime);
    try {
        calendarSettingsRequest_([this, lifetime, generation](ii::core::Result<void> result) {
            if (lifetime.expired() || generation != calendarSettingsGeneration_) return;
            ++calendarSettingsGeneration_;
            if (!deviceAccessNeedsSettings.get()) return;
            // A permission check may have reported a failure while Settings
            // was opening; do not replace that newer recovery instruction.
            if (result && status.get() != "Opening Calendar Privacy Settings.") return;
            status.set(result ? "System Settings opened. Allow full calendar access; use Try again if needed." :
                "Could not open System Settings. Open Privacy & Security > Calendars manually.");
        });
    } catch (...) {
        if (generation != calendarSettingsGeneration_) return;
        ++calendarSettingsGeneration_;
        status.set("Could not open System Settings. Open Privacy & Security > Calendars manually.");
    }
}
// Opening the policy is independent of calendar permission and storage. The
// host owns browser integration; an unsuccessful launch leaves a copyable URL.
void LoginViewModel::openPrivacyPolicy() {
    try {
        if (privacyPolicyOpener_ && privacyPolicyOpener_(privacyPolicyURL_)) {
            privacyPolicyError.set("");
            return;
        }
    } catch (...) {}
    privacyPolicyError.set("Could not open the browser. Visit " + privacyPolicyURL_);
}
void LoginViewModel::openRemindersSettings() {
    if (!remindersSettingsRequest_) { status.set("Open System Settings and allow Daymark Reminders access."); return; }
    try {
        if (!remindersSettingsRequest_()) status.set("Could not open System Settings. Open Privacy & Security > Reminders manually.");
    } catch (...) { status.set("Could not open System Settings. Open Privacy & Security > Reminders manually."); }
}

// Publish the loaded catalog before enabling event creation. A failed open
// retires the pending connection and never claims that local storage opened.
void LoginViewModel::continueLocal() {
    auto value = identifier.get();
    const auto first = value.find_first_not_of(" \t");
    const auto last = value.find_last_not_of(" \t");
    if (first == std::string::npos) value.clear(); else value = value.substr(first, last - first + 1);
    const bool valid = !value.empty() && value.size() <= 256 && ii::core::valid_utf8(value) &&
        std::none_of(value.begin(), value.end(), [](unsigned char c) { return c < 0x20 || c == 0x7f; });
    if (!valid) {
        closeExternalSessions(); localActive.set(false); localIdentity.set(""); clearWorkspace();
        restoreCalendarPreview();
        status.set("Enter a valid account ID."); return;
    }
    try {
        auto next = makeWorkspace(value);
        const auto zone = iiCalendarIntegration::TimeZone::system();
        const auto chosen = next->viewPreferences().overrideDisplayTimeZone ?
            iiCalendarIntegration::TimeZone(next->viewPreferences().displayTimeZone) : zone;
        const auto today = chosen.at(iiCalendarIntegration::Clock::sample().wallTime).local.date;
        auto nextPresentation = std::make_unique<CalendarPresentation>(today, zone.id());
        closeExternalSessions(); clearWorkspace(); workspace = std::move(next); presentation = std::move(nextPresentation);
        publishViewPreferences(workspace->viewPreferences());
        creationPreferences.set(workspace->creationPreferences());
        calendars.set(workspace->calendars());
        refreshCalendar();
    } catch (const std::exception&) {
        closeExternalSessions(); localActive.set(false); localIdentity.set(""); clearWorkspace();
        restoreCalendarPreview();
        status.set("Could not start a local session."); return;
    }
    identifier.set(value); localIdentity.set(value); localActive.set(true);
    timelineAppeared(gridWidth.get(), timelineViewportHeight());
    status.set("Continuing locally as " + value + ". Account ownership is not verified.");
}

// The host invokes this once at startup, or a person retries a failed local
// open. The workspace factory owns persistence; no provider is consulted.
void LoginViewModel::startLocalWorkspace() {
    if (localActive.get()) return;
    const auto owner = externalIdentity_ ? externalIdentity_->ownerId : std::string("daymark-local");
    identifier.set(owner);
    continueLocal();
    if (localActive.get() && workspace) {
        startupLocalWorkspace_ = workspace;
        localIdentity.set(serverAccountsOnly_ ? "Daymark" : "On this device");
        deviceAccessNeedsSettings.set(false);
        status.set(serverAccountsOnly_ ? "Calendar workspace is ready. Add a calendar or account in Preferences." :
                                        "Using local calendars. Add an account in Preferences when ready.");
    } else {
        workspaceMessage.set(status.get());
    }
}

// Offer account and calendar metadata without fetching events. A source is selected only by
// invoking a callback from the current list; invalid and retired rows do nothing.
void LoginViewModel::offerDeviceSources(CalendarProvider provider, std::vector<DeviceCalendarSource> sources,
                                        std::function<void(const DeviceCalendarSource&)> selected) {
    if (serverAccountsOnly_ && provider != CalendarProvider::Google)
        throw std::logic_error("Device calendar accounts are unavailable");
    if (!selected) throw std::invalid_argument("Device source callback is required");
    std::vector<DeviceCalendarSource> unique;
    for (auto& source : sources) {
        if (source.id.empty() || std::ranges::any_of(unique, [&](const auto& existing) { return existing.id == source.id; })) continue;
        if (source.name.empty()) source.name = "Calendar account";
        if (source.identity.empty()) source.identity = "Source ID: " + source.id;
        if (source.calendarSummary.empty()) source.calendarSummary = std::to_string(source.calendarCount) +
            (source.calendarCount == 1 ? " calendar" : " calendars");
        if (source.calendarNames.empty()) source.calendarNames = "No calendar names available";
        unique.push_back(std::move(source));
    }
    std::map<std::string, std::size_t, std::less<>> nameCounts;
    for (const auto& source : unique) ++nameCounts[source.name];
    for (auto& source : unique) if (nameCounts.at(source.name) > 1) source.name += " · " + source.id;
    deviceSourceSelection_ = std::make_shared<int>(0);
    deviceSourceSelected_ = std::move(selected);
    auto prompt = provider == CalendarProvider::Device ? std::string("Choose a source from calendars on this Mac.") :
        "Choose the " + std::string(calendarProviderName(provider)) + " account added in Internet Accounts.";
    deviceSourcePrompt.set(std::move(prompt));
    status.set(unique.empty() ? "No calendar accounts found. Add one in system settings and enable Calendars." :
                               "Choose an account to connect.");
    deviceSources.set(std::move(unique));
    deviceSourcePickerOpen.set(true);
}

// Capture the selection generation so callbacks from retired rows cannot act
// on a later account list, even when the operating system reuses a source ID.
std::function<void()> LoginViewModel::deviceSourceAction(std::string id) {
    const auto selection = std::weak_ptr(deviceSourceSelection_);
    const auto lifetime = std::weak_ptr(authorizationLifetime);
    return [this, id = std::move(id), selection, lifetime] {
        const auto current = selection.lock();
        if (lifetime.expired() || !current || current != deviceSourceSelection_ || !deviceSourcePickerOpen.get()) return;
        const auto sources = deviceSources.get();
        const auto found = std::ranges::find_if(sources, [&](const auto& source) { return source.id == id; });
        if (found == sources.end() || !deviceSourceSelected_) return;
        const auto source = *found;
        auto selected = std::move(deviceSourceSelected_);
        deviceSourceSelection_.reset();
        deviceSourcePickerOpen.set(false);
        deviceSources.set({});
        status.set("Connecting the selected calendar account.");
        try { selected(source); }
        catch (...) { status.set("Could not start the calendar connection."); }
    };
}

// Cancel only the pending selection and its unpublished authorization session.
void LoginViewModel::cancelDeviceSourceSelection() {
    deviceSourceSelection_.reset();
    deviceSourceSelected_ = {};
    deviceSourcePickerOpen.set(false);
    deviceSources.set({});
    deviceAccessNeedsSettings.set(false);
    if (cancelAuthorization) cancelAuthorization();
    if (externalSession && !isConnectedSession(externalSession)) {
        externalSession->signOut();
        externalSession.reset();
    }
    status.set("Account selection cancelled.");
}

// Each authorization gets its own account manager. This keeps an unfinished or
// cancelled attempt from replacing a previously published provider connection.
void LoginViewModel::openExternalWorkspace(iiCalendarIntegration::CalendarWorkspaceIdentity identity) {
    auto nextIdentity = externalIdentity_.value_or(std::move(identity));
    if (!externalIdentity_ && workspace) nextIdentity.ownerId = workspace->owner();
    auto next = std::make_shared<CalendarSession>();
    next->openWorkspace(nextIdentity);
    if (externalSession && !isConnectedSession(externalSession)) externalSession->signOut();
    externalIdentity_ = std::move(nextIdentity);
    externalSession = std::move(next);
}

void LoginViewModel::reserveRestoredWorkspace(const iiCalendarIntegration::CalendarWorkspaceIdentity& identity) {
    if (externalIdentity_ && *externalIdentity_ != identity) throw std::invalid_argument("Calendar workspace changed");
    // A saved credential may belong to the legacy owner used before automatic
    // local startup. It can attach only to the exact startup workspace, never
    // to a subsequently replaced workspace or another pending session.
    const auto startup = startupLocalWorkspace_.lock();
    if (!externalIdentity_ && (externalSession || ((workspace || localActive.get()) && (!startup || workspace != startup))))
        throw std::invalid_argument("Calendar workspace changed");
    externalIdentity_ = identity;
}

void LoginViewModel::restoreLocalWorkspace(const iiCalendarIntegration::CalendarWorkspaceIdentity& identity) {
    reserveRestoredWorkspace(identity);
    if (workspace || localActive.get()) return;
    auto next = makeWorkspace(identity.ownerId);
    if (next->calendars().empty()) return;
    const auto zone = iiCalendarIntegration::TimeZone::system();
    const auto chosen = next->viewPreferences().overrideDisplayTimeZone ?
        iiCalendarIntegration::TimeZone(next->viewPreferences().displayTimeZone) : zone;
    const auto today = chosen.at(iiCalendarIntegration::Clock::sample().wallTime).local.date;
    auto nextPresentation = std::make_unique<CalendarPresentation>(today, zone.id());
    clearWorkspace();
    workspace = std::move(next);
    presentation = std::move(nextPresentation);
    publishViewPreferences(workspace->viewPreferences());
    creationPreferences.set(workspace->creationPreferences());
    localIdentity.set(serverAccountsOnly_ ? "Daymark" : "On this device");
    localActive.set(true);
    calendars.set(workspace->calendars());
    refreshCalendar();
}

void LoginViewModel::publishRestoredExternal(const iiCalendarIntegration::CalendarWorkspaceIdentity& identity,
                                              const std::shared_ptr<CalendarSession>& session, const std::string& accountId,
                                              std::vector<iiCalendarIntegration::CalendarObject> objects,
                                              std::string deviceSourceId, bool systemGoogle) {
    if (!session || !session->isOpen()) throw std::invalid_argument("Restored calendar session is closed");
    reserveRestoredWorkspace(identity);
    externalSession = session;
    const bool pickerWasOpen = accountPickerOpen.get();
    publishExternal(session, accountId, std::move(objects), std::move(deviceSourceId), systemGoogle);
    if (pickerWasOpen) accountPickerOpen.set(true);
}

// Called on the event-loop thread with a snapshot produced on an I/O worker.
void LoginViewModel::publishExternal(const std::shared_ptr<CalendarSession>& expectedSession, const std::string& accountId,
                                     std::vector<iiCalendarIntegration::CalendarObject> objects, std::string deviceSourceId,
                                     bool systemGoogle) {
    const auto previous = connectedSessions_.find(accountId);
    const bool alreadyPublished = previous != connectedSessions_.end() && previous->second.session == expectedSession;
    if (!expectedSession || !expectedSession->isOpen() || (externalSession != expectedSession && !alreadyPublished))
        throw std::invalid_argument("Calendar workspace is closed");
    const auto accounts = expectedSession->accounts();
    const auto found = std::find_if(accounts.begin(), accounts.end(), [&](const auto& account) { return account.id == accountId; });
    if (found == accounts.end() || !found->enabled || found->state != iiCalendarIntegration::CalendarAccountState::Ready || found->primary)
        throw std::invalid_argument("Calendar account is not ready");
    if (alreadyPublished && previous->second.systemGoogle) systemGoogle = true;
    if (systemGoogle && (found->providerId != "apple" || (!alreadyPublished && deviceSourceId.empty())))
        throw std::invalid_argument("Google system calendar source is required");
    if (serverAccountsOnly_ && found->providerId == "apple" && !systemGoogle)
        throw std::invalid_argument("Device calendar accounts are unavailable");
    std::string deviceSource = found->providerId == "apple" ? std::move(deviceSourceId) : std::string{};
    if (found->providerId == "apple") {
        for (const auto& object : objects) if (!object.remote.sourceId.empty()) {
            if (deviceSource.empty()) deviceSource = object.remote.sourceId;
            else if (object.remote.sourceId != deviceSource) throw std::invalid_argument("Device calendar sources do not match");
        }
    }
    std::optional<iiCalendarIntegration::TimeRange> loaded;
    if (!objects.empty()) {
        loaded = objects.front().loadedWindow;
        for (const auto& object : objects) if (object.loadedWindow != loaded) { loaded.reset(); break; }
    }
    if (!workspace) {
        auto next = makeWorkspace(found->ownerId);
        const auto zone = iiCalendarIntegration::TimeZone::system();
        const auto chosen = next->viewPreferences().overrideDisplayTimeZone ?
            iiCalendarIntegration::TimeZone(next->viewPreferences().displayTimeZone) : zone;
        const auto today = chosen.at(iiCalendarIntegration::Clock::sample().wallTime).local.date;
        auto nextPresentation = std::make_unique<CalendarPresentation>(today, zone.id());
        next->replaceExternal(accountId, std::move(objects));
        clearWorkspace(); workspace = std::move(next); presentation = std::move(nextPresentation);
        publishViewPreferences(workspace->viewPreferences());
        creationPreferences.set(workspace->creationPreferences());
        localIdentity.set(found->displayName.empty() ? found->providerId : found->displayName);
        localActive.set(true);
    } else {
        const auto startup = startupLocalWorkspace_.lock();
        const bool restoredLegacyOwner = startup && workspace == startup && externalIdentity_ &&
                                         externalIdentity_->ownerId == found->ownerId;
        if (workspace->owner() != found->ownerId && !restoredLegacyOwner) throw std::invalid_argument("Calendar owner changed");
        workspace->replaceExternal(accountId, std::move(objects));
    }
    const auto retired = previous == connectedSessions_.end() ? std::shared_ptr<CalendarSession>{} : previous->second.session;
    if (retired && retired != expectedSession) { externalTasks_.erase(accountId); cancelExternalUpdate(accountId); retireConnectedTaskRequest(accountId); }
    if (retired && retired != expectedSession && pendingExternalCreation_ && pendingExternalCreation_->request.accountId == accountId) {
        ++externalCreationGeneration_; pendingExternalCreation_.reset(); eventSaving.set(false); taskListModalOpen.set(false);
        modalMessage.set("The account changed during the request. Check the provider before retrying.");
    }
    auto connection = alreadyPublished ? previous->second : ConnectedCalendarSession{expectedSession, *found};
    connection.account = *found;
    connection.systemGoogle = systemGoogle;
    if (!deviceSource.empty()) connection.deviceSourceId = deviceSource;
    connection.loadedWindow = loaded;
    if (!connection.nextRefresh) connection.nextRefresh = iiCalendarIntegration::Clock::sample().wallTime + iiCalendarIntegration::Duration(5 * 60);
    connectedSessions_.insert_or_assign(accountId, std::move(connection));
    if (retired && retired != expectedSession && !isConnectedSession(retired)) retired->signOut();
    accountPickerOpen.set(false);
    calendars.set(workspace->calendars());
    refreshCalendar();
    if (!alreadyPublished) status.set("Calendar account connected.");
    if (!alreadyPublished && !systemGoogle && !deviceSource.empty() && externalTaskSourceRequest_) {
        auto current = connectedSessions_.find(accountId);
        if (current != connectedSessions_.end() && !current->second.reminderRestoreStarted) {
            current->second.reminderRestoreStarted = true;
            if (const auto source = workspace->reminderSource(deviceSource))
                linkPreferenceReminderSource(accountId, *source, [this, lifetime = std::weak_ptr(authorizationLifetime)](auto error) {
                    if (!lifetime.expired() && error) status.set("The saved Reminders source is unavailable. Reconnect it in Preferences.");
                }, false);
        }
    }
}

// Accept only a complete snapshot from the still-published account attachment.
void LoginViewModel::publishExternalTasks(const std::shared_ptr<CalendarSession>& session, const std::string& accountId,
                                          std::vector<iiCalendarIntegration::RemoteTask> tasks) {
    const auto found = connectedSessions_.find(accountId);
    if (!session || !session->isOpen() || !workspace || found == connectedSessions_.end() || found->second.session != session)
        throw std::invalid_argument("Calendar workspace is closed");
    std::set<std::string> ids;
    for (const auto& task : tasks)
        if (task.accountId != accountId || task.id.empty() || !ids.insert(task.id).second)
            throw std::invalid_argument("Invalid account task snapshot");
    externalTasks_.insert_or_assign(accountId, std::move(tasks));
    refreshCalendar();
}

// Remove data after the worker has disabled or disconnected an account.
void LoginViewModel::removeExternal(const std::shared_ptr<CalendarSession>& expectedSession, const std::string& accountId) {
    const auto found = connectedSessions_.find(accountId);
    if (!expectedSession || !expectedSession->isOpen() || !workspace || found == connectedSessions_.end() || found->second.session != expectedSession)
        throw std::invalid_argument("Calendar workspace is closed");
    retireConnectedTaskRequest(accountId);
    if (pendingExternalCreation_ && pendingExternalCreation_->request.accountId == accountId) {
        ++externalCreationGeneration_; pendingExternalCreation_.reset(); eventSaving.set(false); taskListModalOpen.set(false);
        modalMessage.set("The account disconnected during the request. Check the provider before retrying.");
    }
    cancelExternalUpdate(accountId);
    workspace->replaceExternal(accountId, {});
    externalTasks_.erase(accountId);
    connectedSessions_.erase(found);
    if (!isConnectedSession(expectedSession)) {
        expectedSession->signOut();
        if (externalSession == expectedSession) externalSession.reset();
    }
    calendars.set(workspace->calendars());
    refreshCalendar();
}

bool LoginViewModel::isConnectedSession(const std::shared_ptr<CalendarSession>& session) const {
    return session && std::ranges::any_of(connectedSessions_, [&](const auto& entry) { return entry.second.session == session; });
}

void LoginViewModel::closeExternalSessions() {
    deviceSourceSelection_.reset();
    deviceSourceSelected_ = {};
    deviceSourcePickerOpen.set(false);
    deviceSources.set({});
    if (cancelAuthorization) cancelAuthorization();
    if (externalSession && !isConnectedSession(externalSession)) externalSession->signOut();
    for (auto& [id, connection] : connectedSessions_) {
        (void)id;
        connection.session->signOut();
    }
    connectedSessions_.clear();
    externalSession.reset();
    externalIdentity_.reset();
}

// A request is consumed by the existing Preferences view or by a newly
// created one. Keep the chooser closed until that window has a live model.
void LoginViewModel::openAccountConnection() {
    if (!localActive.get() || !workspace || calendarModalOpen.get() || eventModalOpen.get() ||
        moveConfirmOpen.get() || deleteConfirmOpen.get() || connectedTaskDialogOpen.get() || connectedTaskSaving.get()) return;
    if (!preferencesRequest_) {
        status.set("Could not open Preferences."); workspaceMessage.set(status.get()); return;
    }
    const bool alreadyOpen = accountPickerOpen.get();
    try {
        accountConnectionRequested.set(true);
        preferencesRequest_();
    } catch (...) {
        accountConnectionRequested.set(false);
        if (!alreadyOpen && accountPickerOpen.get()) cancelAccountPicker();
        status.set("Could not open Preferences."); workspaceMessage.set(status.get());
    }
}

void LoginViewModel::openAccountPicker() {
    if (!localActive.get() || !workspace || calendarModalOpen.get() || eventModalOpen.get() || deleteConfirmOpen.get()) return;
    status.set("Choose a calendar account to connect.");
    accountPickerOpen.set(true);
}

void LoginViewModel::cancelAccountPicker() {
    ++calendarSettingsGeneration_;
    accountConnectionRequested.set(false);
    if (cancelAuthorization) cancelAuthorization();
    if (externalSession && !isConnectedSession(externalSession)) {
        externalSession->signOut();
        externalSession.reset();
    }
    accountPickerOpen.set(false);
    deviceAccessNeedsSettings.set(false);
    status.set("Account selection cancelled.");
}

// Sign out only provider sessions. The existing in-memory local workspace and
// presentation remain owned by this model, so unsaved UI state and local data
// do not depend on reopening an external account.
void LoginViewModel::disconnectAccounts() {
    if (!localActive.get() || !workspace || !presentation) return;
    ++calendarSettingsGeneration_;
    const bool pending = eventSaving.get() || connectedTaskSaving.get();
    const bool disconnectedDraft = eventModalOpen.get() && workspace->externalCalendar(eventCalendarId_);
    try {
        for (const auto& [id, connection] : connectedSessions_) {
            (void)connection;
            workspace->replaceExternal(id, {});
        }
    } catch (...) {
        status.set("Could not disconnect calendar accounts. Try again.");
        workspaceMessage.set(status.get());
        return;
    }
    // Retire only provider-owned work. A local editor can remain open while
    // Preferences is in front, so clearing the workspace here would lose it.
    for (const auto& [id, connection] : connectedSessions_) {
        (void)connection;
        retireConnectedTaskRequest(id);
        if (pendingExternalCreation_ && pendingExternalCreation_->request.accountId == id) {
            ++externalCreationGeneration_;
            pendingExternalCreation_.reset();
            eventSaving.set(false);
            taskListModalOpen.set(false);
            modalMessage.set("The account disconnected during the request. Check the provider before retrying.");
        }
        cancelExternalUpdate(id);
        externalTasks_.erase(id);
    }
    if (pendingConnectedTask_) {
        connectedTaskError.set("This account was disconnected. Reconnect it before changing this task.");
        connectedTaskCanSubmit.set(false);
    }
    if (disconnectedDraft && !pending) {
        modalMessage.set(eventExternalEditing.get() ? "This account was disconnected. Close and reopen the event after reconnecting."
                                                     : "This account was disconnected. Choose an available calendar before saving.");
    }
    closeExternalSessions();
    bool forgotten = true;
    try { if (forgetCredentialsRequest_) forgetCredentialsRequest_(); }
    catch (...) { forgotten = false; }
    accountPickerOpen.set(false);
    deviceAccessNeedsSettings.set(false);
    calendars.set(workspace->calendars());
    refreshCalendarChoices();
    updateTaskNotice();
    try { refreshCalendar(); }
    catch (...) { workspaceMessage.set(serverAccountsOnly_ ? "Accounts were disconnected, but Daymark calendars could not refresh." :
                                                            "Accounts were disconnected, but the local calendar could not refresh."); }
    status.set(!forgotten ? "Accounts disconnected, but saved credentials could not be removed. Sign out again."
        : pending ? "Accounts disconnected. A pending request may have completed; check the provider before retrying."
                  : serverAccountsOnly_ ? "Connected accounts signed out. Daymark calendars remain available."
                                        : "Connected accounts signed out. Local calendars remain available.");
    if (!forgotten || pending) workspaceMessage.set(status.get());
}

void LoginViewModel::signOut() {
    ++calendarSettingsGeneration_;
    const bool pending = eventSaving.get();
    closeExternalSessions();
    bool forgotten = true;
    try { if (forgetCredentialsRequest_) forgetCredentialsRequest_(); }
    catch (...) { forgotten = false; }
    localActive.set(false);
    localIdentity.set("");
    identifier.set("");
    clearWorkspace();
    restoreCalendarPreview();
    status.set(!forgotten ? "Signed out locally, but saved credentials could not be removed. Sign out again."
        : pending ? "Signed out. A pending request may have completed; check the provider before retrying." : "Signed out.");
}

// Group the already-projected visibility rows by the account that owns each
// calendar. Empty linked accounts still receive a heading; local calendars are
// kept in a separate device group and never attributed to an external provider.
std::vector<CalendarSidebarRow> LoginViewModel::makeSidebarRows(const std::vector<LocalCalendar>& calendars,
                                                                const std::vector<CalendarVisibilityRow>& rows) const {
    std::map<std::string, std::vector<CalendarVisibilityRow>, std::less<>> groups;
    for (const auto& calendar : calendars) {
        const auto row = std::ranges::find_if(rows, [&](const auto& item) { return item.id == calendar.id; });
        if (row != rows.end()) groups[calendar.accountId].push_back(*row);
    }
    std::vector<CalendarSidebarRow> result;
    auto append = [&](const std::string& accountId, const std::string& name) {
        result.push_back({"account:" + accountId, name, {}, 0, true, true});
        if (const auto group = groups.find(accountId); group != groups.end())
            for (const auto& row : group->second)
                {
                    const auto source = std::ranges::find_if(calendars, [&](const auto& calendar) { return calendar.id == row.id; });
                    const bool readOnly = source != calendars.end() && source->readOnly;
                    result.push_back({"calendar:" + row.id, row.name + (readOnly ? " · Read-only" : ""), row.id, row.color, false, row.visible, row.name, readOnly});
                }
    };
    if (groups.contains("")) append("", serverAccountsOnly_ ? "Daymark" : "On this device");
    for (const auto& [id, connection] : connectedSessions_) {
        const auto& account = connection.account;
        std::string name;
        if (connection.systemGoogle || account.providerId == "google") name = "Google";
        else if (account.providerId == "icloud") name = "iCloud";
        else if (account.providerId == "apple") name = account.displayName.empty() ? "Device calendars" : account.displayName;
        else if (account.providerId == "microsoft") name = "Outlook";
        else name = account.displayName.empty() ? account.providerId : account.displayName;
        const auto& identity = account.email.empty() ? account.displayName : account.email;
        if (!identity.empty() && identity != name) name += " · " + identity;
        append(id, name);
    }
    return result;
}
