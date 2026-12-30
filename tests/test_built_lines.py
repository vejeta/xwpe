"""The debugger runs the text the program was built from; the editor shows the
edited one.  After lines are put in or taken out during a session, the marks,
the breakpoints and Go to cursor mean the lines the user sees.

Every row asks the program where it stands (what it has written so far), not
only the mark."""
import os

import pytest

import test_debugger_integration as dbg
import test_lsp_on_the_loop as lsp
from wpe_driver import WpeSession

CTRL_G = dbg.CTRL_G
CTRL_U = "\x15"
CTRL_Y = "\x19"
F4 = dbg.F4
F8 = dbg.F8
END, HOME = "\033OF", "\033OH"

PROG = (
    "#include <stdio.h>\n"
    "static void say(const char *s)\n"
    '{ FILE *f = fopen("out.txt", "a");\n'
    " fputs(s, f); fclose(f); }\n"
    "int main(void)\n"
    "{\n"
    ' say("one\\n");\n'
    ' say("two\\n");\n'
    ' say("three\\n");\n'
    ' say("four\\n");\n'
    ' say("five\\n");\n'
    ' say("six\\n");\n'
    " return 0;\n"
    "}\n"
)
ONE, FOUR, FIVE, SIX = 7, 10, 11, 12
TO_THREE = "one\ntwo\nthree\n"
NOT_RUNNING = "is not in the running program"
NEW_LINE = "is new: it stops there when you run the program again"
STOP_GONE = "Stopped at a line you took out"


def _written(tmp_path):
    try:
        return (tmp_path / "out.txt").read_text()
    except FileNotFoundError:
        return ""


def _session(tmp_path, interface="cli"):
    dbg._need("gcc", "gdb")
    return WpeSession(str(tmp_path), PROG, filename="p.c", wait=1.5,
                      env_extra={dbg.GDB_INTERFACE_ENV: interface})


def _mark_at(w, line):
    dbg._go_to_line(w, line)
    w.key(CTRL_G, "b", delay=0.5)


def _stands(w, tmp_path, line, text, start_s=None):
    """The program has written @text and the current-line mark is on @line."""
    assert dbg._wait_for(
        w, lambda: dbg._mark_line(w) == line and _written(tmp_path) == text,
        start_s or dbg.STEP_TIMEOUT_S), \
        "expected a stop on line %d with %r written; mark %s, written %r:\n%s" \
        % (line, text, dbg._mark_line(w), _written(tmp_path), dbg._screen(w))


def _says(w, words):
    assert dbg._status_row_says(w, words, dbg.STEP_TIMEOUT_S), \
        "the status row should say %r:\n%s" % (words, dbg._screen(w))


def _run_to(w, tmp_path, line, text=""):
    w.key(CTRL_G, "r", delay=0.5)
    _stands(w, tmp_path, line, text, dbg.START_TIMEOUT_S)


def _stop_with_marks(w, tmp_path, *marks):
    for line in marks:
        _mark_at(w, line)
    _run_to(w, tmp_path, marks[0])


def _put_in_above(w, line, count=2):
    dbg._go_to_line(w, line)
    for _ in range(count):
        w.key("\r", delay=0.3)


def _go_on(w):
    w.key(CTRL_G, "r", delay=0.5)


@pytest.mark.parametrize("interface", dbg.GDB_INTERFACES)
def test_continue_after_lines_put_in_above_stops_where_he_marked(tmp_path,
                                                                 interface):
    with _session(tmp_path, interface) as w:
        _stop_with_marks(w, tmp_path, ONE, FOUR)
        _put_in_above(w, ONE)
        _go_on(w)
        _stands(w, tmp_path, FOUR + 2, TO_THREE)


def test_the_mark_of_the_stop_moves_with_its_line(tmp_path):
    with _session(tmp_path) as w:
        _stop_with_marks(w, tmp_path, ONE)
        _put_in_above(w, ONE)
        assert dbg._wait_for(w, lambda: dbg._mark_line(w) == ONE + 2,
                             dbg.STEP_TIMEOUT_S), dbg._screen(w)


