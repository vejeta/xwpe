"""Compile, the Messages window and the error walk, as every user meets them.

F9 builds the file in the active window, the compiler's own lines land in
Messages, and the editor puts the cursor on the line a diagnostic names.
These tests pin what already behaves: they drive the real compilers, and
assert on the editor's status row (the line the cursor is on), on the
Messages window as painted, and on the build products on disk.

Each test that needs a compiler skips itself with a message naming the
binary when it is not installed.
"""
import os
import pathlib
import re
import subprocess
import time

import pytest

import deep_folder
from host_tools import needs, require
from wpe_driver import (WAIT_SCALE, WpeSession, wait_screen, wait_until, watch_for,
                        COMPILER_LINE_TAIL, active_window_title, cols_for,
                        late_reader_c_program, paste_text, end_paste_until,
                        PASTE_LINES,
                        PASTE_BYTES_PER_LINE)

F9 = "\033[20~"            # Make: compile and link
CTRL_F9 = "\033[20;5~"     # Run
F6 = "\033[17~"            # next window
ALT_T = "\033t"            # next error
ALT_V = "\033v"            # previous error
ALT_O = "\033o"            # Options menu
ALT_C = "\033c"            # in a dialog: the Compiler field
UP = "\033[A"
ENTER = "\r"
ESC = "\033"

# A compile that finds nothing to say still needs the compiler to start;
# the slow toolchains (JVM, go, rustc) need longer.  Every wait is scaled
# by XWPE_TEST_WAIT_SCALE inside the driver.
BUILD_WAIT = 4.0
SLOW_BUILD_WAIT = 15.0
FIND_TIMEOUT = 20
SLOW_FIND_TIMEOUT = 60

# The active window shows "line:column" on its bottom border; an inactive
# window shows a plain border.
STATUS_RE = re.compile(r"^m+q[A-Z][* ]q\s+(\d+):(\d+)\s+q")


def wide_for(workdir, filename="t.c"):
    """The screen width that paints a compiler line naming ``filename`` in
    ``workdir`` whole, so the needles a test waits for are on screen however
    long the test's temporary folder is (wpe_driver.cols_for)."""
    return cols_for(os.path.join(str(workdir), filename),
                    tail=COMPILER_LINE_TAIL)


def session(workdir, src, filename):
    """A wide editor session on ``filename`` holding ``src``."""
    return WpeSession(str(workdir), src, filename=filename,
                      cols=wide_for(workdir, filename))


def need(tool):
    """Skip the test, naming the tool, when ``tool`` is not usable here or the
    job switched it off.  The tool is learned by the row's own helper, so
    this is the owner's imperative form (tests/host_tools.py, require())."""
    require(tool)


def active_position(session):
    """(line, column) the status row of the active window shows."""
    for row in session.display():
        m = STATUS_RE.match(row)
        if m:
            return int(m.group(1)), int(m.group(2))
    raise AssertionError("no status row on screen:\n" + "\n".join(session.display()))


def active_title(session):
    """The title of the active window, read by column (wpe_driver owns the
    reader: a name with a letter q in it, or a title the editor cut, has no
    pattern)."""
    return active_window_title(session.display()).text


def screen_text(session):
    return "\n".join(session.display())


def leave_error_line(session, lines=10):
    """Move the cursor of the source window up and away from the error, so a
    following jump is visible as a change of line."""
    session.key(*([UP] * lines), delay=0.2)


ONE_ERROR_C = ("#include <stdio.h>\n"
               "\n"
               "int main(void)\n"
               "{\n"
               "    int x = 1;\n"
               "    printf(\"XQ%d\\n\", x)\n"     # line 6: missing ';'
               "    return 0;\n"
               "}\n")

TWO_WARNINGS_C = ("#include <stdio.h>\n"
                  "\n"
                  "int main(void)\n"
                  "{\n"
                  "    int a = 1 / 0;\n"            # line 5: warning
                  "    int b = 2 / 0;\n"            # line 6: warning
                  "    printf(\"%d\\n\", a + b);\n"
                  "    return 0;\n"
                  "}\n")


# @scenario SC-compile-02
def test_a_fixed_error_rebuilds_and_messages_says_success(tmp_path):
    """The user adds the missing semicolon where F9 left the cursor and
    presses F9 again: Messages reports Success for the compile and for the
    link, and the object and the program exist."""
    need("gcc")
    with session(tmp_path, ONE_ERROR_C, "t.c") as w:
        w.key(F9, delay=BUILD_WAIT)
        assert wait_screen(w, "error", tmo=FIND_TIMEOUT), screen_text(w)
        line, _ = active_position(w)
        assert line == 6, "F9 did not leave the cursor on the error line:\n" + screen_text(w)
        # The jump leaves the cursor at the end of the line, after the
        # closing parenthesis, which is where the semicolon goes.
        w.key(";", delay=0.3)
        w.key(F9, delay=BUILD_WAIT)
        assert wait_screen(w, "Success", tmo=FIND_TIMEOUT), screen_text(w)
        screen = screen_text(w)
        assert w.alive()
    assert screen.count("Success") >= 2, \
        "Messages should say Success for the compile and the link:\n" + screen
    assert "error:" not in screen, "an error is still listed:\n" + screen
    assert "printf(\"XQ%d\\n\", x);" in (tmp_path / "t.c").read_text(), \
        "the fix was not saved before the build"
    assert (tmp_path / "t.o").exists() and (tmp_path / "t.e").exists(), \
        sorted(os.listdir(tmp_path))


# @scenario SC-compile-03
def test_ctrl_f9_runs_the_program_and_messages_shows_its_output(tmp_path):
    """Ctrl-F9 builds and runs: Messages frames the program's output and
    ends with its return code; the source window is untouched."""
    need("gcc")
    src = ("#include <stdio.h>\n"
           "int main(void){int n = 6 * 7; printf(\"RUN%dOK\\n\", n); return 3;}\n")
    with session(tmp_path, src, "t.c") as w:
        w.key(CTRL_F9, delay=BUILD_WAIT)
        assert wait_screen(w, "Return-Code", tmo=FIND_TIMEOUT), screen_text(w)
        screen = screen_text(w)
        assert w.alive()
    assert "RUN42OK" in screen, "the program's computed output is missing:\n" + screen
    assert "Return-Code: 3" in screen, screen
    assert "--- End output" in screen, screen
    assert (tmp_path / "t.c").read_text() == src


LATE_READER_COUNT_RE = re.compile(r"COUNT:(\d+)")
PASTE_TIMEOUT = 90                 # the Run loop forwards a paste key by key


# @scenario SC-compile-03
def test_text_pasted_before_the_run_program_reads_reaches_it_whole(tmp_path):
    """Ctrl-F9 runs a program that does not read yet; a paste larger than
    the pty holds is typed for it.  Once it reads, every byte arrives.
    With the pty master non-blocking the Run loop's write met a full pty
    and the rest of the paste was lost."""
    need("gcc")
    go = tmp_path / "go"
    with session(tmp_path, late_reader_c_program(str(go)), "p.c") as w:
        w.key(CTRL_F9, delay=BUILD_WAIT)
        assert wait_screen(w, "READY", tmo=FIND_TIMEOUT), screen_text(w)
        w.paste(paste_text(), go.touch)
        assert end_paste_until(
            w, lambda: LATE_READER_COUNT_RE.search(screen_text(w)),
            PASTE_TIMEOUT), \
            "the program should print its count:\n" + screen_text(w)
        found = LATE_READER_COUNT_RE.search(screen_text(w))
    assert int(found.group(1)) == PASTE_LINES * PASTE_BYTES_PER_LINE, \
        "the program read %s of the %d bytes pasted for it" \
        % (found.group(1), PASTE_LINES * PASTE_BYTES_PER_LINE)


# @scenario SC-compile-04
def test_a_warning_only_build_succeeds_and_alt_t_walks_the_warnings(tmp_path):
    """Warnings do not fail the build: Messages shows the warning rows and
    Success, the program is linked, and Alt-T then steps to each warning's
    line in order."""
    need("gcc")
    with session(tmp_path, TWO_WARNINGS_C, "t.c") as w:
        w.key(F9, delay=BUILD_WAIT)
        assert wait_screen(w, "Success", tmo=FIND_TIMEOUT), screen_text(w)
        assert (tmp_path / "t.e").exists(), "a warning-only build did not link"
        w.key(ALT_T, delay=1.0)
        first, _ = active_position(w)
        w.key(ALT_T, delay=1.0)
        second, _ = active_position(w)
        w.key(ALT_V, delay=1.0)
        back, _ = active_position(w)
        assert w.alive()
    assert (first, second, back) == (5, 6, 5), \
        "Alt-T / Alt-V did not walk the warnings 5 -> 6 -> 5: %r" % ((first, second, back),)


