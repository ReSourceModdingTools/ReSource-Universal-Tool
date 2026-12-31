"""Audition already loaded banks via the local Apex SDK's network console."""

import base64
import binascii
from pathlib import Path
from queue import Empty, SimpleQueue
import re
import subprocess
from rut_scratch import TemporaryDirectory
from threading import Thread
import time
import tkinter as tk
from tkinter import ttk

from miles_s3_mod import file_hash
from miles_v40_pack import checked_event_name, number
from reaudition_tooltips import tip

NETCON_SHA = "1531ca167a0861e61e0aea8386cf8c4926d91ffe8f74d50f753e20616d3c9d4c"


def server_command(action, event, player, value):
    if type(player) is not int or not 0 <= player <= 63:
        raise ValueError("Choose a local player index from 0 to 63.")
    target = f"GetPlayerArray()[{player}]"
    guard = f"script if ( GetPlayerArray().len() > {player} ) "
    if action == "value":
        value = number(value, 0, 100, "CodeValue")
        return f"{guard}{target}.SetSoundCodeControllerValue( {value:.3f} )"
    event = checked_event_name(event)
    if action == "play":
        return f'{guard}EmitSoundOnEntity( {target}, "{event}" )'
    if action == "stop":
        return f'{guard}StopSoundOnEntity( {target}, "{event}" )'
    raise ValueError("Unknown Apex sound command.")


def validate_password(password):
    if not re.fullmatch(r"[A-Za-z0-9_-]{8,128}", password):
        raise ValueError("Use an RCON password of 8 to 128 letters, digits, underscores, or hyphens.")
    return password


def validate_key(key):
    try:
        if len(key) == 24 and len(base64.b64decode(key, validate=True)) == 16:
            return key
    except binascii.Error:
        pass
    raise ValueError("Paste the 24-character net key printed by net_getkey in Apex.")


class LocalNetConsole:
    def __init__(self, install, port, password, key):
        if type(port) is not int or not 1 <= port <= 65535:
            raise ValueError("Enter the local Apex hostport from 1 to 65535.")
        password, key = validate_password(password), validate_key(key)
        program = install / "bin" / "netcon.exe"
        if not program.is_file() or file_hash(program) != NETCON_SHA:
            raise ValueError("Set the Miles audio folder to a game installation with the supported SDK netcon.exe.")
        self.notifications = SimpleQueue()
        self.authorized = False
        self.password = password
        # The SDK writes a supplementary log in its working directory. Keep it
        # with this connection and clean it up with the owned helper process.
        self.directory = TemporaryDirectory(prefix="reverberate-apex-netcon-")
        try:
            self.process = subprocess.Popen(
                [str(program)],
                cwd=self.directory.name,
                stdin=subprocess.PIPE,
                stdout=subprocess.PIPE,
                stderr=subprocess.STDOUT,
                text=True,
                encoding="utf-8",
                errors="replace",
                creationflags=subprocess.CREATE_NO_WINDOW,
            )
        except OSError:
            self.directory.cleanup()
            raise
        Thread(target=self.read_notifications, daemon=True).start()
        try:
            # The SDK client accepts address and encryption key on its standard input.
            self.write(f"[::1]:{port} {key}")
        except OSError:
            self.close()
            raise

    def read_notifications(self):
        try:
            with self.process.stdout as output:
                for line in output:
                    # The SDK prints the encryption key in its connection log.
                    # Forward only the known connection states.
                    if "Connected to:" in line:
                        self.notifications.put("connected")
                    elif "Authentication successful." in line:
                        self.notifications.put("authorized")
                    elif "Admin password incorrect." in line:
                        self.notifications.put("rejected")
                    elif "Disconnect:" in line:
                        self.notifications.put("disconnected")
        finally:
            self.notifications.put("exited")

    def write(self, line):
        self.process.stdin.write(line + "\n")
        self.process.stdin.flush()

    def authenticate(self):
        if self.password:
            self.write("PASS " + self.password)
            self.password = ""

    def command(self, action, event, player, value):
        if not self.authorized:
            raise ValueError("Connect to your local Apex SDK before sending a sound command.")
        self.write(server_command(action, event, player, value))

    def close(self):
        self.authorized = False
        self.password = ""
        try:
            if self.process.poll() is None:
                self.write("nquit")
                self.process.wait(timeout=0.25)
        except (OSError, subprocess.TimeoutExpired):
            if self.process.poll() is None:
                self.process.terminate()
                self.process.wait()
        finally:
            self.process.stdin.close()
            self.directory.cleanup()


