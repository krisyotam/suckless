#!/usr/bin/python3
"""Event driven X11 state and commands for the dwm top bar."""
import json
import os
from pathlib import Path
import select
import subprocess
import sys
import time

from Xlib import X, Xatom, display, error, protocol
from Xlib.ext import xinput
from Xlib.ext.ge import GenericEventCode


def output(command):
    try:
        return subprocess.check_output(command, text=True, stderr=subprocess.DEVNULL,
                                       timeout=1).strip()
    except (OSError, subprocess.SubprocessError):
        return ""


def system_status():
    volume = output(["wpctl", "get-volume", "@DEFAULT_AUDIO_SINK@"])
    try:
        level = round(float(volume.split()[1]) * 100)
    except (ValueError, IndexError):
        level = None
    interfaces = []
    for interface in Path("/sys/class/net").iterdir():
        try:
            if interface.name != "lo" and (interface / "operstate").read_text().strip() == "up":
                interfaces.append("Wi-Fi" if (interface / "wireless").exists() else "Ethernet")
        except OSError:
            pass
    batteries = []
    for battery in Path("/sys/class/power_supply").glob("*"):
        try:
            if (battery / "type").read_text().strip() == "Battery":
                batteries.append({"percent": int((battery / "capacity").read_text()),
                                  "charging": (battery / "status").read_text().strip() == "Charging"})
        except (OSError, ValueError):
            pass
    return {"volume": level, "muted": "MUTED" in volume,
            "network": interfaces[0] if interfaces else "Offline",
            "battery": batteries[0] if batteries else None}


def main():
    connection = display.Display()
    connection.set_error_handler(lambda *_: None)
    root = connection.screen().root
    state_atom = connection.intern_atom("_DWM_QUICKSHELL_STATE")
    command_atom = connection.intern_atom("_DWM_QUICKSHELL_COMMAND")
    title_atom = connection.intern_atom("_NET_WM_NAME")
    root.change_attributes(event_mask=X.PropertyChangeMask)
    root.xinput_select_events([(xinput.AllMasterDevices, xinput.RawButtonPressMask)])
    watched = set()
    stats = {}
    previous = None
    deadline = 0
    buffer = b""
    dismiss = 0

    def snapshot():
        monitors = []
        prop = root.get_full_property(state_atom, Xatom.CARDINAL)
        if prop is None or len(prop.value) < 3 or list(prop.value[:3]) != [1, 9, 12]:
            return {"ready": False, "monitors": [], "system": stats, "dismiss": dismiss}
        for offset in range(3, len(prop.value) - 11, 12):
            values = list(map(int, prop.value[offset:offset + 12]))
            num, x, y, width, height, tags, occupied, urgent, layout, visible, win, focused = values
            title, app = "Desktop", "dwm"
            if win:
                window = connection.create_resource_object("window", win)
                try:
                    if win not in watched:
                        window.change_attributes(event_mask=X.PropertyChangeMask)
                        watched.add(win)
                    name = window.get_full_property(title_atom, X.AnyPropertyType)
                    title = name.value.decode("utf-8", "replace") if name is not None else window.get_wm_name() or ""
                    classes = window.get_wm_class()
                    app = classes[-1] if classes else "Application"
                except (error.XError, AttributeError, UnicodeError):
                    pass
            monitors.append(dict(num=num, x=x, y=y, width=width, height=height,
                                 tags=tags, occupied=occupied, urgent=urgent,
                                 layout=layout, visible=bool(visible), focused=bool(focused),
                                 window=win, title=title, app=app))
        return {"ready": True, "monitors": monitors, "system": stats, "dismiss": dismiss}

    def command(line):
        try:
            message = json.loads(line)
            code = int(message["command"])
            monitor = int(message["monitor"])
            value = int(message.get("value", 0))
            if code not in range(1, 7) or monitor < 0 or not -(2**31) <= value < 2**31:
                return
            event = protocol.event.ClientMessage(window=root, client_type=command_atom,
                data=(32, [code, monitor, value & 0xffffffff, 0, 0]))
            root.send_event(event, event_mask=X.SubstructureRedirectMask | X.SubstructureNotifyMask)
            connection.flush()
        except (ValueError, KeyError, TypeError):
            pass

    while True:
        now = time.monotonic()
        if now >= deadline:
            stats = system_status()
            deadline = now + 3
        while connection.pending_events():
            event = connection.next_event()
            if event.type == GenericEventCode and event.evtype == xinput.RawButtonPress:
                child = root.query_pointer().child
                owner = None
                if child:
                    try:
                        owner = child.get_full_property(connection.intern_atom("_NET_WM_PID"), Xatom.CARDINAL)
                    except error.XError:
                        pass
                if owner is None or int(owner.value[0]) != os.getppid():
                    dismiss += 1
        current = snapshot()
        encoded = json.dumps(current, ensure_ascii=False, separators=(",", ":"))
        if encoded != previous:
            print(encoded, flush=True)
            previous = encoded
        readable, _, _ = select.select([connection.fileno(), sys.stdin.fileno()], [], [],
                                       max(0, deadline - time.monotonic()))
        if sys.stdin.fileno() in readable:
            chunk = os.read(sys.stdin.fileno(), 4096)
            if not chunk:
                return
            buffer += chunk
            while b"\n" in buffer:
                line, buffer = buffer.split(b"\n", 1)
                command(line)


if __name__ == "__main__":
    try:
        main()
    except (BrokenPipeError, KeyboardInterrupt):
        pass
