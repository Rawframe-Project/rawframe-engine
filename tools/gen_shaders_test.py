#!/usr/bin/env python3
"""Tests of gen_shaders.py's stamp: on a copy of the containers, their
stamps and what --check compares them with, the current tree passes, and
each way a container can stop being the cook the stamp names fails, as do a
container no source gives, a name a module embeds that no source gives,
and a cook with a Maul RHI whose mrhi_dxil.py passes no -Gis. And --tools,
on stand-ins of the tools laid out as Studio's package lays them, passes
the pins and refuses any other. None needs a shader tool."""

import os
import re
import shutil
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
DXIL = Path("third_party/maul-rhi/tools/mrhi_dxil.py")
RHI_TOOLS = Path("third_party/maul-rhi/tools")
CONTRACT = Path("third_party/maul-rhi/contract/mrhi.json")
LISTS = Path("tools/shader_containers.py")
STAMP = Path("modules/render/src/generated/containers.stamp")
CONTAINER = Path("modules/render/src/generated/display.d3d12.mrsc")
PROGRAM_SCENE = Path("modules/render_scene_gpu/src/generated/program_scene.digest")
PINS = Path("third_party/maul-rhi/tools/shader_tools.py")


class Stamp(unittest.TestCase):

    @classmethod
    def setUpClass(cls):
        cls.work = tempfile.TemporaryDirectory()
        cls.copy = Path(cls.work.name)
        listings = [path.relative_to(ROOT) for pattern in ("modules/**/CMakeLists.txt", "modules/**/*.cmake")
                    for path in ROOT.glob(pattern)]
        for path in (Path("tools/gen_shaders.py"), LISTS, CONTRACT, *listings):
            (cls.copy / path).parent.mkdir(parents=True, exist_ok=True)
            shutil.copy2(ROOT / path, cls.copy / path)
        shutil.copytree(ROOT / RHI_TOOLS, cls.copy / RHI_TOOLS, ignore=shutil.ignore_patterns("__pycache__"))
        for directory in ROOT.glob("modules/*/*/generated"):
            if any(directory.glob("*.mrsc")):
                shutil.copytree(directory, cls.copy / directory.relative_to(ROOT))
        # What the containers are built from.
        for directory in (*ROOT.glob("modules/*/shaders"), *ROOT.glob("modules/*/tests/materials")):
            shutil.copytree(directory, cls.copy / directory.relative_to(ROOT))

    @classmethod
    def tearDownClass(cls):
        cls.work.cleanup()

    def test_a_program_depends_on_the_scene_what_makes_it_and_no_other_shader(self):
        def scene():
            with tempfile.TemporaryDirectory() as made:
                subprocess.run([sys.executable, "-B", str(self.copy / "tools/gen_shaders.py"), "--program-scene", made],
                               check=True)
                return (Path(made) / PROGRAM_SCENE.name).read_text()
        shaders = self.copy / "modules/render_scene_gpu/shaders"
        told = scene()
        self.assertEqual(told, (self.copy / PROGRAM_SCENE).read_text())
        # air.slang is the render module's, which the scene imports.
        for path, counts in ((shaders / "sky.slang", False), (shaders / "scene.slang", True),
                             (shaders / "shadow.json", True), (self.copy / "modules/render/shaders/air.slang", True)):
            before = path.read_bytes()
            try:
                path.write_bytes(before + b"\n")
                self.assertEqual(scene() != told, counts, path.name)
            finally:
                path.write_bytes(before)
        # So does the code that makes it, the pins and options in it too, and
        # no comment there.
        tools = self.copy / "third_party/maul-rhi/tools"
        for name, old, new, counts in (
                ("mrhi_dxil.py", b'DXC_FLAGS = ("-Gis", ', b"DXC_FLAGS = (", True),
                ("spirv_loads.py", b"return ", b"return None or ", True),
                ("shader_tools.py", b"vulkan-sdk-1.4.341.0", b"vulkan-sdk-1.4.342.0", True),
                ("mrhi_dxil.py", b"# ", b"# Another word. ", False)):
            before = (tools / name).read_bytes()
            self.assertIn(old, before)
            try:
                (tools / name).write_bytes(before.replace(old, new, 1))
                self.assertEqual(scene() != told, counts, new)
            finally:
                (tools / name).write_bytes(before)
        # A second import on a line is followed, and a way to another file
        # that the digest would not follow is refused.
        mesh = shaders / "mesh.slang"
        before = mesh.read_bytes()
        try:
            mesh.write_bytes(before + b"/* a */ import light; import sky;\n")
            told = scene()
            (shaders / "sky.slang").write_bytes((shaders / "sky.slang").read_bytes() + b"\n")
            self.assertNotEqual(scene(), told)
            for other in (b'#include "sky.slang"\n', b"float a; import\n  render.sky;\n"):
                mesh.write_bytes(before + other)
                self.assertIn("takes another file", self.check().stderr)
        finally:
            mesh.write_bytes(before)
            (shaders / "sky.slang").write_bytes((ROOT / "modules/render_scene_gpu/shaders/sky.slang").read_bytes())

    def check(self):
        return subprocess.run([sys.executable, "-B", str(self.copy / "tools/gen_shaders.py"), "--check"],
                              capture_output=True, text=True)

    def changed(self, path, change):
        """Runs --check with `change` applied to the copy's `path`, then
        puts the file back; returns the check's result."""
        target = self.copy / path
        kept = target.read_bytes()
        try:
            change(target)
            return self.check()
        finally:
            target.write_bytes(kept)

    def assertRefused(self, result, words):
        self.assertNotEqual(result.returncode, 0, result.stdout)
        self.assertIn(words, result.stdout)

    def test_the_current_containers_pass(self):
        result = self.check()
        self.assertEqual(result.returncode, 0, result.stdout)

    def test_an_edited_container_is_refused(self):
        def flip(target):
            data = bytearray(target.read_bytes())
            data[-1] ^= 1
            target.write_bytes(bytes(data))
        self.assertRefused(self.changed(CONTAINER, flip), "not the bytes containers.stamp names")

    def test_a_container_whose_sources_changed_is_refused(self):
        def edited(target):
            target.write_text(target.read_text() + "// Another line.\n")
        scene = Path("modules/render_scene_gpu/shaders")
        materials = Path("modules/render_scene_gpu/tests/materials")
        # Its own source; its interface; a module it imports, or one it is
        # linked with; and a test's material.
        for source, container in ((Path("modules/render/shaders/display.slang"), "render/src/generated/display.mrsc"),
                                  (scene / "scene.json", "render_scene_gpu/src/generated/scene.d3d12.mrsc"),
                                  (scene / "screen.slang", "render_scene_gpu/src/generated/contact.mrsc"),
                                  (scene / "lighting.slang", "tests/generated/heights_graph.scene.metal.mrsc"),
                                  (Path("modules/render/shaders/air.slang"), "render_scene_gpu/src/generated/sky.mrsc"),
                                  (Path("modules/render/shaders/light.slang"),
                                   "tests/generated/heights_graph.scene.mrsc"),
                                  (materials / "heights_graph.json", "tests/generated/heights_graph.shadow.mrsc")):
            with self.subTest(source=str(source)):
                self.assertRefused(self.changed(source, edited), f"{Path(container)}: its sources have changed")
        # What it is not built from leaves it alone.
        result = self.changed(scene / "lighting.slang", edited)
        self.assertNotIn("display.mrsc", result.stdout)
        self.assertNotIn("heights_graph.shadow", result.stdout)

    def test_a_module_that_is_nowhere_is_refused(self):
        result = self.changed(Path("modules/render/shaders/air.slang"), os.remove)
        self.assertNotEqual(result.returncode, 0, result.stdout)
        self.assertIn("air.slang is built or imported, and is not there", result.stderr)

    def test_a_checkouts_line_endings_change_no_source(self):
        def ended(target):
            target.write_bytes(target.read_bytes().replace(b"\r\n", b"\n").replace(b"\n", b"\r\n"))
        result = self.changed(Path("modules/render/shaders/display.slang"), ended)
        self.assertEqual(result.returncode, 0, result.stdout)

    def test_a_missing_container_is_refused(self):
        self.assertRefused(self.changed(CONTAINER, os.remove), "display.d3d12.mrsc: missing")

    def test_an_unlisted_container_is_refused(self):
        extra = self.copy / "modules/render/src/generated/extra.d3d12.mrsc"
        shutil.copy2(self.copy / CONTAINER, extra)
        try:
            result = self.check()
        finally:
            extra.unlink()
        self.assertRefused(result, "extra.d3d12.mrsc: no source gives it")

    def test_an_embedded_name_no_source_gives_is_refused(self):
        def embeds(target):
            target.write_text(target.read_text().replace("NAMES display", "NAMES display extra", 1))
        self.assertRefused(self.changed(Path("modules/render/CMakeLists.txt"), embeds),
                           "embeds extra, which tools/gen_shaders.py does not make")

    def test_an_embedded_name_is_read_as_cmake_reads_the_call(self):
        # The command in any case, space before its parenthesis, NAMES
        # before TARGET, and a call in a file the module includes.
        listing = Path("modules/render/CMakeLists.txt")
        spellings = ("RAWFRAME_SHADER_CONTAINERS (TARGET rawframe_render NAMES display extra)",
                     "rawframe_shader_containers(NAMES extra TARGET rawframe_render)",
                     "rawframe_shader_containers(\n    TARGET rawframe_render\n    NAMES display\n          extra)")
        for spelling in spellings:
            with self.subTest(spelling=spelling):
                def embeds(target):
                    target.write_text(target.read_text() + spelling + "\n")
                self.assertRefused(self.changed(listing, embeds), "embeds extra, which tools/gen_shaders.py")
        included = self.copy / "modules/render/cmake/shaders.cmake"
        included.parent.mkdir(exist_ok=True)
        included.write_text("rawframe_shader_containers(TARGET rawframe_render NAMES extra)\n")
        try:
            result = self.check()
        finally:
            shutil.rmtree(included.parent)
        self.assertRefused(result, f"{Path('modules/render/cmake/shaders.cmake')}: embeds extra")

    def test_a_commented_out_call_embeds_nothing(self):
        def commented(target):
            target.write_text(target.read_text() + "# rawframe_shader_containers(TARGET rawframe_render NAMES extra)\n")
        result = self.changed(Path("modules/render/CMakeLists.txt"), commented)
        self.assertEqual(result.returncode, 0, result.stdout)

    def test_a_stamp_without_gis_is_refused(self):
        def without(target):
            target.write_text(target.read_text().replace("dxc-flags -Gis ", "dxc-flags ", 1))
        self.assertRefused(self.changed(STAMP, without), "compiled without -Gis")

    def test_a_missing_stamp_is_refused(self):
        self.assertRefused(self.changed(STAMP, os.remove), "containers.stamp: missing")

    def test_other_vendored_flags_are_refused(self):
        def other(target):
            target.write_text(re.sub(r"^DXC_FLAGS = .*$", 'DXC_FLAGS = ("-Gis", "-Qstrip_debug")',
                                     target.read_text(), count=1, flags=re.M))
        self.assertRefused(self.changed(DXIL, other), "the vendored mrhi_dxil.py passes -Gis -Qstrip_debug")

    def test_a_cook_by_other_tools_is_refused(self):
        def edited(of, to):
            def change(target):
                text = target.read_text(encoding="utf-8")
                self.assertIn(of, text)
                target.write_text(text.replace(of, to, 1), encoding="utf-8")
            return change
        # A tool of Maul RHI's, a value of its contract the writer reads, this
        # script's pin of Slang, and an option it passes.
        own = Path("tools/gen_shaders.py")
        for path, of, to in ((RHI_TOOLS / "shader_words.py", "BFLT_DIG ", ""),
                             (CONTRACT, '"name": "stage_vertex"', '"name": "stage_vertices"'),
                             (own, 'SLANG_VERSION = "', 'SLANG_VERSION = "1'),
                             (own, '"-profile", "spirv_1_6"', '"-profile", "spirv_1_5"')):
            self.assertRefused(self.changed(path, edited(of, to)), "cooked by other tools")

        # Of two branches that cooked with other tools git joins the lines.
        def joined(target):
            lines = target.read_text(encoding="utf-8").splitlines()
            lines[-1] = lines[-1][:-64] + "0" * 64
            target.write_text("\n".join(lines) + "\n", encoding="utf-8")
        self.assertRefused(self.changed(STAMP, joined), "1 of ")

        # And what the cook's programs are told they were linked with.
        self.assertRefused(self.changed(PROGRAM_SCENE, lambda target: target.write_text("0" * 32 + "\n")),
                           "not the digest of what a material's program is linked with")

    def test_a_cook_without_gis_is_refused_before_any_tool(self):
        def loose(target):
            target.write_text(re.sub(r"^DXC_FLAGS = .*$", 'DXC_FLAGS = ("-Qstrip_reflect", "-Qstrip_debug")',
                                     target.read_text(), count=1, flags=re.M))
        target = self.copy / DXIL
        kept = target.read_bytes()
        try:
            loose(target)
            result = subprocess.run([sys.executable, "-B", str(self.copy / "tools/gen_shaders.py")],
                                    capture_output=True, text=True, env={**os.environ, "PATH": ""})
        finally:
            target.write_bytes(kept)
        self.assertNotEqual(result.returncode, 0)
        self.assertIn("without -Gis", result.stderr)


