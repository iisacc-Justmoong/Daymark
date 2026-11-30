# Daymark agent guidance

**Lifecycle: Deprecated (2026-11-30).** Daymark has been discontinued. Preserve
the archived source, history, local data, credentials and backups. Do not resume
development, build, reinstall or distribution unless the user explicitly requests
it. The existing build directory retains paths from the former project location.

The product is named Daymark. It is intended for standalone distribution and
must not require iisacc account or license checks. Use the Figma provider-selection
screen and LVUI/iiGUI. External authentication and credential storage belong to
the host integration; never synthesize authentication or put tokens in calendar
metadata. Run provider I/O on an application worker and publish results on the
UI thread only for the still-current CalendarSession. External snapshots are published only after the current account confirms a write;
read-only calendars cannot be edited. New events and tasks are written only to their selected account.
Connected task snapshots remain separate account/list data; conditional mutations must retain their captured provider version. Provider registration remains unfinished; never report authorization as successful
until the provider identity and calendar snapshot have loaded. Browser refresh tokens
use the OS credential store; explicit sign-out clears them. The product accepts
external accounts through direct iCloud and Outlook connections, and on macOS
through the system calendar source explicitly selected for Google. The Google route
must not use Daymark's Google OAuth credentials or device Reminders. Never infer that
an EventKit source belongs to Google from its name; persist only a user-selected
source identifier, and do not substitute another source if it disappears. Present
the Daymark-owned durable calendars as Daymark, not as a connected
account; they remain editable and usable without OAuth or any external account.
Do not create a Daymark calendar automatically at startup, while opening an
event or task, or while finding free time. Hide the empty Daymark sidebar group;
preserve existing calendars and let people create one explicitly in Preferences.
The mini-month must fit all 42 dates without scrolling at supported window sizes.
Google and Outlook remain visible. Google requires the macOS account, calendar
permission and an explicit source selection; Outlook explains a missing direct OAuth
client. Never report an unconnected account as connected. Re-read the Outlook runtime
registration on each attempt; a verification flag must not prevent a configured client
from being tried. Classify provider failures without
exposing credentials or untrusted response descriptions.
Preferences → Advanced → Privacy and updates opens the selected iisacc Privacy
Policy through the injected browser opener, even without calendar access. Keep
the policy link and its errors within Preferences.
Keep launch failures and the policy URL visible in Preferences for retry or copying.
The agent can open the same durable Daymark store as the GUI via
`calendar.open_daymark`; `calendar.open_local` remains an explicitly separate
ephemeral session. Never expose connected account snapshots as durable local
items. Poll durable changes without displacing an open draft, and reject stale
edits. Connected task date and recurrence edits must preserve unsupported fields
and confirm series scope.
Account refreshes run on the worker, coalesce per account and reject retired results.
Free-time candidates include busy events from hidden calendars, wait for all connected
account snapshots, never cover event controls and are never presented as reservations. Keep date, selection and the
visible timeline when compacting or reopening auxiliary panels.
Quick add starts with one title or description input, schedule and destination;
retain optional detail values while folded. Explain failed quick parsing inline and
never reuse its previous schedule until the user corrects or explicitly accepts the title.
Week drag previews and drops share `calendarPlanDrag`; show the snapped destination
or the reason a drop is unavailable without mutating the original. Confirm the
single-occurrence scope before moving a local recurring event or any connected
event, whose provider may not expose recurrence. Cancel and reject a stale
confirmation if the event, calendar, permission or account session changed.
Show a separate receipt for the confirmed account and calendar (or actual task list),
not for pending or failed writes; clear an earlier receipt for a new draft or event move.
Preferences is a separate LVUI window borrowing the existing account view model.
Its persistent sidebar uses LVUI MenuItem controls and LVUI catalog icons;
derive selection from the open page, including programmatic account navigation.
The Accounts sidebar `+` must navigate to its account chooser, including when
Preferences is already open on a different page; it must never create a calendar.
In Preferences → Accounts, show provider choices directly without a separate
Add account button. Opening the page alone must not start selection; the main
sidebar `+` may explicitly open it. Start authentication only after a provider
is chosen, and keep the choices available after cancellation or completion.
The chooser and sign-out remain in Preferences. Keep in-progress connection input
and existing calendars intact when navigating or when a window cannot be opened.
The main window hides the system title bar; keep its accessible Preferences icon
opposite the native or client window controls and preserve window dragging.
There is no onboarding modal. Start the persistent local workspace when the app
opens and expose account connection only in Preferences. Restore saved provider
sessions without replacing the active local workspace or in-progress local work.
Never overlay the date on the macOS Dock icon, regardless of a stored icon-date
preference. Preserve the saved value and the independent badge and menu-bar
indicators; Windows may still offer its supported icon-date setting.
Signing out of connected accounts must preserve local calendars, events, settings,
and the current calendar selection; a storage failure remains visible and retryable.
iCloud CalDAV is a separate explicit internet connection using the user's Apple
Account and app-specific password. Never route it through EventKit, expose its
secret in logs or metadata, or send it outside validated iCloud HTTPS origins.
Only verified principals may be restored. Direct iCloud calendars are read-only
until safe writes and task support are implemented; never imply those work.
Keep builds in `build/` and pair human documentation with agent JSON. The
agent-document schema recognizes workspace-docs and codex-document-projection
provenance; each projection must reconstruct the exact Markdown source.
The product manages personal calendars: do not offer invitation creation or
availability sharing. Preserve previously stored participant data. New local
details include priority, tags, a reference URL, task progress, a deadline and recurrence
interval/count. Existing connected events and tasks can have separately keyed,
Daymark-only priority, tags and URL overrides; connected tasks may also have a
personal progress and deadline. Explicitly label these values as local and never
send them to the provider. Detailed connected-series recurrence and personal
fields in the initial connected-item creation form remain unavailable; never
pretend they were saved or modify a provider series without its own API contract.
The agent currently has no connected-item override interface.

ICS file transfer targets a Daymark calendar, validates a complete bounded file
before importing, and commits imported items as one create-only transaction.
Refuse duplicate UIDs and unsupported properties, recurrence overrides, custom
time-zone rules or date-only task deadlines rather than losing data. Export uses
the same bounded codec, never overwrites a destination, and retains a stable
local `ics.uid` on exported items. Generated UIDs may be committed before file
publication; a failed file write may therefore leave only that internal metadata.
Daymark-specific task details are represented by `X-DAYMARK-*` properties and
may be ignored by other applications. File parsing and serialization use the
injected application worker; stale or cancelled results must not be published.

Internet account discovery is an explicit agent request using an injected OS
reader. Treat the deprecated macOS Accounts result as potentially incomplete;
never interpret an unavailable result as an empty list or infer an EventKit
source match. Return protected account descriptions and usernames only when the
OS grants access. Do not read credentials, connect accounts, or persist results.
