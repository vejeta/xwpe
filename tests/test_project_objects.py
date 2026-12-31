"""The program F9 links is what the project's sources say.

Each row builds, changes the project the way its user would, builds again and
asks the program what it returns: an object or a library member left from
other sources shows there and nowhere else.

Run: WPE_BIN=$PWD/wpe tests/.venv/bin/python -m pytest -q tests/test_project_objects.py
"""
import os
import re
import shutil

import pytest

import gui_owner
from host_tools import needs
from test_startplan import Folder
from wpe_driver import WpeSession, wait_until, write_user_store

pytestmark = needs("gcc")

F9 = "\033[20~"
CTRL_G = "\x07"
BUILD_WAIT = 40
ENDED = re.compile(r"\d+ errors?, \d+ warnings?|nothing to build")
UP_TO_DATE = "nothing to build"
ASKS = "Run it"
LONG_WAIT = 240
MOST = 5000                     # files a project's build takes
PAST_THE_MOST = MOST + 1
STORE = "built-records"         # where the editor keeps what it built
PUBLISHED_STORE = "built-outputs"  # and where the editors before it did
AHEAD = 3600                    # seconds a clock was ahead of the right time


def _one(name, value):
    return "int %s(void) { return %d; }\n" % (name, value)


def _main(*calls):
    """A main that returns the digits its calls give, the first one highest."""
    total = "0"
    for call in calls:
        total = "(%s) * 10 + %s()" % (total, call)
    return "%sint main(void) { return %s; }\n" % (
        "".join("int %s(void);\n" % c for c in calls), total)


def _wait_for(s, pattern, wait):
    assert wait_until(s, lambda: pattern.search("\n".join(s.display())), wait,
                      what="the end of the build"), "\n".join(s.display())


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

    def f9(self, wait=BUILD_WAIT, env=None):
        """One editor, one F9, a yes where the project's own line asks; the
        screen once the build has ended."""
        env = dict({"LC_ALL": "C.UTF-8"}, **(env or {}))
        with self.folder.session(filename="t.c", seed="int t;\n", env=env) as s:
            s.key(F9, delay=1.0)
            _wait_for(s, re.compile("%s|%s" % (ENDED.pattern, ASKS)), wait)
            if ASKS in "\n".join(s.display()):
                s.key("r", delay=1.0)
            _wait_for(s, ENDED, wait)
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
    """x.c gives extra in place of the weak one y.c has."""
    main = "int extra(void);\nint main(void) { return extra(); }\n"
    weak = "__attribute__((weak)) " + _one("extra", 7)
    p = Project(tmp_path, {"a.c": main, "x.c": _one("extra", 3), "y.c": weak},
                "a.c x.c y.c", KINDS[kind])
    assert p.returns() == 3
    p.list("a.c y.c")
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
    store = p.folder.store.with_name(STORE)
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


# @scenario SC-compile-47
def test_a_build_that_stopped_leaves_no_file_out_of_the_library(tmp_path):
    """x.c is taken out and b.c broken: the library made anew stops half way."""
    p = Project(tmp_path, {"a.c": _main("one", "two"), "x.c": _one("three", 3),
                           "b.c": _one("one", 1), "c.c": _one("two", 2)},
                "a.c x.c b.c c.c", LIB)
    assert p.returns() == 12
    p.list("a.c b.c c.c")
    p.write("b.c", "int one(void) { return broken; }\n")
    screen = p.f9()
    assert "1 error" in screen, screen
    (p.ws / "demo").unlink()
    p.write("b.c", _one("one", 4))
    assert p.returns() == 42


def _linked(p, link, target):
    """@link in the project's folder, a link to @target of it."""
    path = p.ws / link
    path.parent.mkdir(parents=True, exist_ok=True)
    if path.is_symlink():
        path.unlink()
    path.symlink_to(p.ws / target)


# Compiled beside a link, it takes the conf.h of the link's folder.
BY_FOLDER = '#include "conf.h"\nint NAME(void) { return VALUE; }\n'


def _conf(name, value):
    return "#define NAME %s\n#define VALUE %d\n" % (name, value)


