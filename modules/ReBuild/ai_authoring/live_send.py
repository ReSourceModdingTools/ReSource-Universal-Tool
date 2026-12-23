"""Sends a live reload to a running local game over ReAudition's existing connection (the SDK's netcon helper).

The connection carries server commands only; client commands are returned for the user to paste.
Connection details arrive on standard input as JSON: install, port, password, key. They are never stored or printed.
"""

import json
from pathlib import Path
import sys
from queue import Empty
import time

ROOT = Path(__file__).resolve().parents[3]
TABLE = ROOT / "foundation/profiles/ai/live-reload.json"


def reload_row(kind):
    table = json.loads(TABLE.read_text(encoding="utf-8"))
    row = next((row for row in table["kinds"] if row["id"] == kind), None)
    if row is None:
        raise ValueError(f"No live reload is known for {kind}")
    return row


def send(kind, details, timeout=10.0):
    row = reload_row(kind)
    if not row["server"]:
        raise ValueError(row["restart"] or "This kind of file has no reload command")
    sys.path.insert(0, str(ROOT / "modules/ReAudition/audio_authoring"))
    from reaudition_apex_live import LocalNetConsole

    connection = LocalNetConsole(Path(details["install"]), int(details["port"]), details["password"], details["key"])
    try:
        end = time.monotonic() + timeout
        while not connection.authorized:
            try:
                state = connection.notifications.get(timeout=max(0.0, end - time.monotonic()))
            except Empty:
                raise ValueError("The game did not answer. Check the port and the connection setup.") from None
            if state == "connected":
                connection.authenticate()
            elif state == "authorized":
                connection.authorized = True
            else:
                raise ValueError("The game rejected the password." if state == "rejected" else "The connection to the game closed.")
        for command in row["server"]:
            connection.write(command)
    finally:
        connection.close()
    return {"sent": row["server"], "paste": row["client"], "restart": row["restart"]}
