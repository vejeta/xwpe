"""Projects whose files are named, or found, in an ordinary but not plain way.

A name with a blank, a header in a folder of -I, a FILES line longer than one
read of the project file: each is built, changed, built again and asked what it
returns, as in test_project_objects.py.

Run: WPE_BIN=$PWD/wpe tests/.venv/bin/python -m pytest -q tests/test_project_names.py
"""
import os
import re

import pytest

import gui_owner
from host_tools import needs
from test_project_hold import (KEY_ADD, THIS_PROJECT, _add_member, _open_project, _session,
                               _wait_member_written)
from test_project_objects import (ASKS, BUILD_WAIT, ENDED, F9, INCLUDES, KINDS, LIB, UP_TO_DATE,
                                  Project, _main, _one, _wait_for)
from wpe_driver import WpeSession

pytestmark = needs("gcc")

ALT_P = "\033p"
ALT_W = "\033w"
ALT_N = "\033n"
ALT_1 = "\0331"
LONG_AGO = 1000000000           # a date before anything a row builds


def _returns(program):
    return gui_owner.run_tool([str(program)], 10).returncode


def _add_item_box(s, *keys):
    for key in keys:
        s.key(key, delay=0.6)
    _wait_for(s, re.compile("Add Files to Project"), BUILD_WAIT)


def _nothing_to_build(p):
    before = p.made()
    screen = p.f9()
    assert UP_TO_DATE in screen and p.made() == before, screen


# @scenario SC-compile-50
@pytest.mark.parametrize("kind", sorted(KINDS))
@pytest.mark.parametrize("second", ["my\\ c.c", "my\\ d/b.c"])
def test_a_source_with_a_blank_in_its_name_is_built(tmp_path, kind, second):
    p = Project(tmp_path, {"a.c": _main("one", "two"), "my b.c": _one("one", 1),
                           "my c.c": _one("two", 2), "my d/b.c": _one("two", 2)},
                "a.c my\\ b.c " + second, KINDS[kind])
    assert p.returns() == 12
    _nothing_to_build(p)
    p.write("my b.c", _one("one", 3))
    assert p.returns() == 32


# @scenario SC-compile-50
@pytest.mark.parametrize("word", ["my demo", "my\\ demo", "my demo   # what F9 makes"])
def test_a_program_with_a_blank_in_its_name_is_made(tmp_path, word):
    """As EXENAME of a project "my demo.prj", which the editor writes itself."""
    p = Project(tmp_path, {"a.c": "int main(void) { return 4; }\n"}, "a.c")
    project = p.ws / "demo.prj"
    project.write_text(project.read_text().replace("EXENAME=\tdemo", "EXENAME=\t" + word))
    screen = p.f9()
    assert (p.ws / "my demo").exists(), "%s\n%s" % (sorted(os.listdir(str(p.ws))), screen)
    assert _returns(p.ws / "my demo") == 4
    _nothing_to_build(p)


# @scenario SC-compile-50
@pytest.mark.parametrize("word", ["my lib.a", "my\\ lib.a"])
def test_a_library_with_a_blank_in_its_name_is_made(tmp_path, word):
    p = Project(tmp_path, {"a.c": _main("one"), "b.c": _one("one", 4)}, "a.c b.c",
                "LIBNAME=\t%s\n" % word)
    assert p.returns() == 4
    assert (p.ws / "my lib.a").exists(), sorted(os.listdir(str(p.ws)))
    _nothing_to_build(p)


# @scenario SC-compile-50
@pytest.mark.parametrize("name", ["my b.c", "it's.c", "a$b.c", "a\"b.c"])
def test_a_file_added_in_the_project_window_is_one_file(tmp_path, name):
    """Add Item writes the name so that F9 reads the same one."""
    (tmp_path / "home").mkdir()
    (tmp_path / "ws").mkdir()
    ws = tmp_path / "ws"
    (ws / name).write_text(_one("one", 4))
    (ws / "p.prj").write_text(THIS_PROJECT)
    with _session(ws) as s:
        _open_project(s)
        _add_member(s)
        _wait_member_written(s, ws / "p.prj", name[-3:])
    line = [l for l in (ws / "p.prj").read_text().splitlines() if l.startswith("FILES=")][0]
    (ws / "p.prj").unlink()
    p = Project(tmp_path, {"m.c": _main("one"), name: _one("one", 4)},
                line.split("=", 1)[1].strip())
    assert p.returns() == 4, line


