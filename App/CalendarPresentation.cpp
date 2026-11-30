#include "CalendarPresentation.h"
#include <algorithm>
#include <array>
#include <climits>
#include <cctype>
#include <cmath>
#include <iomanip>
#include <set>
#include <sstream>
#include <stdexcept>
#include <tuple>
#include <utility>

namespace {
using iiCalendarIntegration::Date;
using iiCalendarIntegration::Event;
using iiCalendarIntegration::Instant;
using iiCalendarIntegration::TimeRange;
using iiCalendarIntegration::TimeZone;

constexpr std::array<const char*, 12> monthNames{
    "January", "February", "March", "April", "May", "June",
    "July", "August", "September", "October", "November", "December"};
constexpr std::array<const char*, 7> weekdayNames{
    "Monday", "Tuesday", "Wednesday", "Thursday", "Friday", "Saturday", "Sunday"};

std::string monthTitle(Date date) {
    return std::string(monthNames.at(date.month() - 1)) + " " + std::to_string(date.year());
}

std::string dateTimeText(const iiCalendarIntegration::LocalDateTime& value) {
    return value.date.toString() + " " + calendarTimeLabel(value.time);
}

bool overlaps(TimeRange event, TimeRange day) {
    return event.start < day.end && event.end > day.start;
}

struct VisibleEvent {
    const Event* source;
    TimeRange range;
    CalendarDisplayItem item;
    bool displayed = true;
};

// Project one actual occurrence into display dates and preserve its source ID.
CalendarDisplayItem displayItem(const Event& event, TimeRange range, const TimeZone& zone,
                                const CalendarVisibilityRow& calendar, bool repeating, bool selected,
                                const CalendarViewPreferences& preferences) {
    const auto start = zone.at(range.start).local;
    const auto end = zone.at(range.end).local;
    const bool allDay = std::holds_alternative<iiCalendarIntegration::AllDaySchedule>(event.schedule);
    const auto last = zone.at(range.end - iiCalendarIntegration::Duration(0, 1)).local.date;
    CalendarDisplayItem item;
    item.occurrenceRange = range;
    item.id = event.id;
    item.key = event.id;
    if (repeating) {
        item.occurrenceStart = range.start.toString();
        item.key += "/" + item.occurrenceStart;
    }
    item.calendarId = event.calendarId;
    item.calendar = calendar.name;
    item.title = event.title;
    item.displayTitle = item.title;
    item.time = allDay ? "All-day" : calendarTimeLabel(start.time) + "–" + calendarTimeLabel(end.time);
    item.start = dateTimeText(start);
    item.end = dateTimeText(end);
    item.location = event.location.name;
    item.notes = event.description;
    item.agendaDetail = (allDay || preferences.showEventEndTimes ? item.time : calendarTimeLabel(start.time)) + " · " + calendar.name;
    item.dateLabel = calendarDateLabel(start.date);
    const auto lastDate = allDay ? last : end.date;
    if (lastDate != start.date) item.dateLabel += " – " + calendarDateLabel(lastDate);
    const auto minutes = (range.end - range.start).seconds() / 60;
    const auto hours = minutes / 60;
    item.durationLabel = item.time;
    if (!allDay && minutes > 0) {
        item.durationLabel += " · ";
        if (hours > 0) item.durationLabel += std::to_string(hours) + (hours == 1 ? " hour" : " hours");
        if (hours > 0 && minutes % 60 != 0) item.durationLabel += " ";
        if (minutes % 60 != 0) item.durationLabel += std::to_string(minutes % 60) + " min";
    }
    const auto deadline = calendarTaskDeadline(event, range.start);
    const auto due = deadline ? zone.at(*deadline).local : end;
    item.dueLabel = allDay && !event.due ? "All-day" : calendarTimeLabel(due.time);
    item.color = calendar.color;
    item.selected = selected;
    item.allDay = allDay;
    item.task = event.kind == iiCalendarIntegration::EventKind::Task;
    if (item.task) item.taskDue = deadline ? *deadline : range.end - iiCalendarIntegration::Duration(0, 1);
    item.completed = event.status == iiCalendarIntegration::EventStatus::Completed;
    return item;
}

// Label the visible agenda group relative to the session's current date.
std::string agendaTitle(Date date, Date today) {
    auto label = calendarDateLabel(date, true);
    std::transform(label.begin(), label.end(), label.begin(), [](unsigned char c) { return static_cast<char>(std::toupper(c)); });
    if (date == today) return "TODAY · " + label;
    if (date == today.addDays(1)) return "TOMORROW · " + label;
    return label;
}

// A custom year begins with the displayed week containing the selected date;
// computing on epoch days avoids changing the user's events or display zone.
int customWeekNumber(Date rowStart, const CalendarViewPreferences& preferences) {
    const auto firstWeek = [&](int year) {
        const Date reference(year, static_cast<unsigned>(preferences.customWeekStartMonth), static_cast<unsigned>(preferences.customWeekStartDay));
        return reference.epochDay() - (static_cast<int>(reference.weekday()) - preferences.weekStart + 7) % 7;
    };
    auto year = rowStart.year();
    if (year < 999999 && rowStart.epochDay() >= firstWeek(year + 1)) ++year;
    else if (year > -999999 && rowStart.epochDay() < firstWeek(year)) --year;
    return static_cast<int>((rowStart.epochDay() - firstWeek(year)) / 7 + 1);
}

CalendarMonthGrid makeMonth(Date date, Date today, Date selected, const TimeZone& zone,
                            const std::vector<VisibleEvent>& events, bool includeEvents, const CalendarViewPreferences& preferences) {
    const auto weekStart = preferences.weekStart;
    const Date first(date.year(), date.month(), 1);
    const auto gridStart = first.addDays(-((static_cast<int>(first.weekday()) - weekStart + 7) % 7));
    CalendarMonthGrid result{first.toString(), monthTitle(first), monthNames.at(first.month() - 1), {}, {}};
    for (std::size_t row = 0; row < 6; ++row) {
        CalendarWeekRow week{gridStart.addDays(static_cast<std::int64_t>(row * 7)).toString(), {}};
        // ISO assigns the week to its Thursday, even when the display starts on Sunday.
        const auto thursday = gridStart.addDays(static_cast<std::int64_t>(row * 7) + (4 - weekStart + 7) % 7);
        week.weekNumber = std::to_string(preferences.customWeekNumberStart
            ? customWeekNumber(gridStart.addDays(static_cast<std::int64_t>(row * 7)), preferences)
            : static_cast<int>(thursday.weekDate().week));
        for (std::size_t column = 0; column < 7; ++column) {
            const auto day = gridStart.addDays(static_cast<std::int64_t>(row * 7 + column));
            CalendarDayCell cell{day, day.toString(), std::to_string(day.day()),
                                 day.month() == first.month() && day.year() == first.year(),
                                 day == today, day == selected && day.month() == first.month(), {}, {}};
            cell.weekend = calendarWeekendDay(day.weekday(), preferences.weekendDays);
            if (includeEvents && !events.empty()) {
                const auto range = zone.dayRange(day);
                std::size_t total = 0;
                for (const auto& event : events) {
                    if (!overlaps(event.range, range)) continue;
                    ++total;
                    if (cell.events.size() < 2) {
                        auto item = event.item; item.dimmed = preferences.dimPastDays && day < today;
                        cell.events.push_back(std::move(item));
                    }
                }
                if (total > cell.events.size()) cell.more = "+" + std::to_string(total - cell.events.size()) + " more";
            }
            result.days.push_back(cell);
            week.days.push_back(std::move(cell));
        }
        result.weeks.push_back(std::move(week));
    }
    return result;
}

int minuteOfDay(iiCalendarIntegration::Time time, bool roundUp, std::uint64_t fraction) {
    const auto seconds = time.secondOfDay();
    return static_cast<int>((seconds + (roundUp ? 59 + (fraction != 0 ? 1 : 0) : 0)) / 60);
}

struct ClippedEvent {
    const VisibleEvent* event;
    int start, end;
};

CalendarTimelineDay makeTimelineDay(Date date, Date today, Date selected, const TimeZone& zone,
                                    const std::vector<VisibleEvent>& events, double hourHeight,
                                    bool dimPast, bool multiDayInAllDayArea) {
    CalendarTimelineDay result{date, date.toString(), weekdayNames.at(date.weekday() - 1),
                               std::to_string(date.day()), date == today, date == selected, {}, 0, {}};
    const auto day = zone.dayRange(date);
    std::vector<ClippedEvent> clipped;
    for (const auto& event : events) {
        if (!overlaps(event.range, day)) continue;
        // Treat the end as exclusive: a 23:00–00:00 event occupies only its
        // starting date and must not move into the all-day area.
        const bool multiDay = !event.item.allDay && multiDayInAllDayArea &&
            zone.at(event.range.start).local.date !=
                zone.at(event.range.end - iiCalendarIntegration::Duration(0, 1)).local.date;
        if (event.item.allDay || multiDay) {
            auto item = event.item; item.dimmed = dimPast && date < today;
            if (multiDay) {
                item.title += " · " + item.time;
                item.displayTitle += " · " + item.time;
            }
            result.allDayEvents.push_back(std::move(item)); continue;
        }
        const auto localStart = zone.at(event.range.start).local.time;
        const auto localEnd = zone.at(event.range.end).local.time;
        const int start = event.range.start <= day.start ? 0 : minuteOfDay(localStart, false, event.range.start.fraction());
        int end = event.range.end >= day.end ? 1440 : minuteOfDay(localEnd, true, event.range.end.fraction());
        // A repeated wall-clock hour may end earlier than it starts. Keep the event visible.
        end = std::clamp(std::max(end, start + 1), 1, 1440);
        clipped.push_back({&event, std::clamp(start, 0, 1439), end});
    }
    std::sort(clipped.begin(), clipped.end(), [](const auto& a, const auto& b) {
        if (a.start != b.start) return a.start < b.start;
        if (a.end != b.end) return a.end < b.end;
        return a.event->item.id < b.event->item.id;
    });

    std::vector<std::vector<ClippedEvent>> lanes;
    std::vector<int> ends;
    for (const auto& event : clipped) {
        auto available = std::find_if(ends.begin(), ends.end(), [&](int end) { return end <= event.start; });
        const auto lane = static_cast<std::size_t>(available - ends.begin());
        if (available == ends.end()) { lanes.emplace_back(); ends.push_back(0); }
        lanes[lane].push_back(event);
        ends[lane] = event.end;
    }
    if (lanes.empty()) lanes.emplace_back();
    for (std::size_t index = 0; index < lanes.size(); ++index) {
        CalendarLane lane{date.toString() + "/" + std::to_string(index), {}, 0};
        int cursor = 0;
        auto appendGap = [&](int end) {
            if (end <= cursor) return;
            lane.segments.push_back({"gap/" + std::to_string(cursor), "", "", "", cursor, end, 0,
                                     (end - cursor) * hourHeight / 60.0, true, false});
            cursor = end;
        };
        for (const auto& entry : lanes[index]) {
            appendGap(entry.start);
            const auto& item = entry.event->item;
            lane.segments.push_back({"event/" + item.key, item.id, item.displayTitle, item.time,
                                     entry.start, entry.end, item.color,
                                     (entry.end - entry.start) * hourHeight / 60.0,
                                     false, item.selected, item.occurrenceStart});
            lane.segments.back().dimmed = dimPast && date < today;
            lane.segments.back().hidden = item.hidden;
            lane.segments.back().badge = item.badge;
            lane.segments.back().combined = item.combined;
            cursor = entry.end;
        }
        appendGap(1440);
        result.lanes.push_back(std::move(lane));
    }
    return result;
}

std::string heading(CalendarMode mode, Date anchor, Date weekStart, int weekDays) {
    switch (mode) {
    case CalendarMode::Day:
        return std::string(weekdayNames.at(anchor.weekday() - 1)) + ", " + monthNames.at(anchor.month() - 1) + " " + std::to_string(anchor.day());
    case CalendarMode::Week: {
        const auto last = weekStart.addDays(weekDays - 1);
        auto result = std::string(monthNames.at(weekStart.month() - 1)) + " " + std::to_string(weekStart.day()) + " – ";
        if (weekStart.month() != last.month() || weekStart.year() != last.year()) result += std::string(monthNames.at(last.month() - 1)) + " ";
        if (weekStart.year() != last.year()) result = monthTitle(weekStart) + " " + std::to_string(weekStart.day()) + " – " + monthNames.at(last.month() - 1) + " ";
        return result + std::to_string(last.day()) + ", " + std::to_string(last.year());
    }
    case CalendarMode::Month: return monthTitle(anchor);
    case CalendarMode::Year: return std::to_string(anchor.year());
    }
    throw std::invalid_argument("Invalid calendar mode");
}
} // namespace