class ApexLiveWindow:
    def __init__(self, app):
        self.app = app
        self.connection = self.poll = None
        self.session_ready = False
        self.window = ttk.Frame(app.tool_content)
        self.port = tk.StringVar(self.window, value="37015")
        self.password = tk.StringVar(self.window)
        self.key = tk.StringVar(self.window)
        self.player = tk.StringVar(self.window, value="0")
        self.event = tk.StringVar(self.window)
        self.value = tk.StringVar(self.window, value="0")
        self.status = tk.StringVar(self.window)
        self.connection_status = tk.StringVar(self.window, value="Disconnected")
        self.previous_active_event = None

        frame = ttk.Frame(self.window, padding=16)
        frame.pack(fill=tk.BOTH, expand=True)
        heading = ttk.Frame(frame)
        heading.pack(fill=tk.X)
        ttk.Label(heading, text="Live Apex Testing", style="Heading.TLabel").pack(side=tk.LEFT)
        ttk.Label(heading, textvariable=self.connection_status, style="Meta.TLabel").pack(side=tk.RIGHT, padx=(16, 0))
        ttk.Label(
            frame,
            text="Audition an exported bank already loaded in your local Apex SDK session.",
            style="Meta.TLabel",
            wraplength=470,
        ).pack(fill=tk.X, pady=(2, 12))
        columns = ttk.Frame(frame)
        columns.pack(fill=tk.X)
        columns.columnconfigure((0, 1), weight=1, uniform="apex")
        audition = ttk.Frame(columns)
        audition.grid(row=0, column=0, sticky=tk.NSEW, padx=(0, 5))
        connection = ttk.Frame(columns)
        connection.grid(row=0, column=1, sticky=tk.NSEW, padx=(5, 0))
        self.build_audition(audition)
        self.build_connection(connection)

        self.manual_open = tk.BooleanVar(self.window)
        ttk.Checkbutton(
            frame, text="Console commands", variable=self.manual_open, command=self.toggle_console_commands
        ).pack(anchor=tk.W, pady=(7, 0))
        self.fallback = ttk.Frame(frame, padding=(0, 5))
        for action, label in (("play", "Copy Client Play"), ("stop", "Copy Client Stop"), ("value", "Copy CodeValue")):
            ttk.Button(self.fallback, text=label, command=lambda action=action: self.copy_command(action)).pack(
                side=tk.LEFT, padx=(0, 6)
            )
        self.feedback = ttk.Label(
            frame, textvariable=self.status, style="Meta.TLabel", wraplength=470, padding=(0, 7, 0, 0)
        )
        self.feedback.pack(fill=tk.X, side=tk.BOTTOM)
        self.refresh_events()

    def build_audition(self, parent):
        card = ttk.Frame(parent, style="Card.TFrame", padding=(12, 10))
        card.pack(fill=tk.X, pady=(0, 8))
        card.columnconfigure(0, weight=1)
        ttk.Label(card, text="Event audition", style="Card.TLabel", font=("Segoe UI Semibold", 11)).grid(
            row=0, columnspan=2, sticky=tk.W, pady=(0, 7)
        )
        ttk.Label(card, text="Event", style="Card.TLabel").grid(row=1, column=0, sticky=tk.W)
        ttk.Label(card, text="Player index", style="Card.TLabel").grid(row=1, column=1, sticky=tk.W)
        self.event_box = ttk.Combobox(card, textvariable=self.event, width=34)
        self.event_box.grid(row=2, column=0, sticky=tk.EW, padx=(0, 8), pady=(2, 8))
        tip(self.event_box, "Event", "Choose an event from the current project or enter a name already loaded by Apex.")
        player = ttk.Spinbox(card, textvariable=self.player, from_=0, to=63, width=8)
        player.grid(row=2, column=1, sticky=tk.EW, pady=(2, 8))
        tip(player, "Player index", "Index in the local server's player list. Use 0 for solo testing.")

        actions = ttk.Frame(card, style="Card.TFrame")
        actions.grid(row=3, columnspan=2, sticky=tk.EW)
        self.play_button = ttk.Button(actions, text="Play Event", command=lambda: self.send("play"), state=tk.DISABLED)
        stop = ttk.Button(actions, text="Stop Event", command=lambda: self.send("stop"), state=tk.DISABLED)
        self.play_button.pack(side=tk.LEFT, padx=(0, 6))
        stop.pack(side=tk.LEFT)
        code = ttk.Frame(card, style="Card.TFrame")
        code.grid(row=4, columnspan=2, sticky=tk.EW, pady=(7, 0))
        ttk.Label(code, text="CodeValue (0 to 100)", style="Card.TLabel").pack(side=tk.LEFT)
        value = ttk.Spinbox(code, textvariable=self.value, from_=0, to=100, width=8)
        value.pack(side=tk.LEFT, padx=(8, 6))
        tip(value, "CodeValue", "The live control value sent to this player's sound emitter.")
        send_value = ttk.Button(code, text="Send CodeValue", command=lambda: self.send("value"), state=tk.DISABLED)
        send_value.pack(side=tk.LEFT)
        self.transport = (self.play_button, stop, send_value)

    def build_connection(self, parent):
        card = ttk.Frame(parent, style="Card.TFrame", padding=(12, 10))
        card.pack(fill=tk.X)
        card.columnconfigure(1, weight=1)
        ttk.Label(card, text="Local SDK connection", style="Card.TLabel", font=("Segoe UI Semibold", 11)).grid(
            row=0, columnspan=2, sticky=tk.W, pady=(0, 5)
        )
        self.connection_entries = []
        fields = (
            ("Local hostport", self.port, "The hostport value in your local SDK console.", ""),
            ("RCON password", self.password, "The password configured on the local SDK server.", "*"),
            ("Net key", self.key, "Copy the key printed by net_getkey in the local SDK console.", "*"),
        )
        for row, (label, variable, help_text, mask) in enumerate(fields, 1):
            ttk.Label(card, text=label, style="Card.TLabel").grid(row=row, column=0, sticky=tk.W, padx=(0, 12))
            entry = ttk.Entry(card, textvariable=variable, show=mask)
            entry.grid(row=row, column=1, sticky=tk.EW, pady=3)
            self.connection_entries.append(entry)
            tip(entry, label, help_text)
        actions = ttk.Frame(card, style="Card.TFrame")
        actions.grid(row=4, columnspan=2, sticky=tk.EW, pady=(7, 0))
        setup = ttk.Button(actions, text="Copy Local Setup", command=self.copy_setup)
        setup.pack(side=tk.LEFT)
        tip(setup, "Copy Local Setup", "Enter an RCON password, then paste setup into the local Apex SDK console.")
        self.connection_entries.append(setup)
        self.connect_button = ttk.Button(
            actions, text="Connect", command=self.toggle_connection, style="Export.TButton"
        )
        self.connect_button.pack(side=tk.RIGHT)

    def refresh_events(self):
        self.event_box.configure(values=tuple(sorted(self.app.events, key=str.casefold)))
        active = self.app.active_event or ""
        if not self.event.get() or self.event.get() == self.previous_active_event:
            self.event.set(active)
        self.previous_active_event = active

    def toggle_console_commands(self):
        if self.manual_open.get():
            self.fallback.pack(fill=tk.X, before=self.feedback)
        else:
            self.fallback.pack_forget()

    def copy(self, text):
        self.window.clipboard_clear()
        self.window.clipboard_append(text)

    def copy_setup(self):
        try:
            password = validate_password(self.password.get())
            self.copy(f"sv_rcon_useloopbacksocket 1\nsv_rcon_password {password}\nnet_getkey")
            self.status.set("Local setup copied. Run it in the SDK console before connecting.")
        except ValueError as error:
            self.status.set(str(error))

    def copy_command(self, action):
        try:
            if action == "value":
                command = server_command(action, None, int(self.player.get()), float(self.value.get()))
            else:
                operation = "EmitSoundOnEntity" if action == "play" else "StopSoundOnEntity"
                event = checked_event_name(self.event.get())
                command = f'script_client {operation}( GetLocalClientPlayer(), "{event}" )'
            self.copy(command)
            self.status.set("Console command copied.")
        except ValueError as error:
            self.status.set(str(error))

    def toggle_connection(self):
        if self.connection:
            self.disconnect("Disconnected")
            return
        try:
            ship = Path(self.app.ship.get()).resolve()
            self.connection = LocalNetConsole(
                ship.parent.parent, int(self.port.get()), self.password.get(), self.key.get().strip()
            )
            self.password.set("")
            self.key.set("")
            self.deadline = time.monotonic() + 8
            for entry in self.connection_entries:
                entry.state(["disabled"])
            self.connect_button.configure(text="Cancel", style="TButton")
            self.connection_status.set("Connecting")
            self.status.set("Connecting to the local Apex SDK…")
            self.poll = self.window.after(50, self.read_connection)
        except (OSError, ValueError) as error:
            self.status.set(str(error))

    def read_connection(self):
        self.poll = None
        try:
            while True:
                state = self.connection.notifications.get_nowait()
                if state == "connected":
                    self.connection.authenticate()
                elif state == "authorized":
                    self.connection.authorized = self.session_ready = True
                    for button in self.transport:
                        button.state(["!disabled"])
                    self.play_button.configure(style="Export.TButton")
                    self.connect_button.configure(text="Disconnect")
                    self.connection_status.set("Connected")
                    self.status.set("Connected to the local Apex SDK.")
                else:
                    self.disconnect(
                        "Apex rejected the RCON password."
                        if state == "rejected"
                        else "The SDK closed the connection. Check the port and net key."
                    )
                    return
        except Empty:
            pass
        except OSError:
            self.disconnect("The SDK closed the connection.")
            return
        if not self.session_ready and time.monotonic() >= self.deadline:
            self.disconnect("The SDK did not authenticate. Check hostport, RCON settings, and net_getkey.")
        else:
            self.poll = self.window.after(100, self.read_connection)

    def send(self, action):
        try:
            self.connection.command(
                action, self.event.get(), int(self.player.get()), float(self.value.get()) if action == "value" else 0
            )
            self.status.set("Command sent to Apex. Check the game console for event errors.")
        except ValueError as error:
            self.status.set(str(error))
        except OSError:
            self.disconnect("The SDK closed the connection.")

    def disconnect(self, message):
        if self.poll is not None:
            self.window.after_cancel(self.poll)
            self.poll = None
        if self.connection:
            self.connection.close()
            self.connection = None
        self.session_ready = False
        for entry in self.connection_entries:
            entry.state(["!disabled"])
        self.connect_button.configure(text="Connect", style="Export.TButton")
        for button in self.transport:
            button.state(["disabled"])
        self.play_button.configure(style="TButton")
        self.connection_status.set("Disconnected")
        self.status.set(message)

    def close(self):
        self.disconnect("Disconnected")
        self.app.apex_live = None
        self.window.destroy()


def show_apex_live(app):
    dialog = getattr(app, "apex_live", None)
    if dialog and dialog.window.winfo_exists():
        dialog.refresh_events()
    else:
        dialog = app.apex_live = ApexLiveWindow(app)
    app.show_tool(dialog.window)
    return dialog