# @scenario SC-compile-46
@pytest.mark.parametrize("kind", sorted(KINDS))
def test_two_links_to_one_file_are_two_sources(tmp_path, kind):
    p = Project(tmp_path, {"a.c": _main("one", "two"), "impl.c": BY_FOLDER,
                           "v1/conf.h": _conf("one", 1), "v2/conf.h": _conf("two", 2)},
                "a.c v1/x.c v2/y.c", KINDS[kind])
    _linked(p, "v1/x.c", "impl.c")
    _linked(p, "v2/y.c", "impl.c")
    assert p.returns() == 12


# @scenario SC-compile-48
@pytest.mark.parametrize("kind", sorted(KINDS))
def test_a_link_swapped_for_one_of_its_name_is_built(tmp_path, kind):
    p = Project(tmp_path, {"a.c": _main("one"), "impl.c": BY_FOLDER,
                           "v1/conf.h": _conf("one", 1), "v2/conf.h": _conf("one", 2)},
                "a.c v1/b.c", KINDS[kind])
    _linked(p, "v1/b.c", "impl.c")
    _linked(p, "v2/b.c", "impl.c")
    assert p.returns() == 1
    p.list("a.c v2/b.c")
    assert p.returns() == 2


# @scenario SC-compile-48
def test_a_link_pointed_at_another_file_is_compiled_again(tmp_path):
    """The two files have one size and one time."""
    p = Project(tmp_path, {"a.c": _main("one"), "r1.c": _one("one", 1),
                           "r2.c": _one("one", 2)}, "a.c b.c")
    for name in ("r1.c", "r2.c"):
        os.utime(str(p.ws / name), (1000000, 1000000))
    _linked(p, "b.c", "r1.c")
    assert p.returns() == 1
    _linked(p, "b.c", "r2.c")
    assert p.returns() == 2


# @scenario SC-compile-46
def test_a_source_listed_through_another_folder_is_not_compiled_again(tmp_path):
    (tmp_path / "ws" / "other").mkdir(parents=True)
    p = Project(tmp_path, {"a.c": _main("one"), "sub/b.c": _one("one", 1)},
                "a.c sub/b.c")
    assert p.returns() == 1
    before = p.made()["b.o"]
    p.list("a.c other/../sub/b.c")
    assert p.returns() == 1
    assert p.made()["b.o"] == before


FLAGGED = "int one(void) { return K; }\n"


# @scenario SC-compile-48
@pytest.mark.parametrize("kind", sorted(KINDS))
def test_changed_compile_flags_compile_again(tmp_path, kind):
    p = Project(tmp_path, {"a.c": _main("one"), "b.c": FLAGGED}, "a.c b.c",
                KINDS[kind] + "CMPFLAGS=\t-DK=1\n")
    assert p.returns() == 1
    p.extra = KINDS[kind] + "CMPFLAGS=\t-DK=2\n"
    p.list("a.c b.c")
    assert p.returns() == 2


def _move_an_older_file_over(path, text):
    """What a restore from a backup or an archive does."""
    older = path.with_name("older")
    older.write_text(text)
    os.utime(str(older), (1000000, 1000000))
    os.replace(str(older), str(path))


# @scenario SC-compile-48
@pytest.mark.parametrize("kind", sorted(KINDS))
def test_an_older_file_moved_over_a_source_is_compiled(tmp_path, kind):
    p = Project(tmp_path, {"a.c": _main("one"), "b.c": _one("one", 1)}, "a.c b.c",
                KINDS[kind])
    assert p.returns() == 1
    _move_an_older_file_over(p.ws / "b.c", _one("one", 2))
    assert p.returns() == 2


# @scenario SC-compile-46
@pytest.mark.parametrize("kind", sorted(KINDS))
def test_a_source_dated_ahead_is_compiled_once(tmp_path, kind):
    """A file from a machine whose clock is ahead."""
    p = Project(tmp_path, {"a.c": _main("one"), "b.c": _one("one", 1)}, "a.c b.c",
                KINDS[kind])
    os.utime(str(p.ws / "b.c"), (4000000000, 4000000000))
    assert p.returns() == 1
    before = p.made()
    screen = p.f9()
    assert UP_TO_DATE in screen, screen
    assert p.made() == before, screen