std::string calendarDateLabel(Date date, bool shortLabel) {
    std::string weekday = weekdayNames.at(date.weekday() - 1);
    std::string month = monthNames.at(date.month() - 1);
    if (shortLabel) { weekday.resize(3); month.resize(3); }
    auto label = weekday + ", " + month + " " + std::to_string(date.day());
    if (!shortLabel) label += ", " + std::to_string(date.year());
    return label;
}

std::string calendarTimeLabel(iiCalendarIntegration::Time time) {
    std::ostringstream out;
    out << std::setfill('0') << std::setw(2) << time.hour() << ':' << std::setw(2) << time.minute();
    return out.str();
}

std::string calendarOffsetLabel(int seconds, bool compact) {
    std::ostringstream out;
    const auto absolute = std::abs(seconds);
    const auto hours = absolute / 3600;
    const auto minutes = absolute / 60 % 60;
    out << "GMT" << (seconds < 0 ? '-' : '+');
    if (!compact) out << std::setfill('0') << std::setw(2);
    out << hours;
    if (!compact || minutes != 0) out << ':' << std::setfill('0') << std::setw(2) << minutes;
    return out.str();
}

CalendarPresentation::CalendarPresentation(Date today, std::string timeZone)
    : today_(today), anchor_(today), systemZone_(timeZone), zone_(std::move(timeZone)) {}
