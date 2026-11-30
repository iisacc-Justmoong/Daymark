# Daymark

**Status: Deprecated (2026-11-30).** Daymark has been discontinued and its
project is retained here for historical reference. Existing installations,
local calendar data, account authorizations, and backups are not removed by
this classification. The preserved build directory was generated at its former
location and may require reconfiguration if the project is explicitly resumed.

This public archive is a historical source snapshot. Generated SDK dependencies,
local data, credentials, backups, and test scratch files are not included. The
`resources/native` link points to the original iiGUI workspace layout; a standalone
clone requires suitable external iiSDK packages and font resources, and has not
been independently built or validated. No repository license grants reuse of the
Daymark-owned source. TinyXML-2 has its own included license in
`App/ThirdParty/tinyxml2/LICENSE.txt`.

Daymark is a native desktop application built with LVUI, iiGUI and iiCalendarIntegration.
The Figma-based workspace has day, week, month and year views, calendar
visibility, a grouped agenda, task completion, and an event inspector. Quick add
accepts a title or prefills a draft from an English weekday and time range. The
compact form keeps the schedule and destination visible while availability,
location, alerts, repeat rules, priority, tags, a reference URL and notes stay under Details. Tasks also carry progress. Unrecognized
schedule text is explained beneath the input and cannot silently reuse an old time.
After a confirmed save, a receipt identifies the account and calendar, or the
actual task list for a connected task. Manual entry and all-day events remain available.
An all-day editor shows the final included date; the storage and agent APIs keep
their exclusive end-date convention. If the selected event or account changes
while an edit is open, the draft stays open and the save is rejected.
Direct Microsoft event changes also require a provider version; if it is
missing, Daymark reports that the edit cannot be safely saved.

For local items, Details stores priority (0 to 9), tags and an HTTP(S) reference
URL. Tasks can have a deadline with a date and time, independent of their
scheduled interval; unfinished tasks can also record 0 to 99 percent progress. Repeating local
items can specify an interval and occurrence count. Completion remains a separate
action. Alerts are relative to the scheduled start, including for tasks with a
separate deadline. Untouched existing details and complex recurrence rules are preserved.
Reopening a completed local task restores its prior partial progress.
Editing other fields also preserves every existing alert; choosing a different
alert replaces them with the newly selected single alert.
Recurring deadlines preserve the local time and day offset in the item's time
zone. A nonexistent local time moves forward; an ambiguous time uses the earlier
instant, while the original occurrence retains its exact saved deadline.
An unfinished task remains visible after its deadline. For a repeating task,
the oldest visible overdue occurrence remains actionable; completing it exposes
the next one. Recurrence expansion retains the SDK's bounded scan limit.
Before converting a task to an event, reopen it if completed, clear its deadline
and set any remaining progress to zero.
These extra fields are currently unavailable for connected items, and a draft
containing them cannot be sent to a connected calendar without resolving them.

The Accounts sidebar groups calendars under their account and controls each
calendar's visibility. Its `+` opens Preferences → Accounts with the account
chooser ready; it does not create a calendar. A fresh workspace has no default
Daymark calendar or empty Daymark heading. To create a Daymark calendar, use
Preferences → Calendars & Lists; the sidebar shows the group once a local
calendar exists. Existing local calendars and their items are preserved. The main window hides the system title bar and
keeps a settings icon opposite the window controls. Settings → Preferences and
Command-comma on macOS or Control-comma on Windows are also available in the
local workspace.
The Preferences sidebar uses LVUI menu items with icons. Its selection follows
the open page, including when another part of the app opens Accounts directly.
Accounts shows its provider choices directly. Choosing a provider starts the
connection; cancelling or completing it leaves the choices available.

Preferences also controls the start of the week, rolling or aligned week view,
the number of visible days and month rows, workday hours, the number of hours
visible in the timeline, ISO or custom first-week numbering, past-day dimming, event text size,
multi-day placement, the upcoming-list range, event end times and task
visibility. Timed multi-day items remain timed when placed in the all-day area.
Changes apply to
the open calendar and persist with its local workspace. The mini calendar and
date picker retain six weeks. All six rows of the mini calendar fit without
scrolling. Hidden tasks still block availability and retain
their reminders. Daymark uses LVUI's dark appearance; there is no light mode.
Custom week numbering starts with the displayed week containing the selected
annual date and follows the selected first weekday; February 29 is excluded so
the rule works every year.