# @scenario SC-compile-07
def test_a_missing_compiler_is_named_and_nothing_hangs(tmp_path):
    """The C compiler points at a binary that does not exist: F9 shows the
    command it tried, names the binary in the error row, and the editor
    goes on taking keys."""
    # The user's own config (HOME is the session's folder): a start-folder
    # xwperc's compiler would first be asked about (tests/test_startcmd.py).
    cfg = tmp_path / ".config" / "xwpe"
    cfg.mkdir(parents=True)
    (cfg / "xwperc").write_text("[Language C]\nCompiler : nosuch_cc_for_test\n")
    with session(tmp_path, "int main(void){return 0;}\n", "t.c") as w:
        w.key(F9, delay=BUILD_WAIT)
        assert wait_screen(w, "Error at Command", tmo=FIND_TIMEOUT), screen_text(w)
        row = next(r for r in w.display() if "Error at Command" in r)
        assert "nosuch_cc_for_test" in row, row
        w.key(F6, delay=0.5)
        w.key("Z", delay=0.5)
        w.save()
        assert w.alive()
    assert (tmp_path / "t.c").read_text().startswith("Z"), \
        "the editor stopped taking keys after the failed start"


def build(w, slow=False):
    """Press F9 and give the compiler time to start; the slow toolchains
    (a JVM, go, rustc) get longer."""
    if slow:
        w.key(F9, delay=SLOW_BUILD_WAIT)
    else:
        w.key(F9, delay=BUILD_WAIT)


def assert_enter_jumps(w, needle, filename, line, slow=False):
    """After F9 has shown ``needle`` in Messages, the user moves the source
    cursor away, goes to Messages with F6 and presses Enter: the cursor of
    ``filename`` lands on ``line``."""
    timeout = FIND_TIMEOUT
    if slow:
        timeout = SLOW_FIND_TIMEOUT
    assert wait_screen(w, needle, tmo=timeout), screen_text(w)
    if active_title(w) != "Messages":
        leave_error_line(w)
        w.key(F6, delay=0.8)
    assert active_title(w) == "Messages", screen_text(w)
    w.key(ENTER, delay=1.5)
    assert active_title(w) == filename, \
        "Enter in Messages did not go to %s:\n%s" % (filename, screen_text(w))
    got, _ = active_position(w)
    assert got == line, "Enter went to line %d, not %d:\n%s" % (got, line, screen_text(w))
    assert w.alive()


# @scenario SC-compile-10
def test_cpp_error_row_jumps_to_its_line(tmp_path):
    need("g++")
    # An undeclared name is reported on its own line by gcc and clang alike
    # (a missing semicolon is not: gcc blames the next line, clang this one).
    src = "int main()\n{\n    int x = undefinedThing;\n    return x;\n}\n"
    with session(tmp_path, src, "t.cpp") as w:
        build(w)
        assert_enter_jumps(w, "error:", "t.cpp", 3)


# @scenario SC-compile-11
def test_fortran_error_row_jumps_to_its_line(tmp_path):
    need("gfortran")
    src = ("program t\n  implicit none\n  integer :: x\n"
           "  x = y + 1\n  print *, x\nend program t\n")           # line 4
    with session(tmp_path, src, "t.f90") as w:
        build(w)
        assert_enter_jumps(w, "IMPLICIT type", "t.f90", 4)


# @scenario SC-compile-14
def test_java_error_row_jumps_to_its_line(tmp_path):
    need("javac")
    src = ("public class T {\n  public static void main(String[] a) {\n"
           "    int x = undefinedThing;\n  }\n}\n")                  # line 3
    with session(tmp_path, src, "T.java") as w:
        build(w, slow=True)
        assert_enter_jumps(w, "cannot find symbol", "T.java", 3, slow=True)


# @scenario SC-compile-16
def test_rust_error_row_jumps_to_its_line(tmp_path):
    need("rustc")
    src = "fn main() {\n    let _x: i32 = \"a\";\n}\n"               # line 2
    with session(tmp_path, src, "t.rs") as w:
        build(w, slow=True)
        assert_enter_jumps(w, "mismatched types", "t.rs", 2, slow=True)


# @scenario SC-compile-17
def test_go_error_row_jumps_to_its_line(tmp_path):
    need("go")
    src = "package main\n\nfunc main() {\n\tx := undefinedThing\n\t_ = x\n}\n"   # line 4
    with session(tmp_path, src, "t.go") as w:
        build(w, slow=True)
        assert_enter_jumps(w, "undefined: undefinedThing", "t.go", 4, slow=True)


# @scenario SC-compile-18
def test_python_syntax_error_row_jumps_to_its_line(tmp_path):
    need("python3")
    src = "x = 1\n\ndef f(:\n    pass\n"                              # line 3
    with session(tmp_path, src, "t.py") as w:
        build(w)
        assert_enter_jumps(w, "SyntaxError", "t.py", 3)


# @scenario SC-compile-18
def test_a_last_error_line_with_no_line_end_is_shown_and_the_build_ends(tmp_path):
    """py_compile cannot write its cache when a plain file called __pycache__
    is in the way, and says so on one line with no final newline.  That line
    must reach Messages and the waiting line must go."""
    need("python3")
    (tmp_path / "__pycache__").write_text("in the way\n")
    with session(tmp_path, "x = 1\n", "p.py") as w:
        build(w)
        assert wait_screen(w, "__pycache__", tmo=FIND_TIMEOUT), screen_text(w)
        assert "Esc cancels" not in screen_text(w), screen_text(w)
        assert w.alive()


COBOL_ONE_ERROR = ("       IDENTIFICATION DIVISION.\n"
                   "       PROGRAM-ID. T.\n"
                   "       PROCEDURE DIVISION.\n"
                   "           DISPLAY \"HI\"\n"
                   "           MOVE 1 TO UNDEFVAR.\n"          # line 5
                   "           STOP RUN.\n")


# @scenario SC-compile-19
def test_cobol_error_row_jumps_to_its_line(tmp_path):
    need("cobc")
    with session(tmp_path, COBOL_ONE_ERROR, "t.cob") as w:
        build(w)
        assert_enter_jumps(w, "is not defined", "t.cob", 5)


def open_c_compiler_options(w):
    """Options > Compiler, then the C entry of the language list."""
    w.key(ALT_O, delay=0.6)
    w.key("c", delay=0.8)
    w.key("C", delay=0.8)
    assert "Compiler-Options" in screen_text(w), screen_text(w)


# @scenario SC-compile-21
def test_compiler_options_ok_is_used_by_the_next_f9_and_cancel_is_not(tmp_path):
    """At 80x24 the Compiler-Options dialog fits the screen; a compiler typed
    and accepted with Enter is what the next F9 runs; a compiler typed and
    abandoned with Esc changes nothing."""
    need("gcc")
    work_ok = tmp_path / "ok"
    work_cancel = tmp_path / "cancel"
    work_ok.mkdir()
    work_cancel.mkdir()
    src = "int main(void){return 0;}\n"

    with WpeSession(str(work_ok), src, filename="t.c", cols=80, rows=24) as w:
        open_c_compiler_options(w)
        rows = w.display()
        title = next(i for i, r in enumerate(rows) if "Compiler-Options" in r)
        buttons = next(i for i, r in enumerate(rows) if "Ok" in r and "Cancel" in r)
        # The buttons, then the dialog's bottom border, then the hint row.
        assert title >= 1 and buttons <= len(rows) - 3, \
            "the dialog does not fit 80x24:\n" + screen_text(w)
        w.key(ALT_C, delay=0.5)
        w.key("nosuch_cc_ok", delay=0.5)
        w.key(ENTER, delay=0.8)
        w.key(F9, delay=BUILD_WAIT)
        assert wait_screen(w, "Error at Command", tmo=FIND_TIMEOUT), screen_text(w)
        assert "nosuch_cc_ok -c" in screen_text(w), screen_text(w)

    with WpeSession(str(work_cancel), src, filename="t.c", cols=80, rows=24) as w:
        open_c_compiler_options(w)
        w.key(ALT_C, delay=0.5)
        w.key("nosuch_cc_cancel", delay=0.5)
        w.key(ESC, delay=1.0)
        w.key(F9, delay=BUILD_WAIT)
        assert wait_screen(w, "Success", tmo=FIND_TIMEOUT), screen_text(w)
        assert "nosuch_cc_cancel" not in screen_text(w), screen_text(w)
    assert (work_cancel / "t.e").exists(), "the default compiler did not build after Cancel"