class Blocks(unittest.TestCase):
    """The bytes a shader reads of its blocks, held against what the
    interface tells."""

    # A block of a four-vector and two numbers in table 0, slot 1, and a list
    # of blocks of three four-vectors in table 0, slot 2.
    MODULE = [
        (71, 10, 34, 0), (71, 10, 33, 1), (71, 20, 34, 0), (71, 20, 33, 2),
        (71, 8, 6, 16), (71, 13, 6, 48),
        (72, 5, 0, 35, 0), (72, 5, 1, 35, 16), (72, 5, 2, 35, 20), (72, 9, 0, 35, 0), (72, 14, 0, 35, 0),
        (22, 1, 32), (23, 2, 1, 4), (21, 3, 32, 0), (43, 3, 4, 3), (30, 5, 2, 1, 1), (32, 6, 2, 5), (59, 6, 10, 2),
        (28, 8, 2, 4), (30, 9, 8), (29, 13, 9), (30, 14, 13), (32, 15, 12, 14), (59, 15, 20, 12),
    ]

    def test_a_tool_under_way_ends_with_the_cook_that_asked(self):
        # The cook, what it starts, that one's tool and the tool's own all write
        # in one pipe, which closes when the last of them has ended.
        inner = "import time; print(1, flush=True); time.sleep(60)"
        tool = f"import subprocess, sys; subprocess.run([sys.executable, '-c', {inner!r}])"
        generator = ("import subprocess, sys\n"
                     f"sys.path.insert(0, {str(ROOT / 'tools')!r})\n"
                     "import gen_shaders\n"
                     "gen_shaders.endWithParent()\n"
                     f"subprocess.run([sys.executable, '-c', {tool!r}])\n")
        cook = ("import os, subprocess, sys\n"
                f"child = subprocess.Popen([sys.executable, '-c', {generator!r}], stdout=subprocess.PIPE,\n"
                "                         env=os.environ | {'RAWFRAME_PARENT': str(os.getpid())})\n"
                "print(child.stdout.readline().decode().strip(), flush=True)\n"
                "os._exit(1)\n")
        said = subprocess.run([sys.executable, "-c", cook], stdout=subprocess.PIPE, stderr=subprocess.PIPE, timeout=20)
        self.assertEqual(said.stdout.split(), [b"1"])

    def test_a_size_that_is_not_the_blocks_is_refused(self):
        sys.path.insert(0, str(ROOT / "tools"))
        self.addCleanup(sys.path.remove, str(ROOT / "tools"))
        tool = __import__("gen_shaders")
        words = [0x07230203, 0x10600, 0, 32, 0]
        for code, *rest in self.MODULE:
            words += [(len(rest) + 1) << 16 | code, *rest]
        sizes = tool.blockSizes(words)
        self.assertEqual(sizes, {(0, 1): 32, (0, 2): 48})
        # A list may promise more than its first element, a block nothing else.
        for uniform, listed, wrong in ((32, 96, 0), (16, 48, 1), (48, 16, 2)):
            self.assertEqual(wrong, len(tool.blockProblems(sizes, [
                {"table": 0, "slot": 1, "kind": "uniform_buffer", "min_size": uniform},
                {"table": 0, "slot": 2, "kind": "read_only_storage_buffer", "min_size": listed}])))

    def test_a_vertex_that_hands_on_too_much_is_refused(self):
        sys.path.insert(0, str(ROOT / "tools"))
        self.addCleanup(sys.path.remove, str(ROOT / "tools"))
        tool = __import__("gen_shaders")
        # Two vertex entries, the longer name a whole number of words, and a pixel's.
        # Both give a place, which lies at no location; the first two more, the other
        # one of them, the pixel's a color.
        words = [0x07230203, 0x10600, 0, 32, 0]
        named = [int.from_bytes(text, "little") for text in (b"vs\0\0", b"vsCu", b"t123", b"\0\0\0\0", b"fs\0\0")]
        for code, *rest in [
                (15, 0, 90, named[0], 10, 11, 12), (15, 0, 91, named[1], named[2], named[3], 10, 12),
                (15, 4, 92, named[4], 13),
                (71, 10, 11, 0), (71, 11, 30, 0), (71, 12, 30, 5), (71, 13, 30, 0),
                (22, 1, 32), (21, 2, 32, 0), (23, 3, 1, 4), (32, 4, 3, 3), (32, 5, 3, 2),
                (59, 4, 10, 3), (59, 4, 11, 3), (59, 5, 12, 3), (59, 4, 13, 3)]:
            words += [(len(rest) + 1) << 16 | code, *rest]
        handed = tool.handedOn(words)
        self.assertEqual(handed, {"vs": 20, "vsCut123": 4})
        self.assertEqual([], tool.handedProblems(handed, 20))
        self.assertEqual(1, len(tool.handedProblems(handed, 16)))

    def test_a_stage_that_reads_and_is_not_told_is_refused(self):
        sys.path.insert(0, str(ROOT / "tools"))
        self.addCleanup(sys.path.remove, str(ROOT / "tools"))
        tool = __import__("gen_shaders")
        words = [0x07230203, 0x10600, 0, 32, 0]
        # Entries "vert", a name with a word of zeros behind it, and "fs".
        for code, *rest in [(15, 0, 1, 0x74726576, 0, 20), (15, 4, 2, 0x7366, 10, 20), *self.MODULE]:
            words += [(len(rest) + 1) << 16 | code, *rest]
        reading = tool.stagesReading(words)
        self.assertEqual(reading, {(0, 1): {"fragment"}, (0, 2): {"vertex", "fragment"}})
        for listed, wrong in ((["vertex", "fragment"], 0), (["fragment"], 1)):
            self.assertEqual(wrong, len(tool.stageProblems(reading, [
                {"table": 0, "slot": 1, "stages": ["vertex", "fragment"]},
                {"table": 0, "slot": 2, "stages": listed}])))