void CalendarPresentation::setViewPreferences(const CalendarViewPreferences& preferences) {
    validateCalendarViewPreferences(preferences);
    preferences_ = preferences;
}
void CalendarPresentation::setDisplayTimeZone(const std::string& overrideZone, iiCalendarIntegration::Instant now) {
    const auto& selected = overrideZone.empty() ? systemZone_ : overrideZone;
    if (zone_.id() == selected) return;
    iiCalendarIntegration::TimeZone next(selected);
    const auto today = next.at(now).local.date;
    zone_ = std::move(next);
    today_ = today;
}
void CalendarPresentation::setMode(CalendarMode mode) { mode_ = mode; }
void CalendarPresentation::selectDate(Date date) { anchor_ = date; }
void CalendarPresentation::goToToday(Date today) { today_ = today; anchor_ = today; }
bool CalendarPresentation::observeToday(Date date) {
    if (date == today_) return false;
    today_ = date;
    return true;
}
void CalendarPresentation::setCalendarVisible(const std::string& id, bool visible) { visibility_[id] = visible; }
void CalendarPresentation::setCalendarSet(std::optional<CalendarSet> set) { calendarSet_ = std::move(set); }
void CalendarPresentation::setHiddenItems(CalendarHiddenItems items) { hiddenItems_ = std::move(items); }
void CalendarPresentation::setEventBadges(CalendarEventBadges badges) { eventBadges_ = std::move(badges); }
void CalendarPresentation::selectEvent(std::string id, std::string occurrenceStart) {
    selectedOccurrence_ = occurrenceStart.empty() ? std::nullopt : std::optional{Instant::parse(occurrenceStart)};
    selectedEvent_ = std::move(id);
}
void CalendarPresentation::move(int amount) {
    switch (mode_) {
    case CalendarMode::Day: anchor_ = anchor_.addDays(amount); break;
    case CalendarMode::Week: anchor_ = anchor_.addDays(static_cast<std::int64_t>(amount) *
        (preferences_.weekStartsOnSelectedDay ? preferences_.weekDays : 7)); break;
    case CalendarMode::Month: anchor_ = anchor_.addMonths(amount); break;
    case CalendarMode::Year:
        if (amount > INT_MAX / 12 || amount < INT_MIN / 12) throw std::out_of_range("Calendar navigation exceeds range");
        anchor_ = anchor_.addMonths(amount * 12); break;
    }
}

