#!/usr/bin/env python3
"""What the pictures of a timeline waited for (`timeline.file`, docs/operations/debugging.md).

    tools/timeline.py <timeline.json> [--each "<span>"] [--slowest <count>]

A picture ends where a span called `--each` ends ("handing over" unless said otherwise), and lasts since the one before.
From its end the reader goes back through time on the thread it is on. At a wait it goes over to the thread that ended it,
at the beginning of a piece of work to the thread that asked for it. So every moment of a picture is told once, by the one
span it could not do without: making another faster does not make the picture come sooner.
"""

import argparse
import bisect
import collections
import json
import math
import sys

NOTHING = "nothing recorded"
UNTIL_BEGUN = "until it was begun"
ROWS = 20


class Thread:
    """One thread's time, cut into the innermost spans: each moment is of one piece or of none."""

    def __init__(self, name):
        self.name = name
        self.spans = []
        self.pieces = []  # (from, to, span)
        self.starts = []

    def cut(self):
        # The file has them in the order they ended. Of two with the same beginning and end the later is the outer one.
        self.spans.reverse()
        self.spans.sort(key=lambda span: (span["ts"], -span["dur"]))
        open_spans = []
        at = 0.0

        def close(until):
            nonlocal at
            while open_spans and open_spans[-1]["ts"] + open_spans[-1]["dur"] <= until:
                ended = open_spans.pop()
                self.put(at, ended["ts"] + ended["dur"], ended)
                at = max(at, ended["ts"] + ended["dur"])

        for span in self.spans:
            close(span["ts"])
            if open_spans:
                self.put(at, span["ts"], open_spans[-1])
            open_spans.append(span)
            at = span["ts"]
        close(float("inf"))
        self.starts = [piece[0] for piece in self.pieces]

    def put(self, begin, end, span):
        if end > begin:
            self.pieces.append((begin, end, span))

    def before(self, moment):
        """The piece that ends at `moment` or holds it, or the last one before it."""
        at = bisect.bisect_left(self.starts, moment) - 1
        return self.pieces[at] if at >= 0 else None


def checked(events):
    """The events of `events` that are read here, each with all that is asked of it; ValueError in words otherwise."""

    def need(holds, what):
        if not holds:
            raise ValueError(what)

    def number(value):
        return isinstance(value, (int, float)) and not isinstance(value, bool) and math.isfinite(value)

    need(isinstance(events, list), "not a list of events, as `timeline.file` is")
    named = set()
    kept = []
    for at, event in enumerate(events):
        where = f"event {at}"
        need(isinstance(event, dict) and isinstance(event.get("ph"), str), f"{where} says no kind")
        kind = event["ph"]
        names = kind == "M" and event.get("name") == "thread_name"
        asks = kind == "s" and event.get("cat") == "ask"
        if kind != "X" and not names and not asks:
            continue
        says = event.get("args")
        need(isinstance(event.get("tid"), int), f"{where} is on no thread")
        need(names or number(event.get("ts")), f"{where} has no time")
        need(asks or isinstance(says, dict), f"{where} says nothing of itself")
        if names:
            need(isinstance(says.get("name"), str), f"{where} names no thread")
            named.add(event["tid"])
        elif asks:
            need(isinstance(event.get("id"), int), f"{where} asks for nothing")
        else:
            need(isinstance(event.get("name"), str) and isinstance(event.get("cat"), str), f"{where} has no name or kind")
            need(isinstance(says.get("work"), int), f"{where} says not whose work it is")
            need(number(event.get("dur")) and event["dur"] >= 0, f"{where} has no end")
        kept.append(event)
    for event in kept:
        need(event["tid"] in named, f"thread {event['tid']} has no name")
    return kept