# @scenario SC-compile-23
def test_f9_saves_an_unsaved_buffer_before_compiling(tmp_path):
    """The user edits and presses F9 without saving: the edit is written to
    disk first and the build compiles it (the error it introduces shows)."""
    need("gcc")
    with session(tmp_path, "int main(void){return 0;}\n", "t.c") as w:
        w.key("int bad = ;", ENTER, delay=0.2)
        w.key(F9, delay=BUILD_WAIT)
        assert wait_screen(w, "error", tmo=FIND_TIMEOUT), screen_text(w)
        screen = screen_text(w)
        assert w.alive()
    assert (tmp_path / "t.c").read_text().startswith("int bad = ;"), \
        "the unsaved edit was not written before the compile"
    assert "expected expression" in screen, \
        "the compiler did not see the edited text:\n" + screen


# ---------------------------------------------------------------------------
# What a build prints, how it runs, and how its rows are walked.
# ---------------------------------------------------------------------------

ALT_K = "\033k"           # Run > Execute Make
PGUP = "\033[5~"
CTRL_PGDN = "\033[6;5~"    # end of the buffer
FLOOD_LINES = 1000
FLOOD_ROWS = 60             # Messages then shows more than a dozen lines
FLOOD_PAGES_UP = 20         # well inside the flood, not at its first line
FLOOD_ROW_RE = re.compile(r"FLOODLINE (\d+)\b")


def scaled(seconds):
    """A wait budget stretched like every other wait in the driver."""
    return seconds * WAIT_SCALE


def flood_numbers(w):
    """The FLOODLINE numbers painted on screen, top row first."""
    found = []
    for row in w.display():
        m = FLOOD_ROW_RE.search(row)
        if m:
            found.append(int(m.group(1)))
    return found


# @scenario SC-compile-09
def test_every_line_of_a_large_build_output_reaches_messages_in_order(tmp_path):
    """A make that prints a thousand numbered lines in one burst: Messages
    holds every one of them, in the order printed.  The pump used to keep a
    partial line with its first byte overwritten and drop the next read.  The
    screen is tall: the build's closing rows, which may come after the key to
    the end, must leave numbered lines in sight."""
    makefile = "all:\n\t@seq -f 'FLOODLINE %%g' 1 %d\n\t@echo FLOOD_END\n" % FLOOD_LINES
    (tmp_path / "Makefile").write_text(makefile)
    with WpeSession(str(tmp_path), "int main(void){return 0;}\n",
                    filename="t.c", cols=wide_for(tmp_path), rows=FLOOD_ROWS) as w:
        w.key(ALT_K, delay=BUILD_WAIT)
        if active_title(w) != "Messages":
            w.key(F6, delay=0.8)
        w.key(CTRL_PGDN, delay=0.8)
        assert wait_screen(w, "FLOOD_END", tmo=FIND_TIMEOUT), screen_text(w)
        last_line, _ = active_position(w)
        tail = flood_numbers(w)
        end = screen_text(w)
        for _ in range(FLOOD_PAGES_UP):
            w.key(PGUP, delay=0.05)
        w.display()
        middle = flood_numbers(w)
        assert w.alive()
    # "make", the thousand lines and FLOOD_END come before the closing rows.
    assert last_line >= FLOOD_LINES + 2, \
        "Messages holds %d lines for %d printed" % (last_line, FLOOD_LINES + 2)
    assert tail and tail[-1] == FLOOD_LINES, "the last line is missing: %r\n%s" % (tail, end)
    for seen in (tail, middle):
        assert seen == list(range(seen[0], seen[0] + len(seen))), \
            "the lines are not consecutive: %r" % seen
    assert middle and middle[0] < tail[0], "PgUp did not reach earlier lines: %r" % middle


# @scenario SC-compile-12
def test_pascal_error_line_reaches_messages_and_enter_jumps(tmp_path):
    """fpc writes in 256-byte pieces; under a long directory the first piece
    ends inside the error line.  The whole line still reaches Messages, it
    is made a row, and the build's jump to the first error lands on the
    line it names."""
    need("fpc")
    deep_folder.tool_takes("fpc", deep_folder.FPC_PATH_LIMIT, tmp_path / "t.pas")
    src = "program t;\nbegin\n  y := 1;\nend.\n"                  # line 3
    with session(tmp_path, src, "t.pas") as w:
        w.key(F9, delay=BUILD_WAIT)
        assert wait_screen(w, "Identifier not found", tmo=FIND_TIMEOUT), \
            "the fpc error line was dropped:\n" + screen_text(w)
        assert active_title(w) == "t.pas", screen_text(w)
        line, _ = active_position(w)
        assert w.alive()
    assert line == 3, "the jump went to line %d, not 3" % line


# A make that takes a while and then produces its program.
SLOW_BUILD_SECONDS = 6
SLOW_MAKEFILE = ("all:\n\t@echo BUILD_START\n\t@sleep %s\n\t@echo BUILD_DONE\n"
                 "\t@touch prog\n")
WAITING_LINE = "building ..."
COUNT_ROW_RE = re.compile(r"\b(\d+) errors?, (\d+) warnings?\b")


def slow_build_dir(tmp_path):
    """A directory whose Makefile sleeps (scaled) before it makes ``prog``."""
    seconds = "%g" % scaled(SLOW_BUILD_SECONDS)
    (tmp_path / "Makefile").write_text(SLOW_MAKEFILE % seconds)
    return tmp_path


# @scenario SC-compile-08
def test_a_long_build_keeps_the_editor_and_esc_cancels_it(tmp_path):
    """While make sleeps, Messages shows the waiting line, the editor takes
    keys (F6 moves to the source window at once), and keys typed into
    Messages are not replayed into the file when the build ends.  Esc ends
    the build: "build cancelled", well before the make would have finished,
    and no program is produced."""
    src = "int main(void){return 0;}\n"
    slow_build_dir(tmp_path)
    with WpeSession(str(tmp_path), src, filename="t.c", cols=wide_for(tmp_path)) as w:
        start = time.time()
        w.key(ALT_K, delay=0.8)
        assert wait_screen(w, WAITING_LINE, tmo=FIND_TIMEOUT), \
            "no waiting line while the build runs:\n" + screen_text(w)
        assert active_title(w) == "Messages", screen_text(w)
        w.key("zz", delay=0.3)                  # read-only Messages: ignored
        w.key(F6, delay=0.5)
        answered = active_title(w)
        w.key(ESC, delay=0.5)
        assert wait_screen(w, "build cancelled", tmo=FIND_TIMEOUT), \
            "Esc did not cancel the build:\n" + screen_text(w)
        elapsed = time.time() - start
        w.key(F6, delay=0.5)
        if active_title(w) != "t.c":
            w.key(F6, delay=0.5)
        w.save()
        assert w.alive()
    assert answered == "t.c", "F6 during the build was not answered: %r" % answered
    assert elapsed < scaled(SLOW_BUILD_SECONDS), \
        "the build ran to its end (%.1fs) instead of stopping on Esc" % elapsed
    assert (tmp_path / "t.c").read_text() == src, \
        "keys typed during the build reached the file: %r" % (tmp_path / "t.c").read_text()
    assert not (tmp_path / "prog").exists(), "a cancelled build produced its program"


# @scenario SC-compile-08
def test_a_long_build_left_alone_ends_with_the_count_row(tmp_path):
    """The same build, left alone, runs to its end: its last output, the
    program on disk, and the row that counts errors and warnings."""
    slow_build_dir(tmp_path)
    with WpeSession(str(tmp_path), "int main(void){return 0;}\n",
                    filename="t.c", cols=wide_for(tmp_path)) as w:
        w.key(ALT_K, delay=0.8)
        assert wait_screen(w, WAITING_LINE, tmo=FIND_TIMEOUT), screen_text(w)
        assert wait_screen(w, "BUILD_DONE",
                           tmo=SLOW_BUILD_SECONDS + FIND_TIMEOUT), screen_text(w)
        assert wait_screen(w, "0 errors, 0 warnings", tmo=FIND_TIMEOUT), \
            "no count row after the build:\n" + screen_text(w)
        screen = screen_text(w)
        assert w.alive()
    assert WAITING_LINE not in screen, "the waiting line outlived the build:\n" + screen
    assert (tmp_path / "prog").exists(), "the build did not produce its program"