The macOS Dock uses the original app icon without a date, even if an older
workspace has the icon-date setting enabled. The macOS menu bar shows the date
and the current or next visible timed event, with optional
remaining time and a separate action for a local reference link or a provider-designated link. Its Dock
badge counts visible events that have not ended today. Windows can display the
date on the app icon and provides a taskbar badge and tray actions; the event and remaining time
appear in the tray tooltip. Windows does not show taskbar overlays in its small
icon mode. Indicators refresh with time and preferences and retire on close.

Identical events can optionally appear as one item when their occurrence times,
title, complete location and all-day type match. The item shows the number of
copies; its details let the user select a specific source before editing. Each
edit affects only that source, and dragging a combined item is disabled.
Tasks, different occurrences, source events and reminders remain independent.
Historical invitation responses no longer hide items in the personal calendar;
their original source data is retained.
Items can be hidden locally and revealed with the corresponding view preference.
Recurring events use the selected occurrence; connected tasks retain their
account and list identity. Hidden items still contribute to reminders and
availability, and restoring preferences keeps the user's hidden-item records.
An event can also carry an explicitly entered local emoji or symbol badge.
Turning badge display off retains the stored value, and recurring occurrences
and matching event copies keep their own badges.
The inspector can delete a local event or task after confirmation. For a
recurring local event or task, the user can remove only the selected occurrence or
explicitly confirm deletion of its series. Previously detached edited or
completed items remain when a series is deleted. A writable connected event can
be deleted as one occurrence after a separate confirmation. The provider may
send cancellation notices to attendees.
Completing a recurring task in the calendar affects the selected occurrence;
the remaining series keeps its own completion state and reminders. Editing a
recurring task's details applies to its remaining series; detached occurrences
stay separate. A hidden
occurrence must first be unhidden before its completion can be changed.

New-item defaults include a writable calendar, an explicitly chosen local or
connected task list, and an event duration. A missing saved destination is not
silently replaced. Optionally return to today only after a new item is confirmed.
Tasks can be grouped by their actual calendar or account and list identities;
connected tasks are ordered by their provider dates, with undated tasks last.
The display time zone can be searched and overridden without changing saved
event times or an already-open draft. Signing out and restoring defaults ask for
confirmation; restoring defaults preserves accounts and calendar data.
One additional searchable time zone can be shown beside day and week timelines.
Its labels use the explicitly selected date, include date changes and offsets,
and leave ambiguous or missing primary wall-clock hours unresolved. Favorite
time zones can be managed independently and shown in event details, using the
selected occurrence's actual start and end and their respective UTC offsets.
All-day dates are not converted into invented clock times.
Weekend days can be chosen independently of the first weekday; the selected
days are highlighted in calendar headers and dates using LVUI colors.
Preferences can create a local calendar with an LVUI color. Read-only connected
calendar details show the provider's name and color and its connected account;
they close if that source disappears.
Calendar sets can be created, selected, edited and removed locally, with
separate calendar and task-list members and set-specific default destinations.
Selecting a set filters the view without removing its sources or their reminders;
free-time searches still check all calendars. An unavailable source keeps its
identity. Time-based activation works while Daymark is running; location-based
activation is not yet available.

Location maps are off until enabled. On macOS, the selected event's location
is sent to MapKit only while its detail panel is open; the returned place and
map data sources are displayed with the preview. Changing the selection,
closing the panel or disabling the option cancels the active request. Other
platforms report maps as unavailable. The real map service has not been tested.

Weather forecasts and weather-specific device-location access are not part of
Daymark. Existing workspaces can retain unused legacy weather records; new
workspaces do not create them. Event-location map previews remain available
independently and do not request the device's current location.
The Figma design also contains settings that are not yet implemented, including
location-based calendar-set activation, mirroring and alert defaults. Daymark
does not offer a sharing service or create availability links.

The weekly timeline keeps its space when the window narrows. Calendars, agenda
and details can be opened as needed; selecting an event opens its details in a
compact window. The details panel exposes the full event title in a scrollable,
read-only field. **Find 90 min** highlights representative future slots across
all connected and local calendars, including hidden calendars. Candidates stay
within a single local day and do not enumerate every possible start time. It waits for
connected calendar refreshes and opens a 90-minute draft with a writable calendar
selector when a candidate is chosen. A candidate is not a reservation; another
person or service can still change an account after the refresh.

