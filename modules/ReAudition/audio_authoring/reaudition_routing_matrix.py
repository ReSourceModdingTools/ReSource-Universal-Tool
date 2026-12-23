"""Read-only view of the effective routes in a ReAudition project."""

import tkinter as tk
from tkinter import ttk

from miles_v40_dsp_profiles import EFFECT_LABELS
from miles_v40_pack import EFFECT_BUSES, play_with_audio_defaults
from reaudition_tooltips import tip


def describe_gain(value):
    return f"{value:+g} dB" if type(value) in (float, int) else str(value)


def routing_rows(app):
    """Return display rows and destination columns for the current model."""
    buses = app.dsp["buses"]
    columns = {str(name) for name in buses}
    rows = []

    def add_cell(routes, destination, kind, text):
        if destination is None:
            return
        key = str(destination)
        columns.add(key)
        routes.setdefault(key, []).append((kind, text))

    context = app.audio_context()
    for event_name, event in sorted(app.events.items(), key=lambda item: item[0].casefold()):
        for index, action in enumerate(event["actions"], 1):
            if "layers" not in action:
                continue
            row = play_with_audio_defaults(context, action)
            routes = {}
            primary_flags = "3D" if "spatial" in row else "2D"
            primary_gain = describe_gain(row.get("route_gain_db", 0))
            if "route_gain_rtpc" in row:
                primary_gain += " + RTPC"
            add_cell(routes, row.get("bus", 23), "Main", f"Main: {primary_gain} ({primary_flags})")
            for send in row.get("sends", []):
                destination = send.get("bus", EFFECT_BUSES.get(send.get("effect")))
                gain = describe_gain(send.get("gain_db", 0))
                if "gain_rtpc" in send:
                    gain += " + RTPC"
                flags = "3D" if send.get("spatial", "spatial" in row) else "2D"
                add_cell(routes, destination, "Send", f"Send: {gain} ({flags})")
            suffix = " (excluded)" if not event.get("included", True) else ""
            rows.append((f"{event_name} / Play {index}{suffix}", routes))

    for name, bus in sorted(buses.items(), key=lambda item: item[0].casefold()):
        routes = {}
        paths = [bus.get("effects", []), *bus.get("parallel", [])]
        path_count = len(paths)
        details = f" ({path_count} paths)" if path_count > 1 else ""
        add_cell(routes, bus.get("parent", 2), "Parent", f"Parent: {describe_gain(bus.get('gain_db', 0))}{details}")
        for index, path in enumerate(paths, 1):
            for effect in path:
                destination = effect.get("sidechain_bus")
                if destination is None:
                    continue
                label = EFFECT_LABELS.get(effect.get("type"), "Effect")
                add_cell(routes, destination, "Detector", f"Detector from this bus: {label}, path {index}")
        rows.append((f"DSP: {name}", routes))

    def order(name):
        if name.isdecimal():
            return 0, int(name)
        return 1, name.casefold()

    return rows, sorted(columns, key=order)


