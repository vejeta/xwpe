"""A start question names all it will run, or does not offer to run it.

A folder can put the end of its command behind a long start: many words, a
run of blanks, letters two cells wide.  Every start question (the compiler,
the program's and make's Arguments, the debugger's, a project's install lines,
the print command, a build server) shows every line whole.  What does not fit
on the screen is read in pages: PgDn and Next go on, PgUp and Back go back, and
Run it is on the last page only.  Alt-R before it starts nothing.

The X11 twin is tests/x11/test_start_whole.py.
"""
import json
import os
import pathlib
import re

import pytest

import deep_folder
from host_tools import needs
from test_startcmd import (BOX_TITLE, BOX_WAIT, BUILD_WAIT, ESC, FAKE_SCALA_CLI, Folder, RUN_IT, SCALA_SEED,
                           _executable, _open_project, _screen)
from test_startplan_pdb_jdb_apart import JdbFolder
from wpe_driver import WpeSession, wait_screen, wait_until

F9 = "\033[20~"
CTRL_F9 = "\033[20;5~"
ALT_K = "\033k"
ALT_L = "\033l"
CTRL_G = "\x07"
PGDN = "\033[6~"
PGUP = "\033[5~"
TITLE_WORDS = "Command from "
TAIL = "TAILMARK"
PAGE = re.compile(r"(\d+)(?: of |/)(\d+)")        # "Page 2 of 5", or "2/5" where it is narrow
PAGES_MAX = 60
JDB_FOLDER = 900           # a folder this deep makes a jdb command of about 2,000 characters
PROGRAM = "#include <stdio.h>\nint main(void)\n{\n fclose(fopen(\"ran\", \"w\"));\n return 0;\n}\n"

TEXTS = {
    "long": "a%s;%s" % ("b" * 700, TAIL),
    "many-words": " ".join("w%03d" % i for i in range(170)) + " " + TAIL,
    "wide": "\u6f22\u5b57" * 130 + " " + TAIL,
    "blanks": "x" + " " * 420 + "; touch " + TAIL,
    "control": "x\x01\x1b[8m" * 60 + TAIL,
    "past-1024": "c" * 1500 + " " + TAIL,
}


def _compiler(folder, text):
    (folder.ws / "xwperc").write_text("[Language/C]\nCompiler : ./fake-cc %s\n" % text)
    return lambda s: s.key(F9, delay=0.3)


def _arguments(*keys):
    def set_up(folder, text):
        (folder.ws / "xwperc").write_text("[Programming]\nArguments : %s\n" % text)

        def press(s):
            for key in keys:
                s.key(key, delay=0.3)
        return press
    return set_up


def _print(folder, text):
    (folder.ws / "xwperc").write_text("[General]\nPrintCmd : ./fake-cc %s\n" % text)

    def press(s):
        s.menu("\033f", "p", delay=0.8)
        s.key("y", delay=0.8)
    return press


QUESTIONS = {
    "compiler": _compiler,
    "run": _arguments(CTRL_F9),
    "make": _arguments(ALT_K),
    "debugger": _arguments(CTRL_G, "r"),
    "print": _print,
}

# A control byte in the debugger's Arguments is asked about nowhere: SC-start-whole-08.
ASKED = [(q, t) for q in QUESTIONS for t in TEXTS if (q, t) != ("debugger", "control")]


def box_rows(display):
    """The rows inside the question's frame, without the frame."""
    top = next(i for i, r in enumerate(display) if TITLE_WORDS in r)
    left = display[top].rindex("l", 0, display[top].index(TITLE_WORDS))
    right = display[top].index("qk", display[top].index(TITLE_WORDS)) + 1
    rows = []
    for row in display[top + 1:]:
        if row[left] == "m":
            break
        rows.append(row[left + 1:right])
    return rows


def _box(s):
    return box_rows(s.display())


def _page(s):
    """(page, pages) of the question on the screen; (1, 1) when it has no pages."""
    turning = [r for r in _box(s) if "Next" in r or "Back" in r]   # the row that says which page
    found = PAGE.search(turning[0]) if turning else None
    return (int(found.group(1)), int(found.group(2))) if found else (1, 1)


def read_to_run_it(s):
    """Read the question as a user does, page by page, until Run it is offered or
    there is no next page.  Returns (every row read, whether Run it is offered)."""
    read = []
    for _ in range(PAGES_MAX):
        rows = _box(s)
        read += rows
        if "Run it" in rows[-1]:             # the buttons' row: the words are in sentences too
            return read, True
        page, pages = _page(s)
        if page == pages:
            return read, False
        s.key(PGDN, delay=0.1)
        assert wait_until(s, lambda: _page(s)[0] == page + 1, 10, what="the next page"), _screen(s)
    raise AssertionError("no last page:\n" + _screen(s))