Daymark opens its persistent workspace at startup without an onboarding modal or
an account requirement. It does not create a calendar automatically, including
when an event, task or free-time search is requested. If no destination exists,
create a local calendar in Preferences or connect an account before adding items.
Existing local calendars appear under Daymark, not as a connected account in
Preferences, and their events and tasks work without a network connection.
In Preferences → Accounts, connect Google on macOS by first adding the account
in System Settings → Internet Accounts and enabling Calendars. Allow Daymark full
calendar access, then choose the Google account's source from the displayed list.
The list may include other accounts; Daymark cannot determine the provider from the
source name. The selected calendar events sync through macOS. Google Tasks and
macOS Reminders are not part of this connection. iCloud and Outlook retain their
existing direct connections; Outlook needs a registered OAuth client. Failed or cancelled
connections and sign-out preserve Daymark calendars, existing events and drafts.
A draft aimed at a disconnected account stays open with an explanation and cannot
silently save to a different calendar.
The calendar opens on the current date and uses the saved display preferences.
The existing iisacc Privacy Policy is available from Preferences → Advanced →
Privacy and updates. The link does not require calendar permission or an account;
if a browser cannot be opened, Daymark displays the URL there. Preferences can be
opened without granting calendar access.
Preferences → Accounts also offers a direct iCloud Calendar connection using an
Apple Account and an app-specific password. It contacts iCloud over HTTPS without
requesting macOS calendar access, and stores the credential in the OS vault.
[Apple's app-specific password instructions](https://support.apple.com/en-us/102654)
explain the required two-factor authentication and how to generate a password.
This direct CalDAV connection currently displays calendars and events read-only;
event creation, editing, deletion, event alerts and iCloud Reminders are not
supported on it.
Its WebDAV XML parser includes unmodified TinyXML-2 11.0.0 under the license in
`App/ThirdParty/tinyxml2/LICENSE.txt`.
The existing protected credential adapter supports macOS and Windows; other
platforms fail the connection when a protected store is unavailable.
Direct Outlook sign-in uses the system browser, a loopback callback and PKCE when
the matching registered client is configured. The provider's actual
authorization and calendar response determine whether a connection succeeds.
Browser refresh credentials use the OS secure store and restore the same account after restart; writable external events support title and time changes for one occurrence;
new events go to the selected calendar and new tasks to the selected account's
default task list where it can be identified.
External tasks
do not retain calendar availability. Connected tasks with a verified list and
provider version support completion, reopening, title and notes editing, and
confirmed deletion. Microsoft task editing also supports start and due dates and
simple daily, weekly, monthly or yearly recurrence. A recurrence edit
affects the series; complex existing rules remain unchanged unless replaced.
Completion and deletion of connected recurring tasks remain unavailable, as do
mutations when the provider supplies no version.
Microsoft tasks with non-plain-text notes are read-only to preserve their contents.
Microsoft To Do date changes require a time and time zone.
Daymark does not create or send invitations. Existing attendee metadata is retained
in its source, and deleting an already shared connected event may cause that
provider to send a cancellation. Microsoft OAuth registration is distribution-specific;
the currently configured build does not include a Microsoft client. The macOS
Google system-calendar route does not use Daymark's Google Cloud registration.
macOS schedules up to the next 64 supported alerts within one year with the OS;
permission, system settings and the last synchronized provider snapshot apply.
While Daymark runs, the plan is refreshed every five minutes. The OS handles
already scheduled alerts while Daymark is closed; later remote changes cannot
be fetched and alerts beyond the 64-item plan cannot be scheduled until the app
runs again. Other platforms report scheduling as unsupported.
When Daymark is in the foreground, it asks macOS to show the alert as a banner
and in Notification Center, subject to system settings.
Daymark calendars persist on the device and can be opened by both the GUI and
the agent. Connected account snapshots are not exposed through the agent.
For the direct Outlook connection, the distributor can embed a registered Microsoft
public client ID with `DAYMARK_MICROSOFT_CLIENT_ID`. Developers can supply a
`microsoft.client_id` in `~/Library/Application Support/Daymark/oauth.json` on
macOS, `%APPDATA%/Daymark/oauth.json` on Windows, or the XDG configuration
directory on Linux; `DAYMARK_OAUTH_CONFIG` selects another file. Environment
settings take precedence. The public-client registration must permit the intended
account audience, `http://localhost/callback`, and the required calendar and task
permissions. Organizational consent may still be required. The legacy Google
OAuth code remains available to non-product test hosts, but the Daymark Google
connection neither loads its client configuration nor restores its old tokens.

`DaymarkAgent --mcp-stdio` provides `calendar.open_daymark` for the GUI's durable
Daymark workspace and `calendar.open_local` for a separate ephemeral session.
The Python `CalendarClient` defaults to the durable workspace; supplying an
`owner` selects an ephemeral session. On macOS, the installed client is a ZIP:

```python
import sys
sys.path.insert(0, "/Applications/Daymark.app/Contents/Resources/python/calendar_client.zip")
from calendar_client import CalendarClient
```

The ZIP prevents Python bytecode caches from being written into the signed app.
`event.delete` and Python's `delete_event()` delete a local item, one explicitly
identified recurring occurrence, or a series with `scope="series"` in that
selected workspace. Detached events remain when their source series is removed.
For recurring tasks, `task.set_completed` and Python's `set_task_completed()`
accept `occurrenceStart` / `occurrence_start` for a single occurrence. Without
that argument the agent updates the task source, including its series.
The agent's `preferences.view.get` and `preferences.view.set` tools and the Python
client's matching methods control the selected workspace's view settings. The GUI
refreshes durable external edits after open drafts and confirmations are closed.
Month projections include week numbers.
The `calendar_set.*` tools and Python's `list_calendar_sets()` manage sets for
the selected workspace, including local-calendar task lists. A caller supplies
the instant when evaluating a time rule.
`calendar.find_free_time` and `CalendarClient.find_free_time` search only that
selected Daymark workspace, not accounts connected in the graphical application.
Connected events and tasks can have Daymark-only personal details, including
priority, tags and a reference URL; connected tasks additionally have personal
progress and a deadline. Open **Personal details** from a selected connected
event or a connected task row. These overrides are stored in the Daymark
workspace and included in its backup, never written to the provider or synced
to another device. Read-only provider items can have local overrides. Detailed
repeat rules for connected series and personal fields while initially creating
a connected item are not yet supported; edit a saved item's personal details
separately. The agent does not expose connected-item overrides.
Preferences → Calendars & Lists permits Daymark calendar rename and confirmed
deletion. Deletion checks the confirmed item revisions and removes the calendar's
items and local set/default references atomically. The agenda search covers
Daymark events and tasks and currently loaded connected calendar events; it does
not fetch a provider's full history. Matching ignores ASCII letter case and uses
exact UTF-8 matching for other characters. Results are limited to 200.
The same Preferences page creates a `.daymark` backup and can restore one after
confirmation. A backup includes Daymark calendars, items, sets and preferences;
it does not contain connected-account credentials or the providers' source data.
Choose a new filename: an existing file is never overwritten. Restore validates a
private snapshot against the current workspace schema and rejects a workspace
changed since confirmation. It replaces local data in a single transaction.
The agent's `calendar.backup` and Python's `backup(path)` provide the same export;
they do not restore data. A filesystem that cannot create hard links cannot be
used as a backup destination. Backups made by an incompatible schema are rejected.
If an older workspace contains the retired weather table, restore leaves the
current table untouched; the removed weather feature is not re-enabled.
Preferences → Calendars & Lists also imports and exports `.ics` files for a
selected Daymark calendar. Import validates the whole file and shows an item
count before confirmation; duplicate UIDs or a failed write leave the calendar
unchanged. Export refuses to overwrite a file and retains item UIDs across later
exports. The supported subset includes events, tasks with timed deadlines,
all-day ranges, IANA time zones with equivalent VTIMEZONE rules, supported
daily/weekly/monthly/yearly recurrence, exception and additional dates, and
display alarms. Custom time zones, date-only task deadlines, recurrence
overrides (`RECURRENCE-ID`) and unrepresentable properties are rejected with
an error; connected calendars are not offered as export destinations.
Daymark-specific task end times, exact timestamps and linked-work names use
`X-DAYMARK-*` properties; other calendar apps may ignore those extensions.
An export may assign persistent internal ICS UIDs before publishing the file;
if writing the file fails, those invisible identities can remain in the workspace.
The `calendar.ics.preview`, `calendar.ics.import` and `calendar.ics.export`
agent tools and Python `preview_ics`, `import_ics` and `export_ics` methods use
the same validation. A filesystem without hard-link support cannot be used as
an export destination.
See the [specification](docs/Specification.md) and [validation](docs/Validation.md)
for the API, build prerequisites and verification details.

Version 0.3.0 provides a macOS app bundle containing its native libraries,
fonts, `DaymarkAgent` and Python client. Use the iiSDKBuilder executable with
`build --manifest iiSDKBuilder.json --platform host`; the manifest reuses
`build/` and explicitly permits the static iiGUI and painter libraries currently
provided by this workspace. Build the test targets in `build/` and run CTest.
For distribution, run `cmake --install build --prefix <empty-directory-under-resources>` and move the staged
`Daymark.app` to `/Applications`. Set `DAYMARK_SIGNING_IDENTITY` when staging to
use Developer ID, hardened runtime and a timestamp; notarization is separate.
The macOS bundle icon is generated from the retained `resources/Daymark.png`
artwork: `DaymarkIconGenerator` adds transparent padding and rounded corners to
every iconset size, and `iconutil` builds the ICNS before the app is signed.
`resources/Daymark.icns` is a compatibility snapshot; the build regenerates its
own icon from the PNG. `Daymark.IconShape` checks the iconset and bundled ICNS.
This source requires iiCalendarIntegration 0.3.0 or later. Its `RemoteCalendar`
layout changed, so rebuild native consumers with the same SDK before replacing
any installed shared library. For this development build, the matching SDK is
staged in `resources/dependencies/iiCalendarIntegration` and selected through
`iiCalendarIntegration_DIR`; the generated stage is excluded from version control.
The year view also requires an iiGUI build whose `maximum_canvas_overlays` is
at least 1024. This workspace stages the matching iiGUI build in
`resources/dependencies/iiGUI-personal-repair` and selects its package through
`iiGUI_DIR`; an older SDK is rejected at compile time.
The iiCalendarIntegration library used by this workspace was built with a
macOS 27.2 minimum; compatibility with older macOS releases requires suitable
SDK builds and has not been verified.

Existing events can be moved in the week view, including all-day events. While
dragging, an outline and status identify the destination and the 15-minute
snapped time, or explain why a drop is unavailable. Recurring local events
require confirmation that only the selected occurrence changes. All connected
events use the same confirmation because some device sources do not reliably
identify recurring events. Read-only calendars are labeled. External changes
are displayed only after the provider confirms the write; an uncertain result
should be checked in that account before retrying.

## Internet account metadata

The Daymark agent exposes `system.internet_accounts.list`, and the Python client
provides `CalendarClient.list_internet_accounts()`. An explicit request returns
the account identifiers and types that macOS exposes through its Accounts API.
Names and usernames are returned only if the operating system grants access to
those properties. Missing values are `null`; credentials are never read.

Apple has deprecated this API and does not provide a completeness guarantee.
The response therefore reports `scope: "os_visible"` and `complete: false`;
it may omit accounts or include records outside the Internet Accounts settings.
An empty list is not proof that the Mac has no other Internet Accounts. An
unavailable store and unsupported platforms return an error. This read does not
connect an account, select an EventKit source, or access calendar events; the
Preferences account chooser remains the route for connecting a calendar.

Each entry in `accounts` has `identifier`, `typeIdentifier`, `accessGranted`,
`displayName` and `username` fields. The two protected fields are `null` when
access was not granted; the result is an uncached point-in-time snapshot.

## Direct account synchronization

Daymark uses macOS system calendars for the selected Google source and connects
other supported accounts from the user's device without a Daymark sync server. While the app runs it refreshes each
account every five minutes and requests a date range when it is not yet loaded.
After a failed read, the previous confirmed snapshot stays visible and automatic
retries for that account wait five minutes. Reopening free-time search is an
explicit retry; other accounts can continue refreshing independently.
The Google system-calendar connection does not send requests using Daymark's Google
Cloud project or consume that project's API quota. The operating system and Google
control their own synchronization, availability and any applicable limits.