CalendarScreen CalendarPresentation::project(const std::vector<LocalCalendar>& calendars,
                                             const std::vector<Event>& events, double gridWidth, double hourHeight) const {
    if (!std::isfinite(gridWidth) || gridWidth <= CalendarGrid::timeGutter ||
        !std::isfinite(hourHeight) || hourHeight <= 0)
        throw std::invalid_argument("Calendar grid width is invalid");
    CalendarScreen result;
    result.mode = mode_; result.anchor = anchor_; result.zone = zone_.id();
    std::map<std::string, CalendarVisibilityRow, std::less<>> byId;
    for (std::size_t index = 0; index < calendars.size(); ++index) {
        const auto& c = calendars[index];
        const auto setting = visibility_.find(c.id);
        if (c.color < automaticCalendarColor || c.color >= static_cast<int>(calendarColorOptions.size()))
            throw std::invalid_argument("Invalid calendar color");
        const auto color = c.color == automaticCalendarColor ? static_cast<int>(index % 4) : c.color;
        const bool included = !calendarSet_ || std::ranges::find(calendarSet_->calendarIds, c.id) != calendarSet_->calendarIds.end();
        CalendarVisibilityRow row{c.id, c.name, color, calendarSet_ ? included : (setting == visibility_.end() || setting->second)};
        result.calendars.push_back(row); byId.emplace(c.id, row);
    }
    const auto todayRange = zone_.dayRange(today_);
    const auto todayStart = todayRange.start;
    const TimeRange coming{todayStart, zone_.dayRange(today_.addDays(preferences_.agendaDays)).start};
    const auto first = Date(anchor_.year(), anchor_.month(), 1);
    const auto gridStart = first.addDays(-((static_cast<int>(first.weekday()) - preferences_.weekStart + 7) % 7));
    const TimeRange grid{zone_.dayRange(gridStart).start, zone_.dayRange(gridStart.addDays(41)).end};
    const bool adjacent = grid.overlaps(coming);
    const auto combined = adjacent ? TimeRange{std::min(grid.start, coming.start), std::max(grid.end, coming.end)} : grid;
    const iiCalendarIntegration::CalendarRegistry registry;
    std::vector<VisibleEvent> visible;
    for (const auto& event : events) {
        const auto calendar = byId.find(event.calendarId);
        if (calendar == byId.end() || event.status == iiCalendarIntegration::EventStatus::Cancelled) continue;
        bool display = calendar->second.visible;
        if (calendarSet_ && event.kind == iiCalendarIntegration::EventKind::Task) {
            const auto source = std::ranges::find_if(calendars, [&](const auto& item) { return item.id == event.calendarId; });
            // Only local calendar-backed tasks have a verified list identity
            // here. Connected task lists are filtered by their provider snapshot.
            display = source != calendars.end() && source->accountId.empty() &&
                std::ranges::any_of(calendarSet_->taskLists, [&](const auto& list) { return list.accountId.empty() && list.listId == event.calendarId; });
        }
        // A set changes only display; a hidden source must retain its reminders.
        if (!display && (!calendarSet_ || event.alarms.empty())) continue;
        // Historical invitation responses remain in the source, but no
        // longer decide whether a personal calendar item is visible.
        if (!display && event.alarms.empty()) continue;
        const auto base = event.range();
        if (!base || base->end <= base->start) continue;
        const bool repeating = event.recurrence.frequency != iiCalendarIntegration::Frequency::None || !event.recurrence.additional.empty();
        const auto selectedStart = selectedOccurrence_.value_or(base->start);
        const auto append = [&](TimeRange range) {
            const bool selected = event.id == selectedEvent_ && range.start == selectedStart;
            auto item = displayItem(event, range, zone_, calendar->second, repeating, selected, preferences_);
            const auto occurrence = repeating ? range.start.toString() : std::string();
            item.hidden = hiddenItems_.contains(calendarHiddenEvent(event.id, occurrence));
            if (preferences_.showEmojiBadges && event.kind == iiCalendarIntegration::EventKind::Event) {
                const auto found = eventBadges_.find({event.id, occurrence});
                if (found != eventBadges_.end()) item.badge = found->second;
            }
            item.displayTitle = (item.hidden ? "[Hidden] " : "") + (item.badge.empty() ? std::string() : item.badge + " ") + item.title;
            const bool show = display && (!item.hidden || preferences_.showHiddenItems);
            visible.push_back({&event, range, std::move(item), show});
        };
        if (!repeating) {
            append(*base);
            continue;
        }
        std::set<Instant> added;
        const auto expandInto = [&](TimeRange window) {
            for (const auto& occurrence : iiCalendarIntegration::expand(event, window, registry))
                if (added.insert(occurrence.range.start).second) append(occurrence.range);
        };
        expandInto(combined);
        if (!adjacent) expandInto(coming);
        // A task's deadline can be far from its scheduled interval. Resolve
        // source occurrences whose shifted deadlines fall in the upcoming
        // window, then retain each original occurrence identity.
        if (event.kind == iiCalendarIntegration::EventKind::Task && event.due) {
            const TimeZone sourceZone(event.zone());
            const auto dayOffset = sourceZone.at(*event.due).local.date.epochDay() -
                                   sourceZone.at(base->start).local.date.epochDay();
            // Translate calendar dates in the source zone, including one
            // neighboring day for an OS time-zone gap shifted across midnight.
            const auto firstDate = sourceZone.at(coming.start).local.date.addDays(-dayOffset - 1);
            const auto lastDate = sourceZone.at(coming.end - iiCalendarIntegration::Duration(0, 1)).local.date.addDays(-dayOffset + 1);
            expandInto({sourceZone.dayRange(firstDate).start, sourceZone.dayRange(lastDate).end});
            if (event.status != iiCalendarIntegration::EventStatus::Completed) {
                // Keep the earliest visible unfinished occurrence actionable,
                // even when its scheduled time precedes the displayed window.
                // The SDK's bounded recurrence limits remain authoritative.
                auto earliest = base->start;
                for (const auto extra : event.recurrence.additional) earliest = std::min(earliest, extra);
                const auto cutoffDate = sourceZone.at(todayStart).local.date.addDays(-dayOffset + 1);
                const auto cutoff = sourceZone.dayRange(cutoffDate).end;
                if (earliest < cutoff) {
                    using iiCalendarIntegration::Duration;
                    const Duration maximum(99990LL * 86400);
                    Duration step(86400);
                    for (;;) {
                        const auto end = cutoff - earliest <= step ? cutoff : earliest + step;
                        const auto candidates = iiCalendarIntegration::expand(event, {earliest, end}, registry, {100001, 100000});
                        const auto overdue = std::ranges::find_if(candidates, [&](const auto& occurrence) {
                            const auto deadline = calendarTaskDeadline(event, occurrence.range.start);
                            return deadline && *deadline < todayStart &&
                                (preferences_.showHiddenItems || !hiddenItems_.contains(calendarHiddenEvent(event.id, occurrence.range.start.toString())));
                        });
                        if (overdue != candidates.end()) {
                            if (added.insert(overdue->range.start).second) append(overdue->range);
                            break;
                        }
                        if (end == cutoff) break;
                        if (step >= maximum) throw std::length_error("Overdue recurrence exceeds the supported scan limit");
                        step = std::min(maximum, step + step);
                    }
                }
            }
        }
        if (event.id == selectedEvent_ && !added.contains(selectedStart))
            expandInto({selectedStart, selectedStart + iiCalendarIntegration::Duration(0, 1)});
    }
    std::sort(visible.begin(), visible.end(), [](const auto& a, const auto& b) {
        return a.range.start == b.range.start ? a.item.id < b.item.id : a.range.start < b.range.start;
    });
    const auto tomorrowEnd = zone_.dayRange(today_.addDays(1)).end;
    for (const auto& event : visible) {
        if (!event.item.completed) {
            for (const auto& alarm : event.source->alarms) {
                const auto due = event.range.start - alarm.beforeStart;
                if (todayStart <= due && due < tomorrowEnd)
                    result.reminders.push_back({due, event.item.title});
            }
        }
    }
    // Group only visible, ordinary occurrences. The source snapshots above
    // remain independent so every alarm is retained. The key narrows candidates;
    // exact location equality also checks optional coordinates without ordering NaNs.
    using GroupKey = std::tuple<Instant, Instant, std::string, std::string, std::string, std::string, bool, bool, std::string>;
    std::map<GroupKey, std::vector<std::size_t>> groupIndex;
    std::vector<VisibleEvent> displayed;
    const auto copyOf = [](const CalendarDisplayItem& item) {
        return CalendarEventCopy{item.key, item.id, item.calendarId, item.calendar, item.occurrenceStart};
    };
    for (const auto& event : visible) {
        if (!event.displayed) continue;
        if (preferences_.combineIdenticalEvents && event.source->kind == iiCalendarIntegration::EventKind::Event) {
            const auto& place = event.source->location;
            const GroupKey key{event.range.start, event.range.end, event.item.title, place.name, place.address, place.uri, event.item.allDay, event.item.hidden, event.item.badge};
            auto& candidates = groupIndex[key];
            const auto found = std::ranges::find_if(candidates, [&](std::size_t index) {
                return displayed[index].source->location == place;
            });
            if (found != candidates.end()) {
                auto& representative = displayed[*found];
                auto copies = representative.item.copies;
                if (copies.empty()) copies.push_back(copyOf(representative.item));
                copies.push_back(copyOf(event.item));
                if (event.item.selected) representative = event;
                representative.item.copies = std::move(copies);
                representative.item.combined = true;
                representative.item.displayTitle = (representative.item.hidden ? "[Hidden] " : "") +
                    (representative.item.badge.empty() ? std::string() : representative.item.badge + " ") +
                    representative.item.title + " · " + std::to_string(representative.item.copies.size()) + " copies";
                continue;
            }
            candidates.push_back(displayed.size());
        }
        displayed.push_back(event);
    }
    std::map<Date, CalendarAgendaGroup> grouped;
    for (const auto& event : displayed) {
        const bool displayTask = !event.item.task || !event.item.completed || preferences_.showCompletedTasks;
        const bool scheduledInAgenda = event.range.end > todayStart && event.range.start < coming.end;
        const bool task = event.item.task;
        const auto due = task && event.item.taskDue ? *event.item.taskDue : event.range.end - iiCalendarIntegration::Duration(0, 1);
        const bool dueToday = task && zone_.at(due).local.date == today_;
        const bool deadlineInAgenda = task && event.source->due && due >= coming.start && due < coming.end;
        // Unfinished tasks, including resolved recurring occurrences, remain
        // actionable after their deadline.
        const bool overdue = task && event.source->due && !event.item.completed && due < todayStart;
        if (displayTask && (scheduledInAgenda || deadlineInAgenda || dueToday || overdue)) {
            auto item = event.item;
            const auto dueLocal = zone_.at(due).local;
            if (task && event.source->due) {
                item.dueLabel = overdue ? "Overdue · " + dateTimeText(dueLocal) :
                    dueLocal.date == today_ ? calendarTimeLabel(dueLocal.time) : dateTimeText(dueLocal);
                if (!scheduledInAgenda) item.agendaDetail = "Due " + dateTimeText(dueLocal) + " · " + item.calendar;
            }
            if (scheduledInAgenda || deadlineInAgenda) result.agenda.push_back(item);
            const auto day = !scheduledInAgenda && deadlineInAgenda ? dueLocal.date : zone_.at(std::max(event.range.start, todayStart)).local.date;
            if (task) result.taskListItems.push_back(item);
            if (dueToday || overdue) {
                result.tasksToday.push_back(item);
            } else if ((scheduledInAgenda || deadlineInAgenda) && (!task || !preferences_.organizeTasksByList)) {
                auto [group, inserted] = grouped.try_emplace(day, CalendarAgendaGroup{day.toString(), agendaTitle(day, today_), {}});
                group->second.items.push_back(std::move(item));
            }
        }
        if (event.item.selected) result.selectedEvent = event.item;
    }
    std::stable_sort(result.reminders.begin(), result.reminders.end(),
                     [](const auto& a, const auto& b) { return a.due < b.due; });
    const auto byDue = [](const auto& a, const auto& b) {
        if (a.taskDue != b.taskDue) return a.taskDue && (!b.taskDue || *a.taskDue < *b.taskDue);
        return a.key < b.key;
    };
    std::stable_sort(result.tasksToday.begin(), result.tasksToday.end(), byDue);
    std::stable_sort(result.taskListItems.begin(), result.taskListItems.end(), byDue);
    for (auto& [date, group] : grouped) result.agendaGroups.push_back(std::move(group));
    std::vector<VisibleEvent> calendarItems;
    std::copy_if(displayed.begin(), displayed.end(), std::back_inserter(calendarItems), [&](const auto& event) {
        return event.displayed && (!event.item.task || (preferences_.showTasksInCalendar &&
                                   (preferences_.showCompletedTasks || !event.item.completed)));
    });
    result.month = makeMonth(anchor_, today_, anchor_, zone_, calendarItems, true, preferences_);
    const auto selectedRow = static_cast<int>((anchor_.epochDay() - gridStart.epochDay()) / 7);
    const auto firstRow = std::max(0, selectedRow - preferences_.monthWeeks + 1);
    const auto begin = result.month.days.begin() + firstRow * 7;
    result.mainMonthDays.assign(begin, begin + preferences_.monthWeeks * 7);
    const auto weekBegin = result.month.weeks.begin() + firstRow;
    result.mainMonthWeeks.assign(weekBegin, weekBegin + preferences_.monthWeeks);
    for (unsigned month = 1; month <= 12; ++month)
        result.yearMonths.push_back(makeMonth(Date(anchor_.year(), month, 1), today_, anchor_, zone_, calendarItems, false, preferences_));
    Date weekStart = preferences_.weekStartsOnSelectedDay ? anchor_ :
        anchor_.addDays(-((static_cast<int>(anchor_.weekday()) - preferences_.weekStart + 7) % 7));
    if (anchor_ >= weekStart.addDays(preferences_.weekDays)) weekStart = anchor_.addDays(1 - preferences_.weekDays);
    result.heading = heading(mode_, anchor_, weekStart, preferences_.weekDays);
    if (mode_ == CalendarMode::Day || mode_ == CalendarMode::Week) {
        const auto start = mode_ == CalendarMode::Day ? anchor_ : weekStart;
        const int count = mode_ == CalendarMode::Day ? 1 : preferences_.weekDays;
        for (int day = 0; day < count; ++day) {
            auto column = makeTimelineDay(start.addDays(day), today_, anchor_, zone_, calendarItems, hourHeight,
                                          preferences_.dimPastDays, preferences_.multiDayInAllDayArea);
            column.weekend = calendarWeekendDay(column.date.weekday(), preferences_.weekendDays);
            column.width = (gridWidth - CalendarGrid::timeGutter) / count;
            if (mode_ == CalendarMode::Week) column.weekday.resize(3);
            std::transform(column.weekday.begin(), column.weekday.end(), column.weekday.begin(),
                           [](unsigned char c) { return static_cast<char>(std::toupper(c)); });
            for (auto& lane : column.lanes) lane.width = column.width / static_cast<double>(column.lanes.size());
            result.timeline.push_back(std::move(column));
        }
    }
    return result;
}
