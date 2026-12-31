#!/usr/bin/env python3
"""Tests of timeline.py: every moment of a picture is told once, by what it could not do without. The file is one of two
threads whose second picture waits for work that the thread beside it does, asked for in the middle of the picture."""

import collections
import contextlib
import io
import json
import tempfile
import unittest
from pathlib import Path

import timeline


def span(tid, name, cat, begin, end, work=0):
    return {"ph": "X", "name": name, "cat": cat, "pid": 1, "tid": tid, "ts": begin, "dur": end - begin, "args": {"work": work}}


def events():
    named = [
        {"ph": "M", "name": "thread_name", "pid": 1, "tid": tid, "args": {"name": name}}
        for tid, name in ((1, "host"), (2, "worker"))
    ]
    return named + [
        span(1, "handing over", "span", 0, 1000),
        span(1, "iteration", "span", 1000, 11000),
        span(1, "simulate", "span", 1500, 4000),
        {"ph": "s", "name": "asks for", "cat": "ask", "id": 7, "pid": 1, "tid": 1, "ts": 3000},
        span(2, "cook", "work", 5000, 9000, work=7),
        span(1, "wait", "wait", 4000, 9500, work=7),
        span(1, "handing over", "span", 10000, 11000),
    ]


class TimelineTest(unittest.TestCase):
    def test_a_picture_is_told_by_what_it_waited_for(self):
        read = timeline.Timeline(events())
        self.assertEqual(read.pictures("handing over"), [(1000, 11000, 1)])
        self.assertEqual(
            read.chain(1000, 11000, 1),
            collections.Counter(
                {
                    ("host", "handing over"): 1000,
                    ("host", "iteration"): 500 + 500,  # after the wait, and before `simulate`
                    ("host", "wait"): 500,  # what is left of it once the work was over
                    ("worker", "cook"): 4000,
                    ("worker", timeline.UNTIL_BEGUN): 2000,  # asked for at 3000, begun at 5000
                    ("host", "simulate"): 1500,  # of its 2500 what came before it asked
                }
            ),
        )

    def test_what_nobody_recorded_is_told_as_that(self):
        read = timeline.Timeline([each for each in events() if each["name"] != "iteration"])
        told = read.chain(1000, 11000, 1)
        self.assertEqual(told["host", timeline.NOTHING], 1000)
        self.assertEqual(sum(told.values()), 10000)

    def test_pictures_older_than_a_full_ring_are_left_out(self):
        class Small(timeline.Timeline):
            FULL = 5

        # The host's five spans and one asking fill its ring, which begins with the first picture's end.
        early = [span(2, "handing over", "span", at, at + 10) for at in (-300, -200)]
        self.assertEqual(Small(events() + early).pictures("handing over"), [(1000, 11000, 1)])

    def test_a_ring_that_lost_a_few_askings_is_still_full(self):
        # As many as a full ring leaves in the file with some of its work under way. What ended before its first is lost.
        full = [span(2, "tick", "span", at, at + 1) for at in range(2000, 2000 + 65_000)]
        # What began before that and ended after it is there, and what was in it is not.
        full.append(span(2, "long", "span", 500, 2100))
        late = span(1, "handing over", "span", 80_000, 81_000)
        self.assertEqual(timeline.Timeline(events() + full + [late]).pictures("handing over"), [(11000, 81000, 1)])

    def test_waits_for_each_other_come_to_an_end(self):
        crossed = events()[:2] + [
            span(1, "waits for 1", "wait", 100, 200, work=1),
            span(1, "two", "work", 0, 200, work=2),
            span(2, "waits for 2", "wait", 100, 200, work=2),
            span(2, "one", "work", 0, 200, work=1),
        ]
        self.assertEqual(sum(timeline.Timeline(crossed).chain(0, 200, 1).values()), 200)

    def test_a_wait_as_long_as_what_holds_it_is_gone_over(self):
        # The inner one ended first and stands first in the file.
        same = events() + [
            span(1, "wait", "wait", 20000, 21000, work=9),
            span(1, "helps", "span", 20000, 21000),
            span(2, "nine", "work", 20000, 21000, work=9),
        ]
        self.assertEqual(+timeline.Timeline(same).chain(20000, 21000, 1), {("worker", "nine"): 1000})

    def test_a_file_of_another_kind_is_refused_in_words(self):
        whole = json.dumps(events())
        wrong = [whole[:-9], '{"traceEvents": []}', "[1]", json.dumps(events()[1:]), b"\xff"]
        for right, other in (('"dur": 1000', '"dur": NaN'), ('"ts": 5000', '"ts": "5000"'), ('"work"', '"w"')):
            wrong.append(whole.replace(right, other))
        with tempfile.TemporaryDirectory() as kept:
            path = Path(kept) / "timeline.json"
            for each in [None, *wrong]:
                if each is not None:
                    path.write_bytes(each if isinstance(each, bytes) else each.encode())
                said = io.StringIO()
                with contextlib.redirect_stderr(said):
                    self.assertEqual(timeline.main([str(path)], io.StringIO()), 1)
                self.assertIn("cannot be read as a timeline", said.getvalue())

    def test_the_report_adds_up(self):
        with tempfile.TemporaryDirectory() as kept:
            path = Path(kept) / "timeline.json"
            path.write_text(json.dumps(events()), encoding="utf-8")
            out = io.StringIO()
            self.assertEqual(timeline.main([str(path), "--slowest", "1"], out), 0)
        self.assertIn("1 pictures: 10.00 ms each", out.getvalue())
        self.assertIn("4.000 ms   40.0 %  worker: cook", out.getvalue())


if __name__ == "__main__":
    unittest.main()