# @scenario SC-compile-50
@pytest.mark.parametrize("second", ["-lm", "-s"])
def test_an_option_behind_a_name_is_no_part_of_it(tmp_path, second):
    """As the editors before this one read such a project."""
    p = Project(tmp_path, {"a.c": _main("one"), "b.c": _one("one", 4)}, "a.c b.c",
                "LIBNAME=\tlibx.a %s\n" % second)
    project = p.ws / "demo.prj"
    project.write_text(project.read_text().replace("EXENAME=\tdemo", "EXENAME=\tdemo " + second))
    assert p.returns() == 4
    assert (p.ws / "libx.a").exists(), sorted(os.listdir(str(p.ws)))
    _nothing_to_build(p)


# @scenario SC-compile-50
def test_a_name_that_begins_with_a_hash_is_no_comment(tmp_path):
    """A comment has a blank behind its #."""
    p = Project(tmp_path, {"a.c": "int main(void) { return 4; }\n"}, "a.c")
    project = p.ws / "demo.prj"
    project.write_text(project.read_text().replace("EXENAME=\tdemo", "EXENAME=\t#demo"))
    screen = p.f9()
    assert (p.ws / "#demo").exists(), "%s\n%s" % (sorted(os.listdir(str(p.ws))), screen)
    assert _returns(p.ws / "#demo") == 4
    _nothing_to_build(p)


def _write_by_add_item(p, last, *keys):
    """Add Item with @keys pressed in its box, until the project lists @last."""
    with p.folder.session(filename="t.c", seed="int t;\n", env={"LC_ALL": "C.UTF-8"}) as s:
        _add_item_box(s, ALT_P, "a")
        for key in keys:
            s.key(key, delay=0.6)
        _wait_for(s, re.compile("Added to project"), BUILD_WAIT)
        s.key("\r", delay=0.6)
        _wait_member_written(s, p.ws / "demo.prj", last)
    return (p.ws / "demo.prj").read_text()


# @scenario SC-compile-50
@pytest.mark.parametrize("whole", [False, True], ids=["two-files", "a-file-of-that-name"])
def test_two_names_typed_as_one_are_two_files_unless_one_has_that_name(tmp_path, whole):
    files = {"a.c": _main("one", "two"), "b.c": _one("one", 1), "c.c": _one("two", 2)}
    if whole:
        files["b.c c.c"] = _one("one", 3) + _one("two", 4)
    p = Project(tmp_path, files, "a.c")
    written = _write_by_add_item(p, "c.c", ALT_N, "b.c c.c", "\r")
    assert ("b.c\\ c.c" if whole else "b.c c.c") in written, written
    assert p.returns() == (34 if whole else 12)


# @scenario SC-compile-50
@pytest.mark.parametrize("name, said", [("gone.c", "Added to project, not on disk yet: gone.c"),
                                        ("sub/b.c", "Added to project: sub/b.c"),
                                        pytest.param("link.c", "Added to project: link.c", marks=pytest.mark.skipif(
                                            os.geteuid() == 0, reason="no folder is closed to root"))],
                         ids=["not-there", "there", "behind-a-closed-folder"])
def test_a_name_of_which_there_is_no_file_is_added_and_the_box_says_so(tmp_path, name, said):
    """Of a file in a folder closed to him nobody can tell whether it is there: nothing is said of the disk."""
    p = Project(tmp_path, {"a.c": _main(), "sub/b.c": _one("one", 1)}, "a.c")
    if name == "link.c":
        (p.ws / "closed").mkdir(mode=0)
        os.symlink("closed/c.c", str(p.ws / name))
    with p.folder.session(filename="t.c", seed="int t;\n", env={"LC_ALL": "C.UTF-8"}) as s:
        _add_item_box(s, ALT_P, "a")
        s.key(ALT_N, name, "\r", delay=0.6)
        _wait_for(s, re.compile(re.escape(said)), BUILD_WAIT)
        s.key("\r", delay=0.6)
        _wait_member_written(s, p.ws / "demo.prj", name)


