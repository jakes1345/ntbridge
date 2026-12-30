"""Zero-dependency Linux joystick/gamepad input reader (/dev/input/js*).

Reads standard Linux 8-byte `struct js_event` packets (`<IhBB`) so Xbox,
PlayStation, Steam Deck, and 8BitDo controllers navigate `ntswitch gui`
out of the box without pygame or SDL dependencies.
"""

from __future__ import annotations

import os
import queue
import select
import struct
import threading
import time
from pathlib import Path

JS_EVENT_FORMAT = "<IhBB"
JS_EVENT_SIZE = struct.calcsize(JS_EVENT_FORMAT)
JS_EVENT_BUTTON = 0x01
JS_EVENT_AXIS = 0x02
JS_EVENT_INIT = 0x80

AXIS_THRESHOLD = 16000

BUTTON_ACTIONS: dict[int, str] = {
    0: "confirm",      # A / Cross
    1: "back",         # B / Circle
    2: "dry_run",      # X / Square
    3: "sync",         # Y / Triangle
    4: "prev_filter",  # LB / L1
    5: "next_filter",  # RB / R1
    7: "setup",        # Start / Options
}


def parse_js_event(raw: bytes) -> tuple[int, int, int, int]:
    """Unpack a single 8-byte Linux js_event into (time_ms, value, ev_type, number)."""
    if len(raw) != JS_EVENT_SIZE:
        raise ValueError(f"Expected {JS_EVENT_SIZE} bytes, got {len(raw)}")
    return struct.unpack(JS_EVENT_FORMAT, raw)


def decode_js_event(
    value: int,
    ev_type: int,
    number: int,
    axis_state: dict[int, int],
) -> str | None:
    """Translate a Linux js_event into a high-level UI action name (or None)."""
    if ev_type & JS_EVENT_INIT:
        return None

    kind = ev_type & ~JS_EVENT_INIT
    if kind == JS_EVENT_BUTTON:
        if value == 1:
            return BUTTON_ACTIONS.get(number)
        return None

    if kind == JS_EVENT_AXIS:
        direction = -1 if value < -AXIS_THRESHOLD else (1 if value > AXIS_THRESHOLD else 0)
        prev = axis_state.get(number, 0)
        axis_state[number] = direction
        if direction == 0 or direction == prev:
            return None
        if number in (1, 7):  # Left Stick Y / D-Pad Y
            return "up" if direction < 0 else "down"
        if number in (0, 6):  # Left Stick X / D-Pad X
            return "prev_filter" if direction < 0 else "next_filter"

    return None


def find_joystick_device() -> Path | None:
    for idx in range(4):
        p = Path(f"/dev/input/js{idx}")
        if p.exists() and os.access(p, os.R_OK):
            return p
    return None


class GamepadPoller:
    """Background daemon thread polling /dev/input/js* with hot-plug support."""

    def __init__(self, device_finder=find_joystick_device) -> None:
        self._device_finder = device_finder
        self._queue: queue.Queue[str] = queue.Queue()
        self._stop = threading.Event()
        self._connected = False
        self._device_name = ""
        self._thread: threading.Thread | None = None

    @property
    def connected(self) -> bool:
        return self._connected

    @property
    def device_name(self) -> str:
        return self._device_name

    def start(self) -> None:
        if self._thread is not None:
            return
        self._thread = threading.Thread(target=self._run, name="ntbridge-gamepad", daemon=True)
        self._thread.start()

    def stop(self) -> None:
        self._stop.set()
        if self._thread is not None:
            self._thread.join(timeout=0.5)
            self._thread = None

    def drain_actions(self) -> list[str]:
        out: list[str] = []
        while True:
            try:
                out.append(self._queue.get_nowait())
            except queue.Empty:
                return out

    def _run(self) -> None:
        while not self._stop.is_set():
            dev = self._device_finder()
            if dev is None:
                self._connected = False
                self._device_name = ""
                self._stop.wait(1.5)
                continue

            fd = -1
            try:
                fd = os.open(str(dev), os.O_RDONLY | os.O_NONBLOCK)
                self._connected = True
                self._device_name = dev.name
                axis_state: dict[int, int] = {}

                while not self._stop.is_set():
                    ready, _, _ = select.select([fd], [], [], 0.2)
                    if not ready:
                        continue
                    data = os.read(fd, JS_EVENT_SIZE)
                    if len(data) != JS_EVENT_SIZE:
                        break
                    _, val, etype, num = parse_js_event(data)
                    action = decode_js_event(val, etype, num, axis_state)
                    if action:
                        self._queue.put(action)
            except OSError:
                self._connected = False
                self._device_name = ""
                self._stop.wait(1.5)
            finally:
                if fd >= 0:
                    try:
                        os.close(fd)
                    except OSError:
                        pass
                self._connected = False
                self._device_name = ""
