"""A compiler error goes to the file it names, not to one of the same name.

Two files are called b.c, one in the folder the build works in and one in
sub/.  The jump to an error used to fall back to the name alone when the
window was not found by the name as printed, and put the user in the other
b.c; a row make printed between "Entering directory" and "Leaving directory"
was read from the folder above; and after the build, a name was looked for in
the folder the editor was started in first.

make is real and each row it "compiles" is one it echoes.  Where the jump
went is read from disk: a letter is typed where the cursor landed and saved.

Run: WPE_BIN=$PWD/wpe tests/.venv/bin/python -m pytest -q tests/test_error_jump_folder.py
"""
import os
import shutil

import pytest

from host_tools import make_speaks, needs
from test_compile_and_messages import ALT_K, ALT_T, BUILD_WAIT, FIND_TIMEOUT, screen_text
from test_project_save_ahead import PROJECT
from test_startplan import Folder
from wpe_driver import WpeSession, wait_screen

pytestmark = needs("make")

F2 = "\033OQ"
F9 = "\033[20~"
LINES = 5
BOOM = "%s:%d:1: error: boom"
TOP, SUB, MAIN = "b.c", "sub/b.c", "t.c"


def _body(what):
    return "".join("/* %s %d */\n" % (what, n) for n in range(1, LINES + 1))


def _tree(ws, rows, sub_make=False):
    """ws with b.c, sub/b.c, a link to sub and a Makefile that prints @rows."""
    (ws / "sub").mkdir(parents=True)
    (ws / "link").symlink_to("sub")
    (ws / TOP).write_text(_body("top"))
    (ws / SUB).write_text(_body("sub"))
    echo = "".join("\t@echo '%s'\n" % row for row in rows) + "\t@false\n"
    if sub_make:
        (ws / "Makefile").write_text("all:\n\t@$(MAKE) -C sub\n")
        (ws / "sub" / "Makefile").write_text("all:\n" + echo)
    else:
        (ws / "Makefile").write_text("all:\n" + echo)


def _session(cwd, opened=(), main=MAIN):
    return WpeSession(str(cwd), "int t;\n", filename=main, args=opened, cols=120, rows=30)


def _build(w, shown="boom"):
    w.key(ALT_K, delay=0.8)
    assert wait_screen(w, shown, tmo=BUILD_WAIT), screen_text(w)
    w._drain(1.0)


def _mark(w):
    """Type a letter where the cursor is and save that window."""
    w.key("Z", delay=0.4)
    w.key(F2, delay=1.2)


def _marked(ws):
    """(file, line) of every letter typed into a b.c."""
    found = []
    for name in (TOP, SUB):
        for n, line in enumerate((ws / name).read_text().splitlines(), 1):
            if "Z" in line:
                found.append((name, n))
    return found


OPENED = {"both": (TOP, SUB), "top": (TOP,), "sub": (SUB,), "none": ()}

ONLY, TWIN = "src/a.c", "lib/a.c"
ENTERS = "make[1]: Entering directory '{ws}/%s'"
LEAVES = "make[1]: Leaving directory '{ws}/%s'"


# @scenario SC-compile-42
def test_a_window_of_the_editors_own_is_not_taken_for_a_file_of_its_name(tmp_path):
    """A row names a file called Messages: it is opened, the editor's Messages
    window is not taken for it."""
    _printed(tmp_path, ["Messages:3:1: error: boom"], files=("Messages",))
    with _session(tmp_path) as w:
        _build(w)
        _mark(w)
        screen = screen_text(w)
    assert _typed_at(tmp_path, "Messages") == [3], screen


# @scenario SC-compile-42
def test_the_folder_make_says_it_leaves_is_the_one_left(tmp_path):
    """make -j crosses the lines of two makes: the one still at work is the
    row's folder, not the one that has just left."""
    _printed(tmp_path, [ENTERS % "src", ENTERS % "lib", LEAVES % "src",
                        "a.c:3:1: error: boom", LEAVES % "lib"], files=(ONLY, TWIN))
    with _session(tmp_path, (TWIN, ONLY)) as w:
        _build(w)
        _mark(w)
        screen = screen_text(w)
    assert _typed_at(tmp_path, TWIN) == [3] and _typed_at(tmp_path, ONLY) == [], screen