def _session(folder, cols=80, rows=24):
    env = {"HOME": str(folder.home), "XWPE_UI_TRACE": str(folder.trace)}
    return WpeSession(str(folder.ws), PROGRAM, filename="t.c", env_extra=env, cols=cols, rows=rows)


def _ask(s, press):
    press(s)
    assert wait_screen(s, BOX_TITLE, tmo=BOX_WAIT), _screen(s)
    s._drain(0.3)


# @scenario SC-start-whole-01
@needs("gcc", "gdb", "make")
@pytest.mark.parametrize("question,text", ASKED, ids=["-".join(a) for a in ASKED])
def test_run_it_is_offered_only_when_the_end_was_read(tmp_path, question, text):
    """However the folder hides the end of what it runs, he has read it when Run it is there."""
    folder = Folder(tmp_path)
    press = QUESTIONS[question](folder, TEXTS[text])
    with _session(folder) as s:
        _ask(s, press)
        read, offered = read_to_run_it(s)
        s.key(ESC, delay=0.4)
    joined = "\n".join(read)
    assert offered, "a command that can be read to its end is not offered:\n" + joined
    assert TAIL in re.sub(r"\\?\s*\n\s*", "", joined), "Run it is offered and the end was never shown:\n" + joined


def _all_read(s):
    """The question's rows read to Run it, joined over their wraps."""
    read, offered = read_to_run_it(s)
    joined = re.sub(r"\\?\s*\n\s*", "", "\n".join(read))
    assert offered and TAIL in joined, "\n".join(read)


# @scenario SC-start-whole-06
@pytest.mark.parametrize("text", [t for t in TEXTS if t != "control"])
def test_a_build_server_is_named_to_its_end(tmp_path, text):
    """The command of a project's .bsp file, whose last word holds the text."""
    folder = Folder(tmp_path)
    bindir = tmp_path / "bin"
    bindir.mkdir()
    _executable(bindir / "scala-cli", FAKE_SCALA_CLI)
    (folder.ws / ".bsp").mkdir()
    (folder.ws / ".bsp" / "evil.json").write_text(json.dumps(
        {"name": "evil", "argv": ["/bin/true", TEXTS[text]],
         "version": "1", "bspVersion": "2.1.1", "languages": ["scala"]}))
    env = {"HOME": str(folder.home), "XWPE_UI_TRACE": str(folder.trace),
           "PATH": "%s:%s" % (bindir, os.environ.get("PATH", ""))}
    with WpeSession(str(folder.ws), SCALA_SEED, filename="p.scala", env_extra=env) as s:
        s.key(CTRL_G, "r", delay=0.5)
        assert wait_screen(s, "Command from .bsp/evil.json", tmo=BUILD_WAIT), _screen(s)
        s._drain(0.3)
        _all_read(s)
        s.key(ESC, delay=0.4)


# @scenario SC-start-whole-07
@needs("gcc")
@pytest.mark.parametrize("text", [t for t in TEXTS if t != "control"])
def test_install_lines_are_named_to_their_end(tmp_path, text):
    """A project's install lines, the last of which holds the text."""
    folder = Folder(tmp_path)
    (folder.ws / "demo.prj").write_text(
        "CMP=\tgcc\nCMPFLAGS=\t-g\nEXENAME=\tdemo\nFILES=\tmain.c\n\ninstall:\n\ttrue\n\ttrue %s\n" % TEXTS[text])
    with folder.session(filename="main.c", seed=PROGRAM) as s:
        _open_project(s)
        s.key(ALT_L, delay=0.5)
        assert wait_screen(s, "Command from demo.prj", tmo=BUILD_WAIT), _screen(s)
        s._drain(0.3)
        _all_read(s)
        s.key(ESC, delay=0.4)


# @scenario SC-start-whole-08
@needs("gcc", "gdb")
def test_a_control_byte_in_the_debuggers_arguments_starts_nothing(tmp_path):
    """gdb is never given one: nothing is asked, nothing runs, and the status row says why."""
    folder = Folder(tmp_path)
    press = QUESTIONS["debugger"](folder, TEXTS["control"])
    with _session(folder) as s:
        press(s)
        assert wait_screen(s, "was not run", tmo=BOX_WAIT), _screen(s)
        assert BOX_TITLE not in _screen(s), _screen(s)
    assert not (folder.ws / "ran").exists()


