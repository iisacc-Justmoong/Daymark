#include "LoginViewModel.h"
#include <chrono>
#include <filesystem>
#include <future>
#include <sqlite3.h>
#include <stdexcept>
class ExternalFixture final : public iiCalendarIntegration::ExternalCalendarProvider {
public:
    explicit ExternalFixture(std::string provider = "fixture") : provider_(std::move(provider)) {}
    std::string id() const override { return provider_; }
    std::vector<iiCalendarIntegration::RemoteCalendar> calendars() override { return {{"one", "Remote", {}, {}, "UTC"}}; }
    std::vector<iiCalendarIntegration::Event> events(const iiCalendarIntegration::RemoteCalendar&, iiCalendarIntegration::TimeRange window) override {
        iiCalendarIntegration::Event event; event.id = "one"; event.title = "External meeting"; event.schedule = iiCalendarIntegration::TimedSchedule{window, "UTC"}; return {event};
    }
private:
    std::string provider_;
};
class BlockingExternalFixture final : public iiCalendarIntegration::ExternalCalendarProvider {
public:
    BlockingExternalFixture(std::promise<void>& started, std::shared_future<void> proceed)
        : started_(started), proceed_(std::move(proceed)) {}
    std::string id() const override { return "fixture"; }
    std::vector<iiCalendarIntegration::RemoteCalendar> calendars() override {
        started_.set_value();
        proceed_.wait();
        return {{"waiting", "Waiting", {}, {}, "UTC"}};
    }
    std::vector<iiCalendarIntegration::Event> events(const iiCalendarIntegration::RemoteCalendar&,
                                                       iiCalendarIntegration::TimeRange) override { return {}; }
private:
    std::promise<void>& started_;
    std::shared_future<void> proceed_;
};
class WritableExternalFixture final : public iiCalendarIntegration::ExternalCalendarProvider {
public:
    explicit WritableExternalFixture(std::string provider, bool defaultList = true, bool readOnly = false)
        : provider_(std::move(provider)), defaultList_(defaultList), readOnly_(readOnly) {}
    int eventWrites = 0, taskWrites = 0, listReads = 0;
    std::string selectedList;
    std::string id() const override { return provider_; }
    std::vector<iiCalendarIntegration::RemoteCalendar> calendars() override {
        iiCalendarIntegration::RemoteCalendar item{"work", "Same name", {}, {}, "UTC"}; item.readOnly = readOnly_; return {item};
    }
    std::vector<iiCalendarIntegration::Event> events(const iiCalendarIntegration::RemoteCalendar&, iiCalendarIntegration::TimeRange) override { return {}; }
    iiCalendarIntegration::Event createEvent(const iiCalendarIntegration::RemoteCalendar&, const iiCalendarIntegration::Event& draft) override {
        ++eventWrites; auto saved = draft; saved.id = "event-result-" + std::to_string(eventWrites); return saved;
    }
    std::vector<iiCalendarIntegration::RemoteTaskList> taskLists() override {
        ++listReads; return {{"one", "Personal", defaultList_}, {"two", "Work", false, "reminders-source", "iCloud", true}};
    }
    iiCalendarIntegration::Event createTask(const iiCalendarIntegration::RemoteTaskList& list, const iiCalendarIntegration::Event& draft, bool) override {
        ++taskWrites; selectedList = list.id; auto saved = draft; saved.id = "task-result"; return saved;
    }
private:
    std::string provider_;
    bool defaultList_, readOnly_;
};
// Provider edits do not change the visible snapshot until a current write succeeds.
static void existingEventEdits() {
    using namespace iiCalendarIntegration;
    class Provider final : public ExternalCalendarProvider {
    public:
        bool readOnly = false;
        std::string currentTitle = "Original";
        std::string id() const override { return "fixture"; }
        std::vector<RemoteCalendar> calendars() override { RemoteCalendar c{"calendar", "Team", {}, {}, "UTC"}; c.readOnly = readOnly; return {c}; }
        std::vector<Event> events(const RemoteCalendar&, TimeRange) override {
            Event e; e.id = "instance"; e.title = currentTitle; e.description = "Keep notes";
            e.properties["external.recurringEventId"] = "series";
            e.schedule = TimedSchedule{{Instant::parse("2026-11-25T10:00:00Z"), Instant::parse("2026-11-25T11:00:00Z")}, "UTC"};
            return {e};
        }
        Event updateOccurrence(const RemoteCalendar&, const Event& original, const EventOccurrenceUpdate& change) override {
            auto saved = original; saved.title = change.title; saved.schedule = change.schedule; return saved;
        }
    };
    LoginViewModel model;
    model.openExternalWorkspace({"example.daymark", "owner", "device"});
    auto session = model.externalSession; auto provider = std::make_shared<Provider>();
    TimeRange window{Instant::parse("2026-11-01T00:00:00Z"), Instant::parse("2026-12-01T00:00:00Z")};
    auto account = session->connect({"remote", "fixture", "Account"}, provider, window);
    model.publishExternal(session, account.id, session->calendars(account.id));
    auto calendar = session->calendars(account.id).at(0); auto original = calendar.events.at(0);
    model.selectDate("2026-11-25"); model.selectEvent(original.id);
    model.openSelectedPersonalDetails(); model.personalPriorityEdited("2");
    model.personalTagsEdited("work, personal"); model.personalURLEdited("https://example.test/work");
    model.savePersonalDetails();
    if (model.personalDialogOpen.get() || model.workspace->event(original.id) != std::optional(original) ||
        model.inspector.get().priority != "2 (1 highest)" || model.inspector.get().tags != "work, personal")
        throw std::runtime_error("Connected event personal details did not stay independent of the source");
    model.beginDeleteSelected();
    if (model.deleteConfirmOpen.get() || model.workspace->event(original.id) != std::optional(original) ||
        model.workspaceMessage.get().find("not supported") == std::string::npos)
        throw std::runtime_error("Unsupported connected deletion was not reported safely");
    ExternalUpdateCompletion finish;
    ExternalUpdateRequest sent;
    int updateRequests = 0;
    model.setExternalUpdateRequest([&](ExternalUpdateRequest request, ExternalUpdateCompletion done) { ++updateRequests; sent = std::move(request); finish = std::move(done); });
    model.editSelectedEvent();
    provider->currentTitle = "Changed elsewhere"; (void)session->synchronize(account.id, window);
    model.publishExternal(session, account.id, session->calendars(account.id));
    model.eventTitleEdited("Stale draft"); model.createEvent();
    if (updateRequests || !model.eventModalOpen.get() || model.eventSaving.get() ||
        model.workspace->event(original.id)->title != "Changed elsewhere" || model.modalMessage.get().find("changed") == std::string::npos)
        throw std::runtime_error("A stale connected-event editor sent or silently discarded a write");
    model.cancelEvent(); provider->currentTitle = "Original"; (void)session->synchronize(account.id, window);
    model.publishExternal(session, account.id, session->calendars(account.id)); model.selectEvent(original.id);
    // A refresh may race after UI validation but before the worker gets the request.
    model.editSelectedEvent(); model.eventTitleEdited("Pending stale edit"); model.createEvent();
    provider->currentTitle = "Worker race"; (void)session->synchronize(account.id, window);
    try {
        (void)sent.session->updateOccurrenceIfUnchanged(sent.accountId, sent.calendarId, sent.eventId, sent.expected, sent.change);
        throw std::runtime_error("A stale worker request was accepted");
    } catch (const ExternalCalendarError& error) {
        if (error.code() != ExternalCalendarErrorCode::Conflict) throw;
        finish(error.code(), {}, {});
    }
    if (!model.eventModalOpen.get() || model.eventTitle.get() != "Pending stale edit" || model.eventSaving.get() ||
        model.modalMessage.get().find("changed") == std::string::npos)
        throw std::runtime_error("A worker conflict discarded the draft or failed to report it");
    model.cancelEvent(); provider->currentTitle = "Original"; (void)session->synchronize(account.id, window);
    model.publishExternal(session, account.id, session->calendars(account.id)); model.selectEvent(original.id);
    model.editSelectedEvent();
    if (!model.eventModalOpen.get() || !model.eventExternalEditing.get()) throw std::runtime_error("Writable occurrence did not open");
    model.eventTitleEdited("Changed"); model.createEvent();
    if (!model.eventSaving.get() || model.workspace->event(original.id)->title != "Original") throw std::runtime_error("Edit was published before confirmation");
    finish(ExternalCalendarErrorCode::Transport, {}, {});
    if (!model.eventModalOpen.get() || model.eventSaving.get() || model.workspace->event(original.id)->title != "Original" || model.modalMessage.get().empty())
        throw std::runtime_error("Failed update changed visible data or lost the draft");
    model.createEvent(); finish(ExternalCalendarErrorCode::Unsupported, {}, {});
    if (!model.eventModalOpen.get() || model.eventSaving.get() || model.modalMessage.get().find("safely") == std::string::npos)
        throw std::runtime_error("An unsupported provider update did not explain that saving failed");
    model.createEvent();
    auto saved = sent.session->updateOccurrenceIfUnchanged(sent.accountId, sent.calendarId, sent.eventId, sent.expected, sent.change);
    finish({}, saved, sent.session->calendars(sent.accountId));
    if (model.eventModalOpen.get() || model.workspace->event(saved.id)->title != "Changed" || model.workspace->event(saved.id)->description != "Keep notes")
        throw std::runtime_error("Confirmed occurrence update was not published safely");
    if (model.saveReceipt.get().empty()) throw std::runtime_error("The confirmed edit did not publish a receipt");

    // A week drag remains uncommitted until the provider responds and keeps duration.
    model.selectDate("2026-11-25"); model.weekMode();
    std::string laneId, occurrence;
    double dayWidth = 0;
    for (const auto& day : model.timeline.get()) for (const auto& lane : day.lanes) for (const auto& segment : lane.segments)
        if (segment.eventId == saved.id) { laneId = lane.id; occurrence = segment.occurrenceStart; dayWidth = day.width; }
    if (laneId.empty()) throw std::runtime_error("Event is missing from the week timeline");
    auto drag = model.eventDragAction(saved.id, occurrence, laneId);
    ii::gui::WidgetInput down; down.kind = ii::gui::WidgetInputKind::pointer_down; down.buttons = 1; down.local_position = ii::gui::WidgetPoint{8, 8};
    ii::gui::WidgetInput up; up.kind = ii::gui::WidgetInputKind::pointer_up; up.local_position = ii::gui::WidgetPoint{8 + dayWidth, 24};
    (void)drag(down); (void)drag(up);
    if (!model.moveConfirmOpen.get() || model.eventSaving.get() || model.moveConfirmDetail.get().find("This event only") == std::string::npos ||
        model.workspace->event(saved.id)->range() != saved.range())
        throw std::runtime_error("A recurring external move was written before its occurrence scope was confirmed");
    model.cancelTimelineMove();
    if (model.moveConfirmOpen.get() || model.eventSaving.get() || model.workspace->event(saved.id)->range() != saved.range())
        throw std::runtime_error("Cancelling the occurrence move changed the event");
    (void)drag(down); (void)drag(up); model.confirmTimelineMove();
    if (!model.eventSaving.get() || model.workspace->event(saved.id)->range() != saved.range() || !model.saveReceipt.get().empty())
        throw std::runtime_error("A pending drag changed the displayed event");
    const auto movedRange = std::get<TimedSchedule>(sent.change.schedule).range;
    if (movedRange.end - movedRange.start != saved.range()->end - saved.range()->start || movedRange.start == saved.range()->start)
        throw std::runtime_error("Drag did not preserve the event duration");
    finish(ExternalCalendarErrorCode::Transport, {}, {});
    if (model.eventSaving.get() || model.workspace->event(saved.id)->range() != saved.range() ||
        model.workspaceMessage.get().find("did not confirm") == std::string::npos)
        throw std::runtime_error("A failed drag changed the event or did not show its error in the status bar");
    (void)drag(down); (void)drag(up); model.confirmTimelineMove();
    auto moved = sent.session->updateOccurrenceIfUnchanged(sent.accountId, sent.calendarId, sent.eventId, sent.expected, sent.change);
    finish({}, moved, sent.session->calendars(sent.accountId));
    if (model.workspace->event(moved.id)->range() != std::optional(movedRange)) throw std::runtime_error("Confirmed move was not published");
    // A permission or snapshot change while confirmation is open must not trigger a provider write.
    std::string pendingLane, pendingStart;
    double pendingDayWidth = 0;
    for (const auto& day : model.timeline.get()) for (const auto& lane : day.lanes) for (const auto& segment : lane.segments)
        if (segment.eventId == moved.id) { pendingLane = lane.id; pendingStart = segment.occurrenceStart; pendingDayWidth = day.width; }
    if (pendingLane.empty()) throw std::runtime_error("Moved event is missing from the week timeline");
    auto pendingDrag = model.eventDragAction(moved.id, pendingStart, pendingLane);
    auto pendingUp = up; pendingUp.local_position = ii::gui::WidgetPoint{8 + pendingDayWidth, 24};
    (void)pendingDrag(down); (void)pendingDrag(pendingUp);
    if (!model.moveConfirmOpen.get()) throw std::runtime_error("Moved external event did not request confirmation");
    const int writesBeforePermissionChange = updateRequests;
    provider->readOnly = true; (void)session->synchronize(account.id, window);
    model.publishExternal(session, account.id, session->calendars(account.id));
    model.confirmTimelineMove();
    if (model.moveConfirmOpen.get() || model.eventSaving.get() || updateRequests != writesBeforePermissionChange ||
        model.dragFeedback.get().find("changed") == std::string::npos)
        throw std::runtime_error("A stale external move sent a write after permissions changed");
    // Read-only metadata appears in the sidebar and blocks the editor.
    model.selectEvent(saved.id); model.editSelectedEvent();
    if (model.eventModalOpen.get() || model.selectedEventEditable.get() || model.status.get().find("read-only") == std::string::npos)
        throw std::runtime_error("Read-only calendar allowed editing");
    const auto sidebar = model.sidebarRows.get();
    if (std::none_of(sidebar.begin(), sidebar.end(), [](const auto& row) { return row.name.find("Read-only") != std::string::npos; }))
        throw std::runtime_error("Read-only calendar was not labeled");
    std::string readonlyLane, readonlyStart;
    for (const auto& day : model.timeline.get()) for (const auto& lane : day.lanes) for (const auto& segment : lane.segments)
        if (segment.eventId == saved.id) { readonlyLane = lane.id; readonlyStart = segment.occurrenceStart; }
    if (readonlyLane.empty()) throw std::runtime_error("Read-only event was not in the week timeline");
    const auto beforeReadonlyDrag = model.workspace->event(saved.id)->range();
    auto readonlyDrag = model.eventDragAction(saved.id, readonlyStart, readonlyLane);
    auto readonlyMove = up; readonlyMove.kind = ii::gui::WidgetInputKind::pointer_move;
    (void)readonlyDrag(down); (void)readonlyDrag(readonlyMove);
    if (!model.dragPreview.get().visible || model.dragPreview.get().valid ||
        model.dragPreview.get().message.find("read-only") == std::string::npos)
        throw std::runtime_error("A read-only drag did not display its rejection");
    (void)readonlyDrag(up);
    if (model.eventSaving.get() || model.moveConfirmOpen.get() || model.workspace->event(saved.id)->range() != beforeReadonlyDrag)
        throw std::runtime_error("A read-only drag started a write");
    provider->readOnly = false; (void)session->synchronize(account.id, window);
    model.publishExternal(session, account.id, session->calendars(account.id));
    const auto staleObjects = session->calendars(account.id);
    model.selectEvent(staleObjects[0].events[0].id); model.editSelectedEvent(); model.eventTitleEdited("Delayed"); model.createEvent();
    if (!model.eventSaving.get()) throw std::runtime_error("Fixture update was not pending");
    model.removeExternal(session, account.id);
    finish({}, staleObjects[0].events[0], staleObjects);
    if (model.eventSaving.get() || !model.workspace->calendars().empty())
        throw std::runtime_error("Retired update republished a disconnected account");
}

// A local edit must be rejected when the selected source changes while the
// modal is open, including when the source is a recurring series.
static void staleLocalEventEdits() {
    using namespace iiCalendarIntegration;
    LoginViewModel model; model.edited("owner"); model.continueLocal();
    model.presentation = std::make_unique<CalendarPresentation>(Date(2026, 11, 26), "UTC");
    const auto calendar = model.workspace->createCalendar("Local");
    CalendarEventDraft draft; draft.calendarId = calendar.id; draft.title = "Original";
    draft.start = "2026-11-26T10:00:00Z"; draft.end = "2026-11-26T11:00:00Z"; draft.zone = "UTC";
    const auto original = model.workspace->createEvent(draft);
    model.refreshCalendar(); model.selectEvent(original.id); model.editSelectedEvent();
    draft.title = "Changed elsewhere"; const auto current = model.workspace->updateEvent(original.id, draft);
    model.eventTitleEdited("Stale draft"); model.createEvent();
    if (!model.eventModalOpen.get() || model.workspace->event(original.id) != std::optional(current) ||
        model.modalMessage.get().find("changed") == std::string::npos)
        throw std::runtime_error("A stale local editor overwrote the current event or discarded its draft");
    model.cancelEvent();
    draft.title = "Series"; draft.repeat = Frequency::Daily; const auto series = model.workspace->createEvent(draft);
    model.refreshCalendar(); model.selectEvent(series.id, "2026-11-27T10:00:00Z"); model.editSelectedEvent();
    auto changed = draft; changed.title = "Changed series"; const auto latest = model.workspace->updateEvent(series.id, changed);
    model.eventTitleEdited("Stale occurrence"); model.createEvent();
    if (!model.eventModalOpen.get() || model.workspace->event(series.id) != std::optional(latest) ||
        model.workspace->allEvents().size() != 2 || model.modalMessage.get().find("changed") == std::string::npos)
        throw std::runtime_error("A stale occurrence editor changed the series or created a detached event");
}