def _jump_between_two(ws, env=None):
    """Build in ws with b.c and sub/b.c open; mark where the editor jumped."""
    with WpeSession(str(ws), "int t;\n", filename=MAIN, args=(TOP, SUB), cols=200, rows=30,
                    env_extra=env or {}) as w:
        _build(w)
        _mark(w)
        return screen_text(w)


# @scenario SC-compile-43
@pytest.mark.parametrize("locale", ["es_ES.utf8", "de_DE.utf8", "fr_FR.utf8", "ja_JP.utf8",
                                    "ru_RU.utf8", "zh_CN.utf8"])
def test_a_make_that_speaks_the_users_language_is_followed(tmp_path, locale):
    """The real make, in the user's language: of two files of one name, the
    error of the make of sub/ goes to the one in sub/."""
    env = make_speaks(locale)
    _tree(tmp_path, [BOOM % (TOP, 3)], sub_make=True)
    screen = _jump_between_two(tmp_path, env)
    assert _marked(tmp_path) == [(SUB, 3)], screen


# macOS' make, GNU make 3.81, as far as folders go: a make run by make says nothing of its folder unless it was asked
# with -w, which goes down to every make below it and which --no-print-directory takes back.  The folder stands between
# a back tick and a quote, and a failed recipe's line names no line of the makefile.  The work is done by the make of
# this host, and every build here fails.  ASKED stands for the letter w of MAKEFLAGS, which a make 4 drops beside --no-print-directory.
SILENT_MAKE = r"""#!/bin/sh
folder=.
before=
for word in "$@"; do
  case $word in
    -w|--print-directory) ASKED=1 ;;
    --no-print-directory) ASKED= ;;
  esac
  [ "$before" = -C ] && folder=$word
  before=$word
done
export ASKED
said=make
[ "${MAKELEVEL:-0}" -gt 0 ] && said="make[$MAKELEVEL]"
folder=$(cd "$folder" && pwd -P)
[ -n "$ASKED" ] && echo "$said: Entering directory \`$folder'"
"%s" "$@" --no-print-directory MAKE="$0" 2>&1 | sed 's/\*\*\* \[[^]]*: /*** [/'
[ -n "$ASKED" ] && echo "$said: Leaving directory \`$folder'"
exit 2
"""


def _silent_make(ws):
    """The environment of an editor on a system whose make keeps its folders to itself."""
    tools = ws / "tools"
    tools.mkdir()
    (tools / "make").write_text(SILENT_MAKE % shutil.which("make"))
    (tools / "make").chmod(0o755)
    return {"PATH": "%s:%s" % (tools, os.environ["PATH"]), "XWPE_TEST_FAULT": "make-keeps-folders:1"}


# @scenario SC-compile-43
@pytest.mark.parametrize("name, wanted", [(TOP, SUB), ("./b.c", SUB), ("../b.c", TOP)], ids=["plain", "dot", "up"])
def test_a_make_that_keeps_its_folders_to_itself_is_asked_for_them(tmp_path, name, wanted):
    """The make of macOS: of two files of one name, the error of the make of sub/ goes to the one in sub/."""
    _tree(tmp_path, [BOOM % (name, 3)], sub_make=True)
    screen = _jump_between_two(tmp_path, _silent_make(tmp_path))
    assert _marked(tmp_path) == [(wanted, 3)], screen


# The lines around a make of sub/ as other catalogues of GNU make print them.
STYLES = {
    "guillemets": ("make[1]: se entra en \u00ab\u00a0{ws}/sub\u00a0\u00bb",
                   "make[1]: se sale de \u00ab\u00a0{ws}/sub\u00a0\u00bb"),
    "bulgarian": ("gmake[1]: \u0432\u043b\u0438\u0437\u0430\u043d\u0435 \u201e{ws}/sub\u201c",
                  "gmake[1]: \u0438\u0437\u043b\u0438\u0437\u0430\u043d\u0435 \u201e{ws}/sub\u201c"),
    "chinese": ("make[1]: \u9032\u5165\u300c{ws}/sub\u300d", "make[1]: \u96e2\u958b\u300c{ws}/sub\u300d"),
    "swedish": ("make[1]: G\u00e5r till \u201d{ws}/sub\u201d", "make[1]: L\u00e4mnar \u201d{ws}/sub\u201d"),
}