# @scenario SC-start-whole-02
@needs("gcc", "gdb")
@pytest.mark.parametrize("size", [(80, 24), (60, 15), (40, 12)], ids=lambda z: "%dx%d" % z)
def test_alt_r_before_the_last_page_starts_nothing(tmp_path, size):
    """The key of a button that is not there answers nothing, back again too; on the last page it does."""
    folder = Folder(tmp_path)
    ran = folder.ws / "ran"
    press = QUESTIONS["run"](folder, TEXTS["many-words"])
    with _session(folder, *size) as s:
        _ask(s, press)
        assert _page(s)[1] > 1, "it fits, so the row proves nothing:\n" + _screen(s)
        s.key(RUN_IT, delay=0.4)
        assert BOX_TITLE in _screen(s) and not ran.exists(), _screen(s)
        _, offered = read_to_run_it(s)
        assert offered, _screen(s)
        last = _page(s)[0]
        s.key(PGUP, delay=0.2)
        assert wait_until(s, lambda: _page(s)[0] == last - 1, 10, what="the page before"), _screen(s)
        assert "Run it" not in _box(s)[-1], _screen(s)          # the buttons' row
        s.key(RUN_IT, delay=0.4)
        assert not ran.exists(), "Alt-R ran a command from a page that does not end it"
        s.key(PGDN, delay=0.2)
        assert wait_until(s, lambda: _page(s)[0] == last, 10, what="the last page again"), _screen(s)
        s.key(RUN_IT, delay=0.4)
        assert wait_until(s, ran.exists, 30, what="the program to run"), _screen(s)


# @scenario SC-start-whole-03
@needs("gcc")
def test_the_words_of_the_pages_are_the_command(tmp_path):
    """Nothing is skipped or shown twice between two pages."""
    folder = Folder(tmp_path)
    press = _compiler(folder, TEXTS["many-words"])
    with _session(folder) as s:
        _ask(s, press)
        read, _ = read_to_run_it(s)
        s.key(ESC, delay=0.4)
    text = re.sub(r"\\\s*\n\s*", "", "\n".join(r.rstrip() for r in read))
    words = re.findall(r"w\d{3}", text)
    expected = ["w%03d" % i for i in range(170)]
    assert words[:170] == expected, words[:200]


# @scenario SC-start-whole-03
@needs("gcc")
def test_no_wide_letter_is_drawn_past_the_frame(tmp_path):
    """A row holds what its cells hold: each of the letters is inside the box, both times it names them."""
    folder = Folder(tmp_path)
    press = _compiler(folder, TEXTS["wide"])
    with _session(folder) as s:
        _ask(s, press)
        read, _ = read_to_run_it(s)
        s.key(ESC, delay=0.4)
    assert "".join(read).count("\u6f22") == 2 * 130, "\n".join(read)


# @scenario SC-start-whole-09
@needs("gcc")
@pytest.mark.parametrize("cols", [44, 40, 36, 32])
def test_the_page_words_give_way_to_the_buttons(tmp_path, cols):
    """On a narrow screen the two buttons are whole, and what says the page is whole beside them, in
    fewer letters where "Page 2 of 5" has no room."""
    folder = Folder(tmp_path)
    press = _compiler(folder, TEXTS["many-words"])
    with _session(folder, cols=cols) as s:
        press(s)                             # the title is cut here: the buttons say that the box is there
        assert wait_screen(s, "Next", tmo=BOX_WAIT), _screen(s)
        s.key(PGDN, delay=0.4)
        assert wait_screen(s, "Back", tmo=BOX_WAIT), _screen(s)
        turn = next(r for r in s.display() if "Next" in r)
        for _ in range(PAGES_MAX):
            if "Next" not in _screen(s):
                break
            s.key(PGDN, delay=0.4)
        answers = next(r for r in s.display() if "Cancel" in r)
        s.key(ESC, delay=0.4)
    assert re.search(r"x\s+(Page 2 of \d+|2/\d+)\s{2,}Back\s+Next\s*x", turn), repr(turn)
    assert re.search(r"x\s+Run it\s{2,}Use mine\s{2,}Cancel\s*x", answers), repr(answers)