WAITING_SECONDS_RE = re.compile(re.escape(WAITING_LINE) + r" (\d+)s")
# Seconds the silent build must be seen counting, and how long to watch.
WAITING_ADVANCE_S = 2
WAITING_WATCH_S = 4.0
# Long enough that the watch and the Esc after it land while make still sleeps.
SILENT_BUILD_SECONDS = 20


def waiting_seconds(w):
    """The seconds the build's waiting line shows, or None when it is not on screen."""
    m = WAITING_SECONDS_RE.search(screen_text(w))
    if m:
        return int(m.group(1))
    return None


# @scenario SC-compile-08
def test_the_waiting_line_counts_seconds_while_the_build_is_silent(tmp_path):
    """The make prints its first line and then sleeps without a word: the
    waiting line keeps counting the seconds all the same, so the user sees a
    build that is alive, not a line frozen at the moment the output stopped."""
    (tmp_path / "Makefile").write_text(SLOW_MAKEFILE % ("%g" % scaled(SILENT_BUILD_SECONDS)))
    seen = []
    with WpeSession(str(tmp_path), "int main(void){return 0;}\n",
                    filename="t.c", cols=wide_for(tmp_path)) as w:
        w.key(ALT_K, delay=0.8)
        assert wait_screen(w, "BUILD_START", tmo=FIND_TIMEOUT), screen_text(w)
        def sample_the_waiting_line():
            secs = waiting_seconds(w)
            if secs is not None:
                seen.append(secs)
        watch_for(w, WAITING_WATCH_S, sample_the_waiting_line, turn_s=0.3)
        w.key(ESC, delay=0.5)
        assert wait_screen(w, "build cancelled", tmo=FIND_TIMEOUT), screen_text(w)
    assert seen, "no waiting line while the build was silent"
    assert max(seen) - min(seen) >= WAITING_ADVANCE_S, \
        "the waiting line did not count while the build was silent: %r" % sorted(set(seen))


# The mark a warning row of Messages starts with.
WARNING_MARK = "⚠ "

ERROR_AT_COLUMN_5_C = ("int main(void)\n"
                       "{\n"
                       "    undef_x = 1;\n"              # 3:5
                       "    return 0;\n"
                       "}\n")


def messages_rows(w):
    """The text rows inside the Messages frame, top first."""
    rows = w.display()
    top = next(i for i, r in enumerate(rows) if " Messages " in r)
    found = []
    for r in rows[top + 1:]:
        if not r.startswith("x"):
            break
        found.append(r.rstrip()[1:-1].rstrip())     # between the borders
    return found


# Tall enough that Messages shows a whole small build at once.
TALL = 60


def tall_session(workdir, src, filename):
    """A wide and tall editor session on ``filename`` holding ``src``."""
    return WpeSession(str(workdir), src, filename=filename,
                      cols=wide_for(workdir, filename), rows=TALL)


def last_messages_row(w):
    """The last row of Messages that holds text."""
    filled = [r for r in messages_rows(w) if r.strip()]
    assert filled, "Messages is empty:\n" + screen_text(w)
    return filled[-1].strip()


# @scenario SC-compile-01
def test_one_error_lands_on_its_column_and_messages_counts_it(tmp_path):
    """gcc names 3:5; F9 puts the cursor on line 3, column 5, and the last
    row of Messages says "1 error, 0 warnings"."""
    need("gcc")
    with tall_session(tmp_path, ERROR_AT_COLUMN_5_C, "t.c") as w:
        w.key(F9, delay=BUILD_WAIT)
        assert wait_screen(w, "1 error, 0 warnings", tmo=FIND_TIMEOUT), \
            "no count row after one error:\n" + screen_text(w)
        assert active_title(w) == "t.c", screen_text(w)
        position = active_position(w)
        last = last_messages_row(w)
        assert w.alive()
    assert position == (3, 5), "gcc says 3:5, the cursor is at %d:%d" % position
    assert last == "1 error, 0 warnings", "the count is not the last row: %r" % last


# @scenario SC-compile-04
def test_a_warning_only_build_counts_and_marks_its_warnings(tmp_path):
    """Two warnings and no error: the build succeeds, the last row says
    "0 errors, 2 warnings", and each warning row starts with the warning
    mark."""
    need("gcc")
    with tall_session(tmp_path, TWO_WARNINGS_C, "t.c") as w:
        w.key(F9, delay=BUILD_WAIT)
        assert wait_screen(w, "0 errors, 2 warnings", tmo=FIND_TIMEOUT), \
            "no count row after a warning-only build:\n" + screen_text(w)
        rows = messages_rows(w)
        last = last_messages_row(w)
        assert w.alive()
    warning_rows = [r for r in rows if "warning:" in r]
    assert len(warning_rows) == 2, "Messages rows: %r" % rows
    for r in warning_rows:
        assert r.startswith(WARNING_MARK), "a warning row is not marked: %r" % r
    assert last == "0 errors, 2 warnings", "the count is not the last row: %r" % last
    assert (tmp_path / "t.e").exists(), "a warning-only build did not link"


# @scenario SC-compile-04
def test_a_clean_build_counts_nothing(tmp_path):
    """A build with nothing to say ends with "0 errors, 0 warnings"."""
    need("gcc")
    with session(tmp_path, "int main(void){return 0;}\n", "t.c") as w:
        w.key(F9, delay=BUILD_WAIT)
        assert wait_screen(w, "0 errors, 0 warnings", tmo=FIND_TIMEOUT), \
            "no count row after a clean build:\n" + screen_text(w)
        assert w.alive()
    assert (tmp_path / "t.e").exists()


# a.c has an error on line 1, includes h.h on line 2 (an error on its line
# 3) and has another error on line 5: gcc prints a.c:1, then the include
# chain "In file included from a.c:2:" and h.h:3, then a.c:5.
INTERLEAVED_H = "/* helper header */\n\nstatic int hf(void) { return undef_h; }\n"
INTERLEAVED_A = ("int x = undef_a1;\n"
                 "#include \"h.h\"\n"
                 "int main(void)\n"
                 "{\n"
                 "    return hf() + undef_a5;\n"
                 "}\n")


def where(w):
    """(window title, line) of the active window."""
    return active_title(w), active_position(w)[0]


# @scenario SC-compile-05
def test_alt_t_walks_two_files_in_the_order_printed(tmp_path):
    """F9 lands on a.c:1; Alt-T then visits h.h:3 and a.c:5, in the order
    gcc printed them, and Alt-V steps back to h.h:3.  The include line
    a.c:2 is never a stop of its own."""
    need("gcc")
    (tmp_path / "h.h").write_text(INTERLEAVED_H)
    with session(tmp_path, INTERLEAVED_A, "a.c") as w:
        w.key(F9, delay=BUILD_WAIT)
        assert wait_screen(w, "undef_a5", tmo=FIND_TIMEOUT), screen_text(w)
        walk = [where(w)]
        w.key(ALT_T, delay=1.0)
        walk.append(where(w))
        w.key(ALT_T, delay=1.0)
        walk.append(where(w))
        w.key(ALT_V, delay=1.0)
        back = where(w)
        assert w.alive()
    assert walk == [("a.c", 1), ("h.h", 3), ("a.c", 5)], \
        "the walk did not follow the order printed: %r" % walk
    assert back == ("h.h", 3), "Alt-V did not step back to h.h:3: %r" % (back,)
    assert ("a.c", 2) not in walk + [back], "the include line was a stop: %r" % walk


def sgr_click(col, row):
    """A left press and its release at 1-based screen (col, row), SGR 1006,
    as the terminal sends them: two reports."""
    return ("\x1b[<0;%d;%dM" % (col, row), "\x1b[<0;%d;%dm" % (col, row))


# The pause between the reports of a double click: well inside the editor's
# double-click interval, as a hand makes it.
DOUBLE_CLICK_GAP = 0.03