# @scenario SC-compile-50
def test_a_name_typed_behind_one_the_project_has_is_added(tmp_path):
    p = Project(tmp_path, {"a.c": _main("one"), "b.c": _one("one", 1)}, "a.c")
    with p.folder.session(filename="t.c", seed="int t;\n", env={"LC_ALL": "C.UTF-8"}) as s:
        _add_item_box(s, ALT_P, "a")
        s.key(ALT_N, "a.c b.c", "\r", delay=0.6)
        _wait_for(s, re.compile("already in project"), BUILD_WAIT)
        s.key("\r", delay=0.6)
        _wait_for(s, re.compile("Added to project"), BUILD_WAIT)
        s.key("\r", delay=0.6)
        _wait_member_written(s, p.ws / "demo.prj", "b.c")
    assert "FILES=\ta.c b.c " in (p.ws / "demo.prj").read_text()
    assert p.returns() == 1


# @scenario SC-compile-50
def test_the_variables_of_an_option_stay_when_the_project_is_written(tmp_path):
    """Add Item wrote what they stood for, so a later change of them was lost."""
    lines = ["CMPFLAGS=\t-g $(INCLUDES)", "LDFLAGS=\t$(LIBS)", "LIBNAME=\t$(NAME).a"]
    p = Project(tmp_path, {"a.c": _main("one"), "b.c": INCLUDES, "inc/h.h": "#define H 1\n",
                           "0.c": "int z;\n"}, "a.c b.c",
                "INCLUDES=\t-Iinc\nLIBS=\t-lm\nNAME=\tlibx\n%s\n" % "\n".join(lines))
    assert p.returns() == 1
    written = _write_by_add_item(p, "0.c", "\r", "\r")
    assert all(line + "\n" in written for line in lines), written
    assert p.returns() == 1


# @scenario SC-compile-50
@pytest.mark.parametrize("answer, edited", [("r", False), ("u", False), ("r", True)],
                         ids=["run-it", "use-mine", "edited-under-the-window"])
def test_the_options_are_the_files_when_the_project_is_written_after_a_build(tmp_path, answer, edited):
    """Add Item after F9 wrote the words of the last command as CMPFLAGS: with
    no "\\", twice over, and after "Use mine" the user's own.  Options edited
    in the file while the project window is open are the ones F9 used."""
    flags, libraries = "-DTWO=\\\"ab\\\" -Imy\\ inc", "-L. -Lmy\\ inc"
    source = ('#ifdef TWO\n#include "h.h"\nint main(void) { return sizeof TWO + H; }\n'
              '#else\nint main(void) { return 7; }\n#endif\n')
    p = Project(tmp_path, {"m.c": source, "my inc/h.h": "#define H 1\n", "0.c": "int e;\n"},
                "m.c", "CMPFLAGS=\t%s\nLDFLAGS=\t%s\n" % (flags, libraries))
    project = p.ws / "demo.prj"
    as_built = project.read_text()
    if edited:
        project.write_text(as_built.replace(flags, "-g").replace(libraries, "-lm"))
    with p.folder.session(filename="m.c", seed=source, env={"LC_ALL": "C.UTF-8"}) as s:
        if edited:                      # the window is open and holds nothing unsaved
            s.key(ALT_W, "p", delay=0.8)
            project.write_text(as_built)
        else:
            _add_item_box(s, ALT_P, "a")
            s.key("\033", delay=0.8)    # the project window stays open under F9
        s.key(F9, delay=0.6)
        _wait_for(s, re.compile(ASKS), BUILD_WAIT)
        s.key(answer, delay=0.6)
        _wait_for(s, ENDED, BUILD_WAIT)
        _add_item_box(s, KEY_ADD)
        s.key("\r", "\r", delay=0.6)
        _wait_member_written(s, p.ws / "demo.prj", "0.c")
    assert _returns(p.ws / "demo") == {"r": 4, "u": 7}[answer]
    written = (p.ws / "demo.prj").read_text()
    assert "\t%s\n" % flags in written and "\t%s\n" % libraries in written, written