def _single(tmp_path, filename, seed, change=None, env=None):
    """No project: F9, then @change to the file and F9 again, one editor each;
    the second editor finds the file as the first left it, time included.
    Return: the two screens."""
    ws = tmp_path / "ws"
    ws.mkdir()
    home = tmp_path / "home"
    home.mkdir()
    screens, left = [], None
    for turn in range(2):
        with WpeSession(str(ws), seed, filename=filename,
                        env_extra=dict({"HOME": str(home), "LC_ALL": "C.UTF-8"},
                                       **(env or {}))) as s:
            if left:
                os.utime(str(ws / filename), ns=(left.st_atime_ns, left.st_mtime_ns))
            if turn and change:
                change(ws / filename)
            s.key(F9, delay=1.0)
            _wait_for(s, ENDED, BUILD_WAIT)
            s._drain(0.5)
            screens.append("\n".join(s.display()))
        left = (ws / filename).stat()
    return screens


# @scenario SC-compile-48
def test_an_older_file_moved_over_a_single_file_is_compiled(tmp_path):
    seed = "int main(void) { return 1; }\n"

    def change(path):
        _move_an_older_file_over(path, seed.replace("1", "2"))

    screens = _single(tmp_path, "b.c", seed, change)
    ran = gui_owner.run_tool([str(tmp_path / "ws" / "b.e")], 10).returncode
    assert ran == 2, screens[1]


# Writes the program its source names, as rustc does.
STAND_IN_RUSTC = ("#!/bin/sh\nfor a; do case $a in *.rs)\n"
                  "  n=${a##*/}; n=${n%.rs}\n"
                  "  printf '#!/bin/sh\\nexit 0\\n' > \"$n\"; chmod +x \"$n\";;\n"
                  "esac; done\n")


# @scenario SC-compile-46
def test_a_single_rust_file_built_says_nothing_to_build(tmp_path):
    bin_dir = tmp_path / "bin"
    bin_dir.mkdir()
    (bin_dir / "rustc").write_text(STAND_IN_RUSTC)
    (bin_dir / "rustc").chmod(0o755)
    path = "%s%s%s" % (bin_dir, os.pathsep, os.environ["PATH"])
    screens = _single(tmp_path, "t.rs", "fn main() {}\n", env={"PATH": path})
    assert UP_TO_DATE not in screens[0], screens[0]
    assert UP_TO_DATE in screens[1], screens[1]


TWO_MAINS = {"main.c": "int two(void);\nint three(void);\n"
                       "int main(void) { return two() * 10 + three(); }\n",
             "sub/main.c": _one("two", 2), "lib.c": _one("three", 3)}


# @scenario SC-compile-46
def test_two_files_named_main_and_no_library_yet_make_a_program(tmp_path):
    p = Project(tmp_path, {"main.c": "int two(void);\nint main(void) { return two(); }\n",
                           "sub/main.c": _one("two", 2)}, "main.c sub/main.c", LIB)
    assert p.returns() == 2


# @scenario SC-compile-46
def test_a_file_named_main_stays_out_of_the_library(tmp_path):
    """Also when a second one of its name gives its object a longer name."""
    p = Project(tmp_path, TWO_MAINS, "main.c sub/main.c lib.c", LIB)
    assert p.returns() == 23
    held = os.fsdecode(gui_owner.run_tool(["ar", "t", str(p.ws / "libx.a")], 10).stdout).splitlines()
    # Apple's ar lists the archive's own index too: "__.SYMDEF SORTED", which is no member.
    assert [name for name in held if not name.startswith("__.SYMDEF")] == ["lib.o"]


MANY = 400


def _many(count):
    files = {"f%d.c" % n: _one("f%d" % n, n % 7) for n in range(count)}
    files["a.c"] = _main("f%d" % (count - 1))
    return files, "a.c " + " ".join("f%d.c" % n for n in range(count))


# @scenario SC-compile-46
def test_a_project_of_four_hundred_files_is_built(tmp_path):
    files, listed = _many(MANY)
    p = Project(tmp_path, files, listed)
    screen = p.f9(wait=LONG_WAIT)
    assert (p.ws / "demo").exists(), screen
    assert gui_owner.run_tool([str(p.ws / "demo")], 10).returncode == (MANY - 1) % 7


