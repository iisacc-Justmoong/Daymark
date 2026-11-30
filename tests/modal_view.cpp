#include "CalendarView.generated.h"
#include "../../../../SDK/iiGUI/src/Widgets/WidgetState.h"
#include <LVUI/StyleTokens.h>
#include <algorithm>
#include <cmath>
#include <memory>
#include <stdexcept>
#include <string>

using ii::gui::detail::WidgetState;
template<class T>T take(ii::core::Result<T> value){if(!value)throw std::runtime_error(value.error().message);return std::move(*value);}
void good(ii::core::Result<void> value){if(!value)throw std::runtime_error(value.error().message);}
ii::gui::Widget find(const std::shared_ptr<WidgetState>& tree,const std::string& id){
    for(const auto& item:take(tree->snapshots()))if(item.id==id||item.id.ends_with("/"+id))return take(tree->find(item.id));
    throw std::runtime_error("Missing widget: "+id);
}
// A list selector owns an internal content host between its public root and control.
ii::gui::Widget selectorControl(const std::shared_ptr<WidgetState>& tree,const std::string& name){
    std::string details;
    for(const auto& item:take(tree->snapshots())) {
        if(item.accessibility_name==name&&item.id.ends_with("/control"))
            return take(tree->find(item.id));
        if(item.id.ends_with("/control")) details += " " + item.id + "(" + item.accessibility_name + ")";
    }
    throw std::runtime_error("Missing selector control: "+name+details);
}
// Inspect the rendered material underlay, including its outer gradient stops.
void expectRedMaterial(const ii::gui::CanvasFrame& frame,const std::string& name){
    std::size_t coloredPixels=0,bluePixels=0;
    for(const auto& layer:frame.overlays) if(layer.backdrop&&layer.backdrop->underlay){
        const auto rgba=layer.backdrop->underlay->rgba();
        for(std::size_t at=0;at+3<rgba.size();at+=4) if(rgba[at+3]>4){
            ++coloredPixels;
            if(rgba[at+2]>rgba[at]+2)++bluePixels;
        }
    }
    if(!coloredPixels||bluePixels)throw std::runtime_error(name+" material contains a blue accent");
}
int main(){
    using View=lvui_generated::CalendarView;
    auto tree=std::make_shared<WidgetState>([](ii::runtime::Task task){task();});
    auto host=take(tree->content_host({},"host",{1280,800}));
    std::shared_ptr<View::Scope> scope;
    good(host.set_content([&](auto& builder){return View::build(builder,{}, {},&scope);}));
    auto& model=scope->backend_0;
    model.setWidgetLookup([weak=std::weak_ptr{tree}](std::string_view id)->ii::core::Result<ii::gui::Widget>{
        const auto owner=weak.lock();
        if(!owner)return ii::core::fail(ii::core::ErrorCode::closed,"Test host closed");
        try{return find(owner,std::string(id));}
        catch(const std::exception& e){return ii::core::fail(ii::core::ErrorCode::not_found,e.what());}
    });
    model.edited("creator");model.continueLocal();
    auto calendar=find(tree,"calendar-modal");auto event=find(tree,"event-modal");
    good(find(tree,"open-task").activate());
    if(model.eventModalOpen.get()||model.eventTask.get())
        throw std::runtime_error("New Task started a draft without a calendar");
    model.openCalendarModal();
    if(!take(calendar.snapshot()).opened)throw std::runtime_error("Calendar modal failed to open");
    auto input=find(tree,"calendar-name");
    model.calendarEdited("draft");good(calendar.cancel_popup());
    if(model.calendarModalOpen.get()||!model.calendarName.get().empty()||input.snapshot())throw std::runtime_error("Dismissal did not retire calendar draft");
    model.openCalendarModal();model.calendarEdited("Work");model.createCalendar();
    if(take(calendar.snapshot()).opened||model.calendars.get().size()!=1)throw std::runtime_error("Calendar save did not close popup");
    model.selectDate("2026-11-05");
    good(find(tree,"open-task").activate());
    if(!model.eventModalOpen.get()||!model.eventTask.get()||model.eventIsEvent.get()||
       model.eventModalTitle.get()!="New Task"||model.eventModalAction.get()!="Add task"||
       model.eventStartDate.get()!="2026-11-05")
        throw std::runtime_error("New Task did not open a task draft");
    model.eventEventMode();
    if(model.eventModalTitle.get()!="New event"||model.eventModalAction.get()!="Add event")
        throw std::runtime_error("Switching to event did not update the dialog labels");
    model.eventTaskMode();
    if(model.eventModalTitle.get()!="New Task"||model.eventModalAction.get()!="Add task")
        throw std::runtime_error("Switching back to task did not update the dialog labels");
    model.eventTitleEdited("Task from toolbar");
    model.eventStartEdited("2026-11-05 10:00");model.eventEndEdited("2026-11-05 11:00");
    good(find(tree,"event-add").activate());
    const auto savedTasks=model.workspace->events(model.calendars.get().front().id);
    if(model.eventModalOpen.get()||savedTasks.size()!=1||
       savedTasks.front().kind!=iiCalendarIntegration::EventKind::Task||
       model.status.get()!="Task created for this local session.")
        throw std::runtime_error("New Task did not save a task");
    const auto receiptText = find(tree,"save-receipt-text").text_content({0,model.saveReceipt.get().size()});
    if (!receiptText || receiptText->text.find("On this device") == std::string::npos || receiptText->text.find("Work") == std::string::npos)
        throw std::runtime_error("The saved destination was not displayed after the dialog closed");
    model.toggleFreeTime();
    (void)take(tree->drawing_snapshot({1280,800}));
    const auto finderStatus = take(find(tree,"workspace-message").snapshot());
    const auto receiptWhileFinding = take(find(tree,"save-receipt-text").snapshot());
    const auto receiptContainer = take(find(tree,"save-receipt").snapshot());
    const auto canvas = take(find(tree,"calendar-canvas").snapshot());
    if (!model.findingFreeTime.get() || finderStatus.text.empty() || finderStatus.text != model.freeTimeMessage.get() || !receiptWhileFinding.visible)
        throw std::runtime_error("The saved destination hid the free-time status or disappeared: text=" + finderStatus.text +
                                 ", receipt=" + std::to_string(receiptWhileFinding.visible) +
                                 ", receipt bounds=" + std::to_string(receiptWhileFinding.bounds.y) + "/" + std::to_string(receiptWhileFinding.bounds.height) +
                                 ", container=" + std::to_string(receiptContainer.bounds.y) + "/" + std::to_string(receiptContainer.bounds.height) +
                                 ", canvas=" + std::to_string(canvas.bounds.y) + "/" + std::to_string(canvas.bounds.height));
    good(find(tree,"dismiss-save-receipt").activate());
    if (!model.saveReceipt.get().empty()) throw std::runtime_error("The saved destination could not be dismissed");
    model.toggleFreeTime();
    model.editSelectedEvent();
    if(!model.eventModalOpen.get()||model.eventModalTitle.get()!="Edit task"||model.eventModalAction.get()!="Save task")
        throw std::runtime_error("Editing a task did not use task labels");
    model.eventEventMode();
    if(model.eventModalTitle.get()!="Edit event"||model.eventModalAction.get()!="Save event")
        throw std::runtime_error("Switching an edited task did not update the dialog labels");
    model.cancelEvent();
    good(find(tree,"open-event").activate());
    model.openTaskModal();
    if(model.eventTask.get()||model.eventModalTitle.get()!="New event")
        throw std::runtime_error("New Task replaced an already open event draft");
    if(!take(event.snapshot()).opened)throw std::runtime_error("Event modal failed to open");
    for (const auto& item : take(tree->snapshots()))
        if (item.visible && item.id.ends_with("/event-title"))
            throw std::runtime_error("The initial quick-add form duplicated its title input");
        else if (item.visible && (item.id.ends_with("/event-location") || item.id.ends_with("/event-tags") ||
                             item.id.ends_with("/event-alert") || item.id.ends_with("/event-repeat") || item.id.ends_with("/event-notes")))
            throw std::runtime_error("Optional event details were visible before the user opened them");
    good(find(tree,"event-quick").focus());
    good(tree->input({.kind=ii::gui::WidgetInputKind::text,.text="Budget review"}));
    if (model.eventQuickInput.get() != "Budget review" || model.eventTitle.get() != "Budget review" ||
        model.eventQuickTitleVisible.get())
        throw std::runtime_error("Typing a title into the quick field did not update the draft");
    good(tree->input({.kind=ii::gui::WidgetInputKind::key_down,.key=ii::gui::WidgetKey::select_all}));
    good(tree->input({.kind=ii::gui::WidgetInputKind::key_down,.key=ii::gui::WidgetKey::backspace}));
    if (!model.eventQuickInput.get().empty() || !model.eventTitle.get().empty())
        throw std::runtime_error("Clearing the quick field left a stale title in the draft");
    (void)take(tree->drawing_snapshot({1280,800}));
    if (take(event.snapshot()).bounds.height >= 610)
        throw std::runtime_error("The initial quick-add dialog did not become smaller");
    good(find(tree,"event-details-toggle").activate());
    if (!model.eventDetailsOpen.get()) throw std::runtime_error("Details did not open");
    model.eventLocationEdited("Keep this room"); model.eventTagsEdited("home, focus");
    good(find(tree,"event-details-toggle").activate());
    if (model.eventDetailsOpen.get() || model.eventLocation.get() != "Keep this room" || model.eventTags.get() != "home, focus")
        throw std::runtime_error("Collapsing details discarded a draft value");
    good(find(tree,"event-details-toggle").activate());
    const auto drawing=take(tree->drawing_snapshot({1280,800}));
    const auto surface=lvui::figma_defaults::panel_surface_panel;
    const auto linear=[](double c){return c<=.04045?c/12.92:std::pow((c+.055)/1.055,2.4);};
    const auto containsSurface=[&](const auto& panels){return std::any_of(panels.begin(),panels.end(),[&](const auto& p){
        const auto near=[](double a,double b){return std::abs(a-b)<1e-5;};
        return near(p.bounds.width,600)&&p.bounds.height>=610&&p.bounds.height<=720&&near(p.radius,12)&&p.stroke_width==0&&
               near(p.top.red,linear(surface.red))&&near(p.top.green,linear(surface.green))&&
               near(p.top.blue,linear(surface.blue))&&near(p.top.alpha,surface.alpha);
    });};
    if(!containsSurface(drawing.panels)&&std::none_of(drawing.overlays.begin(),drawing.overlays.end(),
       [&](const auto& layer){return containsSurface(layer.panels);}))
        throw std::runtime_error("Event modal surface is not a rounded LVUI panel");
    for(const auto* id:{"event-start-date","event-start-time","event-end-date","event-end-time",
                        "event-date-picker","event-time-picker"}) (void)find(tree,id);
    if(model.eventStartDate.get().empty()||model.eventStartTime.get()!="09:00"||
       model.eventEndTime.get()!="10:00")
        throw std::runtime_error("Event date and time components were not seeded separately");
    auto title=find(tree,"event-quick");
    const auto form=take(find(tree,"event-form").snapshot());
    if(form.bounds.width!=552)throw std::runtime_error("Quick add form must be 552 logical pixels inside the dialog");
    for(const auto* id:{"event-kind","event-calendar","event-availability","event-tags","event-priority","event-reference-url","event-alert","event-repeat","event-add"}){
        (void)find(tree,id);
    }
    (void)take(tree->drawing_snapshot({1280,800}));
    good(find(tree,"event-details-scroll").set_scroll_offset(120));
    good(find(tree,"event-priority").focus());
    good(tree->input({.kind=ii::gui::WidgetInputKind::key_down,.key=ii::gui::WidgetKey::select_all}));
    good(tree->input({.kind=ii::gui::WidgetInputKind::text,.text="3"}));
    if (model.eventPriority.get() != "3") throw std::runtime_error("Personal priority input did not reach the draft");
    good(find(tree,"event-details-scroll").set_scroll_offset(0));
    good(selectorControl(tree,"Availability").focus());
    good(tree->input({.kind=ii::gui::WidgetInputKind::key_down,.key=ii::gui::WidgetKey::down}));
    if (model.eventBusy.get()) throw std::runtime_error("Availability selector did not update the event draft");
    model.eventBusyEdited(true);
    model.eventAvailabilityEnabled.set(false);
    if (take(selectorControl(tree,"Availability").snapshot()).enabled)
        throw std::runtime_error("Availability selector remained enabled when a task cannot save it");
    model.eventAvailabilityEnabled.set(true);
    if (!take(selectorControl(tree,"Availability").snapshot()).enabled)
        throw std::runtime_error("Availability selector did not become editable again");
    model.eventTaskMode(); model.eventRepeatChosen(2);
    (void)take(tree->drawing_snapshot({1280,800}));
    for (const auto* id : {"event-progress", "event-deadline", "event-repeat-interval", "event-repeat-count"})
        (void)find(tree, id);
    model.eventRepeatChosen(0); model.eventEventMode();
    model.selectDate("2026-10-23");
    model.eventQuickEdited("Review Fri 25-26");
    (void)take(tree->drawing_snapshot({1280,800}));
    const auto quickBounds=take(find(tree,"event-quick").snapshot()).bounds;
    const auto feedback=take(find(tree,"quick-entry-feedback").snapshot());
    if(feedback.text.empty() || feedback.bounds.y < quickBounds.y + quickBounds.height ||
       feedback.bounds.y > quickBounds.y + quickBounds.height + 20 || take(find(tree,"event-add").snapshot()).enabled)
        throw std::runtime_error("Unrecognized quick input was not explained immediately below the field");
    (void)find(tree,"use-quick-title");
    good(host.set_extent({1024,720}));
    (void)take(tree->drawing_snapshot({1024,720}));
    const auto compactDialog=take(event.snapshot()).bounds;
    const auto compactFooter=take(find(tree,"event-footer").snapshot()).bounds;
    const auto detailsViewport=take(find(tree,"event-details-scroll").snapshot());
    if (compactFooter.y < compactDialog.y || compactFooter.y + compactFooter.height > compactDialog.y + compactDialog.height ||
        compactFooter.y + compactFooter.height > 720 || detailsViewport.content_height <= detailsViewport.bounds.height)
        throw std::runtime_error("Expanded quick-add details made the footer inaccessible in the minimum window");
    good(find(tree,"event-details-scroll").set_scroll_offset(detailsViewport.content_height));
    if (take(find(tree,"event-details-scroll").snapshot()).scroll_offset <= 0)
        throw std::runtime_error("Expanded details could not scroll");
    good(host.set_extent({1280,800}));
    good(find(tree,"use-quick-title").activate());
    if (model.eventQuickNeedsReview.get() || model.eventTitle.get() != "Review Fri 25-26")
        throw std::runtime_error("The title fallback button did not resolve the quick-entry error");
    model.eventQuickEdited("Review Fri 2–3pm /Studio");
    const auto preview=model.eventQuickPreview.get();
    if (!take(find(tree,"event-title").snapshot()).visible)
        throw std::runtime_error("The parsed title could not be reviewed or edited");
    if(preview.date!="Fri, Oct 23"||preview.time!="14:00–15:00"||preview.location!="Studio")
        throw std::runtime_error("Quick-add preview did not expose all three parsed fields");
    if(model.eventStartDate.get()!="2026-10-23"||model.eventStartTime.get()!="14:00"||
       model.eventEndDate.get()!="2026-10-23"||model.eventEndTime.get()!="15:00")
        throw std::runtime_error("Quick-add did not synchronize the date and time pickers");
    good(find(tree,"event-start-date").activate());
    if(!take(find(tree,"event-date-picker").snapshot()).opened||model.datePickerHeading.get()!="October 2026")
        throw std::runtime_error("Start date did not open its independent calendar");
    expectRedMaterial(take(tree->drawing_snapshot({1280,800})),"Date picker");
    good(find(tree,"picker-next-month").activate());
    if(model.datePickerHeading.get()!="November 2026")throw std::runtime_error("Date picker month did not advance");
    auto pickerItems=take(tree->snapshots());
    const auto selected=std::find_if(pickerItems.begin(),pickerItems.end(),[](const auto& item){
        return item.visible&&item.accessibility_name=="2026-11-02"&&item.id.ends_with("/picker-date");
    });
    if(selected==pickerItems.end())throw std::runtime_error("Date picker did not expose the chosen date");
    good(take(tree->find(selected->id)).activate());
    if(model.eventStart.get()!="2026-11-02 14:00"||take(find(tree,"event-date-picker").snapshot()).opened)
        throw std::runtime_error("Date selection did not update the start or close the picker");
    good(find(tree,"event-end-time").activate());
    if(!take(find(tree,"event-time-picker").snapshot()).opened)throw std::runtime_error("Time picker did not open");
    expectRedMaterial(take(tree->drawing_snapshot({1280,800})),"Time picker");
    good(selectorControl(tree,"Hour").focus());
    good(tree->input({.kind=ii::gui::WidgetInputKind::key_down,.key=ii::gui::WidgetKey::down}));
    good(selectorControl(tree,"Minute").focus());
    good(tree->input({.kind=ii::gui::WidgetInputKind::key_down,.key=ii::gui::WidgetKey::down}));
    if(model.timePickerHour.get()!=16||model.timePickerMinute.get()!=1)
        throw std::runtime_error("Time selector keyboard changes did not reach its view model");
    model.pickerHourChosen(17);model.pickerMinuteChosen(43);
    good(find(tree,"picker-time-cancel").activate());
    if(model.eventEndTime.get()!="15:00")throw std::runtime_error("Cancel changed the event time");
    good(find(tree,"event-end-time").activate());
    model.pickerHourChosen(17);model.pickerMinuteChosen(43);
    good(find(tree,"picker-time-apply").activate());
    if(model.eventEnd.get()!="2026-10-23 17:43")throw std::runtime_error("Time picker did not apply precise minutes");
    if(!take(scope->binding_failures()).empty())throw std::runtime_error("Date or time picker binding failed");
    good(find(tree,"event-cancel").activate());
    if(model.eventModalOpen.get()||!model.eventTags.get().empty()||title.snapshot())
        throw std::runtime_error("Quick-add cancel did not retire the form and its draft");
    model.openEventModal();
    title=find(tree,"event-quick");
    model.eventAllDayEdited(true);
    const auto allDayWidgets=take(tree->snapshots());
    if(std::any_of(allDayWidgets.begin(),allDayWidgets.end(),[](const auto& item){
        return item.visible&&(item.id.ends_with("/event-start-time")||item.id.ends_with("/event-end-time"));
    })||model.eventEndLabel.get()!="Ends" || model.eventStartDate.get()!=model.eventEndDate.get())
        throw std::runtime_error("All-day mode did not hide times or show the inclusive final date");
    model.eventTitleEdited("One-day all-day event");
    good(find(tree,"event-add").activate());
    const auto savedAllDay=model.workspace->allEvents();
    const auto oneDay=std::find_if(savedAllDay.begin(),savedAllDay.end(),[](const auto& item){return item.title=="One-day all-day event";});
    if(oneDay==savedAllDay.end())throw std::runtime_error("The one-day all-day event did not save");
    const auto range=std::get<iiCalendarIntegration::AllDaySchedule>(oneDay->schedule);
    if(range.start.toString()!="2026-10-23" || range.end.toString()!="2026-10-24")
        throw std::runtime_error("The inclusive all-day date did not produce the correct exclusive storage range");
    model.selectEvent(oneDay->id);model.editSelectedEvent();
    if(model.eventStartDate.get()!="2026-10-23" || model.eventEndDate.get()!="2026-10-23")
        throw std::runtime_error("A saved all-day event displayed the day after its actual end");
    good(find(tree,"event-add").activate());
    if(std::get<iiCalendarIntegration::AllDaySchedule>(model.workspace->event(oneDay->id)->schedule)!=range)
        throw std::runtime_error("Re-saving an untouched all-day event changed its date range");
    good(find(tree,"event-more").activate());
    good(find(tree,"delete-selected-item").activate());
    if(!model.deleteConfirmOpen.get() || !take(find(tree,"delete-confirm-modal").snapshot()).opened)
        throw std::runtime_error("The delete menu did not open a confirmation");
    good(find(tree,"cancel-delete-item").activate());
    if(model.deleteConfirmOpen.get() || !model.workspace->event(oneDay->id))
        throw std::runtime_error("Canceling the delete dialog changed the event");
    good(find(tree,"event-more").activate());
    good(find(tree,"delete-selected-item").activate());
    good(find(tree,"confirm-delete-item").activate());
    if(model.deleteConfirmOpen.get() || model.workspace->event(oneDay->id))
        throw std::runtime_error("Confirming the delete dialog did not delete the event");
    CalendarEventDraft recurring; recurring.calendarId=model.calendars.get().front().id; recurring.title="Series to delete";
    recurring.start="2026-10-23T10:00:00Z"; recurring.end="2026-10-23T11:00:00Z"; recurring.zone="UTC";
    recurring.repeat=iiCalendarIntegration::Frequency::Daily;
    const auto series=model.workspace->createEvent(recurring);
    model.refreshCalendar(); model.selectEvent(series.id,"2026-10-23T10:00:00Z");
    good(find(tree,"event-more").activate()); good(find(tree,"delete-selected-item").activate());
    good(find(tree,"choose-delete-series").activate());
    if(model.deleteConfirmTitle.get()!="Delete series?" || !model.workspace->event(series.id))
        throw std::runtime_error("Series deletion did not present its separate confirmation");
    (void)take(tree->drawing_snapshot({1280,800}));
    const auto primaryDetail=take(find(tree,"delete-confirm-detail").snapshot());
    const auto preservedDetail=take(find(tree,"delete-confirm-detail-secondary").snapshot());
    if(!primaryDetail.visible || !preservedDetail.visible || primaryDetail.bounds.width>392.5 || preservedDetail.bounds.width>392.5 ||
       preservedDetail.text.find("Edited or completed items") == std::string::npos)
        throw std::runtime_error("Series deletion scope did not fit in the confirmation");
    good(find(tree,"cancel-delete-item").activate());
    if(model.deleteConfirmOpen.get() || !model.workspace->event(series.id))
        throw std::runtime_error("Canceling series deletion changed the series");
    good(find(tree,"event-more").activate()); good(find(tree,"delete-selected-item").activate());
    good(find(tree,"choose-delete-series").activate()); good(find(tree,"confirm-delete-item").activate());
    if(model.workspace->event(series.id)) throw std::runtime_error("Confirmed series deletion did not delete its source");
    recurring.title="Recurring task to delete"; recurring.task=true;
    const auto repeatedTask=model.workspace->createEvent(recurring);
    const auto activateTaskWidget=[&](const std::string& id) {
        const auto result=find(tree,id).activate();
        if(!result)throw std::runtime_error(id+": "+result.error().message);
    };
    if(!model.showAgendaPanel.get()) model.toggleAgendaPanel();
    model.presentation->goToToday(iiCalendarIntegration::Date(2026,10,23)); model.refreshCalendar();
    activateTaskWidget("task-completed");
    if(model.workspace->event(repeatedTask.id)->recurrence.excluded.size()!=1 ||
       model.workspace->event(repeatedTask.id)->status==iiCalendarIntegration::EventStatus::Completed)
        throw std::runtime_error("The task checkbox did not complete only the selected occurrence");
    const std::string hiddenOccurrence="2026-10-24T10:00:00Z";
    model.workspace->setEventHidden(repeatedTask.id,hiddenOccurrence,true);
    auto showHidden=model.viewPreferences.get(); showHidden.showHiddenItems=true;
    if(!model.applyViewPreferences(showHidden)) throw std::runtime_error("Could not show hidden tasks");
    model.presentation->goToToday(iiCalendarIntegration::Date(2026,10,24)); model.refreshCalendar();
    activateTaskWidget("task-completed");
    if(model.workspace->event(repeatedTask.id)->recurrence.excluded.size()!=1 ||
       model.workspaceMessage.get().find("Unhide")==std::string::npos || take(find(tree,"task-completed").snapshot()).checked)
        throw std::runtime_error("A failed hidden-task completion left a checked checkbox or changed the series");
    model.workspace->setEventHidden(repeatedTask.id,hiddenOccurrence,false); model.refreshCalendar();
    model.selectEvent(repeatedTask.id,"2026-10-24T10:00:00Z");
    activateTaskWidget("event-more"); activateTaskWidget("toggle-selected-task");
    const auto afterCompletion=model.workspace->allEvents();
    if(model.workspace->event(repeatedTask.id)->status==iiCalendarIntegration::EventStatus::Completed ||
       model.workspace->event(repeatedTask.id)->recurrence.excluded.size()!=2 ||
       std::none_of(afterCompletion.begin(),afterCompletion.end(),[&](const auto& item){return item.id!=repeatedTask.id && item.title==recurring.title && item.status==iiCalendarIntegration::EventStatus::Completed;}))
        throw std::runtime_error("The task menu completed the series rather than the selected occurrence");
    model.selectEvent(repeatedTask.id,"2026-10-25T10:00:00Z");
    good(find(tree,"event-more").activate()); good(find(tree,"delete-selected-item").activate());
    if(model.deleteConfirmTitle.get()!="Delete this task only?")
        throw std::runtime_error("The recurring task confirmation did not name the selected task");
    good(find(tree,"choose-delete-series").activate());
    if(model.deleteConfirmTitle.get()!="Delete task series?")
        throw std::runtime_error("The recurring task series scope was not shown");
    good(find(tree,"confirm-delete-item").activate());
    if(model.workspace->event(repeatedTask.id)) throw std::runtime_error("Confirmed task series deletion did not delete its source");
    model.openEventModal(); model.eventAllDayEdited(true);
    model.eventSaving.set(true);
    if (take(find(tree,"event-add").snapshot()).enabled || take(find(tree,"event-cancel").snapshot()).enabled ||
        take(find(tree,"event-quick").snapshot()).enabled)
        throw std::runtime_error("A pending write left the event draft editable");
    model.eventSaving.set(false);
    lvui::ListItemSelectorConfiguration choices; choices.options = {{"Select list", false}, {"Personal"}, {"Work"}};
    model.taskListChoices.set(choices); model.taskListModalOpen.set(true);
    (void)take(tree->drawing_snapshot({1280,800}));
    // The same device list chooser can represent iCloud or Exchange sources.
    const auto listPrompt = take(tree->snapshots());
    if (std::none_of(listPrompt.begin(), listPrompt.end(), [](const auto& item) {
            return item.visible && item.text == "Choose a list for the selected account.";
        }))
        throw std::runtime_error("The task list prompt incorrectly assumes an iCloud account");
    const auto chooser = take(find(tree,"event-modal").snapshot());
    ii::gui::WidgetSnapshot choice{};
    try { choice = take(find(tree,"task-list-choice").snapshot()); }
    catch (...) {
        std::string details;
        for (const auto& item : take(tree->snapshots())) if (item.id.find("task-list") != std::string::npos)
            details += " " + item.id + " open=" + std::to_string(item.opened);
        for (const auto& failure : take(scope->binding_failures())) details += " error=" + failure.failure.error.message;
        throw std::runtime_error("Task list widgets: " + details);
    }
    if (!chooser.opened || choice.bounds.width != 392)
        throw std::runtime_error("The Reminders list chooser did not match its design: opened=" +
            std::to_string(chooser.opened) + ", width=" + std::to_string(choice.bounds.width));
    (void)find(tree,"task-list-confirm");
    good(find(tree,"task-list-cancel").activate());
    if (model.taskListModalOpen.get() || !model.eventModalOpen.get())
        throw std::runtime_error("Cancelling list selection discarded the event draft");
    if(!take(scope->binding_failures()).empty())throw std::runtime_error("Task list chooser binding failed");
    model.signOut();
    if(model.eventModalOpen.get()||title.snapshot())throw std::runtime_error("Sign-out did not retire event popup");
    {
        using namespace iiCalendarIntegration;
        class TaskProvider final : public ExternalCalendarProvider {
        public:
            std::string id() const override { return "google"; }
            std::vector<RemoteCalendar> calendars() override { RemoteCalendar c{"work", "Work"}; c.readOnly = false; return {c}; }
            std::vector<Event> events(const RemoteCalendar&, TimeRange) override { return {}; }
        };
        model.openExternalWorkspace({"example.daymark", "owner", "device"}); auto session = model.externalSession;
        const auto account = session->connect({"tasks", "google", "Google"}, std::make_shared<TaskProvider>());
        model.publishExternal(session, account.id, session->calendars(account.id));
        RemoteTask task; task.id="connected-task"; task.remoteId="task"; task.accountId=account.id;
        task.listId="list"; task.listTitle="Work"; task.title="Proposal"; task.version="v1"; task.sharedAssignment=true;
        model.publishExternalTasks(session, account.id, {task});
        model.setExternalTaskMutationRequest([](ExternalTaskMutationRequest request, auto done) {
            if (request.deleting) { done({}, {}); return; }
            auto saved=request.expected; if(request.change.title)saved.title=*request.change.title;
            if(request.change.description)saved.description=*request.change.description;
            if(request.change.completed)saved.completed=*request.change.completed;
            if(request.change.due){saved.dueDate=request.change.due->date;saved.due=request.change.due->instant;}
            saved.version += "x"; done({}, std::move(saved));
        });
        if(!model.showAgendaPanel.get()) model.toggleAgendaPanel();
        good(find(tree,"connected-task-personal").activate());
        if(!model.personalDialogOpen.get() || !take(find(tree,"personal-details-modal").snapshot()).opened)
            throw std::runtime_error("Personal details did not open for a connected task");
        good(find(tree,"personal-progress").focus());
        good(tree->input({.kind=ii::gui::WidgetInputKind::text,.text="40"}));
        good(find(tree,"personal-save").activate());
        if(model.personalDialogOpen.get() || model.connectedTasks.get().front().detail.find("40%") == std::string::npos)
            throw std::runtime_error("Personal progress was not saved from its LVUI control");
        good(find(tree,"connected-task-edit").activate());
        if(!model.connectedTaskDialogOpen.get() || !take(find(tree,"connected-task-modal").snapshot()).opened)
            throw std::runtime_error("Connected task edit did not open its modal");
        (void)find(tree,"connected-task-due-edit"); (void)find(tree,"connected-task-repeat");
        model.connectedTaskTitleEdited("Edited proposal"); model.connectedTaskDueEdited("2026-12-05");
        good(find(tree,"connected-task-confirm").activate());
        if(model.connectedTaskDialogOpen.get() || model.connectedTasks.get().front().title!="Edited proposal" ||
           model.connectedTasks.get().front().detail.find("2026-12-05")==std::string::npos)
            throw std::runtime_error("Connected task edit did not update its row");
        good(find(tree,"connected-task-complete").activate());
        if(!model.connectedTasks.get().front().completed) throw std::runtime_error("Connected task completion did not update its row");
        good(find(tree,"connected-task-delete").activate());
        if(!model.connectedTaskDeleting.get() || model.connectedTaskDeleteNotice.get().find("source")==std::string::npos)
            throw std::runtime_error("Assigned task deletion did not disclose its source effect");
        good(find(tree,"connected-task-confirm").activate());
        if(model.connectedTaskDialogOpen.get() || !model.connectedTasks.get().empty())
            throw std::runtime_error("Connected task confirmation did not remove its row");
        if(!take(scope->binding_failures()).empty())throw std::runtime_error("Connected task controls had a binding failure");
    }
    good(host.clear_content());scope.reset();tree->close();
}