# Clicks land inside the Messages frame, clear of its border.
CLICK_COL = 10


def screen_row_with(w, needle):
    """The 1-based screen row that shows ``needle``."""
    rows = w.display()
    return next(i for i, r in enumerate(rows) if needle in r) + 1


def built_with_warnings(w):
    """F9 on TWO_WARNINGS_C: a success, the source window back on top."""
    w.key(F9, delay=BUILD_WAIT)
    assert wait_screen(w, "0 errors, 2 warnings", tmo=FIND_TIMEOUT), screen_text(w)
    assert active_title(w) == "t.c", screen_text(w)


# @scenario SC-compile-06
def test_esc_in_messages_returns_to_the_source_at_the_line_it_left(tmp_path):
    """The user leaves the cursor on line 3 of t.c, goes to Messages with F6
    and presses Esc: t.c is active again, the cursor still on line 3."""
    need("gcc")
    with tall_session(tmp_path, TWO_WARNINGS_C, "t.c") as w:
        built_with_warnings(w)
        w.key(UP, UP, UP, delay=0.3)
        left = active_position(w)
        w.key(F6, delay=0.8)
        assert active_title(w) == "Messages", screen_text(w)
        w.key(ESC, delay=1.0)
        title = active_title(w)
        back = active_position(w)
        assert w.alive()
    assert title == "t.c", "Esc left the user in Messages"
    assert back == left, "Esc came back to %r, the cursor was at %r" % (back, left)


# @scenario SC-compile-06
def test_double_click_on_a_messages_row_jumps_to_it(tmp_path):
    """Two clicks in quick succession on the row of the warning at 6:15,
    from the source window: the cursor lands on line 6 of t.c."""
    need("gcc")
    with tall_session(tmp_path, TWO_WARNINGS_C, "t.c") as w:
        built_with_warnings(w)
        y = screen_row_with(w, "6:15: warning")
        w.key(*(sgr_click(CLICK_COL, y) + sgr_click(CLICK_COL, y)),
              delay=DOUBLE_CLICK_GAP)
        w.display(drain=1.0)
        title = active_title(w)
        line, _ = active_position(w)
        assert w.alive()
    assert title == "t.c", "the double click did not leave Messages"
    assert line == 6, "the double click went to line %d, not 6" % line


# @scenario SC-compile-06
def test_a_double_click_on_messages_a_slow_editor_takes_late_still_jumps(tmp_path):
    """The editor takes longer than a double click over each key it reads,
    as on a loaded machine: both clicks were already sent when it had served
    the first, so they are still one double click."""
    need("gcc")
    with WpeSession(str(tmp_path), TWO_WARNINGS_C, filename="t.c",
                    cols=wide_for(tmp_path, "t.c"), rows=TALL,
                    env_extra={"XWPE_TEST_FAULT": "key-slow:700"}) as w:
        built_with_warnings(w)
        y = screen_row_with(w, "6:15: warning")
        w.key(*(sgr_click(CLICK_COL, y) + sgr_click(CLICK_COL, y)),
              delay=DOUBLE_CLICK_GAP)
        assert wait_until(w, lambda: active_title(w) == "t.c", tmo=FIND_TIMEOUT), \
            "the double click did not leave Messages:\n" + screen_text(w)
        line, _ = active_position(w)
    assert line == 6, "the double click went to line %d, not 6" % line


# @scenario SC-compile-06
def test_a_key_between_two_clicks_a_slow_editor_takes_late_keeps_them_two(tmp_path):
    """Click, a cursor key, click, all typed while the editor was busy: the key
    ends the run, so the two clicks do not jump like a double click."""
    need("gcc")
    with WpeSession(str(tmp_path), TWO_WARNINGS_C, filename="t.c",
                    cols=wide_for(tmp_path, "t.c"), rows=TALL,
                    env_extra={"XWPE_TEST_FAULT": "key-slow:700"}) as w:
        built_with_warnings(w)
        y = screen_row_with(w, "6:15: warning")
        click = "".join(sgr_click(CLICK_COL, y))
        w.key(click + "\x1b[C" + click, delay=DOUBLE_CLICK_GAP)
        w.key(F6, delay=DOUBLE_CLICK_GAP)      # read after all three: out of Messages
        assert wait_until(w, lambda: active_title(w) == "t.c", tmo=FIND_TIMEOUT), \
            screen_text(w)
        line, _ = active_position(w)
    assert line == 1, "two clicks with a key between them jumped to line %d" % line


# @scenario SC-compile-06
def test_a_click_off_a_notice_box_is_acted_on_where_it_was_made(tmp_path):
    """A box nobody asked for is up: a click off it, on a Messages row, closes
    it and is given back, not taken for the double click of itself: it puts
    the Messages cursor on the row, so Enter jumps."""
    need("gcc")
    fifo = str(tmp_path / "says.fifo")
    os.mkfifo(fifo)
    env = {"XWPE_UI_TRACE": str(tmp_path / "ui.trace"),
           "XWPE_UI_HOLD": "callback-says-quiet=%s" % fifo,
           "XWPE_TEST_FAULT": "callback-says:1@1"}
    with WpeSession(str(tmp_path), TWO_WARNINGS_C, filename="t.c",
                    cols=wide_for(tmp_path, "t.c"), rows=TALL,
                    env_extra=env) as w:
        built_with_warnings(w)
        y = screen_row_with(w, "6:15: warning")
        fd = os.open(fifo, os.O_RDWR)
        os.write(fd, b"x")
        assert wait_screen(w, "said by a callback"), screen_text(w)
        os.close(fd)
        w.key("".join(sgr_click(CLICK_COL, y)), delay=DOUBLE_CLICK_GAP)
        w.key("\r", delay=DOUBLE_CLICK_GAP)
        assert wait_until(w, lambda: active_title(w) == "t.c", tmo=FIND_TIMEOUT), \
            "Enter did not leave Messages:\n" + screen_text(w)
        line, _ = active_position(w)
    assert line == 6, "the click off the box was lost: Enter went to line %d" % line


# @scenario SC-compile-06
def test_one_click_on_a_messages_row_only_moves_its_cursor(tmp_path):
    """In Messages, one click on the row of the warning at 6:15 stays in
    Messages, and so does a second click on it well after the first; Enter
    then goes to line 6, so the click had put the Messages cursor there."""
    need("gcc")
    with tall_session(tmp_path, TWO_WARNINGS_C, "t.c") as w:
        built_with_warnings(w)
        w.key(F6, delay=0.8)
        assert active_title(w) == "Messages", screen_text(w)
        y = screen_row_with(w, "6:15: warning")
        w.key(*sgr_click(CLICK_COL, y), delay=0.75)
        first = active_title(w)
        w.key(*sgr_click(CLICK_COL, y), delay=0.5)
        second = active_title(w)
        w.key(ENTER, delay=1.0)
        title = active_title(w)
        line, _ = active_position(w)
        assert w.alive()
    assert first == "Messages", "one click left Messages for %r" % first
    assert second == "Messages", "two separate clicks jumped like a double click"
    assert (title, line) == ("t.c", 6), \
        "the click did not put the Messages cursor on the row: Enter went to %s:%d" % (title, line)


# ---------------------------------------------------------------------------
# The rows a compiler prints, the project, the keys and the dialog.
# ---------------------------------------------------------------------------

UNDEF_AT_3_C = "int main(void)\n{\n    int a = undef_q;\n    return a;\n}\n"   # line 3
LONG_PATH_LENGTH = 200


def hint_row(w):
    """The bottom row of the screen: the key hints, or a status answer."""
    return w.display()[-1]


# @scenario SC-compile-24
def test_a_file_name_with_a_blank_jumps_into_that_file(tmp_path):
    """gcc names "/.../my file.c:3:13": the build's jump goes into "my file.c"
    on line 3, and no empty "file.c" is opened or written."""
    need("gcc")
    with session(tmp_path, UNDEF_AT_3_C, "my file.c") as w:
        w.key(F9, delay=BUILD_WAIT)
        assert wait_screen(w, "1 error, 0 warnings", tmo=FIND_TIMEOUT), screen_text(w)
        title = active_title(w)
        line, _ = active_position(w)
        assert w.alive()
    assert (title, line) == ("my file.c", 3), \
        "the row of 'my file.c' went to %s:%d" % (title, line)
    assert not (tmp_path / "file.c").exists(), "an empty file.c was written"