# @scenario SC-compile-43
@pytest.mark.parametrize("style", sorted(STYLES))
def test_every_languages_quotes_are_read(tmp_path, style):
    enters, leaves = STYLES[style]
    _tree(tmp_path, [])
    (tmp_path / "said").write_text("".join(line.format(ws=tmp_path) + "\n" for line in
                                           (enters, BOOM % (TOP, 3), leaves)), encoding="utf-8")
    (tmp_path / "Makefile").write_text("all:\n\t@cat said\n\t@false\n")
    screen = _jump_between_two(tmp_path)
    assert _marked(tmp_path) == [(SUB, 3)], screen


# @scenario SC-compile-43
def test_a_line_of_makes_that_is_never_answered_moves_nothing(tmp_path):
    """"make[1]: '/x/sub' is up to date." names a folder but enters none."""
    _tree(tmp_path, [])
    (tmp_path / "said").write_text("make[1]: '%s/sub' is up to date.\n%s\n" % (tmp_path, BOOM % (TOP, 3)))
    (tmp_path / "Makefile").write_text("all:\n\t@cat said\n\t@false\n")
    screen = _jump_between_two(tmp_path)
    assert _marked(tmp_path) == [(TOP, 3)], screen


# @scenario SC-compile-43
@pytest.mark.parametrize("locale", [None, "es_ES.utf8"], ids=["english", "spanish"])
def test_a_make_that_runs_itself_in_its_own_folder_has_not_left_it(tmp_path, locale):
    """automake's all and all-am: make[2] enters the folder make[1] is in."""
    env = make_speaks(locale) if locale else None
    _tree(tmp_path, [], sub_make=True)
    (tmp_path / "sub" / "Makefile").write_text(
        "all:\n\t@$(MAKE) real\nreal:\n\t@echo '%s'; false\n" % (BOOM % (TOP, 3)))
    screen = _jump_between_two(tmp_path, env)
    assert _marked(tmp_path) == [(SUB, 3)], screen


# @scenario SC-compile-42
def test_a_file_gone_from_the_folder_make_named_opens_no_other_of_its_name(tmp_path):
    """sub/gen.c was removed by the build; the gen.c above is another file."""
    _tree(tmp_path, [BOOM % ("gen.c", 3)], sub_make=True)
    (tmp_path / "gen.c").write_text(_body("another"))
    with _session(tmp_path, ("gen.c",)) as w:
        _build(w)
        said = wait_screen(w, "cannot find gen.c", tmo=FIND_TIMEOUT)
        _mark(w)
        screen = screen_text(w)
    assert said, screen
    assert _typed_at(tmp_path, "gen.c") == [], screen


# A recipe of the make of sub/ that goes one folder further before it compiles,
# and ninja in sub/build naming its source from there.
FURTHER = {
    "recipe-cds": "@cd src && echo '%s'; false" % (BOOM % ("a.c", 3)),
    "ninja-in-a-build-folder": "@echo '%s'; false" % (BOOM % ("../src/a.c", 3)),
}


# @scenario SC-compile-42
@pytest.mark.parametrize("how", sorted(FURTHER))
def test_an_error_from_below_the_folder_make_named_lands_in_the_open_file(tmp_path, how):
    """The open sub/src/a.c is the only one under sub/ the row can mean; the
    lib/src/a.c beside sub/ is another file, open as well."""
    _tree(tmp_path, [], sub_make=True)
    (tmp_path / "sub" / "Makefile").write_text("all:\n\t%s\n" % FURTHER[how])
    for folder in ("lib/src", "sub/src"):
        (tmp_path / folder).mkdir(parents=True)
        (tmp_path / folder / "a.c").write_text(_body(folder))
    with _session(tmp_path, ("lib/src/a.c", "sub/src/a.c")) as w:
        _build(w)
        _mark(w)
        screen = screen_text(w)
    assert _typed_at(tmp_path, "sub/src/a.c") == [3], screen
    assert _typed_at(tmp_path, "lib/src/a.c") == [], screen