def test_the_line_of_the_stop_taken_out_marks_no_line(tmp_path):
    with _session(tmp_path) as w:
        _stop_with_marks(w, tmp_path, ONE)
        dbg._go_to_line(w, ONE)
        w.key(CTRL_Y, delay=0.5)
        _says(w, STOP_GONE)
        assert dbg._mark_line(w) is None, dbg._screen(w)


def test_the_mark_of_the_stop_goes_up_with_its_line_joined(tmp_path):
    with _session(tmp_path) as w:
        _stop_with_marks(w, tmp_path, ONE)
        dbg._go_to_line(w, ONE)
        w.key("\x7f", delay=0.5)                # Backspace at its start
        assert dbg._wait_for(w, lambda: dbg._mark_line(w) == ONE - 1,
                             dbg.STEP_TIMEOUT_S), dbg._screen(w)


def test_the_line_itself_deleted_stops_nowhere_else(tmp_path):
    with _session(tmp_path) as w:
        _stop_with_marks(w, tmp_path, ONE, FOUR)
        dbg._go_to_line(w, FOUR)
        w.key(CTRL_Y, delay=0.5)
        _go_on(w)
        assert dbg._wait_for(
            w, lambda: _written(tmp_path).endswith("six\n")
            and dbg._mark_line(w) is None, dbg.STEP_TIMEOUT_S), \
            "written %r, mark %s:\n%s" % (_written(tmp_path),
                                          dbg._mark_line(w), dbg._screen(w))


def test_the_line_itself_edited_still_stops_there(tmp_path):
    with _session(tmp_path) as w:
        _stop_with_marks(w, tmp_path, ONE, FOUR)
        _put_in_above(w, ONE)
        dbg._go_to_line(w, FOUR + 2)
        w.key("/**/", delay=0.5)
        _go_on(w)
        _stands(w, tmp_path, FOUR + 2, TO_THREE)


def test_a_copy_of_the_marked_line_above_it_does_not_take_the_stop(tmp_path):
    with _session(tmp_path) as w:
        _stop_with_marks(w, tmp_path, ONE, FOUR)
        _put_in_above(w, FOUR, 1)
        dbg._go_to_line(w, FOUR)
        w.key(' say("four\\n");', delay=0.5)
        _go_on(w)
        _stands(w, tmp_path, FOUR + 1, TO_THREE)


def test_undo_gives_the_line_its_place_back(tmp_path):
    with _session(tmp_path) as w:
        _stop_with_marks(w, tmp_path, ONE, FOUR)
        dbg._go_to_line(w, FOUR - 1)
        for _ in range(3):
            w.key(CTRL_Y, delay=0.3)
        for _ in range(3):
            w.key(CTRL_U, delay=0.3)
        _go_on(w)
        _stands(w, tmp_path, FOUR, TO_THREE)


def test_an_edit_before_there_is_any_mark_of_its_own(tmp_path):
    with _session(tmp_path) as w:
        _stop_with_marks(w, tmp_path, ONE)
        w.key(CTRL_G, "b", delay=0.5)           # no mark left at all
        _put_in_above(w, ONE)
        _mark_at(w, SIX + 2)
        _go_on(w)
        _stands(w, tmp_path, SIX + 2, TO_THREE + "four\nfive\n")


@pytest.mark.parametrize("interface", dbg.GDB_INTERFACES)
def test_go_to_cursor_after_an_edit(tmp_path, interface):
    with _session(tmp_path, interface) as w:
        _stop_with_marks(w, tmp_path, ONE)
        _put_in_above(w, ONE)
        dbg._go_to_line(w, SIX + 2)
        w.key(F4, delay=0.5)
        _stands(w, tmp_path, SIX + 2, TO_THREE + "four\nfive\n")