// The confirmation owns the selected snapshot; cancel and conflicts are inert.
static void localDeletion() {
    using namespace iiCalendarIntegration;
    LoginViewModel model; model.edited("owner"); model.continueLocal();
    model.presentation = std::make_unique<CalendarPresentation>(Date(2026, 11, 26), "UTC");
    const auto calendar = model.workspace->createCalendar("Local");
    CalendarEventDraft draft; draft.calendarId = calendar.id; draft.title = "Original"; draft.zone = "UTC";
    draft.start = "2026-11-26T10:00:00Z"; draft.end = "2026-11-26T11:00:00Z";
    const auto item = model.workspace->createEvent(draft);
    model.refreshCalendar(); model.selectEvent(item.id); model.beginDeleteSelected();
    if (!model.deleteConfirmOpen.get() || model.deleteConfirmTitle.get() != "Delete event?") throw std::runtime_error("Event deletion did not require confirmation");
    model.openCalendarModal(); model.openEventModal();
    if (model.calendarModalOpen.get() || model.eventModalOpen.get()) throw std::runtime_error("An unrelated draft displaced the deletion confirmation");
    model.cancelDeleteSelected();
    if (model.deleteConfirmOpen.get() || model.workspace->event(item.id) != std::optional(item)) throw std::runtime_error("Canceling deletion changed the event");
    model.beginDeleteSelected(); draft.title = "Changed elsewhere"; const auto changed = model.workspace->updateEvent(item.id, draft);
    model.confirmDeleteSelected();
    if (!model.deleteConfirmOpen.get() || model.workspace->event(item.id) != std::optional(changed) || model.deleteConfirmError.get().empty())
        throw std::runtime_error("Stale deletion did not preserve the changed event");
    model.cancelDeleteSelected(); model.refreshCalendar(); model.selectEvent(item.id); model.beginDeleteSelected(); model.confirmDeleteSelected();
    if (model.deleteConfirmOpen.get() || model.workspace->event(item.id)) throw std::runtime_error("Confirmed local event was not deleted");
    draft.title = "Series"; draft.repeat = Frequency::Daily; const auto series = model.workspace->createEvent(draft);
    model.refreshCalendar(); model.selectEvent(series.id, "2026-11-27T10:00:00Z"); model.beginDeleteSelected();
    if (!model.deleteConfirmOpen.get() || model.deleteConfirmTitle.get() != "Delete this event only?") throw std::runtime_error("The recurring deletion scope is unclear");
    model.confirmDeleteSelected();
    if (model.deleteConfirmOpen.get() || !model.workspace->event(series.id) || model.workspace->event(series.id)->recurrence.excluded.size() != 1)
        throw std::runtime_error("Deleting an occurrence removed its series or failed to exclude it");
    auto edit = draft; edit.title = "Detached"; edit.start = "2026-11-28T12:00:00Z"; edit.end = "2026-11-28T13:00:00Z";
    const auto detached = model.workspace->updateLocalOccurrence(series.id, Instant::parse("2026-11-28T10:00:00Z"), edit);
    model.refreshCalendar(); model.selectEvent(series.id, "2026-11-26T10:00:00Z"); model.beginDeleteSelected();
    model.chooseDeleteSeries();
    if (!model.deleteConfirmOpen.get() || model.deleteConfirmTitle.get() != "Delete series?" ||
        model.deleteConfirmDetailSecondary.get().find("Edited or completed items") == std::string::npos)
        throw std::runtime_error("Series deletion did not explain its preserved detached items");
    model.confirmDeleteSelected();
    if (model.workspace->event(series.id) || !model.workspace->event(detached.id))
        throw std::runtime_error("Series deletion removed a detached item or left its source");
    draft.title = "Recurring task"; draft.task = true; draft.repeat = Frequency::Daily;
    const auto task = model.workspace->createEvent(draft);
    model.refreshCalendar(); model.selectEvent(task.id, "2026-11-26T10:00:00Z"); model.beginDeleteSelected();
    if (!model.deleteConfirmOpen.get() || model.deleteConfirmTitle.get() != "Delete this task only?")
        throw std::runtime_error("Recurring task deletion did not explain its single occurrence scope");
    model.confirmDeleteSelected();
    const auto remainingTask = model.workspace->event(task.id);
    if (!remainingTask || remainingTask->recurrence.excluded.size() != 1)
        throw std::runtime_error("Deleting one task occurrence changed the wrong scope");
    model.selectEvent(task.id, "2026-11-27T10:00:00Z"); model.beginDeleteSelected(); model.chooseDeleteSeries();
    if (!model.deleteConfirmOpen.get() || model.deleteConfirmTitle.get() != "Delete task series?")
        throw std::runtime_error("Recurring task series did not get a separate confirmation");
    model.confirmDeleteSelected();
    if (model.workspace->event(task.id)) throw std::runtime_error("Recurring task series was not deleted");
}

static void inclusiveAllDayDates() {
    using namespace iiCalendarIntegration;
    LoginViewModel model; model.edited("owner"); model.continueLocal();
    model.presentation = std::make_unique<CalendarPresentation>(Date(2024, 2, 28), "UTC");
    model.calendarEdited("Dates"); model.createCalendar();
    const auto calendar = model.calendars.get().front(); model.refreshCalendar();
    model.openEventModal(); model.eventTitleEdited("Leap days"); model.eventAllDayEdited(true);
    model.eventStartEdited("2024-02-28"); model.eventEndEdited("2024-02-29"); model.createEvent();
    const auto created = model.workspace->allEvents();
    if (created.size() != 1 || std::get<AllDaySchedule>(created.front().schedule).end != Date(2024, 3, 1))
        throw std::runtime_error("The leap-day inclusive end was not preserved in storage: " + std::to_string(created.size()) + " " + model.modalMessage.get());
    model.selectEvent(created.front().id); model.editSelectedEvent();
    if (model.eventStart.get() != "2024-02-28" || model.eventEnd.get() != "2024-02-29")
        throw std::runtime_error("The editor displayed the wrong last date across February");
    model.cancelEvent(); model.openEventModal(); model.eventTitleEdited("Invalid range"); model.eventAllDayEdited(true);
    model.eventStartEdited("2024-03-01"); model.eventEndEdited("2024-02-29"); model.createEvent();
    if (!model.eventModalOpen.get() || model.modalMessage.get().empty() || model.workspace->allEvents().size() != 1)
        throw std::runtime_error("An inverted all-day range did not remain an editable error");
    model.cancelEvent(); model.openEventModal();
    model.eventStartEdited("2024-02-28 23:00"); model.eventEndEdited("2024-02-29 00:00"); model.eventAllDayEdited(true);
    if (model.eventStart.get() != "2024-02-28" || model.eventEnd.get() != "2024-02-28")
        throw std::runtime_error("A midnight end incorrectly included the following day");
    model.eventAllDayEdited(false);
    if (model.eventStart.get() != "2024-02-28 09:00" || model.eventEnd.get() != "2024-02-28 10:00")
        throw std::runtime_error("Returning to timed mode changed the selected day");
    model.cancelEvent();
    CalendarEventDraft draft; draft.calendarId = calendar.id; draft.title = "Recurring all day"; draft.zone = "UTC";
    draft.start = "2024-02-28"; draft.end = "2024-03-01"; draft.allDay = true; draft.repeat = Frequency::Daily;
    const auto series = model.workspace->createEvent(draft);
    model.selectDate("2024-02-29"); model.selectEvent(series.id, "2024-02-29T00:00:00Z"); model.editSelectedEvent();
    if (!model.eventModalOpen.get() || model.eventStart.get() != "2024-02-29" || model.eventEnd.get() != "2024-03-01")
        throw std::runtime_error("The recurring editor did not show the selected occurrence's inclusive range");
    model.eventTitleEdited("One occurrence"); model.createEvent();
    const auto saved = model.workspace->allEvents();
    const auto detached = std::ranges::find_if(saved, [](const auto& event) { return event.title == "One occurrence"; });
    if (detached == saved.end() || std::get<AllDaySchedule>(detached->schedule).end != Date(2024, 3, 2))
        throw std::runtime_error("The recurring all-day occurrence changed length when saved");
}

static void recurringTaskCompletion() {
    using namespace iiCalendarIntegration;
    LoginViewModel model; model.edited("owner"); model.continueLocal();
    model.presentation = std::make_unique<CalendarPresentation>(Date(2026, 11, 26), "UTC");
    const auto calendar = model.workspace->createCalendar("Tasks");
    CalendarEventDraft draft; draft.calendarId = calendar.id; draft.title = "Repeated"; draft.zone = "UTC";
    draft.start = "2026-11-26T10:00:00Z"; draft.end = "2026-11-26T11:00:00Z"; draft.task = true; draft.repeat = Frequency::Daily;
    const auto source = model.workspace->createEvent(draft); model.refreshCalendar();
    const std::string occurrence = "2026-11-27T10:00:00Z";
    model.selectEvent(source.id, occurrence); model.taskAction(source.id, occurrence)(true);
    const auto all = model.workspace->allEvents();
    const auto done = std::ranges::find_if(all, [&](const auto& item) { return item.id != source.id; });
    if (done == all.end() || done->status != EventStatus::Completed || model.workspace->event(source.id)->status == EventStatus::Completed ||
        model.workspace->event(source.id)->recurrence.excluded.size() != 1)
        throw std::runtime_error("Checking one recurring task completed the whole series");
    model.taskAction(done->id, "")(false);
    if (model.workspace->event(done->id)->status == EventStatus::Completed || model.workspace->event(source.id)->recurrence.excluded.size() != 1)
        throw std::runtime_error("Reopening one completed task changed its series");
    const std::string hidden = "2026-11-28T10:00:00Z";
    model.workspace->setEventHidden(source.id, hidden, true); const auto before = model.workspace->event(source.id);
    model.taskAction(source.id, hidden)(true);
    if (model.workspace->event(source.id) != before || model.workspace->allEvents().size() != 2 ||
        model.workspaceMessage.get().find("Unhide") == std::string::npos)
        throw std::runtime_error("A hidden task completion failed to preserve metadata and explain the error");
}

static void savedTaskWithRefreshFailure() {
    using namespace iiCalendarIntegration;
    LoginViewModel model; model.edited("owner"); model.continueLocal();
    model.presentation = std::make_unique<CalendarPresentation>(Date(2026, 11, 26), "UTC");
    const auto calendar = model.workspace->createCalendar("Tasks");
    CalendarEventDraft draft; draft.calendarId = calendar.id; draft.title = "Saved task"; draft.zone = "UTC";
    draft.start = "2026-11-26T10:00:00Z"; draft.end = "2026-11-26T11:00:00Z"; draft.task = true;
    const auto task = model.workspace->createEvent(draft);
    model.gridWidth.set(0); model.taskAction(task.id)(true);
    if (model.workspace->event(task.id)->status != EventStatus::Completed ||
        model.workspaceMessage.get().find("saved") == std::string::npos ||
        model.workspaceMessage.get().find("refresh") == std::string::npos)
        throw std::runtime_error("A committed task was reported as a failed write after projection failed");
}
// Editing a local recurring event starts from the clicked occurrence's time.
static void localOccurrenceEdit() {
    using namespace iiCalendarIntegration;
    LoginViewModel model; model.edited("owner"); model.continueLocal();
    model.presentation = std::make_unique<CalendarPresentation>(Date(2026, 11, 26), "UTC");
    const auto calendar = model.workspace->createCalendar("Local");
    CalendarEventDraft draft; draft.calendarId = calendar.id; draft.title = "Series"; draft.zone = "UTC";
    draft.start = "2026-11-25T10:00:00Z"; draft.end = "2026-11-25T11:00:00Z"; draft.repeat = Frequency::Daily;
    const auto master = model.workspace->createEvent(draft);
    model.refreshCalendar(); model.selectEvent(master.id, "2026-11-26T10:00:00Z"); model.editSelectedEvent();
    if (!model.eventModalOpen.get() || !model.eventOccurrenceEditing.get() || model.eventStart.get().find("2026-11-26") != 0)
        throw std::runtime_error("The local occurrence editor used the series start");
    model.eventTitleEdited("Only today"); model.createEvent();
    const auto events = model.workspace->allEvents();
    if (events.size() != 2 || model.workspace->event(master.id)->title != "Series" ||
        model.workspace->event(master.id)->recurrence.excluded.size() != 1 ||
        std::none_of(events.begin(), events.end(), [](const auto& e) { return e.title == "Only today"; }))
        throw std::runtime_error("The local edit changed the series instead of one occurrence");
    model.weekMode();
    std::string recurringLane, recurringStart;
    for (const auto& day : model.timeline.get()) for (const auto& lane : day.lanes) for (const auto& segment : lane.segments)
        if (segment.eventId == master.id && segment.occurrenceStart == "2026-11-27T10:00:00Z") {
            recurringLane = lane.id; recurringStart = segment.occurrenceStart;
        }
    if (recurringLane.empty()) throw std::runtime_error("The recurring occurrence was not in the week view");
    auto occurrenceDrag = model.eventDragAction(master.id, recurringStart, recurringLane);
    ii::gui::WidgetInput press; press.kind = ii::gui::WidgetInputKind::pointer_down; press.buttons = 1; press.local_position = ii::gui::WidgetPoint{8, 8};
    ii::gui::WidgetInput move; move.kind = ii::gui::WidgetInputKind::pointer_move; move.local_position = ii::gui::WidgetPoint{8, 24};
    ii::gui::WidgetInput release; release.kind = ii::gui::WidgetInputKind::pointer_up; release.local_position = ii::gui::WidgetPoint{8, 24};
    (void)occurrenceDrag(press); (void)occurrenceDrag(move);
    ii::gui::WidgetInput cancel; cancel.kind = ii::gui::WidgetInputKind::pointer_cancel; cancel.device_id = 1;
    (void)occurrenceDrag(cancel);
    if (!model.dragPreview.get().visible) throw std::runtime_error("Another pointer cancelled the active drag");
    cancel.device_id = 0; (void)occurrenceDrag(cancel); (void)occurrenceDrag(release);
    if (model.dragPreview.get().visible || model.moveConfirmOpen.get() ||
        model.workspace->event(master.id)->recurrence.excluded.size() != 1)
        throw std::runtime_error("A cancelled gesture left a preview or changed the series");
    (void)occurrenceDrag(press); (void)occurrenceDrag(move);
    auto missingPosition = release; missingPosition.local_position.reset();
    (void)occurrenceDrag(missingPosition);
    if (model.dragPreview.get().visible || model.moveConfirmOpen.get() ||
        model.workspace->event(master.id)->recurrence.excluded.size() != 1)
        throw std::runtime_error("A release without coordinates left a preview or changed the series");
    (void)occurrenceDrag(press); (void)occurrenceDrag(move); model.refreshCalendar(); (void)occurrenceDrag(release);
    if (model.dragPreview.get().visible || model.moveConfirmOpen.get() ||
        model.workspace->event(master.id)->recurrence.excluded.size() != 1)
        throw std::runtime_error("A refreshed calendar allowed a stale drag to commit");
    (void)occurrenceDrag(press); (void)occurrenceDrag(move);
    if (!model.dragPreview.get().visible || !model.dragPreview.get().valid ||
        model.dragPreview.get().message.find("This event only") == std::string::npos)
        throw std::runtime_error("A recurring drag did not preview its single-event scope");
    (void)occurrenceDrag(release);
    if (!model.moveConfirmOpen.get() || model.workspace->event(master.id)->recurrence.excluded.size() != 1)
        throw std::runtime_error("A local occurrence was changed before confirmation");
    model.cancelTimelineMove();
    (void)occurrenceDrag(press); (void)occurrenceDrag(move); (void)occurrenceDrag(release); model.confirmTimelineMove();
    const auto movedEvents = model.workspace->allEvents();
    if (model.moveConfirmOpen.get() || model.workspace->event(master.id)->recurrence.excluded.size() != 2 ||
        std::none_of(movedEvents.begin(), movedEvents.end(), [](const auto& item) {
            return item.title == "Series" && item.recurrence == RecurrenceRule{} && item.range() &&
                item.range()->start == Instant::parse("2026-11-27T10:15:00Z");
        })) throw std::runtime_error("The confirmed move did not detach only the chosen local occurrence");
    recurringLane.clear(); recurringStart.clear();
    for (const auto& day : model.timeline.get()) for (const auto& lane : day.lanes) for (const auto& segment : lane.segments)
        if (segment.eventId == master.id && segment.occurrenceStart == "2026-11-28T10:00:00Z") {
            recurringLane = lane.id; recurringStart = segment.occurrenceStart;
        }
    if (recurringLane.empty()) throw std::runtime_error("The next recurring occurrence was not available");
    auto staleDrag = model.eventDragAction(master.id, recurringStart, recurringLane);
    (void)staleDrag(press); (void)staleDrag(move); (void)staleDrag(release);
    if (!model.moveConfirmOpen.get()) throw std::runtime_error("The next recurring move did not request confirmation");
    auto changedDraft = draft; changedDraft.title = "Changed elsewhere"; changedDraft.repeat.reset();
    model.workspace->updateEvent(master.id, changedDraft);
    model.confirmTimelineMove();
    if (model.moveConfirmOpen.get() || model.workspace->event(master.id)->title != "Changed elsewhere" ||
        model.workspace->event(master.id)->recurrence.excluded.size() != 2 ||
        model.dragFeedback.get().find("changed") == std::string::npos)
        throw std::runtime_error("A stale occurrence confirmation overwrote a changed event");
    CalendarEventDraft allDay; allDay.calendarId = calendar.id; allDay.title = "All day"; allDay.zone = "UTC";
    allDay.start = "2026-11-26"; allDay.end = "2026-11-28"; allDay.allDay = true;
    const auto item = model.workspace->createEvent(allDay); model.refreshCalendar(); model.weekMode();
    const auto days = model.timeline.get();
    const auto day = std::find_if(days.begin(), days.end(), [](const auto& value) { return value.id == "2026-11-26"; });
    if (day == days.end()) throw std::runtime_error("All-day origin is missing");
    auto drag = model.allDayDragAction(item.id, {}, day->id);
    ii::gui::WidgetInput down; down.kind = ii::gui::WidgetInputKind::pointer_down; down.buttons = 1; down.local_position = ii::gui::WidgetPoint{8, 8};
    ii::gui::WidgetInput up; up.kind = ii::gui::WidgetInputKind::pointer_up; up.local_position = ii::gui::WidgetPoint{8 + day->width, 8};
    (void)drag(down); (void)drag(up);
    const auto moved = std::get<AllDaySchedule>(model.workspace->event(item.id)->schedule);
    if (moved.start != Date(2026, 11, 27) || moved.end != Date(2026, 11, 29))
        throw std::runtime_error("All-day drag did not preserve the exclusive date span");
    (void)drag(down); model.signOut(); (void)drag(up);
    if (model.localActive.get()) throw std::runtime_error("A late drag revived a retired workspace");
}
// Failures and their cooldown are owned by one account. This uses isolated
// in-memory providers and manually delivered worker completions only.
static void failedRefreshDoesNotBlockOtherAccounts() {
    using namespace iiCalendarIntegration;
    LoginViewModel model;
    const TimeRange initial{Instant::parse("2026-01-01T00:00:00Z"), Instant::parse("2027-01-01T00:00:00Z")};
    model.openExternalWorkspace({"example.daymark", "owner", "device"});
    auto first = model.externalSession;
    const auto google = first->connect({"first", "google", "Google"}, std::make_shared<WritableExternalFixture>("google"), initial);
    model.publishExternal(first, google.id, first->calendars(google.id));
    model.openExternalWorkspace({"example.daymark", "owner", "device"});
    auto second = model.externalSession;
    const auto microsoft = second->connect({"second", "microsoft", "Microsoft"}, std::make_shared<WritableExternalFixture>("microsoft"), initial);
    model.publishExternal(second, microsoft.id, second->calendars(microsoft.id));
    struct Pending { std::shared_ptr<CalendarSession> session; std::string account; TimeRange window; ExternalRefreshCompletion done; };
    std::vector<Pending> pending;
    model.setExternalRefreshRequest([&](auto session, auto account, auto window, bool, auto done) {
        pending.push_back({std::move(session), std::move(account), window, std::move(done)});
    });
    model.selectDate("2032-01-01");
    if (pending.size() != 2) throw std::runtime_error("Both accounts were not scheduled");
    auto failed = std::find_if(pending.begin(), pending.end(), [&](const auto& item) { return item.account == google.id; });
    auto healthy = std::find_if(pending.begin(), pending.end(), [&](const auto& item) { return item.account == microsoft.id; });
    if (failed == pending.end() || healthy == pending.end()) throw std::runtime_error("Account refreshes were not isolated");
    const auto fail = failed->done;
    const auto success = healthy->done;
    const auto healthyWindow = healthy->window;
    fail(ExternalCalendarErrorCode::Transport, {}, {}, false);
    success({}, second->synchronize(microsoft.id, healthyWindow), {}, false);
    pending.clear();
    model.selectDate("2036-01-01");
    if (pending.size() != 1 || pending.front().account != microsoft.id)
        throw std::runtime_error("A failed account blocked another account or retried during its cooldown");
}