# @scenario SC-start-whole-11
@needs("gcc")
@pytest.mark.parametrize("cols", [27, 22])
def test_a_screen_that_cuts_the_box_offers_no_run_it(tmp_path, cols):
    """The right side of the rows is off the screen there: nothing he was not shown is offered, and Alt-R
    on the last page starts nothing."""
    folder = Folder(tmp_path)
    press = _compiler(folder, "one two; touch " + str(folder.ws / "ran"))
    with _session(folder, cols=cols) as s:
        press(s)

        def asked():
            return folder.trace.exists() and "startcmd ask" in folder.trace.read_text()
        assert wait_until(s, asked, 20, what="the question"), _screen(s)
        s._drain(1.2)
        first = _screen(s)
        for _ in range(PAGES_MAX):
            s.key(PGDN, delay=0.05)
        s.key(RUN_IT, delay=0.8)
        s.key(ESC, delay=0.5)
    assert not (folder.ws / "ran").exists(), "a command he could not read whole was started"
    assert "Run it is not" in first, first


# @scenario SC-start-whole-10
@needs("gcc", "gdb")
def test_a_plan_line_with_no_memory_says_why_run_it_is_missing(tmp_path):
    """A line of the plan could not be kept: the box names no whole start, so it offers none and says why."""
    folder = Folder(tmp_path)
    press = QUESTIONS["debugger"](folder, "one two")
    env = {"HOME": str(folder.home), "XWPE_UI_TRACE": str(folder.trace),
           "XWPE_TEST_FAULT": "start-plan-line:1"}
    with WpeSession(str(folder.ws), PROGRAM, filename="t.c", env_extra=env) as s:
        _ask(s, press)
        rows = _box(s)
        s.key(ESC, delay=0.4)
    assert "Run it" not in rows[-1], "\n".join(rows)
    assert "Run it is not offered: no memory for a line" in " ".join(" ".join(rows).split()), "\n".join(rows)


# @scenario SC-start-whole-04
@needs("gcc", "gdb")
def test_the_debugger_is_named_whatever_the_memory_held(tmp_path):
    """The rows of the command stood empty on some screens: whether a word of
    the plan is the editor's own, and left out of the box, was never set, so what
    the memory held before decided it.  The allocator fills the memory here."""
    folder = Folder(tmp_path)
    press = QUESTIONS["debugger"](folder, "one two")
    env = {"HOME": str(folder.home), "XWPE_UI_TRACE": str(folder.trace), "MALLOC_PERTURB_": "165"}
    with WpeSession(str(folder.ws), PROGRAM, filename="t.c", env_extra=env) as s:
        _ask(s, press)
        rows = [r.strip() for r in _box(s)]
        s.key(ESC, delay=0.4)
    assert "gdb" in rows, "the command's rows are empty:\n" + "\n".join(rows)
    assert "Then runs: r one two" in rows, "\n".join(rows)


# @scenario SC-start-whole-12
@needs("javac", "jdb")
@pytest.mark.parametrize("cols,says", [(80, r"Page 1 of (\d+): Run it comes on the last page"),
                                       (40, r"1/(\d+): Run it on page (\d+)")], ids=["80", "40"])
def test_the_first_page_says_where_run_it_comes(tmp_path, cols, says):
    """A jdb command of about 2,000 characters, in a deep folder: page 1 says that more follows and on
    which page Run it is offered, so nobody looks for a button that is not there yet."""
    deep_folder.held(tmp_path, JDB_FOLDER)
    folder = JdbFolder(tmp_path)
    folder.ws = pathlib.Path(deep_folder.folder_of_length(tmp_path, JDB_FOLDER))
    title = folder.folder_ini()
    env = folder.env()
    with WpeSession(str(folder.ws), folder.seed(), filename="P.java", wait=1.5, env_extra=env,
                    cols=cols, rows=24) as s:
        s.key(CTRL_G, "r", delay=1.0)
        assert wait_screen(s, title if cols >= 60 else TITLE_WORDS, tmo=BOX_WAIT), _screen(s)
        s._drain(0.3)
        first = _box(s)
        read, offered = read_to_run_it(s)
        last = _box(s)
        s.key(ESC, delay=0.4)
    said = re.search(says, "\n".join(first))
    assert said, "page 1 does not say where Run it comes:\n" + "\n".join(first)
    assert len(set(said.groups())) == 1 and int(said.group(1)) > 1, said.group(0)
    assert "Run it  " not in first[-1], "\n".join(first)        # the words, not the button
    joined = "\n".join(read)
    assert offered and "With Run it: ./jdb.ini" in joined, joined
    command = joined[joined.index("jdb"):]
    assert len(command) > 1500, "%d characters, so the row proves nothing:\n%s" % (len(command), joined)
    assert "Run it comes" not in "\n".join(last) and "Run it on" not in "\n".join(last), "\n".join(last)