def test_go_to_cursor_on_a_new_line_says_so(tmp_path):
    """The line is not run to, and the word about the changed source is kept
    for the next resume."""
    with _session(tmp_path) as w:
        _stop_with_marks(w, tmp_path, ONE, FOUR)
        _put_in_above(w, ONE)
        dbg._go_to_line(w, ONE)
        w.key(F4, delay=0.5)
        _says(w, "Not run: line %d %s" % (ONE, NOT_RUNNING))
        w._drain(1.0)
        assert _written(tmp_path) == "", dbg._screen(w)
        _go_on(w)
        _says(w, dbg.CHANGED_SINCE_BUILT)
        _stands(w, tmp_path, FOUR + 2, TO_THREE)


def test_a_mark_on_a_new_line_is_hollow_and_set_at_the_next_run(tmp_path):
    with _session(tmp_path) as w:
        _stop_with_marks(w, tmp_path, ONE, FOUR)
        _put_in_above(w, FIVE, 1)
        dbg._go_to_line(w, FIVE)
        w.key(' say("new\\n");', delay=0.5)
        w.key(CTRL_G, "b", delay=0.5)
        _says(w, "Line %d %s" % (FIVE, NEW_LINE))
        assert dbg._wait_for(
            w, lambda: FIVE in w.unconfirmed_breakpoint_lines(),
            dbg.HOLLOW_WAIT_S), dbg._screen(w)
        _go_on(w)
        _stands(w, tmp_path, FOUR, TO_THREE)
        _go_on(w)
        assert dbg._wait_for(w, lambda: _written(tmp_path).endswith("six\n"),
                             dbg.STEP_TIMEOUT_S), dbg._screen(w)
        assert "new" not in _written(tmp_path)
        w.key(CTRL_G, "q", delay=1.0)
        (tmp_path / "out.txt").unlink()
        _run_to(w, tmp_path, ONE)
        _go_on(w)
        _stands(w, tmp_path, FOUR, TO_THREE)
        _go_on(w)
        _stands(w, tmp_path, FIVE, TO_THREE + "four\n")


def test_after_the_session_the_marks_are_of_the_text_now(tmp_path):
    with _session(tmp_path) as w:
        _stop_with_marks(w, tmp_path, ONE, FOUR)
        _put_in_above(w, ONE)
        w.key(CTRL_G, "q", delay=1.0)
        assert dbg._wait_for(
            w, lambda: dbg._breakpoint_lines(w) == [ONE + 2, FOUR + 2],
            dbg.STEP_TIMEOUT_S), dbg._screen(w)
        _run_to(w, tmp_path, ONE + 2)
        _go_on(w)
        _stands(w, tmp_path, FOUR + 2, TO_THREE)


def test_a_step_after_an_edit_marks_the_line_that_runs(tmp_path):
    with _session(tmp_path) as w:
        _stop_with_marks(w, tmp_path, ONE)
        _put_in_above(w, ONE)
        text = ""
        for line, word in ((ONE + 3, "one\n"), (ONE + 4, "two\n"),
                           (ONE + 5, "three\n")):
            text += word
            w.key(F8, delay=0.5)
            _stands(w, tmp_path, line, text)


RUST = (
    "use std::io::Write;\n"
    "fn say(s: &str) {\n"
    "    let mut f = std::fs::OpenOptions::new().create(true).append(true)\n"
    '        .open("out.txt").unwrap();\n'
    "    f.write_all(s.as_bytes()).unwrap();\n"
    "}\n"
    "fn main() {\n"
    '    say("one\\n");\n'
    '    say("two\\n");\n'
    '    say("three\\n");\n'
    '    say("four\\n");\n'
    '    say("five\\n");\n'
    '    say("six\\n");\n'
    "}\n"
)
R_ONE, R_FOUR, R_SIX = 8, 11, 13