int main(){
    failedRefreshDoesNotBlockOtherAccounts();
    {
        const auto root = std::filesystem::path(__FILE__).parent_path().parent_path() / "resources/tests";
        const auto directory = root / ("daymark-shared-ui-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
        if (!std::filesystem::create_directory(directory)) throw std::runtime_error("Cannot prepare shared UI fixture");
        struct Guard { std::filesystem::path path; ~Guard() { std::error_code error; std::filesystem::remove_all(path, error); } } guard{directory};
        const auto file = directory / "workspace.sqlite";
        LoginViewModel gui;
        gui.setWorkspaceFactory([file](std::string owner) { return std::make_shared<CalendarWorkspace>(std::move(owner), file); });
        gui.startLocalWorkspace();
        CalendarWorkspace agent("daymark-local", file);
        const auto calendar = agent.createCalendar("Agent calendar");
        CalendarEventDraft draft; draft.calendarId = calendar.id; draft.title = "Agent event";
        draft.start = "2026-11-26T10:00:00Z"; draft.end = "2026-11-26T11:00:00Z";
        const auto created = agent.createEvent(draft);
        gui.synchronizeWorkspace();
        if (gui.calendars.get().size() != 1 || !gui.workspace->event(created.id))
            throw std::runtime_error("GUI did not publish a durable agent change");
        gui.openEventModal(); gui.eventTitleEdited("Unfinished draft");
        draft.title = "Changed elsewhere"; (void)agent.updateEvent(created.id, draft, created.revision);
        gui.synchronizeWorkspace();
        if (!gui.eventModalOpen.get() || gui.eventTitle.get() != "Unfinished draft")
            throw std::runtime_error("Agent refresh displaced a GUI draft");
        gui.cancelEvent(); gui.synchronizeWorkspace();
        if (!gui.workspace->event(created.id) || gui.workspace->event(created.id)->title != "Changed elsewhere")
            throw std::runtime_error("Deferred agent changes were not published after closing the draft");
    }
    // A fresh workspace stays empty until its owner explicitly creates a
    // calendar; afterward both types of item remain usable without an account.
    for (const bool task : {false, true}) {
        LoginViewModel fresh;
        fresh.requireServerAccounts();
        fresh.startLocalWorkspace();
        if (!fresh.workspace || !fresh.workspace->calendars().empty() || !fresh.sidebarRows.get().empty())
            throw std::runtime_error("Fresh workspace fixture was not empty");
        if (task) fresh.openTaskModal(); else fresh.openEventModal();
        if (fresh.eventModalOpen.get() || !fresh.workspace->calendars().empty() ||
            fresh.workspaceMessage.get().find("calendar") == std::string::npos)
            throw std::runtime_error("An item action implicitly created a local calendar");
        fresh.calendarEdited("Personal"); fresh.createCalendar();
        if (task) fresh.openTaskModal(); else fresh.openEventModal();
        if (!fresh.eventModalOpen.get() || fresh.workspace->calendars().size() != 1 ||
            fresh.eventCalendar.get().empty())
            throw std::runtime_error("First item did not open with the explicitly created calendar");
        fresh.eventTitleEdited(task ? "First task" : "First event");
        fresh.createEvent();
        if (fresh.eventModalOpen.get() || fresh.workspace->allEvents().size() != 1 ||
            (fresh.workspace->allEvents().front().kind == iiCalendarIntegration::EventKind::Task) != task)
            throw std::runtime_error("First item was not saved in the new Daymark calendar");
    }
    {
        LoginViewModel finder; finder.requireServerAccounts(); finder.startLocalWorkspace();
        finder.toggleFreeTime();
        if (!finder.findingFreeTime.get() || !finder.workspace->calendars().empty() ||
            finder.freeTimeMessage.get().find("Add a writable calendar") == std::string::npos)
            throw std::runtime_error("Free-time search created a calendar or omitted the missing-destination message");
    }
    {
        LoginViewModel searchable; searchable.requireServerAccounts(); searchable.startLocalWorkspace();
        searchable.calendarEdited("Personal"); searchable.createCalendar();
        searchable.openEventModal(); searchable.eventTitleEdited("Dentist checkup");
        searchable.eventNotesEdited("Bring insurance card"); searchable.eventTagsEdited("health, annual");
        searchable.eventStartEdited("2026-11-27 10:00"); searchable.eventEndEdited("2026-11-27 11:00");
        searchable.createEvent();
        searchable.calendarSearchEdited("INSURANCE");
        if (searchable.calendarSearchResults.get().size() != 1 || searchable.calendarSearchResults.get().front().title != "Dentist checkup")
            throw std::runtime_error("Search did not find local item notes case-insensitively");
        searchable.calendarSearchEdited("health");
        if (searchable.calendarSearchResults.get().size() != 1)
            throw std::runtime_error("Search did not find local item tags");
        searchable.calendarSearchResultAction(searchable.calendarSearchResults.get().front().id)();
        if (!searchable.hasSelectedEvent.get()) throw std::runtime_error("Search result did not select its event");
    }
    {
        using namespace iiCalendarIntegration;
        class ICloudDateFixture final : public ExternalCalendarProvider {
        public:
            std::string id() const override { return "icloud"; }
            std::vector<RemoteCalendar> calendars() override { return {{"cloud", "iCloud", {}, {}, "Asia/Seoul"}}; }
            std::vector<Event> events(const RemoteCalendar&, TimeRange) override {
                Event item; item.id = "date-only"; item.title = "All-day";
                item.schedule = AllDaySchedule{Date(2026, 11, 25), Date(2026, 11, 26), "Asia/Seoul"};
                return {item};
            }
        };
        LoginViewModel model; model.startLocalWorkspace();
        model.openExternalWorkspace({"example.daymark", "owner", "device"});
        const auto session = model.externalSession;
        const auto account = session->connect({"cloud", "icloud", "iCloud"}, std::make_shared<ICloudDateFixture>(),
            TimeRange{Instant::parse("2026-11-01T00:00:00Z"), Instant::parse("2026-12-01T00:00:00Z")});
        model.publishExternal(session, account.id, session->calendars(account.id));
        auto preferences = model.viewPreferences.get();
        preferences.overrideDisplayTimeZone = true; preferences.displayTimeZone = "America/Los_Angeles";
        if (!model.applyViewPreferences(preferences)) throw std::runtime_error("Could not set the iCloud display-zone fixture");
        model.selectDate("2026-11-25");
        bool onDate = false, onPrevious = false;
        for (const auto& day : model.timeline.get()) for (const auto& item : day.allDayEvents) if (item.title == "All-day") {
            if (day.id == "2026-11-25") onDate = true;
            if (day.id == "2026-11-24") onPrevious = true;
        }
        if (!onDate || onPrevious) throw std::runtime_error("A date-only iCloud event shifted after changing the display zone");
    }
    {
        LoginViewModel replaced;
        replaced.startLocalWorkspace();
        const auto original = replaced.workspace;
        replaced.edited("replacement-owner"); replaced.continueLocal();
        bool rejected = false;
        try { replaced.reserveRestoredWorkspace({"legacy", "previous-owner", "device"}); }
        catch (const std::invalid_argument&) { rejected = true; }
        if (!rejected || !replaced.localActive.get() || replaced.workspace == original)
            throw std::runtime_error("A retired startup workspace accepted a saved external identity");
    }
    {
        LoginViewModel local;
        local.startLocalWorkspace();
        const auto retained = local.workspace;
        local.setForgetCredentialsRequest([] { throw std::runtime_error("fixture credential error"); });
        local.disconnectAccounts();
        if (!local.localActive.get() || local.workspace != retained ||
            local.workspaceMessage.get().find("could not be removed") == std::string::npos)
            throw std::runtime_error("Credential removal failure hid the local workspace or its error");
    }
    {
        LoginViewModel local;
        local.startLocalWorkspace();
        local.calendarEdited("Personal"); local.createCalendar();
        local.openEventModal(); local.eventTitleEdited("Draft while signing out");
        if (!local.eventModalOpen.get()) throw std::runtime_error("Could not open the local draft fixture");
        local.disconnectAccounts();
        if (!local.localActive.get() || !local.eventModalOpen.get() || local.eventTitle.get() != "Draft while signing out")
            throw std::runtime_error("Signing out discarded a local event draft");
        local.createEvent();
        if (local.eventModalOpen.get() || local.workspace->allEvents().size() != 1 ||
            local.workspace->allEvents().front().title != "Draft while signing out")
            throw std::runtime_error("The local event draft could not be saved after signing out");
    }
    {
        LoginViewModel local;
        local.startLocalWorkspace();
        local.calendarEdited("Personal"); local.createCalendar();
        const auto localId = local.calendars.get().front().id;
        local.openExternalWorkspace({"example.daymark", "owner", "device"});
        const auto session = local.externalSession;
        const auto provider = std::make_shared<WritableExternalFixture>("fixture");
        const auto account = session->connect({"remote", "fixture", "Remote account"}, provider);
        local.publishExternal(session, account.id, session->calendars(account.id));
        const auto calendars = local.calendars.get();
        const auto remote = std::find_if(calendars.begin(), calendars.end(), [&](const auto& item) { return item.accountId == account.id; });
        if (remote == calendars.end()) throw std::runtime_error("Could not open the connected draft fixture");
        local.openEventModal(); local.eventCalendarChosen(static_cast<int>(remote - calendars.begin()) + 1);
        local.eventTitleEdited("Draft for disconnected account");
        local.disconnectAccounts();
        if (!local.eventModalOpen.get() || local.eventTitle.get() != "Draft for disconnected account" ||
            local.modalMessage.get().find("disconnected") == std::string::npos)
            throw std::runtime_error("Signing out hid the connected draft or did not explain its destination");
        local.createEvent();
        if (!local.eventModalOpen.get() || !local.workspace->events(localId).empty() || provider->eventWrites)
            throw std::runtime_error("A disconnected draft was silently saved to another calendar");
        local.eventCalendarChosen(1); local.createEvent();
        if (local.eventModalOpen.get() || local.workspace->events(localId).size() != 1)
            throw std::runtime_error("A disconnected draft could not be saved after choosing a local destination");
    }
    {
        using namespace iiCalendarIntegration;
        // Isolate historical multi-alert data under resources and own its lifetime.
        const auto root = std::filesystem::path(__FILE__).parent_path().parent_path() / "resources/tests";
        const auto directory = root / ("daymark-alerts-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
        if (!std::filesystem::create_directory(directory)) throw std::runtime_error("Cannot prepare alert fixture");
        struct Guard { std::filesystem::path path; ~Guard() { std::error_code error; std::filesystem::remove_all(path, error); } } guard{directory};
        const auto file = directory / "workspace.sqlite";
        std::string id;
        {
            CalendarWorkspace workspace("owner", file); const auto calendar = workspace.createCalendar("Personal");
            CalendarEventDraft draft; draft.calendarId = calendar.id; draft.title = "Two alerts"; draft.zone = "UTC";
            draft.start = "2026-11-26T10:00:00Z"; draft.end = "2026-11-26T11:00:00Z"; draft.alertMinutes = 10;
            id = workspace.createEvent(draft).id;
        }
        {
            sqlite3* raw = nullptr;
            if (sqlite3_open(file.string().c_str(), &raw) != SQLITE_OK) throw std::runtime_error("Cannot open alert fixture");
            auto connection = std::shared_ptr<sqlite3>(raw, [](sqlite3* db) { sqlite3_close_v2(db); });
            Store store(connection); auto legacy = store.get(id);
            if (!legacy) throw std::runtime_error("Alert fixture event was not stored");
            legacy->alarms.push_back({Duration(1200)}); (void)store.put(*legacy, legacy->revision);
        }
        LoginViewModel model;
        model.setWorkspaceFactory([file](std::string owner) { return std::make_shared<CalendarWorkspace>(std::move(owner), file); });
        model.edited("owner"); model.continueLocal();
        model.presentation = std::make_unique<CalendarPresentation>(Date(2026, 11, 26), "UTC");
        model.refreshCalendar(); model.selectEvent(id); model.editSelectedEvent();
        if (!model.eventModalOpen.get() || model.eventAlertHint.get().empty())
            throw std::runtime_error("The existing alerts or their replacement scope were not shown");
        model.eventTitleEdited("Unrelated title edit"); model.createEvent();
        const auto preserved = model.workspace->event(id);
        if (!preserved || preserved->alarms.size() != 2 || preserved->alarms[0].beforeStart != Duration(600) ||
            preserved->alarms[1].beforeStart != Duration(1200))
            throw std::runtime_error("An unrelated edit discarded existing alerts");
        model.editSelectedEvent(); model.eventAlertChosen(4); model.createEvent();
        const auto replaced = model.workspace->event(id);
        if (!replaced || replaced->alarms.size() != 1 || replaced->alarms.front().beforeStart != Duration(900))
            throw std::runtime_error("Changing the alert did not replace the existing alerts explicitly");
    }
    {
        using namespace iiCalendarIntegration;
        LoginViewModel model; std::vector<CalendarNotificationPlan> plans;
        model.setNotificationRequest([&](CalendarNotificationPlan plan, auto done) { plans.push_back(std::move(plan)); done(true, ""); });
        model.edited("owner"); model.continueLocal(); model.calendarEdited("Work"); model.createCalendar();
        CalendarEventDraft draft; draft.calendarId = model.workspace->calendars().front().id; draft.title = "Alarm"; draft.zone = "UTC";
        const auto start = Clock::sample().wallTime + Duration(7200); draft.start = start.toString(); draft.end = (start + Duration(3600)).toString();
        draft.alertMinutes = 10; const auto event = model.workspace->createEvent(draft); model.refreshCalendar();
        if (plans.empty() || plans.back().items.size() != 1 || plans.back().items.front().title != "Alarm")
            throw std::runtime_error("Saved calendar alert was not sent to the system planner");
        model.workspace->deleteLocalItem(event.id, {}, event.revision); model.refreshCalendar();
        if (!plans.back().items.empty()) throw std::runtime_error("Deleting an event did not cancel its planned notification");
    }
    {
        using namespace iiCalendarIntegration;
        LoginViewModel model; std::vector<CalendarNotificationPlan> plans;
        std::vector<std::function<void(bool, std::string)>> completions;
        model.setNotificationRequest([&](auto plan, auto done) { plans.push_back(std::move(plan)); completions.push_back(std::move(done)); });
        model.edited("owner"); model.continueLocal(); model.calendarEdited("Work"); model.createCalendar();
        CalendarEventDraft draft; draft.calendarId = model.workspace->calendars().front().id; draft.title = "Queued"; draft.zone = "UTC";
        const auto start = Clock::sample().wallTime + Duration(7200); draft.start = start.toString(); draft.end = (start + Duration(3600)).toString();
        draft.alertMinutes = 10; const auto event = model.workspace->createEvent(draft); model.refreshCalendar();
        if (plans.size() != 1 || !plans.front().items.empty()) throw std::runtime_error("Concurrent reminder plans were not coalesced");
        auto first = completions.front(); first(true, "");
        if (plans.size() != 2 || plans.back().items.size() != 1) throw std::runtime_error("Latest reminder plan was not scheduled after the previous one");
        model.workspace->deleteLocalItem(event.id, {}, event.revision); model.refreshCalendar();
        auto second = completions.back(); second(true, "");
        if (plans.size() != 3 || !plans.back().items.empty()) throw std::runtime_error("A deleted event left a stale queued reminder");
        auto final = completions.back(); final(true, "");
    }
    {
        using namespace iiCalendarIntegration;
        LoginViewModel model; model.openExternalWorkspace({"example.daymark", "owner", "device"});
        auto session = model.externalSession;
        auto account = session->connect({"tasks", "google", "Google"}, std::make_shared<WritableExternalFixture>("google"));
        model.publishExternal(session, account.id, session->calendars(account.id));
        RemoteTask task; task.id = "scoped-task"; task.remoteId = "task"; task.accountId = account.id;
        task.listId = "list"; task.listTitle = "Work"; task.title = "Original"; task.description = "Keep"; task.version = "v1";
        model.publishExternalTasks(session, account.id, {task});
        model.connectedTaskPersonalAction(account.id, task.listId, task.id)();
        model.personalPriorityEdited("1"); model.personalProgressEdited("40"); model.personalDeadlineEdited("2026-12-01T18:00:00Z");
        model.personalTagsEdited("personal"); model.savePersonalDetails();
        const auto own = model.workspace->personalDetails(calendarHiddenTask(account.id, task.listId, task.id));
        if (model.personalDialogOpen.get() || own.priority != 1 || own.progress != 40 || own.tags != std::vector<std::string>{"personal"} ||
            model.connectedTasks.get().front().detail.find("40%") == std::string::npos)
            throw std::runtime_error("Connected task personal details were not saved and shown");
        std::optional<ExternalTaskMutationRequest> request; ExternalTaskMutationCompletion done;
        model.setExternalTaskMutationRequest([&](auto value, auto completion) { request = std::move(value); done = std::move(completion); });
        model.connectedTaskCompletionAction(account.id, task.listId, task.id)();
        if (!request || !request->change.completed || !*request->change.completed || !model.connectedTaskSaving.get())
            throw std::runtime_error("Connected task completion did not target the loaded task");
        auto completed = task; completed.completed = true; completed.version = "v2";
        done({}, completed);
        if (model.connectedTaskSaving.get() || model.connectedTasks.get().empty() || !model.connectedTasks.get()[0].completed)
            throw std::runtime_error("Confirmed connected task completion was not published");
        model.beginConnectedTaskEdit(account.id, task.listId, task.id);
        model.connectedTaskDueEdited("2026-12-05T10:00:00Z"); model.confirmConnectedTask();
        if (model.connectedTaskSaving.get() || model.connectedTaskError.get().find("only a scheduled date") == std::string::npos)
            throw std::runtime_error("Google task time was not rejected before writing");
        model.connectedTaskDueEdited("");
        model.connectedTaskTitleEdited("Edited"); model.confirmConnectedTask();
        if (!request || request->expected.version != "v2" || request->change.title != "Edited")
            throw std::runtime_error("Connected task edit lost its snapshot");
        done(ExternalCalendarErrorCode::Conflict, {});
        if (!model.connectedTaskDialogOpen.get() || model.connectedTaskError.get().empty() || model.connectedTaskCanSubmit.get())
            throw std::runtime_error("A stale connected task edit was not preserved");
        model.cancelConnectedTask(); model.beginConnectedTaskDelete(account.id, task.listId, task.id);
        model.confirmConnectedTask();
        if (!request->deleting || request->expected.version != "v2") throw std::runtime_error("Task deletion lost its scope");
        done({}, {});
        if (model.connectedTaskDialogOpen.get() || !model.connectedTasks.get().empty())
            throw std::runtime_error("Confirmed connected task deletion was not published");
    }
    {
        using namespace iiCalendarIntegration;
        LoginViewModel model; model.openExternalWorkspace({"example.daymark", "owner", "device"});
        auto session = model.externalSession;
        auto account = session->connect({"device", "apple", "Device"}, std::make_shared<WritableExternalFixture>("apple"));
        model.publishExternal(session, account.id, session->calendars(account.id));
        RemoteTask task; task.id = "series"; task.remoteId = "remote"; task.accountId = account.id;
        task.listId = "list"; task.title = "Weekly"; task.version = "v1"; task.recurring = true;
        task.repeat = Frequency::Weekly; task.dueDate = Date(2026, 12, 1);
        model.publishExternalTasks(session, account.id, {task});
        std::optional<ExternalTaskMutationRequest> request;
        model.setExternalTaskMutationRequest([&](auto value, auto) { request = std::move(value); });
        model.beginConnectedTaskEdit(account.id, task.listId, task.id);
        if (!model.connectedTaskDialogOpen.get() || model.connectedTaskDue.get() != "2026-12-01" || model.connectedTaskRepeatIndex.get() != 2)
            throw std::runtime_error("Repeating task schedule was not displayed for editing");
        model.connectedTaskDueEdited("2026-12-05"); model.connectedTaskRepeatChosen(1); model.confirmConnectedTask();
        if (!request || !request->change.due || request->change.due->date != Date(2026, 12, 5) ||
            request->change.repeat != Frequency::Daily || !request->change.confirmSeries)
            throw std::runtime_error("Task schedule and series confirmation were not sent together");
    }
    {
        using namespace iiCalendarIntegration;
        class DeviceWithSource final : public ExternalCalendarProvider {
        public:
            std::string id() const override { return "apple"; }
            std::vector<RemoteCalendar> calendars() override {
                RemoteCalendar calendar{"calendar", "Calendar"}; calendar.sourceId = "calendar-source"; return {calendar};
            }
            std::vector<Event> events(const RemoteCalendar&, TimeRange) override { return {}; }
        };
        LoginViewModel model; model.edited("owner"); model.continueLocal();
        model.workspace->setReminderSource("calendar-source", "reminder-source");
        std::string restoredAccount, restoredSource; ExternalTaskSourceCompletion restored;
        model.setExternalTaskSourceRequest([&](auto, auto account, auto source, auto done) {
            restoredAccount = std::move(account); restoredSource = std::move(source); restored = std::move(done);
        });
        model.openExternalWorkspace({"example.daymark", "owner", "device"});
        auto session = model.externalSession;
        const auto account = session->connect({"device", "apple", "Device"}, std::make_shared<DeviceWithSource>());
        model.publishExternal(session, account.id, {}, "calendar-source");
        if (!restored || restoredAccount != account.id || restoredSource != "reminder-source")
            throw std::runtime_error("Saved reminder source was not restored for its calendar source");
        restored({});
        if (!model.hasLinkedReminderSource(account.id)) throw std::runtime_error("Restored reminder source was lost");
    }
    {
        using namespace iiCalendarIntegration;
        class Deletable final : public ExternalCalendarProvider {
        public:
            std::string id() const override { return "google"; }
            std::vector<RemoteCalendar> calendars() override { RemoteCalendar value{"cal", "Work"}; value.readOnly = false; return {value}; }
            std::vector<Event> events(const RemoteCalendar&, TimeRange) override {
                Event item; item.id = "one"; item.title = "Meeting";
                item.schedule = TimedSchedule{{Instant::parse("2026-11-28T10:00:00Z"), Instant::parse("2026-11-28T11:00:00Z")}, "UTC"};
                return {item};
            }
        };
        LoginViewModel model; model.openExternalWorkspace({"example.daymark", "owner", "device"});
        auto session = model.externalSession;
        const TimeRange window{Instant::parse("2026-11-01T00:00:00Z"), Instant::parse("2026-12-01T00:00:00Z")};
        auto account = session->connect({"google", "google", "Google"}, std::make_shared<Deletable>(), window);
        auto objects = session->calendars(account.id); model.publishExternal(session, account.id, objects);
        const auto id = objects[0].events[0].id; model.selectEvent(id);
        std::optional<ExternalDeleteRequest> request; ExternalDeleteCompletion done;
        model.setExternalDeleteRequest([&](auto value, auto completion) { request = std::move(value); done = std::move(completion); });
        model.beginDeleteSelected();
        if (!model.deleteConfirmOpen.get() || model.deleteCanChooseSeries.get() || model.deleteConfirmDetailSecondary.get().find("attendees") == std::string::npos)
            throw std::runtime_error("Connected deletion did not explain its scope and possible cancellation");
        model.confirmDeleteSelected();
        if (!request || !model.eventSaving.get() || request->expected.id != id || !model.workspace->event(id))
            throw std::runtime_error("Connected deletion did not wait for its selected provider occurrence");
        model.cancelDeleteSelected();
        if (!model.deleteConfirmOpen.get()) throw std::runtime_error("A pending provider deletion appeared cancelled");
        done(ExternalCalendarErrorCode::Transport, {});
        if (!model.workspace->event(id) || model.deleteConfirmError.get().find("may") == std::string::npos || model.deleteConfirmCanSubmit.get())
            throw std::runtime_error("Uncertain provider deletion was treated as a confirmed failure");
        model.cancelDeleteSelected(); model.beginDeleteSelected(); model.confirmDeleteSelected();
        objects[0].events.clear(); done({}, std::move(objects));
        if (model.deleteConfirmOpen.get() || model.workspace->event(id)) throw std::runtime_error("Confirmed deletion was not published");
    }
    {
        using namespace iiCalendarIntegration;
        LoginViewModel invite; invite.openExternalWorkspace({"example.daymark", "owner", "device"});
        auto session = invite.externalSession;
        auto account = session->connect({"google-account", "google", "Google"}, std::make_shared<WritableExternalFixture>("google"));
        invite.publishExternal(session, account.id, session->calendars(account.id));
        std::optional<ExternalCreationRequest> sent;
        invite.setExternalWriteRequest([&](auto request, auto) { sent = std::move(request); });
        invite.openEventModal(); invite.eventCalendarChosen(1); invite.eventTitleEdited("Meeting");
        if (invite.eventPersonalEnabled.get()) throw std::runtime_error("Local-only details were enabled for a connected event");
        invite.eventTagsEdited("personal"); invite.createEvent();
        if (sent || invite.modalMessage.get().find("local calendar") == std::string::npos)
            throw std::runtime_error("Changing destinations silently discarded personal detail");
        invite.cancelEvent(); invite.openEventModal(); invite.eventCalendarChosen(1); invite.eventTitleEdited("Meeting");
        invite.createEvent();
        if (!sent || !sent->draft.participants.empty())
            throw std::runtime_error("A new connected event contained invitation recipients");
    }
    {
        using namespace iiCalendarIntegration;
        LoginViewModel device; device.openExternalWorkspace({"example.daymark", "owner", "device"});
        auto session = device.externalSession;
        auto account = session->connect({"device", "apple", "Device"}, std::make_shared<WritableExternalFixture>("apple"));
        device.publishExternal(session, account.id, session->calendars(account.id));
        bool requestedTasks = false;
        device.setExternalRefreshRequest([&](auto, auto, auto, bool readTasks, auto) { requestedTasks = readTasks; });
        device.checkClock(Clock::sample().wallTime + Duration(3600));
        if (!requestedTasks) throw std::runtime_error("Device account refresh did not request reminders");
    }
    savedTaskWithRefreshFailure();
    recurringTaskCompletion();
    inclusiveAllDayDates();
    localDeletion();
    staleLocalEventEdits();
    localOccurrenceEdit();
    existingEventEdits();
    {
        using namespace iiCalendarIntegration;
        LoginViewModel scheduled; scheduled.edited("owner"); scheduled.continueLocal();
        scheduled.calendarEdited("Work"); scheduled.createCalendar(); scheduled.calendarEdited("Personal"); scheduled.createCalendar();
        const auto work = scheduled.calendars.get()[0]; const auto personal = scheduled.calendars.get()[1];
        auto view = scheduled.viewPreferences.get(); view.overrideDisplayTimeZone = true; view.displayTimeZone = "UTC";
        if (!scheduled.applyViewPreferences(view)) throw std::runtime_error("Could not choose schedule time zone");
        CalendarSetState sets;
        sets.sets.push_back({"set-1", "Work", {work.id}}); sets.sets.front().timeRule = {true, 31, 540, 1080};
        sets.sets.push_back({"set-2", "Personal", {personal.id}}); sets.activeId = "set-2";
        scheduled.workspace->setCalendarSets(sets); scheduled.refreshCalendar();
        scheduled.checkClock(Instant::parse("2026-11-23T08:59:00Z")); scheduled.openEventModal();
        scheduled.checkClock(Instant::parse("2026-11-23T09:00:00Z"));
        if (scheduled.workspace->calendarSets().activeId != "set-2") throw std::runtime_error("Schedule displaced an open draft");
        scheduled.cancelEvent(); scheduled.checkClock(Instant::parse("2026-11-23T09:01:00Z"));
        if (scheduled.workspace->calendarSets().activeId != "set-1") throw std::runtime_error("Time rule did not activate after the draft closed");
        auto manual = scheduled.workspace->calendarSets(); manual.activeId = "set-2";
        if (!scheduled.applyCalendarSets(manual)) throw std::runtime_error("Could not choose a manual set");
        scheduled.checkClock(Instant::parse("2026-11-23T10:00:00Z"));
        if (scheduled.workspace->calendarSets().activeId != "set-2") throw std::runtime_error("Time rule overrode a manual selection in the same window");
        scheduled.checkClock(Instant::parse("2026-11-23T18:00:00Z"));
        scheduled.checkClock(Instant::parse("2026-11-24T09:00:00Z"));
        if (scheduled.workspace->calendarSets().activeId != "set-1") throw std::runtime_error("The next time window did not activate");
        scheduled.checkClock(Instant::parse("2026-11-24T18:00:00Z"));
        if (scheduled.workspace->calendarSets().activeId != "set-2") throw std::runtime_error("The prior manual set was not restored");
        scheduled.checkClock(Instant::parse("2026-11-24T17:00:00Z"));
        if (scheduled.workspace->calendarSets().activeId != "set-1") throw std::runtime_error("A backward clock change did not reevaluate the rule");
        scheduled.checkClock(Instant::parse("2026-11-24T18:00:00Z"));
        if (scheduled.workspace->calendarSets().activeId != "set-2") throw std::runtime_error("Clock recovery lost the prior manual set");
    }
    {
        LoginViewModel defaults; defaults.edited("owner"); defaults.continueLocal();
        defaults.calendarEdited("Work"); defaults.createCalendar();
        defaults.calendarEdited("Personal"); defaults.createCalendar();
        const auto work = defaults.calendars.get()[0]; const auto personal = defaults.calendars.get()[1];
        auto global = defaults.creationPreferences.get(); global.defaultCalendarId = personal.id;
        global.defaultTaskListId = personal.id; global.defaultTaskListName = "Personal";
        if (!defaults.applyCreationPreferences(global)) throw std::runtime_error("Could not save global defaults");
        CalendarSetState sets; sets.sets.push_back({"set-1", "Work set", {work.id}, {{"", work.id, "Work"}}}); sets.activeId = "set-1";
        if (!defaults.applyCalendarSets(sets)) throw std::runtime_error("Could not activate calendar set");
        defaults.openEventModal();
        if (defaults.eventCalendar.get() != "Personal") throw std::runtime_error("A set without a default did not inherit the explicit global default");
        defaults.cancelEvent(); defaults.openTaskModal();
        if (defaults.eventCalendar.get() != "Personal") throw std::runtime_error("A set without a task default did not inherit the global task list");
        defaults.cancelEvent(); sets.sets.front().defaultCalendarId = work.id; sets.sets.front().defaultTaskListId = work.id;
        if (!defaults.applyCalendarSets(sets)) throw std::runtime_error("Could not override a set default");
        defaults.openEventModal();
        if (defaults.eventCalendar.get() != "Work") throw std::runtime_error("A set-specific default did not override the global default");
        defaults.cancelEvent(); defaults.openTaskModal();
        if (defaults.eventCalendar.get() != "Work") throw std::runtime_error("A set-specific task list did not override the global default");
        defaults.cancelEvent();
    }
    {
        using namespace iiCalendarIntegration;
        LoginViewModel grouping; grouping.edited("owner"); grouping.continueLocal();
        grouping.calendarEdited("Personal"); grouping.createCalendar();
        const auto local = grouping.calendars.get().front().id;
        const auto zone = TimeZone(grouping.zoneName.get());
        const auto today = zone.at(Clock::sample().wallTime).local.date;
        CalendarEventDraft task; task.calendarId = local; task.title = "Local task"; task.task = true; task.zone = zone.id();
        task.start = today.toString() + " 09:00"; task.end = today.toString() + " 10:00";
        const auto localTask = grouping.workspace->createEvent(task);
        task.title = "Future local task"; task.start = today.addDays(1).toString() + " 09:00"; task.end = today.addDays(1).toString() + " 10:00";
        grouping.workspace->createEvent(task);
        grouping.refreshCalendar();
        grouping.openExternalWorkspace({"example.daymark", "owner", "device"});
        auto sessionA = grouping.externalSession;
        const auto accountA = sessionA->connect({"a", "fixture", "Same account"}, std::make_shared<ExternalFixture>());
        grouping.publishExternal(sessionA, accountA.id, sessionA->calendars(accountA.id));
        grouping.openExternalWorkspace({"example.daymark", "owner", "device"});
        auto sessionB = grouping.externalSession;
        const auto accountB = sessionB->connect({"b", "fixture", "Same account"}, std::make_shared<ExternalFixture>());
        grouping.publishExternal(sessionB, accountB.id, sessionB->calendars(accountB.id));
        RemoteTask late; late.id = "late"; late.accountId = accountA.id; late.listId = "same"; late.listTitle = "Tasks";
        late.title = "Later"; late.dueDate = today.addDays(3);
        RemoteTask early = late; early.id = "early"; early.title = "Earlier"; early.dueDate = today.addDays(1);
        RemoteTask other = late; other.id = "other"; other.accountId = accountB.id; other.title = "Other account"; other.dueDate.reset();
        grouping.publishExternalTasks(sessionA, accountA.id, {late, early});
        grouping.publishExternalTasks(sessionB, accountB.id, {other});
        if (grouping.connectedTasks.get().size() != 3 || grouping.connectedTasks.get()[0].title != "Earlier" ||
            grouping.connectedTasks.get()[1].title != "Later" || grouping.connectedTasks.get()[2].title != "Other account")
            throw std::runtime_error("Connected tasks were not sorted by date with undated tasks last");
        auto preferences = grouping.viewPreferences.get(); preferences.organizeTasksByList = true;
        if (!grouping.applyViewPreferences(preferences) || grouping.taskGroups.get().size() != 3)
            throw std::runtime_error("Tasks with identical list names were not separated by account and local list identity");
        const auto groups = grouping.taskGroups.get();
        if (std::count_if(groups.begin(), groups.end(), [](const auto& group) { return group.title.find("Tasks") != std::string::npos; }) != 2 ||
            std::count_if(groups.begin(), groups.end(), [](const auto& group) { return group.title.find("Personal") != std::string::npos; }) != 1 ||
            std::none_of(groups.begin(), groups.end(), [](const auto& group) { return group.local.size() == 2 && group.local[0].title == "Local task" && group.local[1].title == "Future local task"; }) ||
            grouping.workspace->event(localTask.id)->status != localTask.status)
            throw std::runtime_error("Grouping lost a list or changed the underlying task");
        for (const auto& agendaGroup : grouping.agendaGroups.get())
            if (std::ranges::any_of(agendaGroup.items, [](const auto& item) { return item.title == "Future local task"; }))
                throw std::runtime_error("A grouped future task was duplicated in the agenda");
        CalendarSetState sets;
        sets.sets.push_back({"set-1", "Work", {local}, {{"", local, "Personal"}, {accountA.id, "same", "Tasks"}},
                             local, accountA.id, "same"});
        sets.activeId = "set-1";
        if (!grouping.applyCalendarSets(sets) || grouping.connectedTasks.get().size() != 2 || grouping.taskGroups.get().size() != 2)
            throw std::runtime_error("Set activation did not select exact account and task-list identities");
        grouping.openEventModal();
        if (!grouping.eventModalOpen.get() || grouping.eventCalendar.get() != "Personal")
            throw std::runtime_error("The set did not supply its default event calendar");
        auto unfiltered = sets; unfiltered.activeId.clear();
        if (grouping.applyCalendarSets(unfiltered) || grouping.workspace->calendarSets() != sets)
            throw std::runtime_error("Changing a set during a draft changed its defaults");
        grouping.cancelEvent();
        grouping.visibilityAction(local)(false);
        if (!grouping.workspace->calendarSets().sets.front().calendarIds.empty() ||
            !grouping.workspace->calendarSets().sets.front().defaultCalendarId.empty() || grouping.workspaceMessage.get().empty())
            throw std::runtime_error("Hiding a set calendar did not update its membership and explain the cleared default");
        grouping.openEventModal();
        if (!grouping.eventModalOpen.get() || !grouping.eventCalendar.get().empty())
            throw std::runtime_error("An empty set silently chose a calendar outside the set");
        grouping.cancelEvent();
        grouping.visibilityAction(local)(true);
        if (!grouping.applyCalendarSets(unfiltered) || grouping.connectedTasks.get().size() != 3 ||
            grouping.workspace->event(localTask.id)->status != localTask.status)
            throw std::runtime_error("Leaving a set lost source tasks or failed to restore them");
    }
    {
        using namespace iiCalendarIntegration;
        LoginViewModel zones; zones.edited("owner"); zones.continueLocal();
        zones.calendarEdited("Work"); zones.createCalendar();
        const auto systemZone = zones.zoneName.get();
        const auto calendar = zones.calendars.get().front().id;
        CalendarEventDraft original; original.calendarId = calendar; original.title = "Zone-independent event";
        original.zone = "UTC"; original.start = "2026-11-26T10:00:00Z"; original.end = "2026-11-26T11:00:00Z";
        const auto saved = zones.workspace->createEvent(original);
        zones.selectDate("2026-11-26"); zones.openEventModal();
        const auto draftZone = zones.eventDraftZone;
        auto settings = zones.viewPreferences.get(); settings.overrideDisplayTimeZone = true; settings.displayTimeZone = "America/New_York";
        if (!zones.applyViewPreferences(settings) || zones.zoneName.get() != "America/New_York" ||
            zones.presentation->anchor() != Date(2026, 11, 26) || zones.eventDraftZone != draftZone ||
            zones.workspace->event(saved.id)->schedule != saved.schedule)
            throw std::runtime_error("Display-zone override changed stored time, selection, or an open draft");
        LoginViewModel reopened;
        auto sharedWorkspace = zones.workspace;
        reopened.setWorkspaceFactory([sharedWorkspace](std::string) { return sharedWorkspace; });
        reopened.edited("owner"); reopened.continueLocal();
        if (reopened.zoneName.get() != "America/New_York" ||
            reopened.presentation->anchor() != TimeZone("America/New_York").at(Clock::sample().wallTime).local.date)
            throw std::runtime_error("A restored display zone did not open on its own current date");
        settings.overrideDisplayTimeZone = false;
        if (!zones.applyViewPreferences(settings) || zones.zoneName.get() != systemZone ||
            zones.viewPreferences.get().displayTimeZone != "America/New_York")
            throw std::runtime_error("Disabling display-zone override lost the previous choice or system zone");
        zones.cancelEvent();
    }
    {
        using namespace iiCalendarIntegration;
        LoginViewModel navigation;
        navigation.edited("owner"); navigation.continueLocal();
        navigation.calendarEdited("Work"); navigation.createCalendar();
        const auto today = TimeZone(navigation.zoneName.get()).at(Clock::sample().wallTime).local.date;
        const auto away = today.addDays(-20);
        auto settings = navigation.creationPreferences.get(); settings.goTodayAfterAdding = true;
        if (!navigation.applyCreationPreferences(settings)) throw std::runtime_error("Could not enable after-creation navigation");
        navigation.selectDate(away.toString()); navigation.openEventModal(); navigation.createEvent();
        if (navigation.presentation->anchor() != away || !navigation.eventModalOpen.get())
            throw std::runtime_error("A failed creation changed the selected date");
        navigation.eventTitleEdited("Go today"); navigation.createEvent();
        if (navigation.presentation->anchor() != today || navigation.events.get().empty())
            throw std::runtime_error("A confirmed local creation did not return to today");
        const auto id = navigation.events.get().back().id;
        navigation.selectDate(away.toString()); navigation.selectEvent(id); navigation.editSelectedEvent();
        navigation.eventTitleEdited("Edited"); navigation.createEvent();
        if (navigation.presentation->anchor() != away)
            throw std::runtime_error("Editing an event unexpectedly returned to today");
    }
    {
        // A title-only quick entry uses the visible date and time without
        // requiring the user to type the same title a second time.
        LoginViewModel quick; quick.edited("owner"); quick.continueLocal();
        quick.calendarEdited("Work"); quick.createCalendar(); quick.openEventModal();
        quick.eventQuickEdited("Budget review");
        if (quick.eventTitle.get() != "Budget review")
            throw std::runtime_error("A title-only quick entry did not populate the event title");
        if (quick.eventQuickMessage.get().empty() || quick.eventQuickNeedsReview.get() || quick.eventQuickTitleVisible.get())
            throw std::runtime_error("A title-only entry did not explain which date and time will be used");
        quick.toggleEventDetails(); quick.eventNotesEdited("Keep this detail"); quick.toggleEventDetails();
        quick.createEvent();
        if (quick.eventModalOpen.get() || quick.saveReceipt.get().find("On this device") == std::string::npos ||
            quick.saveReceipt.get().find("Work") == std::string::npos ||
            quick.workspace->allEvents().front().description != "Keep this detail")
            throw std::runtime_error("A local save did not identify its account and calendar");
        quick.openEventModal();
        if (!quick.saveReceipt.get().empty()) throw std::runtime_error("An old receipt survived into a new draft");
        quick.selectDate("2032-04-05"); quick.eventQuickEdited("Planning Mon 2-3pm /Studio");
        if (!quick.eventQuickTitleVisible.get()) throw std::runtime_error("The parsed title was not offered for review");
        const auto previousStart = quick.eventStart.get();
        quick.eventQuickEdited("Planning Mon 25-26");
        if (quick.eventQuickMessage.get().empty() || !quick.eventQuickNeedsReview.get() ||
            !quick.eventQuickPreview.get().empty() || quick.eventStart.get() != previousStart || !quick.eventLocation.get().empty())
            throw std::runtime_error("An invalid quick entry did not expose the error or clear derived preview data");
        quick.createEvent();
        if (!quick.eventModalOpen.get() || quick.workspace->allEvents().size() != 1 || !quick.saveReceipt.get().empty())
            throw std::runtime_error("An invalid quick entry saved a stale time or reported success");
        quick.useQuickTextAsTitle();
        if (quick.eventQuickNeedsReview.get() || quick.eventTitle.get() != "Planning Mon 25-26" || !quick.modalMessage.get().empty())
            throw std::runtime_error("The user could not explicitly use an unrecognized description as the title");
        quick.createEvent();
        if (quick.eventModalOpen.get() || quick.workspace->allEvents().size() != 2)
            throw std::runtime_error("The explicit title fallback could not be saved");
        quick.openEventModal(); quick.eventQuickEdited("Planning Mon 2-3pm /Studio");
        quick.eventLocationEdited("Manually chosen"); quick.eventQuickEdited("Planning Mon 25-26");
        if (quick.eventLocation.get() != "Manually chosen")
            throw std::runtime_error("A parsing failure erased a manually edited detail");
        quick.eventTitleEdited("Manual title");
        if (quick.eventQuickNeedsReview.get() || quick.eventTitle.get() != "Manual title")
            throw std::runtime_error("Directly editing the title did not resolve the failed quick entry");
        quick.cancelEvent();
    }
    {
        // The timeline stays usable while a narrow window opens one supporting pane.
        LoginViewModel compact;
        compact.resizeWorkspace(1024, 720);
        if (!compact.compactLayout.get() || compact.showAccountsPanel.get() || compact.showAgendaPanel.get() || compact.showInspectorPanel.get())
            throw std::runtime_error("Narrow windows did not collapse their supporting panels");
        compact.toggleAgendaPanel();
        if (!compact.showAgendaPanel.get() || compact.showAccountsPanel.get() || compact.showInspectorPanel.get() ||
            compact.columnsWidth.get() > 1024 || compact.gridWidth.get() < 600)
            throw std::runtime_error("The agenda panel displaced the compact timeline");
        compact.toggleInspectorPanel();
        if (!compact.showInspectorPanel.get() || compact.showAgendaPanel.get() || compact.columnsWidth.get() > 1024)
            throw std::runtime_error("Compact panels did not switch without overflowing");
        compact.edited("owner"); compact.continueLocal();
        compact.calendarEdited("Work"); compact.createCalendar();
        const auto item = compact.workspace->createEvent(compact.calendars.get().front().id, "Selected",
            "2032-04-05T09:00:00Z", "2032-04-05T10:00:00Z");
        compact.selectDate("2032-04-05");
        compact.toggleInspectorPanel(); compact.selectEvent(item.id);
        if (!compact.showInspectorPanel.get() || compact.selectedTitle.get() != "Selected" ||
            compact.presentation->anchor() != iiCalendarIntegration::Date(2032, 4, 5))
            throw std::runtime_error("Selecting an event did not reveal its details alongside the same date");
        compact.resizeWorkspace(1600, 960);
        if (compact.compactLayout.get() || !compact.showAccountsPanel.get() || !compact.showAgendaPanel.get() || !compact.showInspectorPanel.get())
            throw std::runtime_error("Wide layout did not restore its contextual panels");
        if (compact.selectedTitle.get() != "Selected" || compact.presentation->anchor() != iiCalendarIntegration::Date(2032, 4, 5))
            throw std::runtime_error("Resizing the layout lost the selected event or date");
    }
    {
        // Hidden personal calendars still block the finder; selecting a slot
        // opens a draft where another writable calendar can be selected.
        LoginViewModel finder; finder.edited("owner"); finder.continueLocal();
        const auto work = finder.workspace->createCalendar("Work");
        const auto personal = finder.workspace->createCalendar("Personal");
        finder.calendars.set(finder.workspace->calendars());
        finder.workspace->createEvent(work.id, "Work", "2032-04-05T09:00:00Z", "2032-04-05T10:00:00Z");
        finder.workspace->createEvent(personal.id, "Personal", "2032-04-05T11:00:00Z", "2032-04-05T12:00:00Z");
        CalendarEventDraft freeEvent; freeEvent.calendarId = work.id; freeEvent.title = "Optional";
        freeEvent.start = "2032-04-05T12:00:00Z"; freeEvent.end = "2032-04-05T12:30:00Z"; freeEvent.busy = false;
        const auto optional = finder.workspace->createEvent(freeEvent);
        finder.presentation = std::make_unique<CalendarPresentation>(iiCalendarIntegration::Date(2032, 4, 5), "UTC");
        finder.selectDate("2032-04-05"); finder.toggleCalendar(personal.id); finder.toggleFreeTime();
        const auto columns = finder.freeTimeColumns.get();
        if (columns.empty() || std::ranges::none_of(columns[0].segments, [](const auto& slot) {
                return slot.available && slot.id == "2032-04-05/720";
            })) throw std::runtime_error("Free-time finder ignored a hidden personal calendar");
        bool eventVisible = false, candidateVisible = false;
        for (const auto& lane : finder.timelineLanes.get()) for (const auto& segment : lane.segments) {
            eventVisible |= segment.eventId == optional.id;
            candidateVisible |= segment.candidate && segment.id == "2032-04-05/720";
        }
        if (!eventVisible || !candidateVisible)
            throw std::runtime_error("An optional event obscured a valid candidate or disappeared from the timeline");
        CalendarSetState sets; sets.sets.push_back({"set-1", "Work only", {work.id}, {}, work.id}); sets.activeId = "set-1";
        if (!finder.applyCalendarSets(sets) || finder.freeTimeColumns.get().empty() ||
            std::ranges::none_of(finder.freeTimeColumns.get().front().segments, [](const auto& slot) {
                return slot.available && slot.id == "2032-04-05/720";
            })) throw std::runtime_error("A calendar set changed free-time conflict calculation");
        finder.freeSlotAction("2032-04-05/720")();
        if (!finder.eventModalOpen.get() || finder.eventStart.get() != "2032-04-05 12:00" ||
            finder.eventEnd.get() != "2032-04-05 13:30")
            throw std::runtime_error("Choosing a candidate did not open a 90-minute draft");
        finder.eventCalendarChosen(2); finder.eventTitleEdited("Focused work"); finder.createEvent();
        if (finder.eventModalOpen.get() || finder.workspace->events(personal.id).size() != 2 ||
            finder.saveReceipt.get().find("Personal") == std::string::npos || !finder.findingFreeTime.get())
            throw std::runtime_error("A candidate could not be saved to the selected calendar");
    }
    {
        // A failed or pending external read cannot be represented as free time.
        using namespace iiCalendarIntegration;
        LoginViewModel finder; finder.edited("owner"); finder.continueLocal();
        finder.calendarEdited("Local"); finder.createCalendar();
        finder.presentation = std::make_unique<CalendarPresentation>(Date(2032, 4, 5), "UTC");
        finder.selectDate("2032-04-05");
        finder.openExternalWorkspace({"example.daymark", "owner", "device"});
        const auto session = finder.externalSession;
        const auto initial = TimeRange{Instant::parse("2032-03-01T00:00:00Z"), Instant::parse("2032-05-01T00:00:00Z")};
        const auto account = session->connect({"remote", "google", "Owner"}, std::make_shared<WritableExternalFixture>("google"), initial);
        finder.publishExternal(session, account.id, session->calendars(account.id));
        ExternalRefreshCompletion pending;
        TimeRange requested;
        finder.setExternalRefreshRequest([&](auto, auto, TimeRange window, bool, ExternalRefreshCompletion done) {
            requested = window; pending = std::move(done);
        });
        finder.toggleFreeTime();
        if (!pending || !finder.freeTimeColumns.get().empty() || finder.freeTimeMessage.get().find("Refreshing") == std::string::npos)
            throw std::runtime_error("Free time appeared while a connected account was refreshing");
        pending(ExternalCalendarErrorCode::Transport, {}, {}, false);
        if (!finder.freeTimeColumns.get().empty() || finder.freeTimeMessage.get().find("verify") == std::string::npos)
            throw std::runtime_error("A failed calendar read was treated as available time");
        finder.toggleFreeTime(); finder.toggleFreeTime();
        auto retry = std::move(pending);
        retry({}, session->synchronize(account.id, requested), {}, false);
        if (finder.freeTimeColumns.get().empty()) throw std::runtime_error("Successful refresh did not make candidates available");
        std::string candidateId;
        for (const auto& day : finder.freeTimeColumns.get()) for (const auto& item : day.segments)
            if (item.available && candidateId.empty()) candidateId = item.id;
        const auto staleAction = finder.freeSlotAction(candidateId);
        finder.checkClock(Clock::sample().wallTime + Duration(6 * 60));
        staleAction();
        if (!pending || !finder.freeTimeColumns.get().empty() || finder.eventModalOpen.get())
            throw std::runtime_error("A stale candidate remained selectable during an account refresh");
    }
    {
        // One confirmed account cannot stand in for another account still loading.
        using namespace iiCalendarIntegration;
        LoginViewModel finder; finder.edited("owner"); finder.continueLocal();
        finder.calendarEdited("Local"); finder.createCalendar();
        finder.presentation = std::make_unique<CalendarPresentation>(Date(2032, 4, 5), "UTC"); finder.selectDate("2032-04-05");
        const auto initial = TimeRange{Instant::parse("2032-03-01T00:00:00Z"), Instant::parse("2032-05-01T00:00:00Z")};
        finder.openExternalWorkspace({"example.daymark", "owner", "device"});
        const auto first = finder.externalSession;
        const auto work = first->connect({"work", "google", "Work"}, std::make_shared<WritableExternalFixture>("google"), initial);
        finder.publishExternal(first, work.id, first->calendars(work.id));
        finder.openExternalWorkspace({"example.daymark", "owner", "device"});
        const auto second = finder.externalSession;
        const auto personal = second->connect({"personal", "apple", "Personal"}, std::make_shared<WritableExternalFixture>("apple"), initial);
        finder.publishExternal(second, personal.id, second->calendars(personal.id));
        struct Pending { std::shared_ptr<CalendarSession> session; std::string account; TimeRange window; ExternalRefreshCompletion done; };
        std::vector<Pending> pending;
        finder.setExternalRefreshRequest([&](auto session, auto account, auto window, bool, auto done) {
            pending.push_back({session, std::move(account), window, std::move(done)});
        });
        finder.toggleFreeTime();
        if (pending.size() != 2 || !finder.freeTimeColumns.get().empty()) throw std::runtime_error("All account refreshes were not awaited");
        auto firstResult = pending[0].session->synchronize(pending[0].account, pending[0].window);
        pending[0].done({}, std::move(firstResult), {}, false);
        if (!finder.freeTimeColumns.get().empty()) throw std::runtime_error("A partial account refresh was treated as complete availability");
        auto secondResult = pending[1].session->synchronize(pending[1].account, pending[1].window);
        pending[1].done({}, std::move(secondResult), {}, false);
        if (finder.freeTimeColumns.get().empty()) throw std::runtime_error("Candidates remained blocked after all accounts refreshed");
    }
    {
        // Read-only calendars contribute to the search but cannot be selected as the destination.
        using namespace iiCalendarIntegration;
        LoginViewModel finder; finder.edited("owner"); finder.continueLocal();
        finder.calendarEdited("Local"); finder.createCalendar();
        finder.presentation = std::make_unique<CalendarPresentation>(Date(2032, 4, 5), "UTC"); finder.selectDate("2032-04-05");
        finder.openExternalWorkspace({"example.daymark", "owner", "device"});
        const auto session = finder.externalSession;
        const auto initial = TimeRange{Instant::parse("2032-03-01T00:00:00Z"), Instant::parse("2032-05-01T00:00:00Z")};
        const auto account = session->connect({"ro", "apple", "Read-only"}, std::make_shared<WritableExternalFixture>("apple", true, true), initial);
        finder.publishExternal(session, account.id, session->calendars(account.id));
        finder.setExternalRefreshRequest([](auto active, auto id, auto window, bool, auto done) {
            done({}, active->synchronize(id, window), {}, false);
        });
        finder.toggleFreeTime();
        std::string candidate;
        for (const auto& day : finder.freeTimeColumns.get()) for (const auto& item : day.segments)
            if (item.available && candidate.empty()) candidate = item.id;
        finder.freeSlotAction(candidate)();
        const auto choices = finder.calendarChoices.get();
        const auto readonly = std::ranges::find_if(choices.options, [](const auto& item) { return item.text.find("Read-only") != std::string::npos; });
        if (!finder.eventModalOpen.get() || finder.eventCalendar.get() != "Local" || readonly == choices.options.end() || readonly->enabled)
            throw std::runtime_error("The candidate draft did not restrict its destination to writable calendars");
        finder.eventCalendarChosen(static_cast<int>(readonly - choices.options.begin()));
        if (finder.eventCalendar.get() != "Local") throw std::runtime_error("A read-only destination was accepted");
    }
    {
        // A reopened local calendar must be selectable when connection is skipped.
        LoginViewModel offline;
        offline.setWorkspaceFactory([](std::string owner) {
            auto saved = std::make_shared<CalendarWorkspace>(std::move(owner));
            saved->createCalendar("Previously saved");
            return saved;
        });
        offline.startLocalWorkspace();
        if (!offline.localActive.get() || offline.calendars.get().size() != 1 ||
            offline.calendars.get()[0].name != "Previously saved")
            throw std::runtime_error("Local continuation hid the reopened calendar");
        offline.openEventModal();
        if (!offline.eventModalOpen.get() || offline.eventCalendar.get() != "Previously saved")
            throw std::runtime_error("A reopened local calendar cannot receive a new event");
    }
    {
        // GUI hosts choose their workspace storage without changing the agent's ephemeral workspace.
        int openings = 0;
        LoginViewModel hosted;
        hosted.setWorkspaceFactory([&](std::string owner) {
            ++openings; return std::make_shared<CalendarWorkspace>(std::move(owner));
        });
        hosted.openExternalWorkspace({"example.daymark", "owner", "device"});
        auto session = hosted.externalSession;
        const auto account = session->connect({"remote", "fixture", "Owner"}, std::make_shared<ExternalFixture>());
        hosted.publishExternal(session, account.id, session->calendars(account.id));
        if (openings != 1 || !hosted.workspace) throw std::runtime_error("Host workspace factory was not used");
    }
    {
        // Remote tasks remain account-scoped and undated tasks remain visible.
        LoginViewModel model;
        model.openExternalWorkspace({"example.daymark", "owner", "device"});
        auto session = model.externalSession;
        auto account = session->connect({"remote", "fixture", "Owner"}, std::make_shared<ExternalFixture>());
        model.publishExternal(session, account.id, session->calendars(account.id));
        iiCalendarIntegration::RemoteTask dated; dated.id = "one"; dated.accountId = account.id;
        dated.title = "Date only"; dated.listTitle = "Tasks"; dated.dueDate = iiCalendarIntegration::Date(2026, 11, 25);
        iiCalendarIntegration::RemoteTask undated; undated.id = "two"; undated.accountId = account.id;
        undated.title = "Undated"; undated.listTitle = "Work"; undated.completed = true;
        model.publishExternalTasks(session, account.id, {dated, undated});
        const auto rows = model.connectedTasks.get();
        if (rows.size() != 2 || rows[0].title != "Date only" || rows[0].detail.find("2026-11-25") == std::string::npos ||
            rows[1].detail.find("No date") == std::string::npos || rows[1].detail.find("Completed") == std::string::npos)
            throw std::runtime_error("External task projection lost date, completion or account identity");
        if (!session->disconnect(account.id)) throw std::runtime_error("Could not disconnect fixture account");
        model.removeExternal(session, account.id);
        if (!model.connectedTasks.get().empty()) throw std::runtime_error("Disconnected tasks remained visible");
        bool rejected = false;
        try { model.publishExternalTasks(session, account.id, {dated}); } catch (const std::invalid_argument&) { rejected = true; }
        if (!rejected) throw std::runtime_error("Stale external tasks were published");
    }
    {
        // Even if every saved provider is offline, a later reconnect must reuse
        // the protected workspace rather than invent an incompatible owner.
        LoginViewModel retry;
        const iiCalendarIntegration::CalendarWorkspaceIdentity saved{"example.daymark", "saved-owner", "saved-device"};
        retry.reserveRestoredWorkspace(saved);
        retry.openExternalWorkspace({"example.daymark", "new-owner", "new-device"});
        if (retry.externalWorkspaceIdentity() != saved)
            throw std::runtime_error("Reconnect replaced the saved workspace identity");
    }
    CalendarDatePickerViewModel datePicker;
    if(!datePicker.showDate("2028-02-29")||datePicker.days.get().size()!=42)
        throw std::runtime_error("Date picker did not show the selected leap day");
    bool leapDay=false;
    for(const auto& day:datePicker.days.get())
        if(day.id=="2028-02-29"&&day.selected) leapDay=true;
    datePicker.setWeekendDays(48);
    for (const auto& day : datePicker.days.get()) {
        const auto weekday = iiCalendarIntegration::Date::parse(day.id).weekday();
        if (day.weekend != (weekday == 5 || weekday == 6))
            throw std::runtime_error("Date picker did not apply the chosen weekend weekdays");
    }
    datePicker.moveMonth(1);
    if(!leapDay||datePicker.heading.get()!="March 2028")
        throw std::runtime_error("Date picker lost leap-day selection or month navigation");
    CalendarTimePickerViewModel timePicker;
    if(!timePicker.showTime("23:59")||timePicker.value()!="23:59"||timePicker.showTime("24:00"))
        throw std::runtime_error("Time picker accepted an invalid time or lost minute precision");
    {
        // The independent pickers must update the schedule that is actually saved.
        LoginViewModel draft;
        draft.edited("picker-test");draft.continueLocal();
        draft.calendarEdited("Work");draft.createCalendar();draft.openEventModal();
        draft.eventTitleEdited("Picker event");
        draft.eventStartEdited("2026-11-05 10:00");draft.eventEndEdited("2026-11-06 15:00");
        draft.pickerDateAction("2026-11-06")();
        if(!draft.timePicker.showTime("13:37"))throw std::runtime_error("Time picker rejected a valid time");
        draft.applyTimePicker();
        const auto zone=iiCalendarIntegration::TimeZone(draft.eventDraftZone);
        draft.createEvent();
        const auto saved=draft.workspace->events(draft.calendars.get().front().id);
        if(draft.eventModalOpen.get()||saved.size()!=1||!saved.front().range())
            throw std::runtime_error("Picker event was not saved");
        const auto start=zone.at(saved.front().range()->start).local;
        if(start.date!=iiCalendarIntegration::Date::parse("2026-11-06")||
           start.time.hour()!=13||start.time.minute()!=37)
            throw std::runtime_error("Saved event did not retain picker date and time");
    }
    {
        // Selecting an external calendar with the same name as a local calendar
        // must never silently create either kind of item in the local calendar.
        LoginViewModel selection;
        selection.edited("owner"); selection.continueLocal();
        selection.calendarEdited("Remote"); selection.createCalendar();
        const auto local = selection.calendars.get().front().id;
        selection.openExternalWorkspace({"example.daymark", "owner", "device"});
        auto session = selection.externalSession;
        auto account = session->connect({"external", "fixture", "Other account"}, std::make_shared<ExternalFixture>());
        selection.publishExternal(session, account.id, session->calendars(account.id));
        // Simulate account identities for the three providers without live credentials.
        for (const auto* provider : {"google", "microsoft", "apple"}) {
            selection.openExternalWorkspace({"example.daymark", "owner", "device"});
            const auto next = selection.externalSession;
            const auto attached = next->connect({provider, provider, provider}, std::make_shared<ExternalFixture>(provider));
            selection.publishExternal(next, attached.id, next->calendars(attached.id));
        }
        for (int index = 1; index < 5; ++index) for (const bool task : {false, true}) {
            if (task) selection.openTaskModal(); else selection.openEventModal();
            selection.eventCalendarChosen(index + 1);
            if (selection.calendarChoices.get().selected_index != index + 1)
                throw std::runtime_error("Calendar selection lost the selected account");
            if (selection.calendarChoices.get().options.at(1).text == selection.calendarChoices.get().options.at(index + 1).text)
                throw std::runtime_error("Calendar choices did not identify their accounts");
            selection.eventTitleEdited("Wrong account regression");
            selection.createEvent();
            if (!selection.workspace->events(local).empty())
                throw std::runtime_error("External selection created an item in the same-named local calendar");
            if (!selection.eventModalOpen.get())
                throw std::runtime_error("Unsupported external creation was reported as successful");
            if (selection.modalMessage.get().find("not supported") == std::string::npos)
                throw std::runtime_error("External write limitation was not explained");
            selection.cancelEvent();
        }
        selection.openEventModal();
        selection.eventCalendarEdited("Remote");
        selection.eventTitleEdited("Ambiguous destination"); selection.createEvent();
        if (!selection.eventModalOpen.get() || !selection.workspace->events(local).empty())
            throw std::runtime_error("A duplicate typed name chose an account silently");
        selection.cancelEvent();
        selection.openEventModal();
        const auto current = selection.calendars.get();
        const auto removed = std::find_if(current.begin(), current.end(), [&](const auto& item) { return item.accountId == account.id; });
        if (removed == current.end()) throw std::runtime_error("Expected account is missing");
        selection.eventCalendarChosen(static_cast<int>(removed - current.begin()) + 1);
        selection.eventTitleEdited("Disconnected destination");
        if (!session->disconnect(account.id)) throw std::runtime_error("Could not disconnect test account");
        selection.removeExternal(session, account.id);
        selection.createEvent();
        if (!selection.eventModalOpen.get() || !selection.workspace->events(local).empty())
            throw std::runtime_error("A disconnected destination fell back to another account");
        selection.cancelEvent();
        selection.openEventModal(); selection.eventCalendarChosen(1);
        selection.eventTitleEdited("Local destination"); selection.createEvent();
        if (selection.eventModalOpen.get() || selection.workspace->events(local).size() != 1)
            throw std::runtime_error("Explicit local selection did not save locally");
        selection.signOut();
    }
    {
        // Indistinguishable account and calendar names still identify the
        // chosen concrete calendar in the receipt.
        using namespace iiCalendarIntegration;
        LoginViewModel duplicate;
        const TimeRange window{Instant::parse("2026-11-01T00:00:00Z"), Instant::parse("2026-12-01T00:00:00Z")};
        duplicate.openExternalWorkspace({"example.daymark", "owner", "device"});
        const auto first = duplicate.externalSession;
        const auto a = first->connect({"first", "google", "Shared owner"}, std::make_shared<WritableExternalFixture>("google"), window);
        duplicate.publishExternal(first, a.id, first->calendars(a.id));
        duplicate.openExternalWorkspace({"example.daymark", "owner", "device"});
        const auto second = duplicate.externalSession;
        const auto b = second->connect({"second", "google", "Shared owner"}, std::make_shared<WritableExternalFixture>("google"), window);
        duplicate.publishExternal(second, b.id, second->calendars(b.id));
        duplicate.setExternalWriteRequest([](ExternalCreationRequest request, auto done) {
            auto saved = request.session->createEvent(request.accountId, request.calendarId, request.draft);
            done({}, saved, request.session->calendars(request.accountId));
        });
        const auto list = duplicate.calendars.get();
        const auto selected = std::ranges::find_if(list, [&](const auto& item) { return item.accountId == b.id; });
        if (selected == list.end()) throw std::runtime_error("Duplicate account fixture is missing its calendar");
        duplicate.selectDate("2026-11-05"); duplicate.openEventModal();
        duplicate.eventCalendarChosen(static_cast<int>(selected - list.begin()) + 1);
        duplicate.eventTitleEdited("Identical names"); duplicate.createEvent();
        if (duplicate.eventModalOpen.get() || duplicate.saveReceipt.get().find(selected->id) == std::string::npos)
            throw std::runtime_error("A receipt did not disambiguate identical account and calendar names");
    }
    {
        // Host callbacks stand in for the worker, preserving account routing.
        LoginViewModel creation;
        const auto range = iiCalendarIntegration::TimeRange{iiCalendarIntegration::Instant::parse("2026-11-01T00:00:00Z"), iiCalendarIntegration::Instant::parse("2026-12-01T00:00:00Z")};
        auto first = std::make_shared<WritableExternalFixture>("google"), second = std::make_shared<WritableExternalFixture>("apple", false);
        creation.openExternalWorkspace({"example.daymark", "owner", "device"});
        auto firstSession = creation.externalSession;
        auto a = firstSession->connect({"one", "google", "Google owner"}, first, range);
        creation.publishExternal(firstSession, a.id, firstSession->calendars(a.id));
        creation.publishExternalTasks(firstSession, a.id, {});
        creation.openExternalWorkspace({"example.daymark", "owner", "device"});
        auto secondSession = creation.externalSession;
        auto b = secondSession->connect({"two", "apple", "iCloud owner"}, second, range);
        creation.publishExternal(secondSession, b.id, secondSession->calendars(b.id));
        creation.openEventModal();
        const auto deviceChoices = creation.calendarChoices.get();
        if (std::ranges::none_of(deviceChoices.options, [](const auto& item) {
                return item.text.find("Device · iCloud owner") != std::string::npos;
            }))
            throw std::runtime_error("A device source was incorrectly labelled as an iCloud provider");
        creation.cancelEvent();
        creation.setExternalTaskListsRequest([](auto session, const auto& account, const auto&, auto done) {
            done({}, session->taskLists(account));
        });
        creation.setExternalWriteRequest([](ExternalCreationRequest request, auto done) {
            auto saved = request.draft.kind == iiCalendarIntegration::EventKind::Task
                ? request.session->createTask(request.accountId, request.calendarId, request.taskListId, request.draft, request.confirmUnverifiedSource)
                : request.session->createEvent(request.accountId, request.calendarId, request.draft);
            done({}, saved, request.session->calendars(request.accountId));
        });
        const auto list = creation.calendars.get();
        auto indexFor = [&](const std::string& id) {
            const auto found = std::find_if(list.begin(), list.end(), [&](const auto& c) { return c.accountId == id; });
            if (found == list.end()) throw std::runtime_error("Missing creation target");
            return static_cast<int>(found - list.begin()) + 1;
        };
        creation.selectDate("2026-11-05");
        creation.openEventModal(); creation.eventCalendarChosen(indexFor(b.id));
        creation.eventTitleEdited("Remote event"); creation.eventStartEdited("2026-11-05T10:00:00Z"); creation.eventEndEdited("2026-11-05T11:00:00Z");
        creation.createEvent();
        if (first->eventWrites != 0 || second->eventWrites != 1 || creation.eventModalOpen.get())
            throw std::runtime_error("Event was not sent to the selected account");
        if (creation.saveReceipt.get().find("Device · iCloud owner") == std::string::npos ||
            creation.saveReceipt.get().find("Same name") == std::string::npos)
            throw std::runtime_error("Remote event receipt did not identify the selected account and calendar");
        if (creation.inspector.get().calendar.find("iCloud owner") == std::string::npos ||
            creation.inspector.get().updated.find("iCloud owner") == std::string::npos)
            throw std::runtime_error("External event inspector lost its account identity");
        creation.openTaskModal(); creation.eventCalendarChosen(indexFor(a.id));
        if (creation.modalMessage.get().find("date") == std::string::npos)
            throw std::runtime_error("Google task date-only warning was missing");
        if (creation.modalMessage.get().find("scheduled") == std::string::npos ||
            creation.modalMessage.get().find("deadline") == std::string::npos)
            throw std::runtime_error("Google task did not explain that its date is scheduled, not a deadline");
        if (creation.modalMessage.get().find("availability") == std::string::npos)
            throw std::runtime_error("Google task availability limitation was not explained");
        if (creation.eventAvailabilityEnabled.get())
            throw std::runtime_error("Google task allowed an unsaved availability choice");
        creation.eventEventMode();
        if (!creation.eventAvailabilityEnabled.get() || !creation.modalMessage.get().empty())
            throw std::runtime_error("Switching to an event did not restore availability");
        creation.eventTaskMode();
        creation.eventTitleEdited("Google task"); creation.eventStartEdited("2026-11-05T10:00:00Z"); creation.eventEndEdited("2026-11-05T11:00:00Z");
        creation.createEvent();
        if (first->taskWrites != 1 || first->selectedList != "one" || creation.eventModalOpen.get())
            throw std::runtime_error("Task did not use the selected account's default list");
        if (creation.saveReceipt.get().find("Google owner") == std::string::npos ||
            creation.saveReceipt.get().find("Personal") == std::string::npos)
            throw std::runtime_error("Task receipt did not identify its actual account and list");
        if (creation.connectedTasks.get().size() != 1 || creation.connectedTasks.get()[0].title != "Google task")
            throw std::runtime_error("Created task was not added to the loaded account snapshot");
        creation.openTaskModal(); creation.eventCalendarChosen(indexFor(b.id));
        if (creation.modalMessage.get().find("availability") == std::string::npos)
            throw std::runtime_error("iCloud task availability limitation was not explained");
        if (creation.eventAvailabilityEnabled.get())
            throw std::runtime_error("iCloud task allowed an unsaved availability choice");
        creation.eventTitleEdited("iCloud task"); creation.eventStartEdited("2026-11-05T10:00:00Z"); creation.eventEndEdited("2026-11-05T11:00:00Z");
        creation.createEvent();
        if (!creation.taskListModalOpen.get() || second->taskWrites != 0)
            throw std::runtime_error("Missing default did not request a list choice");
        creation.confirmTaskList();
        if (second->taskWrites != 0 || creation.taskListMessage.get().empty())
            throw std::runtime_error("Unchosen task list was silently selected");
        creation.taskListChosen(2); creation.confirmTaskList();
        if (second->taskWrites != 1 || second->selectedList != "two" || creation.eventModalOpen.get())
            throw std::runtime_error("Chosen account list was not used");
        if (creation.saveReceipt.get().find("iCloud owner") == std::string::npos ||
            creation.saveReceipt.get().find("Work") == std::string::npos)
            throw std::runtime_error("Task receipt did not identify the explicitly selected list");
        auto taskDefaults = creation.creationPreferences.get();
        taskDefaults.defaultTaskAccountId = b.id; taskDefaults.defaultTaskListId = "one"; taskDefaults.defaultTaskListName = "Personal";
        if (!creation.applyCreationPreferences(taskDefaults)) throw std::runtime_error("Could not save a default task list");
        const auto beforeDefault = second->taskWrites;
        creation.openTaskModal(); creation.eventTitleEdited("Preferred task");
        creation.eventStartEdited("2026-11-05T10:00:00Z"); creation.eventEndEdited("2026-11-05T11:00:00Z");
        if (creation.calendarChoices.get().selected_index != indexFor(b.id))
            throw std::runtime_error("The default task list did not select its owning account");
        creation.createEvent();
        if (second->taskWrites != beforeDefault + 1 || second->selectedList != "one" || creation.eventModalOpen.get())
            throw std::runtime_error("The saved task list was not used for its owning account");
        taskDefaults.defaultTaskListId = "two"; taskDefaults.defaultTaskListName = "Work";
        if (!creation.applyCreationPreferences(taskDefaults)) throw std::runtime_error("Could not save an unverified task list");
        creation.openTaskModal(); creation.eventTitleEdited("Confirm preferred task");
        creation.eventStartEdited("2026-11-05T10:00:00Z"); creation.eventEndEdited("2026-11-05T11:00:00Z"); creation.createEvent();
        if (!creation.taskListModalOpen.get() || second->taskWrites != beforeDefault + 1 || creation.taskListMessage.get().empty())
            throw std::runtime_error("An unverified default list was used without confirmation");
        creation.confirmTaskList();
        if (second->taskWrites != beforeDefault + 2 || second->selectedList != "two")
            throw std::runtime_error("Confirming an unverified default did not use its exact list");
        taskDefaults.defaultTaskListId = "missing"; taskDefaults.defaultTaskListName = "Missing";
        if (!creation.applyCreationPreferences(taskDefaults)) throw std::runtime_error("Could not retain an unavailable list identity");
        creation.openTaskModal(); creation.eventTitleEdited("Missing preferred list");
        creation.eventStartEdited("2026-11-05T10:00:00Z"); creation.eventEndEdited("2026-11-05T11:00:00Z"); creation.createEvent();
        if (!creation.taskListModalOpen.get() || second->taskWrites != beforeDefault + 2 ||
            creation.taskListMessage.get().find("unavailable") == std::string::npos)
            throw std::runtime_error("An unavailable default list silently fell back to another list");
        creation.cancelTaskList(); creation.cancelEvent();
        if (!creation.applyCreationPreferences({})) throw std::runtime_error("Could not clear task defaults");
        CalendarSetState taskSet;
        const auto deviceCalendar = list[static_cast<std::size_t>(indexFor(b.id) - 1)].id;
        taskSet.sets.push_back({"set-1", "Device tasks", {deviceCalendar}, {{b.id,"one","Personal"}}, deviceCalendar, b.id, "one"});
        taskSet.activeId = "set-1";
        if (!creation.applyCalendarSets(taskSet)) throw std::runtime_error("Could not activate the task-list set");
        creation.openTaskModal(); creation.eventTitleEdited("Set default task");
        creation.eventStartEdited("2026-11-05T10:00:00Z"); creation.eventEndEdited("2026-11-05T11:00:00Z");
        auto changedGlobal = creation.creationPreferences.get(); changedGlobal.defaultTaskAccountId = a.id;
        changedGlobal.defaultTaskListId = "one"; changedGlobal.defaultTaskListName = "Personal";
        if (!creation.applyCreationPreferences(changedGlobal)) throw std::runtime_error("Could not change global defaults during a draft");
        creation.createEvent();
        if (second->taskWrites != beforeDefault + 3 || second->selectedList != "one" || creation.eventModalOpen.get())
            throw std::runtime_error("A set draft did not retain its exact account and task list");
        taskSet.activeId.clear();
        if (!creation.applyCalendarSets(taskSet) || !creation.applyCreationPreferences({}))
            throw std::runtime_error("Could not leave the task-list set");
        auto returnToday = creation.creationPreferences.get(); returnToday.goTodayAfterAdding = true;
        if (!creation.applyCreationPreferences(returnToday)) throw std::runtime_error("Could not enable after-creation navigation");
        const auto now = iiCalendarIntegration::Clock::sample().wallTime;
        const auto today = iiCalendarIntegration::TimeZone(creation.zoneName.get()).at(now).local.date;
        const auto away = today.addDays(-20);
        ExternalCreationCompletion navigateCompletion;
        ExternalCreationRequest navigateRequest;
        creation.setExternalWriteRequest([&](ExternalCreationRequest request, ExternalCreationCompletion done) {
            navigateRequest = std::move(request); navigateCompletion = std::move(done);
        });
        creation.selectDate(away.toString()); creation.openEventModal(); creation.eventCalendarChosen(indexFor(b.id));
        creation.eventTitleEdited("Pending navigation"); creation.createEvent();
        if (!navigateCompletion || creation.presentation->anchor() != away)
            throw std::runtime_error("A pending remote creation changed the selected date");
        navigateCompletion(iiCalendarIntegration::ExternalCalendarErrorCode::Transport, {}, {});
        if (creation.presentation->anchor() != away || !creation.eventModalOpen.get())
            throw std::runtime_error("A failed remote creation changed the selected date");
        creation.createEvent();
        auto confirmed = navigateRequest.session->createEvent(navigateRequest.accountId, navigateRequest.calendarId, navigateRequest.draft);
        navigateCompletion({}, confirmed, navigateRequest.session->calendars(navigateRequest.accountId));
        if (creation.presentation->anchor() != today)
            throw std::runtime_error("A confirmed remote creation did not return to today");
        if (!creation.applyCreationPreferences({})) throw std::runtime_error("Could not clear after-creation navigation");
        ExternalCreationCompletion late;
        creation.setExternalWriteRequest([&](ExternalCreationRequest, ExternalCreationCompletion done) { late = std::move(done); });
        creation.openEventModal(); creation.eventCalendarChosen(indexFor(b.id)); creation.eventTitleEdited("Pending");
        creation.eventStartEdited("2026-11-05T10:00:00Z"); creation.eventEndEdited("2026-11-05T11:00:00Z");
        creation.createEvent(); creation.createEvent(); creation.cancelEvent();
        if (!late || !creation.eventSaving.get() || !creation.eventModalOpen.get() || !creation.saveReceipt.get().empty())
            throw std::runtime_error("Pending provider write allowed a duplicate or discarded its draft");
        late(iiCalendarIntegration::ExternalCalendarErrorCode::Transport, {}, {});
        if (creation.eventSaving.get() || !creation.eventModalOpen.get() || !creation.saveReceipt.get().empty() ||
            creation.modalMessage.get().find("may have been created") == std::string::npos)
            throw std::runtime_error("Unknown provider outcome was reported as a definite failure");
        creation.createEvent();
        const auto stale = late;
        creation.signOut();
        stale({}, {}, {});
        if (creation.localActive.get() || creation.workspace || creation.eventModalOpen.get())
            throw std::runtime_error("A late creation result revived a signed-out workspace");
    }
    LoginViewModel model;
    model.calendarEdited("unowned");model.createCalendar();
    if(!model.calendars.get().empty())throw std::runtime_error("Calendar created without local session");
    model.connectGoogle();
    if(model.localActive.get() || model.status.get().find("not configured") == std::string::npos)
        throw std::runtime_error("Unconfigured provider must not report a connection");
    CalendarProvider requested = CalendarProvider::ICloud;
    model.setProviderRequest([&](CalendarProvider provider) { requested = provider; });
    model.connectOutlook();
    if(requested != CalendarProvider::Outlook || model.localActive.get())
        throw std::runtime_error("Provider selection must request authorization without claiming success");
    {
        // No calendar data is selected or imported until an offered device source is chosen.
        std::string selected;
        model.offerDeviceSources(CalendarProvider::ICloud, {{"one", "Personal"}, {"two", "Work"}},
                                 [&](const DeviceCalendarSource& source) { selected = source.id; });
        if (!model.deviceSourcePickerOpen.get() || model.deviceSources.get().size() != 2 || model.localActive.get())
            throw std::runtime_error("Device source selection did not open");
        model.deviceSourceAction("unknown")();
        if (!selected.empty() || !model.deviceSourcePickerOpen.get())
            throw std::runtime_error("An unoffered source was accepted");
        model.deviceSourceAction("two")();
        if (selected != "two" || model.deviceSourcePickerOpen.get())
            throw std::runtime_error("The selected source did not reach the connection callback");
        model.offerDeviceSources(CalendarProvider::ICloud, {{"first-id", "iCloud"}, {"second-id", "iCloud"}},
                                 [&](const DeviceCalendarSource& source) { selected = source.id; });
        const auto duplicateSources = model.deviceSources.get();
        if (duplicateSources.size() != 2 || duplicateSources[0].name == duplicateSources[1].name)
            throw std::runtime_error("Same-named device accounts were indistinguishable");
        model.deviceSourceAction("second-id")();
        if (selected != "second-id") throw std::runtime_error("Duplicate device source changed the selected identifier");
        model.offerDeviceSources(CalendarProvider::ICloud, {{"one", "iCloud"}},
                                 [&](const DeviceCalendarSource&) { throw std::runtime_error("Cancelled source was selected"); });
        auto stale = model.deviceSourceAction("one");
        model.cancelDeviceSourceSelection();
        bool replacementSelected = false;
        model.offerDeviceSources(CalendarProvider::ICloud, {{"one", "iCloud"}},
                                 [&](const DeviceCalendarSource&) { replacementSelected = true; });
        stale();
        if (replacementSelected || !model.deviceSourcePickerOpen.get())
            throw std::runtime_error("A retired source row acted on a later selection");
        model.cancelDeviceSourceSelection();
    }
    model.openExternalWorkspace({"example.daymark", "owner", "device"});
    auto account = model.externalSession->connect({"external", "fixture", "Fixture"}, std::make_shared<ExternalFixture>());
    auto window = iiCalendarIntegration::TimeRange{iiCalendarIntegration::Instant::parse("2026-11-01T00:00:00Z"), iiCalendarIntegration::Instant::parse("2026-12-01T00:00:00Z")};
    auto snapshots = model.externalSession->synchronize(account.id, window);
    auto sourceSession = model.externalSession;
    model.publishExternal(sourceSession, account.id, snapshots);
    if (!model.localActive.get() || model.calendars.get().size() != 1 || model.workspace->events(snapshots[0].id).at(0).title != "External meeting")
        throw std::runtime_error("Connected account snapshot was not published");
    const auto originalWorkspace = model.workspace;
    model.openAccountPicker();
    if (!model.accountPickerOpen.get()) throw std::runtime_error("Account picker did not open");
    model.openExternalWorkspace({"example.daymark", "different-owner", "different-device"});
    const auto secondSession = model.externalSession;
    if (secondSession == sourceSession || model.workspace != originalWorkspace || !sourceSession->isOpen())
        throw std::runtime_error("A new authorization displaced the connected account");
    auto second = secondSession->connect({"second", "fixture", "Second account"}, std::make_shared<ExternalFixture>(), window);
    const auto secondSnapshots = secondSession->calendars(second.id);
    model.publishExternal(secondSession, second.id, secondSnapshots);
    if (model.accountPickerOpen.get() || model.calendars.get().size() != 2 || !sourceSession->isOpen())
        throw std::runtime_error("Connecting another account discarded the first account");
    const auto rows = model.sidebarRows.get();
    auto groupContains = [&](const std::string& accountId, const std::string& calendarId) {
        bool inGroup = false;
        for (const auto& row : rows) {
            if (row.account) inGroup = row.id == "account:" + accountId;
            else if (row.calendarId == calendarId) return inGroup;
        }
        return false;
    };
    if (!groupContains(account.id, snapshots[0].id) || !groupContains(second.id, secondSnapshots[0].id))
        throw std::runtime_error("Calendars were not placed beneath their own account");
    model.openAccountPicker();
    model.openExternalWorkspace({"example.daymark", "ignored", "ignored"});
    auto replacement = model.externalSession;
    auto reconnected = replacement->connect({"external", "fixture", "Fixture"}, std::make_shared<ExternalFixture>(), window);
    if (reconnected.id != account.id || !sourceSession->isOpen())
        throw std::runtime_error("A reconnect changed the account identity before publication");
    model.publishExternal(replacement, reconnected.id, replacement->calendars(reconnected.id));
    if (sourceSession->isOpen() || !secondSession->isOpen() || model.calendars.get().size() != 2)
        throw std::runtime_error("Successful reconnect did not replace only its own session");
    sourceSession = replacement;
    model.toggleCalendar(snapshots[0].id);
    const auto afterToggle = model.sidebarRows.get();
    const auto firstRow = std::find_if(afterToggle.begin(), afterToggle.end(), [&](const auto& row) { return row.calendarId == snapshots[0].id; });
    const auto secondRow = std::find_if(afterToggle.begin(), afterToggle.end(), [&](const auto& row) { return row.calendarId == secondSnapshots[0].id; });
    if (firstRow == afterToggle.end() || secondRow == afterToggle.end() || firstRow->visible || !secondRow->visible)
        throw std::runtime_error("A calendar visibility change affected another account");
    model.openAccountPicker();
    model.openExternalWorkspace({"example.daymark", "ignored", "ignored"});
    const auto pending = model.externalSession;
    std::promise<void> started, proceed;
    auto startedFuture = started.get_future();
    auto fixture = std::make_shared<BlockingExternalFixture>(started, proceed.get_future().share());
    auto waiting = std::async(std::launch::async, [pending, fixture, window] {
        try { (void)pending->connect({"waiting", "fixture", "Waiting"}, fixture, window); return false; }
        catch (const std::exception&) { return true; }
    });
    if (startedFuture.wait_for(std::chrono::seconds(5)) != std::future_status::ready) {
        proceed.set_value();
        (void)waiting.get();
        throw std::runtime_error("Pending provider did not start");
    }
    model.cancelAccountPicker();
    proceed.set_value();
    if (!waiting.get()) throw std::runtime_error("Cancelled provider published an in-flight connection");
    if (pending->isOpen() || !sourceSession->isOpen() || !secondSession->isOpen() || model.calendars.get().size() != 2)
        throw std::runtime_error("Cancelling a pending connection damaged an existing account");
    if (!secondSession->disconnect(second.id)) throw std::runtime_error("Second account was not disconnected");
    model.removeExternal(secondSession, second.id);
    if (model.calendars.get().size() != 1 || !sourceSession->isOpen())
        throw std::runtime_error("Removing one account damaged another account");
    if (!sourceSession->disconnect(account.id)) throw std::runtime_error("External account was not disconnected");
    model.removeExternal(sourceSession, account.id);
    if (!model.calendars.get().empty()) throw std::runtime_error("Disconnected account remained visible");
    model.signOut();
    if (model.localActive.get() || model.externalSession || model.workspace)
        throw std::runtime_error("Sign-out retained external state");
    bool staleRejected = false;
    try { model.publishExternal(sourceSession, account.id, snapshots); } catch (const std::invalid_argument&) { staleRejected = true; }
    if (!staleRejected) throw std::runtime_error("A retired account snapshot was accepted");
    {
        LoginViewModel shared;
        shared.openExternalWorkspace({"example.daymark", "shared-owner", "shared-device"});
        auto session = shared.externalSession;
        auto first = session->connect({"first", "fixture", "First"}, std::make_shared<ExternalFixture>(), window);
        auto other = session->connect({"other", "fixture", "Other"}, std::make_shared<ExternalFixture>(), window);
        shared.publishExternal(session, first.id, session->calendars(first.id));
        shared.publishExternal(session, other.id, session->calendars(other.id));
        if (!session->disconnect(first.id)) throw std::runtime_error("Shared-session account did not disconnect");
        shared.removeExternal(session, first.id);
        if (!session->isOpen() || shared.calendars.get().size() != 1)
            throw std::runtime_error("Removing one shared-session account retired another");
        shared.signOut();
    }
    model.edited("  creator-123  ");
    model.continueLocal();
    if(model.localIdentity.get()!="creator-123" || !model.localActive.get())throw std::runtime_error("Local identifier was not retained");
    if(model.status.get()!="Continuing locally as creator-123. Account ownership is not verified.")throw std::runtime_error("Unverified state is not explicit");
    model.openEventModal();
    if(model.eventModalOpen.get())throw std::runtime_error("Event modal opened without a calendar");
    model.openCalendarModal();
    if(!model.calendarModalOpen.get())throw std::runtime_error("Calendar modal did not open");
    model.createCalendar();
    if(!model.calendarModalOpen.get() || model.modalMessage.get().empty())throw std::runtime_error("Invalid calendar must keep modal open");
    model.calendarEdited("discard");model.cancelCalendar();
    if(model.calendarModalOpen.get() || !model.calendarName.get().empty() || !model.calendars.get().empty())throw std::runtime_error("Calendar cancellation failed");
    model.openCalendarModal();model.calendarEdited("Work"); model.createCalendar();
    if(model.calendarModalOpen.get())throw std::runtime_error("Successful calendar creation did not close modal");
    if(model.calendars.get().size()!=1 || model.eventCalendar.get()!="Work")throw std::runtime_error("Calendar creation failed");
    model.openEventModal();
    if(!model.eventModalOpen.get())throw std::runtime_error("Event modal did not open");
    model.selectDate("2026-10-23");model.eventQuickEdited("Review Fri 2-3pm /Studio");
    if(model.eventTitle.get()!="Review" || model.eventStart.get()!="2026-10-23 14:00" || model.eventLocation.get()!="Studio" || model.eventQuickPreview.get().empty())
        throw std::runtime_error("Quick entry did not populate its editable preview");
    model.eventStartEdited("2026-10-23 14:30");
    if(!model.eventQuickPreview.get().empty())throw std::runtime_error("Editing retained a stale quick-entry preview");
    const std::string precise="2026-10-23T14:30:42.123456789Z";
    model.eventStartEdited(precise);
    const auto shownDay=model.eventStartDate.get();
    model.pickerDateAction(shownDay)();
    if(model.eventStart.get()!=precise)throw std::runtime_error("Choosing the same date rewrote a precise instant");
    if(!model.timePicker.showTime(model.eventStartTime.get()))throw std::runtime_error("Precise event time did not project");
    model.applyTimePicker();
    if(model.eventStart.get()!=precise)throw std::runtime_error("Applying the same time rewrote a precise instant");
    const auto following=iiCalendarIntegration::Date::parse(shownDay).addDays(1);
    model.pickerDateAction(following.toString())();
    const auto zone=iiCalendarIntegration::TimeZone(model.eventDraftZone);
    const auto local=zone.at(calendarParseTime(model.eventStart.get(),zone)).local;
    if(local.date!=following||local.time.second()!=42||local.time.fraction()!=123456789000000000ULL)
        throw std::runtime_error("Changing a date discarded sub-minute event precision");
    model.cancelEvent();model.openEventModal();
    model.createEvent();
    if(!model.eventModalOpen.get() || model.modalMessage.get().empty())throw std::runtime_error("Invalid event must keep modal open");
    model.eventTitleEdited("Discard");model.cancelEvent();
    if(model.eventModalOpen.get() || !model.eventTitle.get().empty() || !model.events.get().empty())throw std::runtime_error("Event cancellation failed");
    model.openEventModal();
    model.eventTitleEdited("Planning");model.eventStartEdited("2026-11-05T10:00:00Z");model.eventEndEdited("2026-11-05T11:00:00Z");model.createEvent();
    if(model.eventModalOpen.get())throw std::runtime_error("Successful event creation did not close modal");
    if(model.events.get().size()!=1 || model.events.get()[0].title!="Planning" || model.events.get()[0].start.empty() || model.events.get()[0].end.empty())throw std::runtime_error("Event creation failed");
    const auto eventId=model.events.get()[0].id;
    model.editSelectedEvent();
    if(!model.eventModalOpen.get() || model.eventEditingId.get()!=eventId)throw std::runtime_error("Selected event did not open for editing");
    model.eventTitleEdited("Updated planning");model.eventLocationEdited("Studio");model.eventNotesEdited("Bring notes");model.createEvent();
    const auto updated=model.workspace->event(eventId);
    if(!updated || updated->title!="Updated planning" || updated->location.name!="Studio" || updated->description!="Bring notes" || model.events.get().size()!=1)
        throw std::runtime_error("Event editing failed");
    model.openEventModal();model.eventTitleEdited("All-day task");model.eventAllDayEdited(true);model.eventTaskMode();
    model.eventStartEdited("2026-11-07");model.eventEndEdited("2026-11-08");model.eventBusyEdited(false);model.createEvent();
    const auto created=model.workspace->event(model.events.get().back().id);
    if(!created || created->kind!=iiCalendarIntegration::EventKind::Task || !std::holds_alternative<iiCalendarIntegration::AllDaySchedule>(created->schedule) || created->busy)
        throw std::runtime_error("All-day task was not retained");
    const auto localWorkspace = model.workspace;
    model.openExternalWorkspace({"example.daymark", "another-owner", "another-device"});
    auto localAttachment = model.externalSession;
    auto attached = localAttachment->connect({"local-attachment", "fixture", "Fixture"}, std::make_shared<ExternalFixture>(), window);
    model.publishExternal(localAttachment, attached.id, localAttachment->calendars(attached.id));
    if (model.workspace != localWorkspace || !model.workspace->event(eventId) || model.calendars.get().size() != 2)
        throw std::runtime_error("Adding an account discarded local calendar data");
    const auto localRows = model.sidebarRows.get();
    if (std::none_of(localRows.begin(), localRows.end(), [](const auto& row) { return row.account && row.name == "On this device"; }))
        throw std::runtime_error("Local calendars were not kept in their own group");
    model.signOut();
    if(model.localActive.get()||!model.localIdentity.get().empty()||!model.identifier.get().empty())throw std::runtime_error("Sign-out did not clear local identity");
    if(!model.calendars.get().empty()||!model.events.get().empty())throw std::runtime_error("Sign-out retained workspace data");
    model.edited("second-owner");model.continueLocal();
    if(!model.calendars.get().empty()||!model.events.get().empty())throw std::runtime_error("Different local session received prior data");
    model.signOut();
    model.identifier.set("  \t  "); model.continueLocal();
    if(model.localActive.get())throw std::runtime_error("Blank identifier accepted");
    model.identifier.set(std::string(257,'x')); model.continueLocal();
    if(model.localActive.get())throw std::runtime_error("Oversize identifier accepted");
    model.identifier.set("bad\nline"); model.continueLocal();
    if(model.localActive.get())throw std::runtime_error("Control character accepted");
    model.identifier.set(std::string("\xFF",1)); model.continueLocal();
    if(model.localActive.get())throw std::runtime_error("Invalid UTF-8 accepted");
    {
        using namespace iiCalendarIntegration;
        LoginViewModel indicators; indicators.edited("owner"); indicators.continueLocal();
        indicators.calendarEdited("Visible"); indicators.createCalendar();
        auto preferences=indicators.viewPreferences.get();preferences.overrideDisplayTimeZone=true;preferences.displayTimeZone="UTC";
        if(!indicators.applyViewPreferences(preferences))throw std::runtime_error("Indicator fixture timezone was rejected");
        const auto now=Instant::parse("2026-11-27T10:00:00Z");
        indicators.presentation->observeToday(Date(2026,11,27));
        CalendarEventDraft item;item.calendarId=indicators.calendars.get().front().id;item.title="Conference";
        item.start="2026-11-27T09:00:00Z";item.end="2026-11-27T11:00:00Z";item.url="https://meet.example/room";
        const auto created=indicators.workspace->createEvent(item);
        indicators.refreshCalendar();
        std::vector<CalendarIndicatorPresentation> delivered;bool fail=true;
        indicators.setIndicatorSink([&](auto value)->ii::core::Result<void>{
            if(fail){fail=false;return ii::core::fail(ii::core::ErrorCode::failed,"fixture");}
            delivered.push_back(std::move(value));return {};
        },{true,true,true,true,true},"UTC");
        indicators.updateIndicator(now);
        if(indicators.indicatorStatus.get().empty())throw std::runtime_error("Indicator failure was not reported");
        indicators.updateIndicator(now);
        if(delivered.empty() || delivered.back().conferenceUrl!="https://meet.example/room" ||
           !indicators.indicatorConferenceCurrent("https://meet.example/room",now) ||
           indicators.indicatorConferenceCurrent("https://meet.example/room",Instant::parse("2026-11-27T11:00:00Z")))
            throw std::runtime_error("A stale or retried conference indicator was not handled correctly");
        const auto previousPublications=delivered.size();
        indicators.indicatorEffectFailed();
        if(indicators.indicatorStatus.get().empty())throw std::runtime_error("Deferred native failure was not reported");
        indicators.updateIndicator(now);
        if(delivered.size()!=previousPublications+1 || !indicators.indicatorStatus.get().empty())
            throw std::runtime_error("Deferred native failure did not retry the unchanged presentation");
        indicators.workspace->setEventHidden(created.id,"",true);indicators.refreshCalendar();indicators.updateIndicator(now);
        if(indicators.indicatorConferenceCurrent("https://meet.example/room",now))throw std::runtime_error("A hidden event retained its conference action");
        indicators.clearWorkspace();
        if(!delivered.back().conferenceUrl.empty() || !delivered.back().badge.empty())throw std::runtime_error("Sign-out retained private indicator data");
    }
    {
        LoginViewModel personal; personal.edited("owner"); personal.continueLocal();
        personal.calendarEdited("Personal"); personal.createCalendar(); personal.openTaskModal();
        personal.eventTitleEdited("Write journal"); personal.eventStartEdited("2026-11-30T09:00:00Z");
        personal.eventEndEdited("2026-11-30T10:00:00Z"); personal.eventPriorityEdited("2");
        personal.eventProgressEdited("100"); personal.eventDeadlineEdited("2026-12-01 18:00"); personal.eventTagsEdited("writing, home");
        personal.eventReferenceURLEdited("https://example.com/journal"); personal.eventRepeatChosen(2);
        personal.eventRepeatIntervalEdited("2"); personal.eventRepeatCountEdited("4"); personal.createEvent();
        if (!personal.eventModalOpen.get() || personal.modalMessage.get().find("0 to 99") == std::string::npos || !personal.events.get().empty())
            throw std::runtime_error("Invalid task progress changed the workspace");
        personal.eventProgressEdited("35"); personal.createEvent();
        if (personal.eventModalOpen.get() || personal.events.get().size() != 1)
            throw std::runtime_error("Personal task details did not save");
        const auto saved = personal.workspace->event(personal.events.get().front().id);
        if (!saved || saved->priority != 2 || saved->percentComplete != 35 || !saved->due || saved->tags.size() != 2 ||
            saved->url != "https://example.com/journal" || saved->recurrence.interval != 2 || saved->recurrence.count != 4)
            throw std::runtime_error("Personal task details did not reach storage");
        personal.editSelectedEvent();
        if (personal.modalMessage.get().find("series") == std::string::npos)
            throw std::runtime_error("Recurring task editing did not disclose the series scope");
        personal.eventTitleEdited("Write a journal"); personal.createEvent();
        const auto edited = personal.workspace->event(saved->id);
        if (!edited || edited->title != "Write a journal" || edited->tags != saved->tags ||
            edited->recurrence != saved->recurrence || edited->percentComplete != saved->percentComplete || edited->due != saved->due)
            throw std::runtime_error("Editing a title discarded personal task details");
    }
    model.edited("사용자"); model.continueLocal();
    if(!model.localActive.get()||model.localIdentity.get()!="사용자")throw std::runtime_error("Valid UTF-8 rejected");
    model.edited(std::string("a\0b",3)); model.continueLocal();
    if(model.localActive.get()||!model.localIdentity.get().empty())throw std::runtime_error("Invalid replacement retained identity");
}