# What make says of a folder it does not enter, then the make of that folder.
ONLY_NAMED = {
    "english-up-to-date": ("make[1]: '{ws}/sub' is up to date.",
                           "make[1]: Entering directory '{ws}/sub'",
                           "make[1]: Leaving directory '{ws}/sub'"),
    "english-nothing-to-do": ("make[1]: Nothing to be done for '{ws}/sub'.",
                              "make[1]: Entering directory '{ws}/sub'",
                              "make[1]: Leaving directory '{ws}/sub'"),
    "spanish-up-to-date": ("make[1]: '{ws}/sub' est\u00e1 actualizado.",
                           "make[1]: se entra en el directorio '{ws}/sub'",
                           "make[1]: se sale del directorio '{ws}/sub'"),
}


# @scenario SC-compile-43
@pytest.mark.parametrize("said", sorted(ONLY_NAMED))
def test_a_line_that_only_names_a_folder_does_not_take_its_entering(tmp_path, said):
    named, enters, leaves = ONLY_NAMED[said]
    _tree(tmp_path, [])
    lines = (named, enters, BOOM % (TOP, 3), leaves)
    (tmp_path / "said").write_text("".join(line.format(ws=tmp_path) + "\n" for line in lines),
                                   encoding="utf-8")
    (tmp_path / "Makefile").write_text("all:\n\t@cat said\n\t@false\n")
    screen = _jump_between_two(tmp_path)
    assert _marked(tmp_path) == [(SUB, 3)], screen


LONE = 40


# @scenario SC-compile-43
def test_a_line_naming_a_folder_never_left_is_read_once(tmp_path):
    """"make[1]: '/x/sub' is up to date." many times over: the editor reads
    each row for its folder once, not the rest of Messages for each."""
    _tree(tmp_path, [])
    said = "make[1]: '%s/sub' is up to date.\n" % tmp_path
    (tmp_path / "said").write_text(said * LONE + BOOM % (TOP, 3) + "\n")
    (tmp_path / "Makefile").write_text("all:\n\t@cat said\n\t@false\n")
    trace = tmp_path / "ui.trace"
    screen = _jump_between_two(tmp_path, {"XWPE_UI_TRACE": str(trace)})
    read = trace.read_text().count("make folder ")
    assert _marked(tmp_path) == [(TOP, 3)], screen
    # Once per list, and a build reads its list more than once; following each
    # unanswered line to the end read them LONE * (LONE + 1) / 2 times a list.
    assert 0 < read <= 4 * LONE, read


def _printed(ws, lines, files=(ONLY,)):
    """@files, and a Makefile that prints @lines as they are; {ws} is ws."""
    for name in files:
        (ws / name).parent.mkdir(exist_ok=True)
        (ws / name).write_text(_body(name))
    (ws / "build").mkdir()
    (ws / "said").write_text("".join(line.format(ws=ws) + "\n" for line in lines))
    (ws / "Makefile").write_text("all:\n\t@cat said\n\t@false\n")


def _typed_at(ws, name):
    """The lines of @name a letter was typed into."""
    return [n for n, line in enumerate((ws / name).read_text().splitlines(), 1) if "Z" in line]


# Builds that print a row from a folder they do not name in a way that is read.
UNTOLD = {
    "ninja": ["ninja: Entering directory `build'", "../src/a.c:3:1: error: boom"],
    "no-folder-printed": ["../src/a.c:3:1: error: boom"],
    "gmake": ["gmake[1]: Entering directory '{ws}/src'", "a.c:3:1: error: boom",
              "gmake[1]: Leaving directory '{ws}/src'"],
    "localized": ["make[1]: se entra en el directorio '{ws}/src'", "a.c:3:1: error: boom",
                  "make[1]: se sale del directorio '{ws}/src'"],
    "no-print-directory": ["./a.c:3:1: error: boom"],
}