# @scenario SC-compile-46
def test_a_project_past_the_most_files_is_refused_in_words(tmp_path):
    _, listed = _many(PAST_THE_MOST)
    p = Project(tmp_path, {"a.c": "int main(void) { return 0; }\n"}, listed)
    with p.folder.session(filename="t.c", seed="int t;\n",
                          env={"LC_ALL": "C.UTF-8"}) as s:
        s.key(F9, delay=1.0)
        _wait_for(s, re.compile("the most a build takes|did not show|%s" % ENDED.pattern),
                  LONG_WAIT)
        screen = "\n".join(s.display())
    assert "the most a build takes is %d" % MOST in screen, screen


# @scenario SC-compile-47
def test_a_folder_link_that_becomes_a_folder_leaves_no_old_member(tmp_path):
    """sub a link to "." makes sub/b.c and b.c one file, then two."""
    p = Project(tmp_path, {"a.c": _main("one"), "b.c": _one("one", 1)},
                "a.c b.c sub/b.c", LIB)
    (p.ws / "sub").symlink_to(".")
    assert p.returns() == 1
    (p.ws / "sub").unlink()
    p.write("sub/b.c", _one("other", 7))
    p.write("b.c", _one("one", 3))
    assert p.returns() == 3
    p.write("b.c", _one("one", 5))
    assert p.returns() == 5


# @scenario SC-compile-46
@pytest.mark.parametrize("kind", sorted(KINDS))
def test_two_links_of_one_folder_are_one_source(tmp_path, kind):
    p = Project(tmp_path, {"a.c": _main("one"), "b.c": _one("one", 1)},
                "a.c b.c l.c", KINDS[kind])
    _linked(p, "l.c", "b.c")
    assert p.returns() == 1


# @scenario SC-compile-48
def test_the_records_of_an_editor_before_this_one_are_left_alone(tmp_path):
    """An older editor reads its own file, and refuses one it cannot read."""
    p = Project(tmp_path, {"a.c": _main("one"), "b.c": _one("one", 1)}, "a.c b.c")
    old = p.folder.store.with_name(PUBLISHED_STORE)
    text = "xwpe-built-outputs 1\n"
    write_user_store(old, text)
    assert p.returns() == 1
    assert old.read_text() == text


