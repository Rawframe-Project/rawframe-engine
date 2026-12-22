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

It is Python and not a shell script, whose kill cannot send the Ctrl+Break
that asks a program of Windows to stop.

usage: drawn.py <rawframe-arena or rawframe-bake> <configuration> [<text> [<seconds>]]
"""
import os
import signal
import subprocess
import sys
import tempfile
import time

WINDOWS = os.name == "nt"
FRAMES_MADE = '"code":"frames_made"'
ENDED = (b'"device_unavailable"', b'"code":"frame_failed"', b'"code":"scene_drawing_failed"',
         b'"code":"drawing_failed"')


def drawn(program, configuration, text=None, seconds=0.0):
    """The run's exit status and its log; none for a run skipped."""
    with tempfile.TemporaryDirectory() as directory:
        path = os.path.join(directory, "log")
        with open(path, "wb") as written:
            began = time.monotonic()
            run = subprocess.Popen([program, "--config", configuration], stdout=written, stderr=subprocess.STDOUT,
                                   creationflags=subprocess.CREATE_NEW_PROCESS_GROUP if WINDOWS else 0)
            with open(path, "rb") as log:
                # What was read of a line not yet whole is kept for its end.
                held = b""
                found = False
                while text is not None and run.poll() is None:
                    held += log.read()
                    found = found or text.encode() in held
                    if (found and time.monotonic() - began >= seconds) or any(each in held for each in ENDED):
                        run.send_signal(signal.CTRL_BREAK_EVENT if WINDOWS else signal.SIGINT)
                        break
                    held = held[held.rfind(b"\n") + 1:]
                    time.sleep(0.1)
            status = run.wait()
        with open(path, encoding="utf-8", errors="replace") as log:
            told = log.read()
    if '"device_unavailable"' in told and not os.environ.get("RAWFRAME_REQUIRE_GPU"):
        return 0, None
    return status, told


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
