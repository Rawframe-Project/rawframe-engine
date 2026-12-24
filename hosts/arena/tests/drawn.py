#!/usr/bin/env python3
"""Runs the arena (or the bake) on a configuration that draws offscreen and
prints what it logged. A machine with no adapter the configuration allows
skips, unless RAWFRAME_REQUIRE_GPU is set, as the check sets it where
lavapipe is: then no device is a failure.

Given a text, the run is asked to stop once a line it logged holds it, and
stops as it would at its end, its summaries logged: a test that waits for
one record ends when the record is there, not when the configuration's
iterations are. Given seconds too, it is not asked sooner. So a run whose
configuration says `render.tell_frames` ends once those frames are made: a
game drawn fast still plays that long, and one drawn slowly goes on until
there is something to check. A run that will draw nothing more, for want of
a device or after a frame that failed, is asked at once.

RAWFRAME_TEST_ADAPTER, a part of a graphics card's name, whatever its case,
has it drawn on that card, as the modules' tests (rawframe/test/device.h),
unless the configuration asks for the software rasterizer. The card it got is
printed first. A run that opens one of another name is asked to stop at once,
since someone may be timing on it, and fails; then nothing of its log is told:
ctest looks for its lines alone and not for the exit status.

It is Python and not a shell script, whose kill cannot send the Ctrl+Break
that asks a program of Windows to stop.

usage: drawn.py <rawframe-arena or rawframe-bake> <configuration> [<text> [<seconds>]]
"""
import os
import re
import signal
import subprocess
import sys
import tempfile
import time

WINDOWS = os.name == "nt"
SOFTWARE = re.compile(r"^render\.device\s*=\s*software", re.MULTILINE)
CARD = re.compile(rb'"code":"device_ready".*?"adapter":"([^"]*)"')
FRAMES_MADE = '"code":"frames_made"'
ENDED = (b'"device_unavailable"', b'"code":"frame_failed"', b'"code":"scene_drawing_failed"',
         b'"code":"drawing_failed"')


def wanted(card, got):
    """Whether the card a run got is the one asked for, or any was as good."""
    return card.lower().encode("utf-8") in got.group(1).lower()


def drawn(program, configuration, text=None, seconds=0.0):
    """The run's exit status and its log; none for a run skipped."""
    card = os.environ.get("RAWFRAME_TEST_ADAPTER", "")
    with tempfile.TemporaryDirectory() as directory:
        with open(configuration, encoding="utf-8") as given:
            asked = given.read()
        if SOFTWARE.search(asked):
            card = ""
        if card:
            configuration = os.path.join(directory, "drawn.conf")
            with open(configuration, "w", encoding="utf-8") as made:
                made.write(f"{asked}\nrender.adapter = {card}\n")
        path = os.path.join(directory, "log")
        with open(path, "wb") as written:
            began = time.monotonic()
            run = subprocess.Popen([program, "--config", configuration], stdout=written, stderr=subprocess.STDOUT,
                                   creationflags=subprocess.CREATE_NEW_PROCESS_GROUP if WINDOWS else 0)
            with open(path, "rb") as log:
                # What was read of a line not yet whole is kept for its end.
                held = b""
                found = False
                got = None
                while (text is not None or (card and got is None)) and run.poll() is None:
                    held += log.read()
                    got = got or CARD.search(held)
                    found = found or (text is not None and text.encode() in held)
                    if (found and time.monotonic() - began >= seconds) or (got and not wanted(card, got)) or (
                            text is not None and any(each in held for each in ENDED)):
                        run.send_signal(signal.CTRL_BREAK_EVENT if WINDOWS else signal.SIGINT)
                        break
                    held = held[held.rfind(b"\n") + 1:]
                    time.sleep(0.1)
            status = run.wait()
        with open(path, encoding="utf-8", errors="replace") as log:
            told = log.read()
    if '"device_unavailable"' in told and not os.environ.get("RAWFRAME_REQUIRE_GPU"):
        return 0, None
    got = CARD.search(told.encode("utf-8"))
    name = got.group(1).decode("utf-8") if got else "none"
    if got and not wanted(card, got):
        return status or 1, f'RAWFRAME_TEST_ADAPTER asks for "{card}", and the card is {name}\n'
    return status, f"card: {name}\n{told}"


def main():
    program, configuration = sys.argv[1:3]
    text = sys.argv[3] if len(sys.argv) > 3 else None
    status, told = drawn(program, configuration, text, float(sys.argv[4]) if len(sys.argv) > 4 else 0.0)
    if told is None:
        print("skip: no device")
        return 0
    sys.stdout.buffer.write(told.encode("utf-8"))
    return status


if __name__ == "__main__":
    sys.exit(main())