@pytest.mark.parametrize("resume", ["continue", "go-to-cursor"])
@pytest.mark.parametrize("adapter", ["lldb-dap", "gdb-dap"])
def test_an_adapter_is_told_and_shows_the_lines_of_the_text(tmp_path, adapter,
                                                            resume):
    case = dbg.DAP_CASES[adapter]
    dbg._need(*case["need"])
    with WpeSession(str(tmp_path), RUST, filename="main.rs", wait=2.0,
                    env_extra=dict(case["env"])) as w:
        _mark_at(w, R_ONE)
        _mark_at(w, R_FOUR)
        _go_on(w)
        _stands(w, tmp_path, R_ONE, "", case["start_s"])
        _put_in_above(w, R_ONE)
        if resume == "continue":
            _go_on(w)
            _stands(w, tmp_path, R_FOUR + 2, TO_THREE)
        else:
            dbg._go_to_line(w, R_FOUR)          # "two" now stands two lower
            w.key(F4, delay=0.5)
            _stands(w, tmp_path, R_FOUR, "one\n")


GO = (
    "package main\n"
    'import "os"\n'
    "func say(s string) {\n"
    '    f, _ := os.OpenFile("out.txt", os.O_APPEND|os.O_CREATE|os.O_WRONLY,'
    " 0644)\n"
    "    f.WriteString(s)\n"
    "    f.Close()\n"
    "}\n"
    "func main() {\n"
    '    say("one\\n")\n'
    '    say("two\\n")\n'
    '    say("three\\n")\n'
    '    say("four\\n")\n'
    "}\n"
)
G_ONE, G_FOUR = 9, 12


def test_dlv_is_told_and_shows_the_lines_of_the_text(tmp_path):
    case = dbg.DAP_CASES["dlv"]
    dbg._need(*case["need"])
    (tmp_path / "go.mod").write_text("module p\n\ngo 1.21\n")
    with WpeSession(str(tmp_path), GO, filename="main.go", wait=2.0) as w:
        _mark_at(w, G_ONE)
        _mark_at(w, G_FOUR)
        _go_on(w)
        _stands(w, tmp_path, G_ONE, "", case["start_s"])
        _put_in_above(w, G_ONE)
        _go_on(w)
        _stands(w, tmp_path, G_FOUR + 2, TO_THREE)


def _close_the_window(w):
    w.key(dbg.CTRL_W, delay=1.0)
    assert dbg._wait_for(w, lambda: "int main" not in dbg._screen(w),
                         dbg.STEP_TIMEOUT_S), dbg._screen(w)


def _open_again(w):
    """The File Manager, the source's name and Enter."""
    w.key(dbg.F3, delay=1.2)
    w.key("p.c", delay=0.6)
    w.key("\r", delay=1.2)
    if "File-Manager" in dbg._screen(w):
        w.key(dbg.ESC, delay=1.0)
    assert dbg._wait_for(w, lambda: "int main" in dbg._screen(w),
                         dbg.STEP_TIMEOUT_S), dbg._screen(w)


def test_the_window_closed_and_opened_again(tmp_path):
    with _session(tmp_path) as w:
        _stop_with_marks(w, tmp_path, ONE, FOUR)
        _put_in_above(w, ONE)
        w.key(dbg.F2, delay=0.8)
        _close_the_window(w)
        _open_again(w)
        _go_on(w)
        _stands(w, tmp_path, FOUR + 2, TO_THREE)


def test_saved_and_closed_before_the_next_resume_still_gets_the_word(tmp_path):
    with _session(tmp_path) as w:
        _stop_with_marks(w, tmp_path, ONE, FOUR)
        _put_in_above(w, ONE)
        w.key(dbg.F2, delay=0.8)
        _close_the_window(w)
        _go_on(w)
        _says(w, dbg.CHANGED_SINCE_BUILT)
        _stands(w, tmp_path, FOUR + 2, TO_THREE)