class Timeline:
    # A ring holds 65,535. The writer leaves out an asking whose work is not in the file, so a full one has some fewer
    # there: a thread with so many may have lost earlier ones.
    FULL = 59_000

    def __init__(self, events):
        self.threads = {}
        self.done = {}  # the span of each piece of work, with its thread
        self.asked = {}  # when each was asked for, and by which thread
        self.kept = collections.Counter()  # by thread, how much of its ring is in the file
        # And the earliest end in it: a ring keeps what ended last, so what began before that may lack what was in it.
        self.reach = {}
        events = checked(events)
        for event in events:
            if event["ph"] == "M" and event["name"] == "thread_name":
                self.threads[event["tid"]] = Thread(event["args"]["name"])
        for event in events:
            if event["ph"] == "X":
                self.threads[event["tid"]].spans.append(event)
                self.keep(event["tid"], event["ts"] + event["dur"])
                if event["cat"] == "work" and event["args"]["work"]:
                    self.done[event["args"]["work"]] = event
            elif event["ph"] == "s" and event["cat"] == "ask":
                self.asked[event["id"]] = event
                self.keep(event["tid"], event["ts"])
        for thread in self.threads.values():
            thread.cut()

    def keep(self, tid, ended):
        self.kept[tid] += 1
        self.reach[tid] = min(self.reach.get(tid, ended), ended)

    def pictures(self, name):
        """(begin, end, thread) of each picture: from one end of a span so called to the next. Those from before every
        full ring reaches back are left out: who asked for their work is not in the file."""
        since = max((self.reach[tid] for tid, kept in self.kept.items() if kept >= self.FULL), default=0)
        ends = sorted(
            (span["ts"] + span["dur"], tid)
            for tid, thread in self.threads.items()
            for span in thread.spans
            if span["name"] == name
        )
        return [(before[0], after[0], after[1]) for before, after in zip(ends, ends[1:]) if before[0] >= since]

    def chain(self, begin, end, tid):
        """What each moment from `end` back to `begin` went to: {(thread, what): microseconds}."""
        told = collections.Counter()
        at = end
        gone_over = set()  # the waits gone over at this moment: two for each other's work would go to and fro for good
        still = end
        while at > begin:
            if at != still:
                still = at
                gone_over.clear()
            thread = self.threads[tid]
            piece = thread.before(at)
            if piece is None or piece[1] < at:
                # It stood, and nobody said why: since its last piece ended.
                since = max(begin, piece[1] if piece else begin)
                told[thread.name, NOTHING] += at - since
                at = since
                continue
            since, _, span = piece
            work = span["args"]["work"]
            if span["cat"] == "wait" and work in self.done:
                ended = self.done[work]
                over = min(at, ended["ts"] + ended["dur"])
                if over > since and id(span) not in gone_over:
                    gone_over.add(id(span))
                    # The wait itself is only what is left after the work was over.
                    told[thread.name, span["name"]] += at - max(over, begin)
                    at, tid = max(over, begin), ended["tid"]
                    continue
            since = max(since, begin)
            told[thread.name, span["name"]] += at - since
            at = since
            if span["cat"] == "work" and work in self.asked and at <= span["ts"]:
                asked = self.asked[work]
                over = max(begin, min(at, asked["ts"]))
                told[thread.name, UNTIL_BEGUN] += at - over
                at, tid = over, asked["tid"]
        return told


def report(title, pictures, out):
    whole = sum(end - begin for begin, end, _ in pictures)
    told = sum((chain for _, _, chain in pictures), collections.Counter())
    if abs(whole - sum(told.values())) > 0.001 * len(pictures) + 1e-9 * whole:
        raise ValueError(f"{whole} microseconds of pictures, and {sum(told.values())} told")
    print(f"{title}: {whole / len(pictures) / 1000:.2f} ms each", file=out)
    rows = [(took, f"{thread}: {what}") for (thread, what), took in told.most_common() if took > 0]
    if len(rows) > ROWS:
        rows[ROWS:] = [(sum(took for took, _ in rows[ROWS:]), f"{len(rows) - ROWS} more")]
    for took, what in rows:
        print(f"  {took / len(pictures) / 1000:8.3f} ms  {100 * took / whole:5.1f} %  {what}", file=out)


def tell(given, out):
    with open(given.file, encoding="utf-8") as file:
        timeline = Timeline(json.load(file))
    pictures = [(begin, end, timeline.chain(begin, end, tid)) for begin, end, tid in timeline.pictures(given.each)]
    if not pictures:
        print(f"no two spans called '{given.each}' in {given.file}", file=sys.stderr)
        return 1
    report(f"{len(pictures)} pictures", pictures, out)
    for picture in sorted(pictures, key=lambda each: each[0] - each[1])[: given.slowest]:
        report(f"the one that ended at {picture[1] / 1000:.1f} ms", [picture], out)
    return 0


def main(arguments, out=sys.stdout):
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("file")
    parser.add_argument(
        "--each", default="handing over", metavar="<span>", help="the span whose end is a picture's end"
    )
    parser.add_argument(
        "--slowest", type=int, default=5, metavar="<count>", help="how many of the slowest are told one by one"
    )
    given = parser.parse_args(arguments)
    try:
        return tell(given, out)
    except (OSError, ValueError) as wrong:
        print(f"{given.file} cannot be read as a timeline: {wrong}", file=sys.stderr)
        return 1


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
