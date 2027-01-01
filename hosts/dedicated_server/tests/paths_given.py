#!/usr/bin/env python3
"""Gives every setting of the server that names a file or a directory what an
operator may give it by mistake: a directory, a file, nothing, what is not
there, what the server has no right to read, and what is larger than any memory
or has no end. The server then runs without it
or ends as it does for any refusal, and says which path or setting it was.

usage: paths_given.py <rawframe-server> <scratch directory>
"""
import json
import os
import pathlib
import shutil
import subprocess
import sys

ROOT = pathlib.Path(__file__).resolve().parents[3]
GAME = f"kest.game = {(ROOT / 'games/runners/runners.game').as_posix()}"
QUIC = f"{GAME}\nreplication.endpoint = 127.0.0.1:0"
# What else the configuration says, for the setting to be read.
SETTINGS = {
    "kest.game": "",
    "content.root": "",
    "content.library": "",
    "content.composition": "content.library = {folder}",
    "checkpoint.restore": GAME,
    "checkpoint.capture_prefix": f"{GAME}\ncheckpoint.capture_ticks = 1",
    "save.directory": f"{GAME}\nsave.namespace = {'0' * 31}1",
    "timeline.file": GAME,
    "tooling.token_file": f"{GAME}\ntooling.endpoint = 127.0.0.1:0",
    "network.quic.certificate_file": f"{QUIC}\nnetwork.quic.private_key_file = {{file}}",
    "network.quic.private_key_file": f"{QUIC}\nnetwork.quic.certificate_file = {{file}}",
    "network.quic.fingerprint_file": f"{QUIC}\nnetwork.quic.self_signed = true",
}
# The files it reads. Only these are given a device: what the server writes it
# moves over the path, which would put a plain file in the device's place where
# this runs as root.
READ = ("kest.game", "content.composition", "checkpoint.restore", "tooling.token_file",
        "network.quic.certificate_file", "network.quic.private_key_file")
# The codes of sysexits.h that a server ends with when it refuses to start.
REFUSED = (64, 65, 69, 73, 74, 77, 78)


def without_rights(path):
    path.write_text("x\n", encoding="utf-8")
    if os.name == "nt":
        subprocess.run(["icacls", str(path), "/inheritance:r"], check=True, capture_output=True)
    else:
        path.chmod(0)


def main():
    server, scratch = sys.argv[1], pathlib.Path(sys.argv[2]).resolve()
    if scratch.exists():
        if os.name == "nt":
            subprocess.run(["icacls", str(scratch), "/reset", "/t", "/q"], check=False, capture_output=True)
        shutil.rmtree(scratch)
    wrong, tried = [], 0
    for setting, beside in SETTINGS.items():
        # Anew for each, since some are written to.
        here = scratch / setting
        (here / "folder").mkdir(parents=True)
        (here / "file").write_text("x\n", encoding="utf-8")
        without_rights(here / "locked")
        # Sparse where a system makes it so; else only past the bounds of text.
        with open(here / "large", "wb") as large:
            large.truncate(1 << 26 if os.name == "nt" else 1 << 42)
        beside = beside.replace("{folder}", (here / "folder").as_posix()).replace("{file}", (here / "file").as_posix())
        endless = ["/dev/zero"] if setting in READ and os.path.exists("/dev/zero") else []
        for name in ("folder", "file", "locked", "no/such", "large", "", *endless):
            value = name if name in endless else (here / name).as_posix() if name else ""
            configuration = here / "server.conf"
            configuration.write_text("host.maximum_iterations = 3\nhost.iteration_rate = 1000\n"
                                     f"{beside}\n{setting} = {value}\n", encoding="utf-8")
            run = subprocess.run([server, "--config", str(configuration)], capture_output=True, encoding="utf-8",
                                 errors="replace", timeout=60, check=False)
            tried += 1
            said = [json.loads(line) for line in (run.stdout + run.stderr).splitlines() if line.startswith("{")]
            why = next((each for each in said if each.get("code") in ("start_failed", "bad_configuration")), {})
            told = f"{why.get('message', '')} {json.dumps(why.get('fields', {}), ensure_ascii=False)}"
            if run.returncode not in (0, *REFUSED):
                wrong.append(f"{setting} = {name or 'nothing'}: ended with {run.returncode}: {run.stderr[-300:]}")
            elif run.returncode != 0 and name and setting not in told and value not in told:
                wrong.append(f"{setting} = {name}: refused without a word of it: {told}")
    print("\n".join(wrong))
    print(f"{tried} paths given, {len(wrong)} taken badly")
    return 1 if wrong else 0


if __name__ == "__main__":
    sys.exit(main())
