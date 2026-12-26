#!/usr/bin/env python3
"""That build_paths.py finds a builder's folder however a program holds it."""
import pathlib
import unittest

import build_paths


class ToldTest(unittest.TestCase):
    def test_a_name_beyond_ascii_is_found_in_both_encodings(self):
        wanted = build_paths.names([pathlib.PureWindowsPath("C:/Users/\u00c9mile \u015eahin/game")])
        path = "..\\..\\Users\\\u00c9mile \u015eahin\\game\\a.c"
        for encoding in ("utf-8", "utf-16-le"):
            with self.subTest(encoding):
                held = b"\x01\x02" + path.encode(encoding) + b"\0\0"
                self.assertIsNotNone(build_paths.told(held, wanted))
                other = held.replace("mile".encode(encoding), "mila".encode(encoding))
                self.assertIsNone(build_paths.told(other, wanted[1:]))


if __name__ == "__main__":
    unittest.main()