# @scenario SC-compile-24
def test_a_path_of_200_characters_makes_a_row_and_jumps(tmp_path):
    """The source lives under a path longer than 200 characters: its error
    row is made, the count says so, and the jump lands on line 3."""
    need("gcc")
    deep = pathlib.Path(deep_folder.at_least(tmp_path, LONG_PATH_LENGTH + 1,
                                             leaf="t.c"))
    with session(deep, UNDEF_AT_3_C, "t.c") as w:
        w.key(F9, delay=BUILD_WAIT)
        assert wait_screen(w, "1 error, 0 warnings", tmo=FIND_TIMEOUT), \
            "no row from a long path:\n" + screen_text(w)
        title = active_title(w)
        line, _ = active_position(w)
        assert w.alive()
    assert (title, line) == ("t.c", 3), "the jump went to %s:%d" % (title, line)


MISSING_FILE_MAKEFILE = "all:\n\t@echo 'gone.c:3:1: error: boom'\n"


# @scenario SC-compile-24
def test_a_row_naming_a_missing_file_says_so_and_creates_nothing(tmp_path):
    """make prints a row for gone.c, which does not exist: the jump says
    "cannot find gone.c" on the status row, opens no window for it, and
    nothing named gone.c appears on disk."""
    (tmp_path / "Makefile").write_text(MISSING_FILE_MAKEFILE)
    with session(tmp_path, "int main(void){return 0;}\n", "t.c") as w:
        w.key(ALT_K, delay=BUILD_WAIT)
        assert wait_screen(w, "cannot find gone.c", tmo=FIND_TIMEOUT), \
            "the missing file was not named:\n" + screen_text(w)
        status = hint_row(w)
        title = active_title(w)
        assert w.alive()
    assert "cannot find gone.c" in status, status
    assert title != "gone.c", "a window was opened for the missing file"
    assert not (tmp_path / "gone.c").exists(), "gone.c was created"


TWO_FILES_MAKEFILE = "all:\n\tgcc -c t.c u.c\n"
U_UNDEF_AT_2_C = "int f(void)\n{\n    return undef_u;\n}\n"      # error on line 3


# @scenario SC-compile-24
def test_alt_t_opens_the_second_file_of_a_build_run_in_another_directory(tmp_path):
    """wpe sub/t.c from the parent; make in sub/ compiles t.c and u.c and both
    fail.  The first jump opens t.c while the build's directory is current;
    Alt-T from the key loop, back in the parent directory, still opens
    sub/u.c on its line, because the row's relative name is looked for where
    the compiler ran."""
    need("gcc")
    sub = tmp_path / "sub"
    sub.mkdir()
    (sub / "Makefile").write_text(TWO_FILES_MAKEFILE)
    (sub / "u.c").write_text(U_UNDEF_AT_2_C)
    with WpeSession(str(tmp_path), UNDEF_AT_3_C, filename="sub/t.c",
                    cols=wide_for(tmp_path, "sub/t.c")) as w:
        w.key(ALT_K, delay=BUILD_WAIT)
        # Messages scrolls to the first error row, so that row is what is on
        # screen when the build has ended (the count row may sit below the view).
        assert wait_screen(w, "t.c:3:13: error", tmo=FIND_TIMEOUT), screen_text(w)
        # A file opened by a path keeps that path as its title.
        assert active_title(w).endswith("t.c"), screen_text(w)
        w.key(ALT_T, delay=1.5)
        title = active_title(w)
        line, _ = active_position(w)
        status = hint_row(w)
        assert w.alive()
    assert "cannot find" not in status, status
    assert title.endswith("u.c") and line == 3, \
        "Alt-T went to %s:%d instead of sub/u.c:3" % (title, line)


ABSOLUTE_TWO_FILES_MAKEFILE = "all:\n\tgcc -c $(CURDIR)/t.c $(CURDIR)/u.c\n"


# @scenario SC-compile-24
def test_alt_t_reaches_a_file_named_by_a_path_wider_than_the_window(tmp_path):
    """make compiles t.c and u.c by their full paths, more than 200
    characters under a directory with a dash in its name: each compiler
    row stays one row in Messages, so Alt-T after the first jump opens
    u.c on its line instead of finding no file in a path cut in two."""
    need("gcc")
    deep = pathlib.Path(deep_folder.at_least(tmp_path / "x-y",
                                             LONG_PATH_LENGTH + 1, leaf="t.c"))
    (deep / "Makefile").write_text(ABSOLUTE_TWO_FILES_MAKEFILE)
    (deep / "u.c").write_text(U_UNDEF_AT_2_C)
    with WpeSession(str(deep), UNDEF_AT_3_C, filename="t.c", rows=40,
                    cols=wide_for(deep)) as w:
        w.key(ALT_K, delay=BUILD_WAIT)
        assert wait_screen(w, "2 errors, 0 warnings", tmo=FIND_TIMEOUT), \
            screen_text(w)
        first = (active_title(w), active_position(w)[0])
        w.key(ALT_T, delay=1.5)
        title = active_title(w)
        line, _ = active_position(w)
        status = hint_row(w)
        assert w.alive()
    assert first == ("t.c", 3), "the first jump went to %s:%d" % first
    assert title.endswith("u.c") and line == 3, \
        "Alt-T went to %s:%d instead of u.c:3 (%s)" % (title, line, status.strip())


TITLE_FOLDER_BYTES = 120    # a folder whose path cannot fit the title of an 80 column window


# @scenario SC-compile-24
def test_a_title_cut_for_a_long_path_keeps_the_file_name(tmp_path):
    """A file in a folder whose path is longer than the title of a 80 column
    window: the title the user reads must still say which file it is.  The
    folders in front give way (`...`, `~`), the file name stays at the end;
    a frame that kept the head of the path ended the title with "..."
    where the name was.  Whether the title holds the mark is not asked: a
    name may hold "..." itself."""
    deep = deep_folder.at_least(tmp_path, TITLE_FOLDER_BYTES, leaf="t.c")
    name = os.path.relpath(os.path.join(deep, "t.c"), str(tmp_path))
    with WpeSession(str(tmp_path), UNDEF_AT_3_C, filename=name) as w:
        shown = active_window_title(w.display())
    assert shown.text.endswith("/t.c"), \
        "the title lost the file name: %r" % shown.text


PROJECT_A ="int helper(void);\nint main(void)\n{\n    return helper();\n}\n"
PROJECT_B = "int helper(void)\n{\n    return 0;\n}\n"
PROJECT_PRJ = ("CMP=\tgcc\nCMPFLAGS=\t-g\nLDFLAGS=\t\nEXENAME=\tp\n"
               "CMPSWTCH=\tgnu\n\nFILES=\ta.c b.c\n")


def project_dir(parent):
    """proj/ under ``parent`` with the project's two sources."""
    proj = parent / "proj"
    proj.mkdir()
    (proj / "a.c").write_text(PROJECT_A)
    (proj / "b.c").write_text(PROJECT_B)
    return proj


# @scenario SC-compile-20
def test_a_project_opened_from_its_parent_builds_in_its_own_directory(tmp_path):
    """wpe proj/p.prj, started in the parent: F9 compiles a.c and b.c and
    links p, all inside proj/, and no source is reported missing."""
    need("gcc")
    proj = project_dir(tmp_path)
    with WpeSession(str(tmp_path), PROJECT_PRJ, filename="proj/p.prj",
                    rows=40, cols=wide_for(tmp_path, "proj/p.prj")) as w:
        w.key(F9, delay=BUILD_WAIT)
        assert wait_screen(w, "0 errors, 0 warnings", tmo=FIND_TIMEOUT), \
            screen_text(w)
        screen = screen_text(w)
        assert w.alive()
    assert "No such file or directory" not in screen, screen
    for built in ("a.o", "b.o", "p"):
        assert (proj / built).exists(), "%s was not built in proj/:\n%s" % (built, screen)