def test_the_project_file_keeps_the_lines_of_the_text(tmp_path):
    """Saved while the session stands: the file holds the lines on the
    screen, not the ones the debugger is told."""
    dbg._need("gcc", "gdb")
    (tmp_path / "p.c").write_text(PROG)
    with WpeSession(str(tmp_path), dbg.PRJ_TEXT + "CMPFLAGS=\t-g\n",
                    filename="p.prj", wait=1.5) as w:
        dbg._open_the_project(w)
        _mark_at(w, ONE)
        _mark_at(w, FOUR)
        _go_on(w)
        dbg._run_the_projects_program(w)
        _stands(w, tmp_path, ONE, "", dbg.START_TIMEOUT_S)
        _put_in_above(w, ONE)
        w.key("\033x", delay=1.0)
        assert dbg._wait_for(
            w, lambda: "project list has unsaved" in dbg._screen(w),
            dbg.STEP_TIMEOUT_S), dbg._screen(w)
        w.key("s", delay=0.4)
        w.ended_within(dbg.STEP_TIMEOUT_S, "the quit to end the editor")
    saved = (tmp_path / "p.prj").read_text()
    lines = [row for row in saved.splitlines() if "BREAKPOINTS" in row]
    text = (tmp_path / "p.c").read_text().splitlines()
    for word in ("one", "four"):
        number = next(i for i, row in enumerate(text, 1) if word in row)
        assert any(":%d" % number in row for row in lines), (lines, text)


def test_go_to_definition_in_a_session_is_not_mapped(tmp_path):
    """A language server reads the text on the screen: its line is that
    text's line."""
    dbg._need("gcc", "gdb")
    method = "textDocument/definition"
    try:
        with WpeSession(str(tmp_path), PROG, filename="p.c", wait=1.5,
                        env_extra=lsp._server_env(tmp_path, [])) as w:
            _stop_with_marks(w, tmp_path, ONE)
            _put_in_above(w, 1)
            assert lsp._started(w, tmp_path), dbg._screen(w)
            assert lsp._ask(w, tmp_path, "d", method), dbg._screen(w)
            assert lsp._answered(w, tmp_path, method), dbg._screen(w)
            w._drain(1.0)
            w.key("Q", delay=0.4)
            w.save()
            rows = w.text().split("\n")
            assert rows[lsp.DEF_LINE].startswith("Q"), rows
    finally:
        lsp._release_the_stub(tmp_path)
        lsp._end_the_stub(tmp_path)


PY = (
    "def say(s):\n"
    '    open("out.txt", "a").write(s)\n'
    "\n"
    'say("one\\n")\n'
    'say("two\\n")\n'
    'say("three\\n")\n'
    'say("four\\n")\n'
)
JAVA = (
    "import java.nio.file.*;\n"
    "public class P {\n"
    "  static void say(String s) throws Exception {\n"
    '    Files.writeString(Path.of("out.txt"), s, StandardOpenOption.CREATE,'
    " StandardOpenOption.APPEND);\n"
    "  }\n"
    "  public static void main(String[] a) throws Exception {\n"
    '    say("one\\n");\n'
    '    say("two\\n");\n'
    '    say("three\\n");\n'
    '    say("four\\n");\n'
    "  }\n"
    "}\n"
)
A68 = (
    "INT y := 0;\n"
    "y := 1;\n"
    "y +:= 1;\n"
    "y +:= 1;\n"
    "y +:= 1;\n"
    "print ((y, new line))\n"
)
# filename, program, needs, first mark, mark below the edit, written at it
OTHERS = {
    "pdb": ("p.py", PY, ("python3",), 4, 7, TO_THREE),
    "jdb": ("P.java", JAVA, ("jdb", "javac"), 7, 10, TO_THREE),
    "a68g": ("p.a68", A68, ("a68g",), 2, 5, ""),
}


@pytest.mark.parametrize("debugger", sorted(OTHERS))
def test_the_other_debuggers_stop_below_an_edit_where_he_marked(tmp_path,
                                                                debugger):
    filename, program, need, first, below, written = OTHERS[debugger]
    dbg._need(*need)
    with WpeSession(str(tmp_path), program, filename=filename,
                    wait=1.5) as w:
        _mark_at(w, first)
        _mark_at(w, below)
        _go_on(w)
        _stands(w, tmp_path, first, "", dbg.START_TIMEOUT_S * 2)
        _put_in_above(w, first)
        _go_on(w)
        _stands(w, tmp_path, below + 2, written, dbg.START_TIMEOUT_S)