# @scenario SC-compile-42
@pytest.mark.parametrize("build", sorted(UNTOLD))
def test_a_row_from_an_untold_folder_lands_in_the_open_file_it_names(tmp_path, build):
    """The only open file whose path ends in the row's name is the one meant."""
    _printed(tmp_path, UNTOLD[build])
    with _session(tmp_path, (ONLY,)) as w:
        _build(w)
        _mark(w)
        screen = screen_text(w)
    assert _typed_at(tmp_path, ONLY) == [3], screen


# @scenario SC-compile-42
@pytest.mark.parametrize("opened", [(ONLY, TWIN), ()], ids=["two-such-windows", "none-open"])
def test_a_row_that_two_windows_or_none_could_be_takes_neither(tmp_path, opened):
    _printed(tmp_path, UNTOLD["no-print-directory"], files=(ONLY, TWIN))
    with _session(tmp_path, opened) as w:
        _build(w)
        said = wait_screen(w, "cannot find ./a.c", tmo=FIND_TIMEOUT)
        _mark(w)
        screen = screen_text(w)
    assert said, screen
    assert _typed_at(tmp_path, ONLY) == [] and _typed_at(tmp_path, TWIN) == [], screen


# @scenario SC-compile-42
def test_a_log_names_a_file_found_only_in_the_build_folder(tmp_path):
    """wpe -pm build.log: the log's row is looked for in the folder of the
    source as well."""
    (tmp_path / "sub").mkdir()
    (tmp_path / "sub" / "only.c").write_text(_body("only"))
    (tmp_path / "sub" / "t.c").write_text("int t;\n")
    with WpeSession(str(tmp_path), "only.c:3:1: error: boom\n", filename="build.log",
                    args=("sub/t.c", "-pm"), cols=120, rows=30) as w:
        w.key(ALT_T, delay=1.5)
        _mark(w)
        screen = screen_text(w)
    assert _typed_at(tmp_path, "sub/only.c") == [3], screen


# @scenario SC-compile-42
def test_an_error_named_through_a_link_to_a_file_lands_in_its_window(tmp_path):
    """The compiler names l.c, a link to sub/b.c, which is open with an edit:
    the jump goes to that window, not to a second copy of the file."""
    _tree(tmp_path, [BOOM % ("l.c", 3)])
    (tmp_path / "l.c").symlink_to(SUB)
    with WpeSession(str(tmp_path), "int t;\n", filename=MAIN, args=(SUB,), cols=120, rows=30) as w:
        w.key("\0331", delay=0.6)
        w.key("Q", delay=0.4)
        w.key("\0332", delay=0.6)
        _build(w)
        _mark(w)
        screen = screen_text(w)
    text = (tmp_path / SUB).read_text()
    assert "Q" in text and "Z" in text, screen + text


# @scenario SC-compile-42
@pytest.mark.parametrize("sub_make", [False, True], ids=["by-path", "entering"])
@pytest.mark.parametrize("opened", sorted(OPENED))
def test_an_error_in_sub_goes_to_subs_file(tmp_path, opened, sub_make):
    """The error is in sub/b.c, named with its folder or printed by the make of
    sub/: the cursor lands there whichever b.c is open."""
    _tree(tmp_path, [BOOM % (TOP if sub_make else SUB, 3)], sub_make)
    with _session(tmp_path, OPENED[opened]) as w:
        _build(w)
        _mark(w)
        screen = screen_text(w)
    assert _marked(tmp_path) == [(SUB, 3)], screen


# @scenario SC-compile-42
@pytest.mark.parametrize("name, sub_make, wanted", [
    ("./sub/b.c", False, SUB), ("sub/../b.c", False, TOP), ("link/b.c", False, SUB),
    ("../b.c", True, TOP), ("./b.c", True, SUB),
], ids=["dot", "up", "link", "sub-make-up", "sub-make-dot"])
def test_the_folder_in_the_name_is_followed(tmp_path, name, sub_make, wanted):
    """./, ../ and a link to the folder lead to the file they name."""
    _tree(tmp_path, [BOOM % (name, 3)], sub_make)
    with _session(tmp_path, OPENED["both"]) as w:
        _build(w)
        _mark(w)
        screen = screen_text(w)
    assert _marked(tmp_path) == [(wanted, 3)], screen