WHERE = {"-Iinc": '"h.h"', "-I inc": "<h.h>", "-iquote inc": '"h.h"', "-isystem inc": "<h.h>",
         "-include inc/h.h": None, "-Imy\\ inc": '"h.h"'}


# @scenario SC-compile-51
@pytest.mark.parametrize("flag", sorted(WHERE))
def test_a_changed_header_of_a_folder_the_compile_searches_is_compiled(tmp_path, flag):
    source = INCLUDES.replace('"h.h"', WHERE[flag]) if WHERE[flag] else INCLUDES.split("\n", 1)[1]
    header = "my inc/h.h" if "my" in flag else "inc/h.h"
    p = Project(tmp_path, {"a.c": _main("one"), "b.c": source, header: "#define H 1\n"},
                "a.c b.c", "CMPFLAGS=\t%s\n" % flag)
    assert p.returns() == 1
    p.write(header, "#define H 3\n")
    assert p.returns() == 3
    _nothing_to_build(p)


# @scenario SC-compile-51
@pytest.mark.parametrize("kind", sorted(KINDS))
def test_a_header_that_got_another_name_is_an_error_until_the_source_says_so(tmp_path, kind):
    p = Project(tmp_path, {"a.c": _main("one"), "b.c": INCLUDES, "h.h": "#define H 1\n"},
                "a.c b.c", KINDS[kind])
    assert p.returns() == 1
    os.rename(str(p.ws / "h.h"), str(p.ws / "k.h"))
    screen = p.f9()
    assert UP_TO_DATE not in screen and "0 errors" not in screen, screen
    p.write("b.c", INCLUDES.replace("h.h", "k.h"))
    assert p.returns() == 1
    _nothing_to_build(p)


# A compiler that writes h.h while it compiles a.c, once, as a generator does.
CC_THAT_WRITES_A_HEADER = ("#!/bin/sh\ncase \"$*\" in *\"-c a.c\"*) [ -s other ] && cp other h.h && "
                           ": > other;; esac\nexec gcc \"$@\"\n")


# @scenario SC-compile-51
def test_a_header_a_step_of_the_build_writes_is_compiled_in_that_build(tmp_path):
    """b.c was looked at with a.c, before the step; its object was current then."""
    p = Project(tmp_path, {"a.c": "#include \"h.h\"\n" + _main("one"), "b.c": INCLUDES,
                           "h.h": "#define H 1\n", "cc": CC_THAT_WRITES_A_HEADER}, "a.c b.c")
    (p.ws / "cc").chmod(0o755)
    project = p.ws / "demo.prj"
    project.write_text(project.read_text().replace("CMP=\tgcc", "CMP=\t./cc"))
    assert p.returns() == 1
    p.write("a.c", (p.ws / "a.c").read_text() + "/* again */\n")
    p.write("other", "#define H 3\n")
    assert p.returns() == 3
    assert (p.ws / "other").read_text() == ""


# @scenario SC-compile-51
def test_a_header_that_is_another_name_of_an_edited_source_is_compiled(tmp_path):
    """gen.h leads to b.c, which is saved after a.c was looked at."""
    main = ("#include \"gen.h\"\n#ifdef TWO\nint main(void) { return 2; }\n#else\n"
            "int main(void) { return 1; }\n#endif\n")
    p = Project(tmp_path, {"a.c": main, "b.c": "enum { B };\n"}, "a.c b.c")
    os.symlink("b.c", str(p.ws / "gen.h"))
    assert p.returns() == 1
    env = {"HOME": str(p.folder.home), "LC_ALL": "C.UTF-8"}
    with WpeSession(str(p.ws), "int t;\n", filename="t.c", args=("b.c",), env_extra=env) as s:
        s.key(ALT_1, delay=0.6)
        s.key("#define TWO", "\r", delay=0.4)
        s.key(F9, delay=1.0)
        _wait_for(s, ENDED, BUILD_WAIT)
        s._drain(0.5)
    assert (p.ws / "b.c").read_text().startswith("#define TWO\n")
    assert _returns(p.ws / "demo") == 2