@unittest.skipIf(os.name == "nt", "the stand-ins are shell scripts")
class Tools(unittest.TestCase):

    def setUp(self):
        self.work = tempfile.TemporaryDirectory()
        self.copy = Path(self.work.name)
        for path in (Path("tools/gen_shaders.py"), LISTS, PINS, DXIL):
            (self.copy / path).parent.mkdir(parents=True, exist_ok=True)
            shutil.copy2(ROOT / path, self.copy / path)
        sys.path.insert(0, str(ROOT / PINS.parent))
        try:
            import shader_tools
        finally:
            sys.path.pop(0)
        version, commit = re.fullmatch(r"libdxcompiler ([\d.]+), (\w+)", shader_tools.PINNED["dxc"]).groups()
        slang = re.search(r'^SLANG_VERSION = "(.*)"$', (ROOT / "tools/gen_shaders.py").read_text(), re.M).group(1)
        self.said = {
            "slangc": slang,
            "dxc": f"libdxcompiler.so: 1.10(0-{commit})({version})",
            "spirv-cross": f"Git commit: {shader_tools.PINNED['spirv-cross'].split()[1]} Timestamp: 2026-01-01T00:00:00",
            **{tool: shader_tools.PINNED["SPIRV-Tools"] + " v0-0-g0" for tool in ("spirv-val", "spirv-dis", "spirv-as")},
        }
        (self.copy / "bin").mkdir()
        for tool, words in self.said.items():
            self.standIn(tool, words)

    def tearDown(self):
        self.work.cleanup()

    def standIn(self, tool, words):
        program = self.copy / "bin" / tool
        program.write_text(f"#!/bin/sh\necho '{words}'\n")
        program.chmod(0o755)

    def tools(self):
        return subprocess.run([sys.executable, "-B", str(self.copy / "tools/gen_shaders.py"), "--tools"],
                              capture_output=True, text=True)

    def test_the_pinned_tools_pass(self):
        result = self.tools()
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)

    def test_another_release_of_each_tool_is_refused(self):
        others = {"slangc": "2026.1", "dxc": "libdxcompiler.so: 1.9(0-0d3ee6b5)(1.9.0.1)",
                  "spirv-cross": "Git commit: 2021.01.15 Timestamp: 2021-01-15T00:00:00",
                  "spirv-as": "SPIRV-Tools v2025.1 unknown hash"}
        for tool, words in others.items():
            with self.subTest(tool=tool):
                self.standIn(tool, words)
                try:
                    result = self.tools()
                finally:
                    self.standIn(tool, self.said[tool])
                self.assertEqual(result.returncode, 1, result.stdout + result.stderr)
                installed, pinned = re.search(rf"(?m)^{tool}: installed (.*), pinned (.*)$", result.stdout).groups()
                self.assertNotEqual(installed, pinned)

    def test_a_missing_tool_is_refused(self):
        (self.copy / "bin" / "spirv-dis").unlink()
        result = subprocess.run([sys.executable, "-B", str(self.copy / "tools/gen_shaders.py"), "--tools"],
                                capture_output=True, text=True, env={**os.environ, "PATH": str(self.copy / "bin")})
        self.assertEqual(result.returncode, 1, result.stdout + result.stderr)
        self.assertIn("spirv-dis: installed not found", result.stdout)
        # A cook of the engine's own containers asks the same first.
        result = subprocess.run([sys.executable, "-B", str(self.copy / "tools/gen_shaders.py"), "--try"],
                                capture_output=True, text=True, env={**os.environ, "PATH": str(self.copy / "bin")})
        self.assertEqual(result.returncode, 1, result.stdout)
        self.assertIn("spirv-dis: installed not found", result.stderr)

    def test_a_mac_cooks_the_engines_only_for_trying(self):
        def told(*arguments):
            program = ("import os, runpy, sys, urllib.request\n"
                       "sys.platform = 'darwin'\n"
                       "sys.argv = sys.argv[1:]\n"
                       "sys.path.insert(0, os.path.dirname(sys.argv[0]))\n"
                       "runpy.run_path(sys.argv[0], run_name='__main__')\n")
            return subprocess.run([sys.executable, "-B", "-c", program, str(self.copy / "tools/gen_shaders.py"),
                                   *arguments], capture_output=True, text=True,
                                  env={**os.environ, "PATH": str(self.copy / "bin")}).stderr
        self.assertIn("cooked on Linux or Windows", told())
        # One for trying goes on to the tools, and what a game's cook asks for.
        out = str(self.copy)
        for arguments in (("--try",), ("--material", "a.slang", out), ("--program-scene", out)):
            self.assertNotIn("cooked on Linux or Windows", told(*arguments))


if __name__ == "__main__":
    unittest.main()