# @scenario SC-compile-42
def test_a_name_no_file_answers_to_says_so_and_opens_no_other(tmp_path):
    """gone/b.c is not there: the row says it cannot be found, and the open b.c
    is not taken for it."""
    _tree(tmp_path, [BOOM % ("gone/b.c", 3)])
    with _session(tmp_path, OPENED["both"]) as w:
        _build(w)
        said = wait_screen(w, "cannot find gone/b.c", tmo=FIND_TIMEOUT)
        _mark(w)
        screen = screen_text(w)
    assert said, screen
    assert _marked(tmp_path) == [], screen


# @scenario SC-compile-42
def test_alt_t_walks_on_inside_a_file_named_with_its_folder(tmp_path):
    """Two errors in sub/b.c: Alt-T from the first goes to the second, not back
    to the start of the list."""
    _tree(tmp_path, [BOOM % (SUB, 2), BOOM % (SUB, 4)])
    with _session(tmp_path, OPENED["both"]) as w:
        _build(w)
        w.key(ALT_T, delay=1.5)
        _mark(w)
        screen = screen_text(w)
    assert _marked(tmp_path) == [(SUB, 4)], screen


# @scenario SC-compile-42
def test_after_the_build_the_name_is_still_read_from_the_builds_folder(tmp_path):
    """The editor was started one folder up, which has its own sub/b.c: Alt-T,
    pressed after the build, opens the project's file."""
    ws = tmp_path / "ws"
    _tree(ws, [BOOM % (MAIN, 1), BOOM % (SUB, 3)])
    (tmp_path / "sub").mkdir()
    (tmp_path / SUB).write_text(_body("other"))
    with _session(tmp_path, main="ws/" + MAIN) as w:
        _build(w)
        w.key(ALT_T, delay=1.5)
        _mark(w)
        screen = screen_text(w)
    assert (tmp_path / SUB).read_text() == _body("other"), "the other folder's file was written:\n" + screen
    assert _marked(ws) == [(SUB, 3)], screen


# What gcc is given: its second line is the wrong one, and it prints it under
# the message with the tab as spaces.
WRONG = "int f(void)\n{\treturn nothing_of_this_name; }\n"
RIGHT = "int g(void)\n{ return 0; }\n"
OTHERS = "other files of the project"
NOTICE = "name not unique"      # beside the count of the build


def _project(ws, top, listed="b.c sub/b.c"):
    """A project of b.c and sub/b.c, whose Makefile compiles sub/b.c without
    saying in which folder."""
    folder = Folder(ws)
    (folder.ws / "sub").mkdir()
    (folder.ws / "b.c").write_text(top)
    (folder.ws / "sub" / "b.c").write_text(WRONG)
    (folder.ws / "Makefile").write_text("all:\n\t@$(MAKE) --no-print-directory -C sub\n")
    (folder.ws / "sub" / "Makefile").write_text("all:\n\t@gcc -c b.c\n")
    (folder.ws / "demo.prj").write_text(PROJECT.replace("a.c b.c", listed))
    folder.own_config("[Programming]\nProject : %s\n" % (folder.ws / "demo.prj"))
    return folder


def _make_and_type(folder):
    with folder.session(filename="t.c", seed="int t;\n", env={"LC_ALL": "C.UTF-8"}) as w:
        _build(w, shown="error:")
        screen = screen_text(w)
        _mark(w)
    return screen


# @scenario SC-compile-42
@needs("gcc")
def test_one_file_listed_twice_is_not_told_of_as_two(tmp_path):
    """FILES names b.c and ./b.c, and the compiler quotes no line."""
    folder = _project(tmp_path, WRONG, listed="b.c ./b.c")
    (folder.ws / "Makefile").write_text("all:\n\t@gcc -c b.c 2>&1 | grep error:; false\n")     # gcc and clang name the option apart
    screen = _make_and_type(folder)
    assert _typed_at(folder.ws, "b.c") == [2], screen
    assert OTHERS not in screen, screen


