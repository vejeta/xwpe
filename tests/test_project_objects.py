"""The program F9 links is what the project's sources say.

Each row builds, changes the project the way its user would, builds again and
asks the program what it returns: an object or a library member left from
other sources shows there and nowhere else.

Run: WPE_BIN=$PWD/wpe tests/.venv/bin/python -m pytest -q tests/test_project_objects.py
"""
import os
import re

import pytest

import gui_owner
from host_tools import needs
from test_startplan import Folder
from wpe_driver import WpeSession, wait_until

pytestmark = needs("gcc")

F9 = "\033[20~"
CTRL_G = "\x07"
BUILD_WAIT = 40
ENDED = re.compile(r"\d+ errors?, \d+ warnings?|nothing to build")
UP_TO_DATE = "nothing to build"


def _one(name, value):
    return "int %s(void) { return %d; }\n" % (name, value)


def _main(*calls):
    """A main that returns the digits its calls give, the first one highest."""
    total = "0"
    for call in calls:
        total = "(%s) * 10 + %s()" % (total, call)
    return "%sint main(void) { return %s; }\n" % (
        "".join("int %s(void);\n" % c for c in calls), total)


class Project:
    """The sources, the project file and the program of one folder."""

    def __init__(self, tmp_path, files, listed, extra=""):
        self.folder = Folder(tmp_path)
        self.ws = self.folder.ws
        self.extra = extra
        for name, text in files.items():
            self.write(name, text)
        self.list(listed)
        self.folder.own_config("[Programming]\nProject : %s\n" % (self.ws / "demo.prj"))

    def write(self, name, text):
        path = self.ws / name
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_text(text)

    def list(self, listed):
        (self.ws / "demo.prj").write_text(
            "CMP=\tgcc\n%sEXENAME=\tdemo\nFILES=\t%s\n" % (self.extra, listed))

    def f9(self):
        """One editor, one F9; the screen once the build has ended."""
        with self.folder.session(filename="t.c", seed="int t;\n",
                                 env={"LC_ALL": "C.UTF-8"}) as s:
            s.key(F9, delay=1.0)
            assert wait_until(s, lambda: ENDED.search("\n".join(s.display())),
                              BUILD_WAIT, what="the end of the build"), "\n".join(s.display())
            s._drain(0.5)
            return "\n".join(s.display())

    def returns(self):
        """F9, and what the program it left returns."""
        screen = self.f9()
        program = self.ws / "demo"
        assert program.exists(), screen
        return gui_owner.run_tool([str(program)], 10).returncode

    def made(self):
        """The times of everything a build writes."""
        return {p.relative_to(self.ws).as_posix(): p.stat().st_mtime_ns
                for p in self.ws.rglob("*")
                if p.suffix in (".o", ".a") or p.name == "demo"}


LIB = "LIBNAME=\tlibx.a\n"
KINDS = {"library": LIB, "no-library": ""}


# @scenario SC-compile-47
def test_a_source_taken_out_leaves_no_member_in_the_library(tmp_path):
    p = Project(tmp_path, {"a.c": _main("one"), "b.c": _one("one", 1),
                           "sub/b.c": _one("two", 2)}, "a.c b.c sub/b.c", LIB)
    assert p.returns() == 1
    p.list("a.c b.c")
    p.write("b.c", _one("one", 4))
    assert p.returns() == 4


# @scenario SC-compile-47
def test_a_source_of_the_same_name_added_leaves_no_old_member(tmp_path):
    p = Project(tmp_path, {"a.c": _main("one"), "b.c": _one("one", 1),
                           "sub/b.c": _one("two", 2)}, "a.c b.c", LIB)
    assert p.returns() == 1
    p.list("a.c b.c sub/b.c")
    p.write("b.c", _one("one", 4))
    assert p.returns() == 4


# @scenario SC-compile-47
@pytest.mark.parametrize("kind", sorted(KINDS))
def test_a_source_taken_out_with_nothing_to_compile_is_linked_out(tmp_path, kind):
    """x.c gives extra, which main calls only where the program has it."""
    main = ("extern int extra(void) __attribute__((weak));\n"
            "int main(void) { return extra ? extra() : 7; }\n")
    p = Project(tmp_path, {"a.c": main, "x.c": _one("extra", 3)}, "a.c x.c")
    assert p.returns() == 3
    p.list("a.c")
    assert p.returns() == 7


# @scenario SC-compile-48
def test_an_object_left_by_another_source_is_compiled_again(tmp_path):
    """b.c, then b.c and sub/b.c, then sub/b.c alone: b.o is b.c's."""
    weak = "__attribute__((weak)) " + _one("one", 2)
    p = Project(tmp_path, {"a.c": _main("one"), "b.c": _one("one", 1),
                           "sub/b.c": weak}, "a.c b.c")
    assert p.returns() == 1
    p.list("a.c b.c sub/b.c")
    assert p.returns() == 1
    p.list("a.c sub/b.c")
    p.write("a.c", _main("one") + "/* again */\n")
    assert p.returns() == 2