# @scenario SC-compile-20
def test_each_project_command_is_shown_once(tmp_path):
    """Messages shows each compile and the link once: the child's own
    command line, not a second copy written before it."""
    need("gcc")
    proj = project_dir(tmp_path)
    with WpeSession(str(proj), PROJECT_PRJ, filename="p.prj",
                    rows=40, cols=wide_for(proj)) as w:
        w.key(F9, delay=BUILD_WAIT)
        assert wait_screen(w, "0 errors, 0 warnings", tmo=FIND_TIMEOUT), \
            screen_text(w)
        rows = messages_rows(w)
        assert w.alive()
    for command in ("gcc -c -g a.c -o ./a.o", "gcc -c -g b.c -o ./b.o"):
        shown = [r for r in rows if command in r]
        assert len(shown) == 1, "%r shown %d times: %r" % (command, len(shown), rows)


PROJECT_A_BROKEN = "int helper(void);\nint main(void)\n{\n    return helpr();\n}\n"   # line 4


# @scenario SC-compile-20
def test_a_project_build_stops_at_the_first_file_with_errors(tmp_path):
    """a.c fails: the build stops there, as Turbo C's did, so b.c is not
    compiled; the count names a.c's one error and the jump lands on it."""
    need("gcc")
    proj = project_dir(tmp_path)
    (proj / "a.c").write_text(PROJECT_A_BROKEN)
    with WpeSession(str(proj), PROJECT_PRJ, filename="p.prj", rows=40,
                    cols=wide_for(proj)) as w:
        w.key(F9, delay=BUILD_WAIT)
        assert wait_screen(w, "1 error, 0 warnings", tmo=FIND_TIMEOUT), screen_text(w)
        title = active_title(w)
        line, _ = active_position(w)
        assert w.alive()
    assert (title, line) == ("a.c", 4), "the jump went to %s:%d" % (title, line)
    assert not (proj / "b.o").exists(), "b.c was compiled after a.c failed"
    assert not (proj / "p").exists(), "the program was linked after a failed compile"


MAKE_ONE_ERROR = "all:\n\tgcc -c t.c\n"


MAKE_381_OUTPUT = ("t.c:3:13: error: 'undef_q' undeclared (first use in this function)\n"
                   "make: *** [all] Error 1\n")


# @scenario SC-compile-01
def test_a_make_that_names_no_makefile_line_is_not_counted_and_the_jump_stays(tmp_path):
    """GNU make 3.81, which macOS ships, ends a failed recipe with "make: ***
    [all] Error 1" and no makefile line.  A stand-in make that prints exactly
    that: the count is one error, the cursor is on the compiler's column, and
    Alt-T has no other place to go."""
    stand_in = tmp_path / "bin"
    stand_in.mkdir()
    (tmp_path / "out.txt").write_text(MAKE_381_OUTPUT)
    program = stand_in / "make"
    program.write_text("#!/bin/sh\ncat out.txt\nexit 2\n")
    program.chmod(0o755)
    (tmp_path / "Makefile").write_text("all:\n\t@false\n")
    env = {"PATH": "%s:%s" % (stand_in, os.environ["PATH"])}
    with WpeSession(str(tmp_path), UNDEF_AT_3_C, filename="t.c", cols=wide_for(tmp_path),
                    rows=24, env_extra=env) as w:
        w.key(ALT_K, delay=BUILD_WAIT)
        assert wait_screen(w, "1 error, 0 warnings", tmo=FIND_TIMEOUT), screen_text(w)
        w.key("Z", delay=0.5)
        w.key(ALT_T, delay=1.0)
        w.key("Y", delay=0.5)
        w.save()
        line = w.text().splitlines()[2]
    assert line == "    int a = YZundef_q;", line


# @scenario SC-compile-01
@needs("fact:make-names-its-line")
def test_makes_own_error_line_is_not_counted_and_the_count_is_on_the_status_row(tmp_path):
    """make prints the compiler's error and then its own "*** [Makefile:2:
    all] Error 1" line.  The count says 1 error, not 2; make's line stays a
    stop of the walk (Alt-T reaches the Makefile row); and the count is on
    the status row as well, where a short Messages window cannot hide it."""
    need("gcc")
    (tmp_path / "Makefile").write_text(MAKE_ONE_ERROR)
    with WpeSession(str(tmp_path), UNDEF_AT_3_C, filename="t.c", cols=wide_for(tmp_path),
                    rows=24) as w:
        w.key(ALT_K, delay=BUILD_WAIT)
        # Messages is four rows high here and scrolled to the error row: make's
        # own line and the count row sit below the view, which is why the count
        # is on the status row.
        assert wait_screen(w, "1 error, 0 warnings", tmo=FIND_TIMEOUT), screen_text(w)
        status = hint_row(w)
        w.key(ALT_T, delay=1.0)
        title = active_title(w)
        assert w.alive()
    assert "1 error, 0 warnings" in status, "the count is not on the status row: %r" % status
    assert title == "Makefile", "Alt-T did not reach make's own row: %s" % title


A68_ONE_ERROR = "BEGIN\n  INT x := 1;\n  print((x, yy))\nEND\n"     # line 3


# @scenario SC-compile-13
def test_algol68_error_row_jumps_to_its_line(tmp_path):
    """a68g prints the source line with its number and, under it,
    "a68g: error: 1: tag "yy" has not been declared properly ...": the
    message reaches Messages with no key pressed, a row is made, and Enter
    on it lands on line 3."""
    need("a68g")
    with session(tmp_path, A68_ONE_ERROR, "t.a68") as w:
        build(w)
        assert wait_screen(w, "has not been declared", tmo=FIND_TIMEOUT), \
            "the last a68g line was not painted:\n" + screen_text(w)
        assert_enter_jumps(w, "1 error", "t.a68", 3)


SCALA_ONE_ERROR = ("object T {\n  def main(a: Array[String]): Unit = {\n"
                   "    val x: Int = \"s\"\n  }\n}\n")              # line 3


def need_scalac(tmp_path):
    """Skip, naming scalac, unless it compiles a one-line object: a scalac
    whose libraries are incomplete prints its version and then fails every
    compile."""
    need("scalac")
    probe = tmp_path / "probe"
    probe.mkdir()
    (probe / "P.scala").write_text("object P\n")
    ran = subprocess.run(["scalac", "-d", str(probe), str(probe / "P.scala")],
                         stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL,
                         timeout=scaled(SLOW_FIND_TIMEOUT))
    if ran.returncode != 0:
        pytest.skip("no scalac: the installed one cannot compile")


# @scenario SC-compile-15
def test_scala_error_row_jumps_to_its_line(tmp_path):
    """F9 on t.scala runs scalac from the default Scala entry; Enter on its
    error row lands on line 3."""
    need_scalac(tmp_path)
    with session(tmp_path, SCALA_ONE_ERROR, "t.scala") as w:
        build(w, slow=True)
        assert wait_screen(w, "scalac", tmo=SLOW_FIND_TIMEOUT), screen_text(w)
        assert_enter_jumps(w, "1 error", "t.scala", 3, slow=True)


NO_ENTRY_LINE = "no compiler entry for .xyz; add one in Options > Compiler"


# @scenario SC-compile-15
def test_a_file_type_with_no_compiler_entry_says_how_to_add_one(tmp_path):
    """F9 on t.xyz names the extension and where to add an entry; it does
    not call the file "not a C - File"."""
    with session(tmp_path, "plain text\n", "t.xyz") as w:
        w.key(F9, delay=1.0)
        screen = screen_text(w)
        assert w.alive()
    assert NO_ENTRY_LINE in screen, screen
    assert "not a C - File" not in screen, screen


ALT_R = "\033r"            # the Run menu
ALT_M = "\033m"            # Make
ALT_U = "\033u"            # Run the program
ALT_C_KEY = "\033c"        # Compile
F9_HINT = "F9 Build"
LEGACY_ALIASES = ("Alt F9", "Alt F8", "Alt F7")


# @scenario SC-compile-22
@pytest.mark.parametrize("filename", ["t.c", "notes.txt"])
def test_the_source_hint_row_names_f9_on_80_columns(tmp_path, filename):
    """At 80 columns the bottom row of a source window names "F9 Build", and
    still shows every hint from F1 Help to Alt-X Quit whole: with a
    language server (t.c) and without one (notes.txt)."""
    with WpeSession(str(tmp_path), "int main(void){return 0;}\n",
                    filename=filename, cols=80, rows=24) as w:
        hint = hint_row(w)
        assert w.alive()
    assert F9_HINT in hint, "hint row: %r" % hint
    assert "F1 Help" in hint and "Alt-X Quit" in hint, "hint row: %r" % hint