CALLS = PROG.split("int main")[0] + (
    "static void twice(void)\n"
    "{\n"
    ' say("a\\n");\n'
    "}\n"
    "int main(void)\n"
    "{\n"
    ' say("one\\n");\n'
    " twice();\n"
    " return 0;\n"
    "}\n"
)
C_INNER, C_FIRST, C_CALL = 7, 11, 12
R_CALLS = RUST.split("fn main")[0] + (
    "fn twice() {\n"
    '    say("a\\n");\n'
    "}\n"
    "fn main() {\n"
    '    say("one\\n");\n'
    "    twice();\n"
    "}\n"
)
RC_INNER, RC_FIRST, RC_CALL = 8, 11, 12


def _cursor_on_row(w, words):
    """Move down in the Stack window to the row that holds @words."""
    for _ in range(12):
        if words in dbg._cursor_row_text(w):
            return True
        w.key(dbg.DOWN, delay=0.2)
    return words in dbg._cursor_row_text(w)


def _whole_row(w):
    """The Stack window's row the cursor is on, its wrapped lines joined."""
    rows = w.display(drain=0)
    y = w.screen.cursor.y
    col = rows[y].index("#")
    text = ""
    for row in rows[y:]:
        part = row[col:].rstrip()[:-1].rstrip()     # without the right border
        if not part.endswith("\\"):
            return text + part
        text += part[:-1]
    return text


def _the_caller_frame_is_the_line_on_the_screen(w, filename, call):
    """Ctrl-G K: the caller's row names line @call, and Enter on it marks that
    line."""
    w.key(CTRL_G, "k", delay=0.8)
    assert dbg._wait_for(w, lambda: "#1 " in dbg._screen(w),
                         dbg.STEP_TIMEOUT_S), dbg._screen(w)
    assert _cursor_on_row(w, "#1 "), dbg._screen(w)
    row = _whole_row(w)
    if row.endswith(filename):                  # cut at the window's edge
        w.key(END, delay=0.5)
        row = dbg._cursor_row_text(w)
    assert "%s:%d" % (filename, call) in row, \
        "the caller's row should name line %d:\n%s" % (call, dbg._screen(w))
    w.key(HOME, delay=0.3)
    w.key("\r", delay=0.8)
    assert dbg._wait_for(w, lambda: dbg._mark_line(w) == call,
                         dbg.STEP_TIMEOUT_S), \
        "Enter on the caller's frame should mark line %d, mark %s:\n%s" \
        % (call, dbg._mark_line(w), dbg._screen(w))


@pytest.mark.parametrize("interface", dbg.GDB_INTERFACES)
def test_the_stack_window_of_gdb_means_the_lines_of_the_text(tmp_path,
                                                             interface):
    dbg._need("gcc", "gdb")
    with WpeSession(str(tmp_path), CALLS, filename="p.c", wait=1.5,
                    env_extra={dbg.GDB_INTERFACE_ENV: interface}) as w:
        _mark_at(w, C_INNER)
        _run_to(w, tmp_path, C_INNER, "one\n")
        _put_in_above(w, C_FIRST)
        _the_caller_frame_is_the_line_on_the_screen(w, "p.c", C_CALL + 2)


@pytest.mark.parametrize("adapter", ["lldb-dap", "gdb-dap"])
def test_the_stack_window_of_an_adapter_means_the_lines_of_the_text(tmp_path,
                                                                    adapter):
    case = dbg.DAP_CASES[adapter]
    dbg._need(*case["need"])
    with WpeSession(str(tmp_path), R_CALLS, filename="main.rs", wait=2.0,
                    env_extra=dict(case["env"])) as w:
        _mark_at(w, RC_INNER)
        _go_on(w)
        _stands(w, tmp_path, RC_INNER, "one\n", case["start_s"])
        _put_in_above(w, RC_FIRST)
        _the_caller_frame_is_the_line_on_the_screen(w, "main.rs", RC_CALL + 2)
