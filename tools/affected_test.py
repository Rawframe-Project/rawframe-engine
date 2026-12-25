#!/usr/bin/env python3
"""Tests of affected.py --meets: two changes that can only break each other
together are named whichever of the two changed what the other uses, and two
that cannot are let through."""

import unittest

import affected

DEPENDS = {"base": set(), "physics": {"base"}, "world": {"physics"}, "audio": {"base"}, "arena": {"world", "audio"}}


class Meets(unittest.TestCase):
    def test_a_changed_module_meets_a_change_in_what_uses_it(self):
        self.assertEqual(affected.meets({"physics"}, {"world"}, DEPENDS), {"world"})
        self.assertEqual(affected.meets({"world"}, {"physics"}, DEPENDS), {"world"})
        self.assertEqual(affected.meets({"physics"}, {"scenarios"}, DEPENDS), {"scenarios"})
        self.assertEqual(affected.meets({"audio"}, {"physics"}, DEPENDS), set())
        self.assertEqual(affected.meets({"audio"}, {"everything"}, DEPENDS), {"everything"})
        self.assertEqual(affected.meets(set(), {"everything"}, DEPENDS), set())


if __name__ == "__main__":
    unittest.main()