def run_menu_rows(w):
    """The rows of the Run menu, opened with Alt-R and closed with Esc."""
    w.key(ALT_R, delay=0.8)
    rows = [r for r in w.display() if "Execute Make" in r or "Error" in r
            or "Compile" in r or "Make" in r or "Run" in r]
    w.key(ESC, delay=0.5)
    return rows


# @scenario SC-compile-22
def test_the_run_menu_shows_no_key_a_terminal_swallows(tmp_path):
    """The Run menu names Alt C, F9, Alt M, ^F9, Alt U, Alt K, Alt T and
    Alt V; Alt-F9, Alt-F8 and Alt-F7, which terminal emulators keep for
    themselves, are not shown."""
    with session(tmp_path, "int main(void){return 0;}\n", "t.c") as w:
        rows = run_menu_rows(w)
        assert w.alive()
    menu = "\n".join(rows)
    assert "Execute Make" in menu, menu
    for legacy in LEGACY_ALIASES:
        assert legacy not in menu, "the Run menu still shows %s:\n%s" % (legacy, menu)
    for key in ("Alt C", "F9", "Alt M", "^F9", "Alt U", "Alt K", "Alt T", "Alt V"):
        assert key in menu, "the Run menu does not show %s:\n%s" % (key, menu)


# @scenario SC-compile-22
def test_every_build_key_the_run_menu_shows_does_what_it_says(tmp_path):
    """Alt C compiles (t.o), Alt M and F9 make (t.e), ^F9 and Alt U run the
    program (its output and return code in Messages), Alt K runs make."""
    need("gcc")
    src = "#include <stdio.h>\nint main(void){printf(\"RANOK\\n\"); return 0;}\n"
    (tmp_path / "Makefile").write_text("all:\n\t@echo MAKE_RAN\n")
    with session(tmp_path, src, "t.c") as w:
        w.key(ALT_C_KEY, delay=BUILD_WAIT)
        assert wait_screen(w, "0 errors", tmo=FIND_TIMEOUT), screen_text(w)
        compiled = (tmp_path / "t.o").exists()
        linked_early = (tmp_path / "t.e").exists()
        w.key(ALT_M, delay=BUILD_WAIT)
        assert wait_screen(w, "Success", tmo=FIND_TIMEOUT), screen_text(w)
        made_by_alt_m = (tmp_path / "t.e").exists()
        (tmp_path / "t.e").unlink()
        w.key(F9, delay=BUILD_WAIT)
        assert wait_screen(w, "0 errors", tmo=FIND_TIMEOUT), screen_text(w)
        made_by_f9 = (tmp_path / "t.e").exists()
        w.key(CTRL_F9, delay=BUILD_WAIT)
        ran_by_ctrl_f9 = wait_screen(w, "RANOK", tmo=FIND_TIMEOUT)
        w.key(F6, delay=0.5)
        w.key(ALT_U, delay=BUILD_WAIT)
        ran_by_alt_u = wait_screen(w, "Return-Code: 0", tmo=FIND_TIMEOUT)
        w.key(F6, delay=0.5)
        w.key(ALT_K, delay=BUILD_WAIT)
        made_by_alt_a = wait_screen(w, "MAKE_RAN", tmo=FIND_TIMEOUT)
        assert w.alive()
    assert compiled and not linked_early, "Alt C did not compile without linking"
    assert made_by_alt_m, "Alt M did not make the program"
    assert made_by_f9, "F9 did not make the program"
    assert ran_by_ctrl_f9, "^F9 did not run the program"
    assert ran_by_alt_u, "Alt U did not run the program"
    assert made_by_alt_a, "Alt K did not run make"


# @scenario SC-compile-25
def test_a_second_f9_says_nothing_to_build(tmp_path):
    """After a build, F9 with nothing changed starts Messages afresh with
    "nothing to build: t.e is up to date"; Alt-C says the same of t.o, and
    no "Already compiled" box opens."""
    need("gcc")
    with session(tmp_path, "int main(void){return 0;}\n", "t.c") as w:
        w.key(F9, delay=BUILD_WAIT)
        assert wait_screen(w, "0 errors, 0 warnings", tmo=FIND_TIMEOUT), screen_text(w)
        w.key(F9, delay=1.5)
        assert wait_screen(w, "nothing to build: t.e is up to date",
                           tmo=FIND_TIMEOUT), screen_text(w)
        after_f9 = screen_text(w)
        w.key(ALT_C_KEY, delay=1.5)
        assert wait_screen(w, "nothing to build: t.o is up to date",
                           tmo=FIND_TIMEOUT), screen_text(w)
        after_alt_c = screen_text(w)
        title = active_title(w)
        assert w.alive()
    assert "0 errors, 0 warnings" not in after_f9, \
        "the old run still stands in Messages:\n" + after_f9
    assert "Already compiled" not in after_alt_c, after_alt_c
    assert title == "t.c", "the keys did not go back to the source: %r" % title


NOTHING_TO_WALK = "no messages to walk"


# @scenario SC-compile-26
def test_alt_t_and_alt_v_with_no_list_say_no_messages_to_walk(tmp_path):
    """Before any build, Alt-T and Alt-V each answer on the status row; the
    cursor stays where it was."""
    with session(tmp_path, "int main(void){return 0;}\n", "t.c") as w:
        before = active_position(w)
        w.key(ALT_T, delay=0.8)
        after_t = hint_row(w)
        w.key("x", delay=0.5)                   # any key puts the hints back
        w.key(ALT_V, delay=0.8)
        after_v = hint_row(w)
        position = active_position(w)
        assert w.alive()
    assert NOTHING_TO_WALK in after_t, "Alt-T: %r" % after_t
    assert NOTHING_TO_WALK in after_v, "Alt-V: %r" % after_v
    assert position[0] == before[0], "the walk moved the cursor"


# @scenario SC-compile-27
def test_the_compiler_style_caption_has_its_own_row(tmp_path):
    """At 80x24 Options > Compiler shows "Compiler-Style:" on the row right
    above its GNU radio, the Start sYmbol row holds only its caption and
    its value, and the dialog fits the screen."""
    with WpeSession(str(tmp_path), "int main(void){return 0;}\n",
                    filename="t.c", cols=80, rows=24) as w:
        open_c_compiler_options(w)
        rows = w.display()
        assert w.alive()
    screen = "\n".join(rows)
    caption = next((i for i, r in enumerate(rows) if "Compiler-Style:" in r), None)
    gnu = next(i for i, r in enumerate(rows) if "GNU" in r)
    symbol = next(r for r in rows if "Start sYmbol" in r)
    assert caption is not None, "the caption is painted over:\n" + screen
    assert caption == gnu - 1, "the caption is not right above GNU:\n" + screen
    assert "Start sYmbol: :" not in screen and "main" in symbol, symbol
    buttons = next(i for i, r in enumerate(rows) if "Ok" in r and "Cancel" in r)
    assert buttons <= len(rows) - 3, "the dialog does not fit 80x24:\n" + screen


CPP_TWO_WARNINGS = ("#include <cstdio>\n"
                    "\n"
                    "int main()\n"
                    "{\n"
                    "    int a = 1 / 0;\n"                 # line 5: warning
                    "    int b = 2 / 0;\n"                 # line 6: warning
                    "    std::printf(\"%d\\n\", a + b);\n"
                    "    return 0;\n"
                    "}\n")


# @scenario SC-compile-04
def test_a_cpp_warning_only_build_counts_and_marks_its_warnings(tmp_path):
    """The same count and marks in a second language: g++ with two
    warnings ends with "0 errors, 2 warnings", each warning row marked, and
    the program linked."""
    need("g++")
    with tall_session(tmp_path, CPP_TWO_WARNINGS, "t.cpp") as w:
        w.key(F9, delay=BUILD_WAIT)
        assert wait_screen(w, "0 errors, 2 warnings", tmo=FIND_TIMEOUT), \
            "no count row after a g++ warning-only build:\n" + screen_text(w)
        rows = messages_rows(w)
        last = last_messages_row(w)
        assert w.alive()
    warning_rows = [r for r in rows if "warning:" in r]
    assert len(warning_rows) == 2, "Messages rows: %r" % rows
    for r in warning_rows:
        assert r.startswith(WARNING_MARK), "a warning row is not marked: %r" % r
    assert last == "0 errors, 2 warnings", "the count is not the last row: %r" % last
    assert (tmp_path / "t.e").exists(), "a warning-only build did not link"

