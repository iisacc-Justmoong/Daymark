"""Exercise the Python client and real stdio framing without starting Calendar."""

from pathlib import Path
import sys
import tempfile

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "App"))

from calendar_client import CalendarClient, CalendarError


def main(agent: str) -> None:
    """Check workspace isolation, recurring event metadata and task completion."""
    with CalendarClient(agent, "테스트 사용자", time_zone="Asia/Seoul", today="2026-10-23") as calendar:
        work = calendar.call("calendar.create", name="Studio", color="purple")
        assert work["color"] == "purple"
        personal = calendar.call("calendar.create", name="Personal")
        work_set = calendar.call("calendar_set.create", name="Studio set")
        calendar.call("calendar_set.calendar", setId=work_set["id"], calendarId=work["id"], included=True)
        calendar.call("calendar_set.task_list", setId=work_set["id"], calendarId=work["id"], included=True)
        calendar.call("calendar_set.defaults", setId=work_set["id"], calendarId=work["id"], taskListId=work["id"])
        calendar.call("calendar_set.time_rule", setId=work_set["id"], enabled=True, weekdays=31, startMinute=540, endMinute=1080)
        assert calendar.call("calendar_set.evaluate_time", instant="2026-11-23T00:00:00Z")["activeId"] == work_set["id"]
        assert calendar.call("calendar_set.evaluate_time", instant="2026-11-23T09:00:00Z")["activeId"] == ""
        calendar.call("calendar_set.activate", setId=work_set["id"])
        assert calendar.list_calendar_sets()["activeId"] == work_set["id"]
        task = calendar.call(
            "event.create",
            calendarId=work["id"],
            title="Review",
            start="2026-10-23 14:00",
            end="2026-10-23 15:00",
            task=True,
            alertMinutes=10,
            repeat="weekly",
            tags=["review", "personal"], priority=2, progress=40, deadline="2026-10-23T10:00:00Z",
            linkedWorkName="Canvas",
            linkedWorkUrl="https://example.com/canvas",
        )
        assert task["tags"] == ["review", "personal"] and task["priority"] == 2 and task["progress"] == 40
        assert task["deadline"] == "2026-10-23T10:00:00Z"
        assert task["alertMinutes"] == 10
        assert task["linkedWorkName"] == "Canvas"
        calendar.call("event.create", calendarId=personal["id"], title="Hidden in set",
                      start="2026-10-23 16:00", end="2026-10-23 17:00")
        filtered = calendar.call("calendar.view", mode="day")
        assert all(item["title"] != "Hidden in set" for item in filtered["agenda"])
        calendar.call("calendar_set.remove", setId=work_set["id"])
        assert any(item["title"] == "Hidden in set" for item in calendar.call("calendar.view", mode="day")["agenda"])
        candidates = calendar.find_free_time("2026-10-23", not_before="2026-10-22T15:00:00Z")
        assert candidates["scope"] == "local" and candidates["candidates"]
        preferences = calendar.set_view_preferences(weekStart=7, customWeekNumberStart=True,
                                                    customWeekStartMonth=1, customWeekStartDay=1,
                                                    combineIdenticalEvents=True,
                                                    showAdditionalTimeZone=True, additionalTimeZone="America/New_York",
                                                    showFavoriteTimeZones=True, favoriteTimeZones=["America/New_York", "Asia/Seoul"],
                                                    overrideDisplayTimeZone=True, displayTimeZone="UTC")
        assert preferences["customWeekNumberStart"] and preferences["combineIdenticalEvents"] and preferences["displayTimeZone"] == "UTC"
        assert preferences["showAdditionalTimeZone"] and preferences["additionalTimeZone"] == "America/New_York"
        assert preferences["showFavoriteTimeZones"] and preferences["favoriteTimeZones"] == ["America/New_York", "Asia/Seoul"]
        preferences = calendar.set_view_preferences(weekendDays=48)
        assert preferences["weekendDays"] == 48
        preferences = calendar.set_view_preferences(iconDate=False, statusVisible=False, statusRemaining=True, badgeUpcoming=False)
        assert not preferences["iconDate"] and not preferences["statusVisible"] and preferences["statusRemaining"] and not preferences["badgeUpcoming"]
        weekend = calendar.call("calendar.view", mode="day", date="2026-11-27")
        assert weekend["timeline"][0]["weekend"]
        january = calendar.call("calendar.view", mode="month", date="2021-01-01")
        assert january["timeZone"] == "UTC" and january["month"]["weeks"][0] == {"startDate": "2020-12-27", "weekNumber": "1"}
        extra = calendar.call("calendar.view", mode="day", date="2026-11-01")
        assert extra["additionalTimeZone"] == "America/New_York" and len(extra["additionalTimeZoneHours"]) == 24
        assert "GMT-4" in extra["additionalTimeZoneHours"][5]["label"] and "GMT-5" in extra["additionalTimeZoneHours"][6]["label"]
        try:
            calendar.set_view_preferences(customWeekStartMonth=2, customWeekStartDay=29)
        except CalendarError:
            pass
        else:
            raise AssertionError("Invalid first-week date was accepted")
        assert calendar.get_view_preferences() == preferences
        calendar.set_view_preferences(overrideDisplayTimeZone=False)
        calendar.call("calendar.view", mode="day", date="2026-10-23")
        assert calendar.call("calendar.view", mode="day")["tasksToday"][0]["id"] == task["id"]
        future = calendar.call("calendar.view", mode="day", date="2026-10-30")
        assert future["timeline"][0]["lanes"][0]["segments"][0]["eventId"] == task["id"]
        assert calendar.call("task.set_completed", id=task["id"], completed=True)["completed"]
        reopened_task = calendar.set_task_completed(task["id"], False)
        assert not reopened_task["completed"] and reopened_task["progress"] == 40
        daily_task = calendar.call("event.create", calendarId=work["id"], title="Daily task",
                                   start="2026-10-23T10:00:00Z", end="2026-10-23T11:00:00Z", task=True, repeat="daily")
        done_task = calendar.set_task_completed(daily_task["id"], True, occurrence_start="2026-10-24T10:00:00Z")
        assert done_task["id"] != daily_task["id"] and done_task["completed"]
        assert not next(item for item in calendar.call("event.list", calendarId=work["id"])["events"]
                        if item["id"] == daily_task["id"])["completed"]
        series = calendar.call("event.create", calendarId=work["id"], title="Series",
                               start="2026-10-23T00:00:00Z", end="2026-10-23T01:00:00Z", repeat="daily")
        occurrence = calendar.call("event.update", id=series["id"], calendarId=work["id"], title="One occurrence",
                                   start="2026-10-24T02:00:00Z", end="2026-10-24T03:00:00Z",
                                   occurrenceStart="2026-10-24T00:00:00Z")
        assert occurrence["id"] != series["id"] and occurrence["title"] == "One occurrence"
        favorite = calendar.favorite_event_times(series["id"], occurrence_start="2026-10-25T00:00:00Z")
        calendar.set_item_hidden(series["id"], True, occurrence_start="2026-10-25T00:00:00Z")
        assert all(item.get("occurrenceStart") != "2026-10-25T00:00:00Z"
                   for item in calendar.call("calendar.view", mode="day", date="2026-10-25")["agenda"])
        calendar.set_view_preferences(showHiddenItems=True)
        assert calendar.set_view_preferences(showLocationMaps=True)["showLocationMaps"]
        assert any(item.get("occurrenceStart") == "2026-10-25T00:00:00Z" and item["hidden"]
                   for item in calendar.call("calendar.view", mode="day", date="2026-10-25")["agenda"])
        calendar.set_item_hidden(series["id"], False, occurrence_start="2026-10-25T00:00:00Z")
        calendar.set_event_badge(series["id"], "👩‍💻", occurrence_start="2026-10-25T00:00:00Z")
        assert any(item.get("occurrenceStart") == "2026-10-25T00:00:00Z" and item["badge"] == "👩‍💻"
                   for item in calendar.call("calendar.view", mode="day", date="2026-10-25")["agenda"])
        calendar.set_event_badge(series["id"], "", occurrence_start="2026-10-25T00:00:00Z")
        assert len(favorite["times"]) == 2 and favorite["times"][0]["start"].startswith("2026-10-24 20:00")
        try:
            calendar.delete_event(series["id"])
        except CalendarError:
            pass
        else:
            raise AssertionError("Recurring series deletion must name one occurrence")
        assert calendar.delete_event(series["id"], occurrence_start="2026-10-25T00:00:00Z")["deleted"]
        try:
            calendar.favorite_event_times(series["id"], occurrence_start="2026-10-25T00:00:00Z")
        except CalendarError:
            pass
        else:
            raise AssertionError("Deleted occurrence remained available")
        assert calendar.delete_event(series["id"], scope="series")["deleted"]
        assert any(item["id"] == occurrence["id"] for item in calendar.call("event.list", calendarId=work["id"])["events"])
        assert calendar.delete_event(occurrence["id"])["deleted"]
        try:
            calendar.call("event.create", calendarId=work["id"], title="Missing schedule")
        except CalendarError:
            pass
        else:
            raise AssertionError("Invalid event did not return a CalendarError")
    with CalendarClient(agent, "테스트 사용자") as calendar:
        assert calendar.call("calendar.list")["calendars"] == []
    # The same executable can use an explicitly isolated persistent file.
    # Reopening in another process must retain the saved item.
    root = Path(__file__).resolve().parents[1] / "resources" / "tests"
    with tempfile.TemporaryDirectory(prefix="daymark-python-", dir=root) as directory:
        file = Path(directory) / "workspace.sqlite"
        with CalendarClient(agent, workspace_file=file, time_zone="UTC") as calendar:
            created = calendar.call("calendar.create", name="Persistent")
            calendar.call("event.create", calendarId=created["id"], title="Saved",
                          start="2026-11-26T10:00:00Z", end="2026-11-26T11:00:00Z")
        with CalendarClient(agent, workspace_file=file, time_zone="UTC") as reopened:
            calendars = reopened.call("calendar.list")["calendars"]
            assert len(calendars) == 1 and calendars[0]["name"] == "Persistent"
            assert reopened.call("event.list", calendarId=calendars[0]["id"])["events"][0]["title"] == "Saved"
            backup = Path(directory) / "safe.daymark"
            assert reopened.backup(backup)["saved"] and backup.exists()
            try:
                reopened.backup(backup)
            except CalendarError:
                pass
            else:
                raise AssertionError("Backup overwrote an existing file")
            ics = Path(directory) / "calendar.ics"
            assert reopened.export_ics(ics, created["id"])["exported"] == 1
            second_ics = Path(directory) / "calendar-again.ics"
            assert reopened.export_ics(second_ics, created["id"])["exported"] == 1
            def uid(path: Path) -> bytes:
                return next(line for line in path.read_bytes().splitlines() if line.startswith(b"UID:"))
            assert uid(ics) == uid(second_ics) and uid(ics) != b"UID:event-1"
            assert reopened.preview_ics(ics)["items"] == 1
            destination = reopened.call("calendar.create", name="Imported")
            assert reopened.import_ics(ics, destination["id"])["imported"] == 1
            assert reopened.call("event.list", calendarId=destination["id"])["events"][0]["title"] == "Saved"
            try:
                reopened.import_ics(ics, destination["id"])
            except CalendarError:
                pass
            else:
                raise AssertionError("Import duplicated an existing UID")
        with CalendarClient(agent, workspace_file=backup, time_zone="UTC") as restored_copy:
            assert restored_copy.call("event.list", calendarId=created["id"])["events"][0]["title"] == "Saved"


if __name__ == "__main__":
    main(sys.argv[1])
