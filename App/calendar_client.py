"""Synchronous Python API for Daymark and explicitly isolated workspaces."""

import json
import os
import subprocess
import threading
from typing import Any


class CalendarError(RuntimeError):
    """A local DaymarkAgent transport, protocol or tool error."""


class CalendarClient:
    """Own a DaymarkAgent process and one explicitly selected calendar session."""

    def __init__(
        self,
        agent: str | os.PathLike[str],
        owner: str | None = None,
        *,
        time_zone: str | None = None,
        today: str | None = None,
        workspace: str | None = None,
        workspace_file: str | os.PathLike[str] | None = None,
    ) -> None:
        """Open Daymark by default; an explicit owner retains legacy isolation."""
        selected = workspace or ("ephemeral" if owner is not None else "daymark")
        if selected not in {"daymark", "ephemeral"}:
            raise ValueError("workspace must be 'daymark' or 'ephemeral'")
        if selected == "daymark" and owner is not None:
            raise ValueError("A Daymark workspace does not accept a separate owner")
        if selected == "ephemeral" and not owner:
            raise ValueError("An ephemeral workspace requires an owner")
        if workspace_file is not None and selected != "daymark":
            raise ValueError("An isolated workspace file requires the Daymark workspace")
        arguments = [os.fspath(agent), "--mcp-stdio"]
        if workspace_file is not None:
            file = os.fspath(workspace_file)
            if not os.path.isabs(file):
                raise ValueError("The isolated workspace file must be an absolute path")
            arguments.extend(["--isolated-workspace", file])
        self._lock = threading.Lock()
        self._next_id = 1
        self._process = subprocess.Popen(
            arguments,
            stdin=subprocess.PIPE,
            stdout=subprocess.PIPE,
            encoding="utf-8",
        )
        try:
            version = "2025-11-25"
            response = self._request(
                "initialize",
                {
                    "protocolVersion": version,
                    "capabilities": {},
                    "clientInfo": {"name": "calendar-client", "version": "1"},
                },
            )
            if response.get("protocolVersion") != version:
                raise CalendarError("DaymarkAgent negotiated an unsupported protocol")
            self._write({"jsonrpc": "2.0", "method": "notifications/initialized"})
            identity = {"owner": owner} if selected == "ephemeral" else {}
            if time_zone is not None:
                identity["timeZone"] = time_zone
            if today is not None:
                identity["today"] = today
            self.call("calendar.open_local" if selected == "ephemeral" else "calendar.open_daymark", **identity)
        except BaseException:
            self.close()
            raise

    def _write(self, message: dict[str, Any]) -> None:
        """Write one bounded UTF-8 protocol message."""
        pipe = self._process.stdin
        if pipe is None or pipe.closed:
            raise CalendarError("Calendar session is closed")
        line = json.dumps(message, ensure_ascii=False, separators=(",", ":"))
        if len(line.encode("utf-8")) > 256 * 1024:
            raise CalendarError("Calendar request exceeds 256 KiB")
        try:
            pipe.write(line + "\n")
            pipe.flush()
        except OSError as error:
            raise CalendarError("Could not write to DaymarkAgent") from error

    def _request(self, method: str, params: dict[str, Any]) -> dict[str, Any]:
        """Send a request and consume the matching result under one lock."""
        with self._lock:
            request_id = self._next_id
            self._next_id += 1
            self._write({"jsonrpc": "2.0", "id": request_id, "method": method, "params": params})
            output = self._process.stdout
            if output is None or output.closed:
                raise CalendarError("Calendar session is closed")
            line = output.readline()
            if not line:
                raise CalendarError("DaymarkAgent exited before replying")
            try:
                reply = json.loads(line)
            except ValueError as error:
                raise CalendarError("DaymarkAgent returned an invalid response") from error
            if not isinstance(reply, dict) or reply.get("id") != request_id:
                raise CalendarError("DaymarkAgent returned an unexpected response ID")
            if "error" in reply:
                raise CalendarError(reply["error"]["message"])
            return reply["result"]

    def call(self, tool_name: str, /, **arguments: Any) -> dict[str, Any]:
        """Invoke an advertised Calendar tool and return its structured result."""
        result = self._request("tools/call", {"name": tool_name, "arguments": arguments})
        value = result["structuredContent"]
        if result.get("isError"):
            raise CalendarError(value["error"])
        return value

    def find_free_time(self, date: str, *, not_before: str | None = None) -> dict[str, Any]:
        """Find 90-minute candidates in the selected workspace."""
        arguments = {"date": date}
        if not_before is not None:
            arguments["notBefore"] = not_before
        return self.call("calendar.find_free_time", **arguments)

    def backup(self, path: str | os.PathLike[str]) -> dict[str, Any]:
        """Save a consistent durable workspace snapshot without overwriting."""
        return self.call("calendar.backup", path=os.fspath(path))

    def preview_ics(self, path: str | os.PathLike[str], *, time_zone: str | None = None) -> dict[str, Any]:
        """Validate a calendar file without changing the workspace."""
        args = {"path": os.fspath(path)}
        if time_zone is not None:
            args["timeZone"] = time_zone
        return self.call("calendar.ics.preview", **args)

    def import_ics(self, path: str | os.PathLike[str], calendar_id: str, *, time_zone: str | None = None) -> dict[str, Any]:
        """Atomically import a file into one Daymark calendar."""
        args = {"path": os.fspath(path), "calendarId": calendar_id}
        if time_zone is not None:
            args["timeZone"] = time_zone
        return self.call("calendar.ics.import", **args)

    def export_ics(self, path: str | os.PathLike[str], calendar_id: str) -> dict[str, Any]:
        """Export one Daymark calendar without overwriting an existing file."""
        return self.call("calendar.ics.export", path=os.fspath(path), calendarId=calendar_id)

    def list_internet_accounts(self) -> dict[str, Any]:
        """Return OS-visible account metadata and its completeness limitation.

        The OS may withhold accounts or protected properties. The response does
        not include credentials and does not connect any calendar source.
        """
        return self.call("system.internet_accounts.list")

    def get_view_preferences(self) -> dict[str, Any]:
        """Read display settings for this independent, ephemeral session."""
        return self.call("preferences.view.get")

    def set_view_preferences(self, **changes: Any) -> dict[str, Any]:
        """Apply named MCP view fields without changing a graphical workspace."""
        return self.call("preferences.view.set", **changes)

    def list_calendar_sets(self) -> dict[str, Any]:
        """List set metadata in the selected workspace."""
        return self.call("calendar_set.list")

    def favorite_event_times(self, event_id: str, *, occurrence_start: str | None = None) -> dict[str, Any]:
        """Convert a specific occurrence using this session's saved favorite zones."""
        arguments = {"id": event_id}
        if occurrence_start is not None:
            arguments["occurrenceStart"] = occurrence_start
        return self.call("event.favorite_times", **arguments)

    def delete_event(self, event_id: str, *, occurrence_start: str | None = None, scope: str | None = None) -> dict[str, Any]:
        """Delete a local item or one named occurrence in this isolated session.

        The caller owns confirmation. A recurring series requires the absolute
        occurrence start or an explicit ``scope="series"``. Detached items remain;
        errors leave the item unchanged.
        """
        arguments = {"id": event_id}
        if occurrence_start is not None:
            arguments["occurrenceStart"] = occurrence_start
        if scope is not None:
            arguments["scope"] = scope
        return self.call("event.delete", **arguments)

    def set_task_completed(self, task_id: str, completed: bool, *, occurrence_start: str | None = None) -> dict[str, Any]:
        """Change one occurrence when specified, otherwise the task source."""
        arguments = {"id": task_id, "completed": completed}
        if occurrence_start is not None:
            arguments["occurrenceStart"] = occurrence_start
        return self.call("task.set_completed", **arguments)

    def set_item_hidden(self, item_id: str, hidden: bool, *, occurrence_start: str | None = None) -> dict[str, Any]:
        """Change local display metadata for one item or recurring occurrence."""
        arguments = {"id": item_id, "hidden": hidden}
        if occurrence_start is not None:
            arguments["occurrenceStart"] = occurrence_start
        return self.call("item.set_hidden", **arguments)

    def set_event_badge(self, event_id: str, badge: str, *, occurrence_start: str | None = None) -> dict[str, Any]:
        """Set an explicit local event badge, or clear it with an empty string."""
        arguments = {"id": event_id, "badge": badge}
        if occurrence_start is not None:
            arguments["occurrenceStart"] = occurrence_start
        return self.call("event.set_badge", **arguments)

    def close(self) -> None:
        """Close the pipes and retire the child workspace."""
        with self._lock:
            stdin, stdout = self._process.stdin, self._process.stdout
            try:
                if stdin is not None:
                    stdin.close()
            except BrokenPipeError:
                pass
            try:
                self._process.wait(timeout=3)
            except subprocess.TimeoutExpired:
                self._process.kill()
                self._process.wait()
            finally:
                if stdout is not None:
                    stdout.close()

    def __enter__(self) -> "CalendarClient":
        """Return the active workspace client."""
        return self

    def __exit__(self, *_: Any) -> None:
        """Retire the client when leaving the context."""
        self.close()