def show_routing_matrix(app):
    """Open or refresh the project routing matrix."""
    rows, columns = routing_rows(app)
    window = getattr(app, "routing_matrix_window", None)
    fingerprint = repr((rows, columns))
    if window is not None and getattr(window, "routing_fingerprint", None) == fingerprint:
        app.show_tool(window)
        return window
    if window is None:
        window = app.routing_matrix_window = ttk.Frame(app.tool_content)
    else:
        for child in window.winfo_children():
            child.destroy()
    window.routing_fingerprint = fingerprint
    style = ttk.Style(window)
    background_row = style.lookup("Treeview", "background")
    text = style.lookup(".", "foreground")
    quiet = style.lookup("Meta.TLabel", "foreground")
    divider = style.lookup(".", "bordercolor")
    header_color = style.lookup("Treeview.Heading", "background")
    ink = {"Main": "#edc16f", "Send": "#a7c7cb", "Parent": "#ded4b6", "Detector": "#c5b5e3"}

    heading = ttk.Frame(window, padding=(12, 10))
    heading.pack(fill=tk.X)
    ttk.Label(heading, text="Routing Matrix", style="Page.TLabel").pack(anchor="w")
    ttk.Label(
        heading,
        text="Event and bus outputs read across. Detector cells name an incoming sidechain.",
        style="Meta.TLabel",
        wraplength=560,
    ).pack(anchor="w", pady=(3, 0))
    if not rows:
        ttk.Label(
            window, text="Create a Play action or a DSP bus to see project routes.", style="Quiet.TLabel", padding=12
        ).pack(anchor="w")
        app.show_tool(window)
        return window

    grid = ttk.Frame(window, padding=(12, 0, 12, 12))
    grid.pack(fill=tk.BOTH, expand=True)
    grid.rowconfigure(1, weight=1)
    grid.columnconfigure(1, weight=1)

    left_width, cell_width, row_height, header_height = 260, 182, 38, 42
    content_width, content_height = cell_width * len(columns), row_height * len(rows)
    canvas_options = {"highlightthickness": 0, "borderwidth": 0}
    corner = tk.Canvas(grid, background=header_color, height=header_height, width=left_width, **canvas_options)
    header = tk.Canvas(grid, background=header_color, height=header_height, **canvas_options)
    labels = tk.Canvas(grid, background=background_row, width=left_width, **canvas_options)
    cells = tk.Canvas(grid, background=background_row, **canvas_options)
    corner.grid(row=0, column=0, sticky="nsew")
    header.grid(row=0, column=1, sticky="nsew")
    labels.grid(row=1, column=0, sticky="nsew")
    cells.grid(row=1, column=1, sticky="nsew")
    cells.configure(scrollregion=(0, 0, content_width, content_height), yscrollincrement=row_height)
    labels.configure(scrollregion=(0, 0, left_width, content_height), yscrollincrement=row_height)
    header.configure(scrollregion=(0, 0, content_width, header_height))

    def scroll_x(*args):
        cells.xview(*args)
        header.xview_moveto(cells.xview()[0])

    def scroll_y(*args):
        cells.yview(*args)
        labels.yview_moveto(cells.yview()[0])

    xbar = ttk.Scrollbar(grid, orient=tk.HORIZONTAL, command=scroll_x)
    ybar = ttk.Scrollbar(grid, orient=tk.VERTICAL, command=scroll_y)
    xbar.grid(row=2, column=1, sticky="ew")
    ybar.grid(row=1, column=2, sticky="ns")
    cells.configure(xscrollcommand=xbar.set, yscrollcommand=ybar.set)
    for canvas in (cells, labels):
        canvas.bind("<MouseWheel>", lambda event: scroll_y("scroll", -int(event.delta / 120), "units"))
        canvas.bind("<Shift-MouseWheel>", lambda event: scroll_x("scroll", -int(event.delta / 120), "units"))

    def short_label(value, limit):
        return value if len(value) <= limit else value[: limit - 3] + "..."

    corner.create_text(
        11, header_height / 2, anchor="w", text="Event / DSP Bus", fill=text, font=("Segoe UI Semibold", 10)
    )
    x_index = {name: index for index, name in enumerate(columns)}
    for index, name in enumerate(columns):
        x = index * cell_width
        header.create_text(
            x + 10,
            header_height / 2,
            anchor="w",
            text=short_label(f"Bus {name}" if name.isdecimal() else name, 23),
            fill=text,
            font=("Segoe UI Semibold", 10),
        )
        header.create_line(x, 0, x, header_height, fill=divider)
        cells.create_line(x, 0, x, content_height, fill=divider)
    cells.create_line(content_width - 1, 0, content_width - 1, content_height, fill=divider)

    for row_index, (name, routes) in enumerate(rows):
        y = row_index * row_height
        labels.create_text(
            11, y + row_height / 2, anchor="w", text=short_label(name, 37), fill=text, font=("Segoe UI", 9)
        )
        labels.create_line(0, y + row_height - 1, left_width, y + row_height - 1, fill=divider)
        cells.create_line(0, y + row_height - 1, content_width, y + row_height - 1, fill=divider)
        for dest, values in routes.items():
            x = x_index[dest] * cell_width
            kind, label = values[0]
            if len(values) > 1:
                label = f"{label} +{len(values)-1}"
            cells.create_rectangle(x + 5, y + 6, x + cell_width - 5, y + row_height - 7, fill=header_color, outline="")
            cells.create_text(
                x + 11,
                y + row_height / 2,
                anchor="w",
                text=short_label(label, 27),
                fill=ink[kind],
                font=("Segoe UI", 9),
            )

    def under_pointer(canvas, axis, step):
        x, y = canvas.winfo_pointerxy()
        offset = canvas.canvasx(x - canvas.winfo_rootx()) if axis == "x" else canvas.canvasy(y - canvas.winfo_rooty())
        return int(offset // step)

    def row_tip():
        index = under_pointer(labels, "y", row_height)
        return rows[index][0] if 0 <= index < len(rows) else ""

    def column_tip():
        index = under_pointer(header, "x", cell_width)
        return f"Bus {columns[index]}" if 0 <= index < len(columns) else ""

    def route_tip():
        row = under_pointer(cells, "y", row_height)
        col = under_pointer(cells, "x", cell_width)
        if 0 <= row < len(rows) and 0 <= col < len(columns):
            name, routes = rows[row]
            column = columns[col]
            paths = [label for _, label in routes.get(column, [])]
            return "\n".join((f"{name} / Bus {column}", *paths)) if paths else ""
        return ""

    tip(labels, "Route source", row_tip)
    tip(header, "Bus", column_tip)
    tip(cells, "Route", route_tip)
    ttk.Label(
        window,
        text="Main output     Auxiliary send     Parent bus     Sidechain detector",
        style="Meta.TLabel",
        foreground=quiet,
        padding=(12, 0, 12, 8),
    ).pack(anchor="w")
    app.show_tool(window)
    return window