# @scenario SC-compile-48
@pytest.mark.parametrize("kind", sorted(KINDS))
def test_a_source_swapped_for_one_of_its_name_is_built(tmp_path, kind):
    p = Project(tmp_path, {"a.c": _main("one"), "sub/b.c": _one("one", 2),
                           "b.c": _one("one", 1)}, "a.c b.c", KINDS[kind])
    assert p.returns() == 1
    p.list("a.c sub/b.c")
    assert p.returns() == 2
    p.list("a.c b.c")
    assert p.returns() == 1


# @scenario SC-compile-48
def test_an_object_recorded_without_its_source_is_compiled_again(tmp_path):
    """What an editor before this one noted says nothing about the source."""
    p = Project(tmp_path, {"a.c": _main("one"), "sub/b.c": _one("one", 2),
                           "b.c": _one("one", 1)}, "a.c b.c")
    assert p.returns() == 1
    store = p.folder.store.with_name("built-outputs")
    lines = store.read_text().splitlines()
    store.write_text("".join("\t".join(line.split("\t")[:9]) + "\n" for line in lines))
    p.list("a.c sub/b.c")
    assert p.returns() == 2


# @scenario SC-compile-48
@needs("g++")
def test_a_single_file_of_the_same_stem_is_compiled(tmp_path):
    """No project: b.cc after b.c, both of them b.o."""
    ws = tmp_path / "ws"
    ws.mkdir()
    home = tmp_path / "home"
    home.mkdir()
    got = []
    for name, seed in (("b.c", "int main(void) { return 1; }\n"),
                       ("b.cc", "int main(void) { return 2; }\n")):
        with WpeSession(str(ws), seed, filename=name, env_extra={"HOME": str(home)}) as s:
            # A source older than the b.o of the other one, as a checkout's is.
            os.utime(str(ws / name), (1000000, 1000000))
            s.key(F9, delay=1.0)
            assert wait_until(s, lambda: ENDED.search("\n".join(s.display())),
                              BUILD_WAIT, what="the end of the build"), "\n".join(s.display())
            s._drain(0.5)
        got.append(gui_owner.run_tool([str(ws / "b.e")], 10).returncode)
    assert got == [1, 2]


# @scenario SC-compile-46
@pytest.mark.parametrize("kind", sorted(KINDS))
def test_nothing_changed_compiles_nothing(tmp_path, kind):
    p = Project(tmp_path, {"a.c": _main("one", "two"), "b.c": _one("one", 1),
                           "sub/b.c": _one("two", 2)}, "a.c b.c sub/b.c ./b.c",
                KINDS[kind])
    assert p.returns() == 12
    before = p.made()
    screen = p.f9()
    assert UP_TO_DATE in screen, screen
    assert p.made() == before, screen


JOINS = {
    "folder-or-underscore": ("a.c a/b/c.c a_b/c.c",
                             {"a/b/c.c": _one("one", 1), "a_b/c.c": _one("two", 2)}, 12),
    "a-stem-that-is-a-whole-name": (
        "a.c b.c sub/b.c b.c.c",
        {"b.c": _one("one", 1), "sub/b.c": _one("two", 2), "b.c.c": _one("three", 3)}, 123),
    "a-path-past-a-file-name": (
        "a.c b.c %s/%s/b.c" % ("d" * 200, "e" * 100),
        {"b.c": _one("one", 1), "%s/%s/b.c" % ("d" * 200, "e" * 100): _one("two", 2)}, 12),
}


# @scenario SC-compile-46
@pytest.mark.parametrize("case", sorted(JOINS))
def test_no_two_sources_share_an_object(tmp_path, case):
    listed, files, value = JOINS[case]
    calls = ["one", "two", "three"][:len(files)]
    p = Project(tmp_path, dict(files, **{"a.c": _main(*calls)}), listed)
    assert p.returns() == value


# @scenario SC-compile-46
@pytest.mark.parametrize("twice", ["b.c ./b.c", "b.c sub/../b.c"])
@pytest.mark.parametrize("kind", sorted(KINDS))
def test_a_file_listed_twice_is_linked_once(tmp_path, kind, twice):
    (tmp_path / "ws" / "sub").mkdir(parents=True)
    p = Project(tmp_path, {"a.c": _main("one"), "b.c": _one("one", 1)},
                "a.c " + twice, KINDS[kind])
    assert p.returns() == 1


# @scenario SC-compile-49
@needs("gdb")
def test_a_breakpoint_in_a_source_of_a_shared_name_stops(tmp_path):
    two = "int two(void)\n{\n  return 2;\n}\n"
    p = Project(tmp_path, {"a.c": _main("one", "two"), "b.c": _one("one", 1),
                           "sub/b.c": two}, "a.c b.c sub/b.c", "CMPFLAGS=\t-g\n")
    assert p.returns() == 12
    with WpeSession(str(p.ws), two, filename="sub/b.c",
                    env_extra={"HOME": str(p.folder.home)}) as s:
        s.key("\033[B\033[B", delay=0.4)
        s.key(CTRL_G, "b", delay=0.6)
        s.key(CTRL_G, "r", delay=1.0)
        assert wait_until(s, lambda: s.mark_line() == 3, BUILD_WAIT,
                          what="the stop in sub/b.c"), "\n".join(s.display())