def _made_ahead(p, seconds):
    """What was built, and its record, as if the clock had been @seconds
    ahead while it was made."""
    store = p.folder.store.with_name(STORE)
    lines = []
    for line in store.read_text().splitlines():
        f = line.split("\t")
        if len(f) >= 9:
            st = os.stat(f[1])
            os.utime(f[1], ns=(st.st_atime_ns, st.st_mtime_ns + seconds * 10**9))
            st = os.stat(f[1])
            f[5], f[6] = str(st.st_mtime_ns // 10**9), str(st.st_mtime_ns % 10**9)
            f[7], f[8] = str(st.st_ctime_ns // 10**9), str(st.st_ctime_ns % 10**9)
        lines.append("\t".join(f))
    store.write_text("\n".join(lines) + "\n")


# @scenario SC-compile-48
@pytest.mark.parametrize("kind", sorted(KINDS))
def test_an_edit_after_a_clock_set_back_reaches_the_program(tmp_path, kind):
    p = Project(tmp_path, {"a.c": _main("one"), "b.c": _one("one", 1)}, "a.c b.c",
                KINDS[kind])
    assert p.returns() == 1
    _made_ahead(p, AHEAD)
    p.write("b.c", _one("one", 3))
    assert p.returns() == 3
    assert UP_TO_DATE in p.f9()


# @scenario SC-compile-46
@pytest.mark.parametrize("kind", sorted(KINDS))
def test_after_the_build_of_an_edit_there_is_nothing_to_build(tmp_path, kind):
    p = Project(tmp_path, {"a.c": _main("one"), "b.c": _one("one", 1)}, "a.c b.c",
                KINDS[kind])
    assert p.returns() == 1
    p.write("b.c", _one("one", 3))
    assert p.returns() == 3
    before = p.made()
    screen = p.f9()
    assert UP_TO_DATE in screen and p.made() == before, screen


# Fails while the file "no-ar" stands beside it.
STAND_IN_AR = ('#!/bin/sh\n[ -e "${0%%/*}/no-ar" ] && exit 1\n'
               'exec %s "$@"\n')


# @scenario SC-compile-47
def test_an_object_its_library_did_not_take_goes_in_at_the_next_f9(tmp_path):
    """The library was stamped by a clock ahead, and ar failed once."""
    bin_dir = tmp_path / "bin"
    bin_dir.mkdir()
    (bin_dir / "ar").write_text(STAND_IN_AR % shutil.which("ar"))
    (bin_dir / "ar").chmod(0o755)
    env = {"PATH": "%s%s%s" % (bin_dir, os.pathsep, os.environ["PATH"])}
    p = Project(tmp_path, {"a.c": _main("one"), "b.c": _one("one", 1)}, "a.c b.c", LIB)
    p.f9(env=env)
    _made_ahead(p, AHEAD)
    p.write("b.c", _one("one", 3))
    (bin_dir / "no-ar").write_text("")
    p.f9(env=env)
    (bin_dir / "no-ar").unlink()
    screen = p.f9(env=env)
    assert gui_owner.run_tool([str(p.ws / "demo")], 10).returncode == 3, screen


# @scenario SC-compile-48
def test_a_file_whose_name_begins_like_the_programs_reaches_the_library(tmp_path):
    p = Project(tmp_path, {"a.c": _main("one"), "demo_x.c": _one("one", 1)},
                "a.c demo_x.c", LIB)
    assert p.returns() == 1
    p.write("demo_x.c", _one("one", 3))
    assert p.returns() == 3
    screen = p.f9()
    assert UP_TO_DATE in screen, screen


INCLUDES = '#include "h.h"\nint one(void) { return H; }\n'


def _with_header(tmp_path):
    p = Project(tmp_path, {"a.c": _main("one"), "b.c": INCLUDES, "h.h": "#define H 1\n"},
                "a.c b.c")
    assert p.returns() == 1
    return p


# @scenario SC-compile-48
def test_an_older_header_moved_over_is_compiled(tmp_path):
    p = _with_header(tmp_path)
    _move_an_older_file_over(p.ws / "h.h", "#define H 3\n")
    assert p.returns() == 3


# @scenario SC-compile-46
def test_a_header_dated_ahead_is_compiled_once(tmp_path):
    p = _with_header(tmp_path)
    os.utime(str(p.ws / "h.h"), (4000000000, 4000000000))
    assert p.returns() == 1
    before = p.made()
    screen = p.f9()
    assert UP_TO_DATE in screen and p.made() == before, screen


# @scenario SC-compile-48
def test_an_older_header_of_a_single_file_is_compiled(tmp_path):
    (tmp_path / "h").mkdir()
    header = tmp_path / "h" / "h.h"
    header.write_text("#define H 1\n")
    seed = '#include "%s"\nint main(void) { return H; }\n' % header

    def change(_):
        _move_an_older_file_over(header, "#define H 2\n")

    screens = _single(tmp_path, "b.c", seed, change)
    ran = gui_owner.run_tool([str(tmp_path / "ws" / "b.e")], 10).returncode
    assert ran == 2, screens[1]


BRK_FN = "int %s(void)\n{\n  return %d;\n}\n"
GDB_INTERFACES = ("cli", "mi")


# @scenario SC-compile-49
@needs("gdb")
@pytest.mark.parametrize("interface", GDB_INTERFACES)
@pytest.mark.parametrize("where", ["b.c", "sub/b.c"])
@pytest.mark.parametrize("listed", ["a.c b.c sub/b.c", "a.c sub/b.c b.c"])
def test_a_breakpoint_stops_in_the_file_it_was_set_in(tmp_path, interface, where, listed):
    """Both files have a line 3; the text on the screen tells which."""
    texts = {"b.c": BRK_FN % ("one", 1), "sub/b.c": BRK_FN % ("two", 2)}
    p = Project(tmp_path, dict(texts, **{"a.c": _main("one", "two")}), listed,
                "CMPFLAGS=\t-g\n")
    assert p.returns() == 12
    with WpeSession(str(p.ws), texts[where], filename=where,
                    env_extra={"HOME": str(p.folder.home),
                               "XWPE_GDB_INTERFACE": interface}) as s:
        s.key("\033[B\033[B", delay=0.4)
        s.key(CTRL_G, "b", delay=0.6)
        s.key(CTRL_G, "r", delay=1.0)
        assert wait_until(s, lambda: s.mark_line() == 3, BUILD_WAIT,
                          what="the stop"), "\n".join(s.display())
        screen = "\n".join(s.display())
    mine, other = ("return 1", "return 2")[::1 if where == "b.c" else -1]
    assert mine in screen and other not in screen, screen