# @scenario SC-compile-51
def test_a_header_dated_back_is_compiled_once(tmp_path):
    """One build, as any change of the file, and not one at every F9."""
    p = Project(tmp_path, {"a.c": _main("one"), "b.c": INCLUDES, "h.h": "#define H 1\n"}, "a.c b.c")
    assert p.returns() == 1
    os.utime(str(p.ws / "h.h"), (LONG_AGO, LONG_AGO))
    screen = p.f9()
    assert UP_TO_DATE not in screen, screen
    _nothing_to_build(p)


# @scenario SC-compile-47
@pytest.mark.parametrize("kind", sorted(KINDS))
@pytest.mark.parametrize("then", ["a.c sub/b.c", "a.c sub/b.c c.c"])
def test_a_file_that_gives_way_to_one_of_its_name_is_not_in_the_program(tmp_path, kind, then):
    """b.o of b.c is still on the disk when sub/b.c takes its place."""
    p = Project(tmp_path, {"a.c": _main("one"), "b.c": _one("one", 1), "sub/b.c": _one("one", 2),
                           "c.c": "int c;\n"}, "a.c b.c", KINDS[kind])
    assert p.returns() == 1
    p.list(then)
    assert p.returns() == 2
    _nothing_to_build(p)
    p.list("a.c b.c")
    assert p.returns() == 1


# A compiler beside which another editor takes b.o out of the library, once.
CC_WITH_ANOTHER_EDITOR = ("#!/bin/sh\ncase \"$*\" in *\"-c c.c\"*) [ -s other ] && : > other && "
                          "ar d libx.a b.o;; esac\nexec gcc \"$@\"\n")
# What the linker says of a function that is nowhere: GNU ld, Apple's ld, lld.
FUNCTION_IS_NOWHERE = re.compile(r"undefined reference|symbol\(s\) not found|undefined symbol")


# @scenario SC-compile-47
def test_a_library_another_editor_wrote_meanwhile_is_made_anew(tmp_path):
    """The build it happened in cannot be right; the next F9 is."""
    p = Project(tmp_path, {"a.c": _main("one", "two"), "b.c": _one("one", 1), "c.c": _one("two", 2),
                           "cc": CC_WITH_ANOTHER_EDITOR}, "a.c b.c c.c", LIB)
    (p.ws / "cc").chmod(0o755)
    project = p.ws / "demo.prj"
    project.write_text(project.read_text().replace("CMP=\tgcc", "CMP=\t./cc"))
    assert p.returns() == 12
    p.write("b.c", _one("one", 3))
    p.write("c.c", _one("two", 4))
    p.write("other", "waits for the compile of c.c\n")
    screen = p.f9()
    assert (p.ws / "other").read_text() == "" and FUNCTION_IS_NOWHERE.search(screen), screen
    assert p.returns() == 34
    _nothing_to_build(p)


DEEP = "/".join(["d" * 60] * 5)     # a folder whose name alone is over one read


# @scenario SC-compile-46
@pytest.mark.parametrize("folder", [DEEP, "$(DEEP)"], ids=["written-out", "a-variable"])
def test_files_longer_than_one_read_of_the_project_are_built(tmp_path, folder):
    names = ["f%d.c" % n for n in range(4)]
    files = {"%s/%s" % (DEEP, name): _one(name[:2], n) for n, name in enumerate(names)}
    files["a.c"] = _main("f3")
    p = Project(tmp_path, files, "a.c " + " ".join("%s/%s" % (folder, name) for name in names),
                LIB + "DEEP=\t%s\n" % DEEP)
    assert p.returns() == 3
    _nothing_to_build(p)
    p.write("%s/f3.c" % DEEP, _one("f3", 6))
    assert p.returns() == 6
