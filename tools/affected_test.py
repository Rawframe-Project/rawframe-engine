#!/usr/bin/env python3
"""Tests of affected.py --meets: two changes that can only break each other
together are named whichever of the two changed what the other uses, and two
that cannot are let through."""

import io
import os
import subprocess
import tempfile
import unittest
from contextlib import redirect_stdout
from pathlib import Path
from unittest import mock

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
        self.assertEqual(affected.meets({"physics"}, {"games"}, DEPENDS), {"games"})

    def test_a_module_left_by_a_move_and_a_new_dependency_count(self):
        # The request makes audio use physics; main moves a file out of physics.
        # A push hook names its repository to git by GIT_DIR, and all below would
        # be done to that one.
        own = {name: value for name, value in os.environ.items() if not name.startswith("GIT_")}
        with mock.patch.dict(os.environ, own, clear=True), tempfile.TemporaryDirectory() as root:
            root = Path(root)

            def commit(files, *removed):
                for name, text in files.items():
                    (root / name).parent.mkdir(parents=True, exist_ok=True)
                    (root / name).write_text(text)
                git("rm", "-q", *removed) if removed else None
                git("add", "-A")
                git("-c", "user.name=a", "-c", "user.email=a@b", "commit", "-q", "-m", "a")

            def git(*arguments):
                subprocess.run(["git", "-c", "core.hooksPath=", *arguments], cwd=root, check=True)

            body = "int force(int mass, int speed);\n" * 20
            graph = "base:\nphysics: base\nnetwork: base\naudio: base\n"
            git("init", "-q", "-b", "line")
            commit({"tools/modules.txt": graph, "modules/physics/a.h": body, "modules/audio/b.cpp": "\n",
                    "third_party/lib/a.h": "\n", "third_party/top.cmake": "set(TOP_USES lib)\n"})
            git("switch", "-q", "-c", "request")
            commit({"tools/modules.txt": graph.replace("audio: base", "audio: base physics"),
                    "modules/audio/b.cpp": "force(1, 2);\n",
                    "modules/audio/CMakeLists.txt": "target_link_libraries(rawframe_audio PRIVATE\n  top::top)\n"})
            git("switch", "-q", "line")
            commit({"modules/network/a.h": body}, "modules/physics/a.h")
            with mock.patch.object(affected, "ROOT", root), redirect_stdout(io.StringIO()) as said:
                affected.print_meets("request", "line")
            self.assertIn("audio", said.getvalue().split())
            # A library is in the modules that link it, by way of another too, and
            # though only the request links it, which is not what is checked out.
            git("switch", "-q", "-c", "moved", "request~1")
            commit({"third_party/lib/a.h": body})
            with mock.patch.object(affected, "ROOT", root), redirect_stdout(io.StringIO()) as said:
                affected.print_meets("request", "moved")
            self.assertEqual(said.getvalue(), "audio\n")
            # What the graph cannot place is named by its file.
            commit({"tools/some_test.py": "\n", "third_party/unlinked/a.h": body})
            with mock.patch.object(affected, "ROOT", root), redirect_stdout(io.StringIO()) as said:
                affected.print_meets("request", "moved")
            self.assertEqual(said.getvalue(), "everything third_party/unlinked/a.h\n")


if __name__ == "__main__":
    unittest.main()