# @scenario SC-compile-42
@needs("gcc")
def test_the_file_the_editors_own_build_compiled_is_the_one(tmp_path):
    """F9 compiles b.c of the project itself; sub/b.c holding the same line
    is no reason to say there are others."""
    folder = _project(tmp_path, WRONG)
    with folder.session(filename="t.c", seed="int t;\n", env={"LC_ALL": "C.UTF-8"}) as w:
        w.key(F9, delay=1.0)
        assert wait_screen(w, "error:", tmo=BUILD_WAIT), screen_text(w)
        w._drain(1.0)
        screen = screen_text(w)
        _mark(w)
    assert _typed_at(folder.ws, "b.c") == [2] and _typed_at(folder.ws, "sub/b.c") == [], screen
    assert OTHERS not in screen, screen


# @scenario SC-compile-42
@needs("gcc")
def test_a_long_quoted_line_is_still_told_apart(tmp_path):
    """The wrong line is longer than the buffer a line is usually read into."""
    folder = _project(tmp_path, RIGHT)
    long = WRONG.replace("; }", "; } /* %s */" % ("word " * 300 + "end"))
    (folder.ws / "sub" / "b.c").write_text(long)
    (folder.ws / "b.c").write_text(long.replace("end */", "other */"))
    screen = _make_and_type(folder)
    assert _typed_at(folder.ws, "sub/b.c") == [2] and _typed_at(folder.ws, "b.c") == [], screen


# @scenario SC-compile-42
@needs("gcc")
def test_of_two_project_files_of_a_name_the_one_with_the_quoted_line_is_taken(tmp_path):
    folder = _project(tmp_path, RIGHT)
    screen = _make_and_type(folder)
    assert _typed_at(folder.ws, "sub/b.c") == [2] and _typed_at(folder.ws, "b.c") == [], screen
    assert OTHERS not in screen, screen


# @scenario SC-compile-42
@needs("gcc")
@pytest.mark.parametrize("listed, top, wanted", [("b.c sub/b.c", RIGHT, "sub/b.c"), ("sub/b.c", None, "sub/b.c")],
                         ids=["two-of-a-name", "one"])
def test_a_make_below_that_keeps_quiet_is_looked_for_in_the_project(tmp_path, listed, top, wanted):
    """The editor asks the make of macOS for its folders and the first one names the build's own; the one in sub/
    was told to say nothing.  That line is no word about sub/, and the project's files are looked through."""
    folder = _project(tmp_path, RIGHT, listed=listed)
    if top is None:
        (folder.ws / "b.c").unlink()
    env = dict(_silent_make(folder.ws), LC_ALL="C.UTF-8")
    with folder.session(filename="t.c", seed="int t;\n", env=env) as w:
        _build(w, shown="error:")
        screen = screen_text(w)
        _mark(w)
    assert _typed_at(folder.ws, wanted) == [2], screen


# @scenario SC-compile-42
@needs("gcc")
def test_two_project_files_with_the_quoted_line_are_told_of(tmp_path):
    """Nothing tells them apart: the one of the build's folder, as before, and
    the status row says there is another."""
    folder = _project(tmp_path, WRONG)
    screen = _make_and_type(folder)
    assert _typed_at(folder.ws, "b.c") == [2] and _typed_at(folder.ws, "sub/b.c") == [], screen
    assert any(NOTICE in row and "1 error, 0 warnings" in row for row in screen.splitlines()), \
        "the count and the notice are not on one row:\n" + screen


# The same line 2 in two files that can both be linked: a warning.
WARNS = "int %s(void)\n{\tint unused_thing; return 0; }\n"


# @scenario SC-compile-42
@needs("gcc")
@pytest.mark.parametrize("cols", [80, 40])
def test_a_make_that_fails_after_a_warning_keeps_the_count_on_the_row(tmp_path, cols):
    """make ends the build with its own status, a long count line: the word
    about other files does not push the count off the row."""
    folder = _project(tmp_path, WARNS % "f")
    (folder.ws / "sub" / "b.c").write_text(WARNS % "g")
    (folder.ws / "sub" / "Makefile").write_text("all:\n\t@gcc -Wall -c b.c\n\t@false\n")
    env = {"LC_ALL": "C.UTF-8", "HOME": str(folder.home)}
    with WpeSession(str(folder.ws), "int t;\n", cols=cols, env_extra=env) as w:
        _build(w, shown="0 errors")           # 40 columns cut the line's middle
        rows = w.display()
    count = [row for row in rows if "0 errors, 1 warning" in row]
    assert count, "\n".join(rows)
    if cols == 80:
        assert any(NOTICE in row for row in count), "\n".join(rows)


# @scenario SC-compile-42
@needs("gcc")
def test_the_rows_of_every_file_f9_compiled_are_not_told_of_as_two(tmp_path):
    """b.c, sub/b.c and then a.c compiled by F9 itself: the warning of b.c is
    b.c's, whatever was compiled last."""
    folder = _project(tmp_path, WARNS % "f", listed="b.c sub/b.c a.c")
    (folder.ws / "sub" / "b.c").write_text(WARNS % "g")
    (folder.ws / "a.c").write_text("int main(void) { return nothing_of_this_name; }\n")
    text = (folder.ws / "demo.prj").read_text()
    (folder.ws / "demo.prj").write_text("CMPFLAGS=\t-Wall\n" + text)
    with folder.session(filename="t.c", seed="int t;\n", env={"LC_ALL": "C.UTF-8"}) as w:
        w.key(F9, delay=1.0)
        assert wait_screen(w, "Run it", tmo=BUILD_WAIT), screen_text(w)   # -Wall
        w.key("r", delay=0.8)
        assert wait_screen(w, "2 warnings", tmo=BUILD_WAIT), screen_text(w)
        w._drain(1.0)
        screen = screen_text(w)
    assert NOTICE not in screen and OTHERS not in screen, screen


# @scenario SC-compile-42
@needs("gcc")
def test_the_one_project_file_of_a_name_is_taken_from_its_folder(tmp_path):
    """The project has sub/b.c alone and the build folder no b.c at all."""
    folder = _project(tmp_path, RIGHT, listed="sub/b.c")
    (folder.ws / "b.c").unlink()
    screen = _make_and_type(folder)
    assert _typed_at(folder.ws, "sub/b.c") == [2], screen
    assert OTHERS not in screen, screen


# @scenario SC-compile-42
@needs("gcc")
def test_a_name_given_from_the_build_folder_is_taken_as_it_is(tmp_path):
    """ninja and cmake name files from the folder they build in: the compiler
    run that way names the one, and the line under the message agrees."""
    folder = _project(tmp_path, RIGHT)
    (folder.ws / "Makefile").write_text("all:\n\t@gcc -c sub/b.c -o b.o\n")
    screen = _make_and_type(folder)
    assert _typed_at(folder.ws, "sub/b.c") == [2] and _typed_at(folder.ws, "b.c") == [], screen


# @scenario SC-compile-42
@needs("gcc")
def test_a_quoted_line_no_project_file_holds_opens_none(tmp_path):
    """The make compiles lib/b.c, which the project does not list: its error
    is not one of sub/b.c."""
    folder = _project(tmp_path, RIGHT, listed="sub/b.c")
    (folder.ws / "b.c").unlink()
    (folder.ws / "sub" / "b.c").write_text(RIGHT)
    (folder.ws / "lib").mkdir()
    (folder.ws / "lib" / "b.c").write_text(WRONG)
    (folder.ws / "Makefile").write_text("all:\n\t@$(MAKE) --no-print-directory -C lib\n")
    (folder.ws / "lib" / "Makefile").write_text("all:\n\t@gcc -c b.c\n")
    screen = _make_and_type(folder)
    assert _typed_at(folder.ws, "sub/b.c") == [], screen


# @scenario SC-compile-42
@needs("gcc")
def test_one_file_reached_by_two_names_is_not_told_of_as_two(tmp_path):
    """sub/ under its own name and through a link to it."""
    folder = _project(tmp_path, RIGHT, listed="sub/b.c lnk/b.c")
    (folder.ws / "b.c").unlink()
    (folder.ws / "lnk").symlink_to("sub")
    screen = _make_and_type(folder)
    assert _typed_at(folder.ws, "sub/b.c") == [2], screen
    assert NOTICE not in screen, screen
